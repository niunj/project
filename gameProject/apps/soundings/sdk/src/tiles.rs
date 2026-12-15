//! World-anchored base tiles. Labels, symbols, current arrows and host overlays are screen-space passes.
use super::*;
#[cfg(not(target_arch = "wasm32"))]
use soundings_tile_cache::disk::Store;
use soundings_tile_cache::{Key, Lru, Tile};
pub const SIDE: u32 = 256;
pub const GUTTER: u32 = 2;
const BYTES: usize = SIDE as usize * SIDE as usize * 4;
pub const MIB: usize = 1 << 20;
#[derive(Clone)]
pub struct Placement {
    pub x: i32,
    pub y: i32,
    pub key: Key,
    pub pixels: Tile,
    #[cfg(all(feature = "gpu", not(target_arch = "wasm32")))]
    pub texture: Option<wgpu::BindGroup>,
}
#[derive(Default)]
struct Stats {
    frames: u64,
    hits: u64,
    misses: u64,
    disk_hits: u64,
    disk_errors: u64,
    last_tiles: usize,
    last_reused: usize,
    last_ms: f64,
    vertices: usize,
    source_vertices: usize,
}
pub struct Engine {
    memory: Lru<Key, Tile>,
    #[cfg(not(target_arch = "wasm32"))]
    disk: Option<Arc<Store>>,
    stats: Stats,
    pub atlas: crate::atlas::Atlas,
    #[cfg(all(feature = "gpu", not(target_arch = "wasm32")))]
    pub gpu: Option<crate::gpu::Backend>,
    pub gpu_limit: usize,
    pub backend: &'static str,
}
impl Default for Engine {
    fn default() -> Self {
        Self {
            memory: Lru::new(64 * MIB),
            #[cfg(not(target_arch = "wasm32"))]
            disk: None,
            stats: Default::default(),
            atlas: Default::default(),
            #[cfg(all(feature = "gpu", not(target_arch = "wasm32")))]
            gpu: None,
            gpu_limit: 64 * MIB,
            backend: "cpu",
        }
    }
}
#[cfg(not(target_arch = "wasm32"))]
pub(crate) fn workers() -> usize {
    std::thread::available_parallelism().map_or(2, |n| n.get().min(8))
}
impl Engine {
    pub fn configure(&mut self, memory: usize, gpu: usize, dir: &str, disk: usize) -> Result<()> {
        #[cfg(target_arch = "wasm32")]
        if !dir.is_empty() || disk != 0 {
            return Err("Disk cache requires a native filesystem");
        }
        #[cfg(not(target_arch = "wasm32"))]
        {
            self.disk = if disk == 0 {
                None
            } else {
                if dir.is_empty() {
                    return Err("Missing cache directory");
                }
                Some(Arc::new(
                    Store::open(std::path::Path::new(dir), disk as u64)
                        .map_err(|_| "Cannot open cache directory")?,
                ))
            };
        }
        self.gpu_limit = gpu;
        #[cfg(all(feature = "gpu", not(target_arch = "wasm32")))]
        if let Some(g) = &mut self.gpu {
            g.resize_cache(gpu)
        }
        self.memory = Lru::new(memory);
        Ok(())
    }
    pub fn clear(&mut self, disk: bool) -> Result<()> {
        self.memory.clear();
        self.atlas = Default::default();
        #[cfg(all(feature = "gpu", not(target_arch = "wasm32")))]
        if let Some(g) = &mut self.gpu {
            g.resize_cache(self.gpu_limit)
        }
        if disk {
            #[cfg(not(target_arch = "wasm32"))]
            if let Some(store) = &self.disk {
                store.clear().map_err(|_| "Cannot clear tile store")?;
            }
        }
        self.stats = Default::default();
        Ok(())
    }
    pub fn select(&mut self, backend: u32) -> Result<()> {
        if backend == 0 {
            #[cfg(all(feature = "gpu", not(target_arch = "wasm32")))]
            {
                self.gpu = None;
            }
            self.backend = "cpu";
            return Ok(());
        }
        if backend != 1 {
            return Err("Unknown backend");
        }
        #[cfg(all(feature = "gpu", not(target_arch = "wasm32")))]
        {
            let gpu = crate::gpu::Backend::new(self.gpu_limit)?;
            self.gpu = Some(gpu);
            self.backend = "wgpu";
            Ok(())
        }
        #[cfg(not(all(feature = "gpu", not(target_arch = "wasm32"))))]
        Err("wgpu is not compiled into this SDK")
    }
    pub fn metrics(&self, v: &View) -> Value {
        let s = &self.stats;
        #[cfg(not(target_arch = "wasm32"))]
        let threads = workers();
        #[cfg(target_arch = "wasm32")]
        let threads = 1;
        #[cfg(all(feature = "gpu", not(target_arch = "wasm32")))]
        let gpu = self.gpu.as_ref().map(crate::gpu::Backend::metrics);
        #[cfg(not(all(feature = "gpu", not(target_arch = "wasm32"))))]
        let gpu = Value::Null;
        json!({"backend":self.backend,"gpu":gpu,"threads":threads,"frames":s.frames,"lastRenderMs":s.last_ms,
    "tiles":s.last_tiles,"reused":s.last_reused,"memoryHits":s.hits,"diskHits":s.disk_hits,"diskErrors":s.disk_errors,
    "misses":s.misses,"memoryBytes":self.memory.bytes(),"tileSize":SIDE,"lod":v.lod(),
    "newTileVertices":s.vertices,"newTileSourceVertices":s.source_vertices,"indexEntries":v.chart.index.tree.entries(),
    "atlas":self.atlas.metrics(),"raster":v.chart.grid.as_ref().map(products::Grid::stats)})
    }
    pub fn finished(&mut self, ms: f64) {
        self.stats.frames += 1;
        self.stats.last_ms = ms;
    }
    pub fn gather(
        &mut self,
        v: &View,
        region: Option<[i32; 4]>,
        _allow_textures: bool,
    ) -> Result<Vec<Placement>> {
        let mut tiles = v.placements();
        if let Some([x, y, r, b]) = region {
            tiles.retain(|p| p.x < r && p.y < b && p.x + SIDE as i32 > x && p.y + SIDE as i32 > y);
        }
        let mut misses = Vec::new();
        self.stats.vertices = 0;
        self.stats.source_vertices = 0;
        for (i, p) in tiles.iter_mut().enumerate() {
            if let Some(data) = self.memory.get(p.key) {
                p.pixels = data.clone();
                self.stats.hits += 1;
                continue;
            }
            #[cfg(all(feature = "gpu", not(target_arch = "wasm32")))]
            if _allow_textures {
                // Pin the bind group until submission, even when new uploads evict its LRU slot.
                p.texture = self.gpu.as_mut().and_then(|g| g.lookup(p.key));
                if p.texture.is_some() {
                    continue;
                }
            }
            #[cfg(not(target_arch = "wasm32"))]
            if let Some(store) = &self.disk {
                match store.get(p.key, BYTES) {
                    Ok(Some(data)) => {
                        self.stats.disk_hits += 1;
                        self.memory.insert(p.key, data.clone(), BYTES);
                        p.pixels = data;
                        continue;
                    }
                    Err(_) => self.stats.disk_errors += 1,
                    _ => {}
                }
            }
            misses.push(i);
        }
        self.stats.last_tiles = tiles.len();
        self.stats.last_reused = tiles.len() - misses.len();
        self.stats.misses += misses.len() as u64;
        let draw = |&i: &usize| -> Result<_> {
            #[cfg(not(target_arch = "wasm32"))]
            if let Some(task) = &v.task {
                task.check()?;
            }
            let p = &tiles[i];
            let (data, n, total) = v.draw_tile(p.x, p.y)?;
            #[cfg(not(target_arch = "wasm32"))]
            if let Some(task) = &v.task {
                task.tile(misses.len());
            }
            Ok((i, data, n, total))
        };
        #[cfg(not(target_arch = "wasm32"))]
        let fresh = if misses.len() > 1 && workers() > 1 {
            use rayon::prelude::*;
            // Scoped workers are joined before an embedding host can unload the SDK.
            rayon::ThreadPoolBuilder::new()
                .num_threads(workers().min(misses.len()))
                .thread_name(|i| format!("snd-tile-{i}"))
                .build_scoped(
                    |t| t.run(),
                    |p| p.install(|| misses.par_iter().map(draw).collect::<Result<Vec<_>>>()),
                )
                .unwrap_or_else(|_| misses.iter().map(draw).collect())?
        } else {
            misses.iter().map(draw).collect::<Result<Vec<_>>>()?
        };
        #[cfg(target_arch = "wasm32")]
        let fresh = misses.iter().map(draw).collect::<Result<Vec<_>>>()?;
        for (i, data, n, total) in fresh {
            let p = &mut tiles[i];
            self.stats.vertices += n;
            self.stats.source_vertices += total;
            #[cfg(not(target_arch = "wasm32"))]
            if self
                .disk
                .as_ref()
                .is_some_and(|s| s.put(p.key, &data).is_err())
            {
                self.stats.disk_errors += 1
            }
            self.memory.insert(p.key, data.clone(), BYTES);
            p.pixels = data;
        }
        #[cfg(not(target_arch = "wasm32"))]
        if !misses.is_empty() && self.disk.as_ref().is_some_and(|s| s.maintain().is_err()) {
            self.stats.disk_errors += 1
        }
        Ok(tiles)
    }
    pub fn base(&mut self, v: &View, buf: &mut [u8], region: Option<[i32; 4]>) -> Result<()> {
        let tiles = self.gather(v, region, true)?;
        #[cfg(all(feature = "gpu", not(target_arch = "wasm32")))]
        if let Some(g) = &mut self.gpu {
            return g.draw(v.w, v.h, &tiles, buf);
        }
        for p in &tiles {
            let x = p.x.max(0);
            let w = ((p.x + SIDE as i32).min(v.w as i32) - x) as usize * 4;
            for y in p.y.max(0)..(p.y + SIDE as i32).min(v.h as i32) {
                let dst = (y as usize * v.w as usize + x as usize) * 4;
                let src = ((y - p.y) as usize * SIDE as usize + (x - p.x) as usize) * 4;
                buf[dst..dst + w].copy_from_slice(&p.pixels[src..src + w]);
            }
        }
        Ok(())
    }
}
impl View {
    pub(crate) fn lod(&self) -> i32 {
        self.mpp.log2().floor() as i32
    }
    pub fn metrics(&self) -> Value {
        self.engine
            .lock()
            .unwrap_or_else(|e| e.into_inner())
            .metrics(self)
    }
    pub fn backend(&mut self, id: u32) -> Result<()> {
        self.engine
            .lock()
            .map_err(|_| "Renderer unavailable")?
            .select(id)?;
        self.changed();
        Ok(())
    }
    pub fn configure_cache(
        &mut self,
        memory_mb: u32,
        grid_mb: u32,
        gpu_mb: u32,
        dir: &str,
        disk_mb: u32,
    ) -> Result<()> {
        if memory_mb > 1024 || !(1..=1024).contains(&grid_mb) || gpu_mb > 1024 || disk_mb > 4095 {
            return Err("Invalid cache limits");
        }
        self.engine
            .lock()
            .map_err(|_| "Renderer unavailable")?
            .configure(
                memory_mb as usize * MIB,
                gpu_mb as usize * MIB,
                dir,
                disk_mb as usize * MIB,
            )?;
        self.grid_budget = grid_mb as usize * MIB;
        if let Some(g) = &self.chart.grid {
            g.reset(self.grid_budget)
        }
        self.reset_layers();
        self.changed();
        Ok(())
    }
    pub fn clear_cache(&mut self, disk: bool) -> Result<()> {
        self.engine
            .lock()
            .map_err(|_| "Renderer unavailable")?
            .clear(disk)?;
        if let Some(g) = &self.chart.grid {
            g.reset(self.grid_budget)
        }
        self.reset_layers();
        self.changed();
        Ok(())
    }
    fn placements(&self) -> Vec<Placement> {
        let mut base = Sha256::new()
            .chain_update(b"soundings-tiles-0.3.0-2")
            .chain_update(self.fingerprint)
            .chain_update(self.mpp.to_le_bytes())
            .chain_update(self.layers.to_le_bytes())
            .chain_update([self.night as u8, self.transparent as u8])
            .chain_update((self.time as u64).to_le_bytes());
        for k in &self.hidden {
            base.update((k.len() as u64).to_le_bytes());
            base.update(k.as_bytes());
        }
        let top = self.world(0., 0.);
        let left = (top.x / self.mpp).round() as i64;
        let top = (-top.y / self.mpp).round() as i64;
        let size = SIDE as i64;
        let mut out = Vec::new();
        for y in top.div_euclid(size)..=(top + self.h as i64 - 1).div_euclid(size) {
            for x in left.div_euclid(size)..=(left + self.w as i64 - 1).div_euclid(size) {
                let key = base
                    .clone()
                    .chain_update(x.to_le_bytes())
                    .chain_update(y.to_le_bytes())
                    .finalize()
                    .into();
                out.push(Placement {
                    x: (x * size - left) as i32,
                    y: (y * size - top) as i32,
                    key,
                    pixels: Arc::from([]),
                    #[cfg(all(feature = "gpu", not(target_arch = "wasm32")))]
                    texture: None,
                });
            }
        }
        out
    }
    pub(crate) fn snapshot(&self) -> Self {
        Self {
            chart: self.chart.clone(),
            scene: self.scene.clone(),
            transparent: self.transparent,
            #[cfg(not(target_arch = "wasm32"))]
            task: self.task.clone(),
            engine: self.engine.clone(),
            grid_budget: self.grid_budget,
            time: self.time,
            fingerprint: self.fingerprint,
            w: self.w,
            h: self.h,
            center: self.center,
            mpp: self.mpp,
            layers: self.layers,
            night: self.night,
            revision: self.revision,
            draw_status: vec![],
            hidden: self.hidden.clone(),
        }
    }
}
