use super::*;
impl Default for View {
    fn default() -> Self {
        let mut v = Self {
            chart: Arc::new(demo::make()),
            engine: Default::default(),
            scene: Default::default(),
            transparent: false,
            #[cfg(not(target_arch = "wasm32"))]
            task: None,
            grid_budget: 48 * tiles::MIB,
            time: 0,
            fingerprint: [0; 32],
            w: 960,
            h: 640,
            center: Point::xy(0., 0.),
            mpp: 1.,
            layers: ALL,
            night: false,
            revision: 0,
            draw_status: vec![],
            hidden: Default::default(),
        };
        v.fit();
        v
    }
}
impl View {
    pub fn open(&mut self, bytes: &[u8]) -> Result<()> {
        let progress = |_percent| {
            #[cfg(not(target_arch = "wasm32"))]
            if let Some(task) = &self.task {
                return task.stage(_percent);
            }
            Ok(())
        };
        let chart = Chart::parse_with_progress(bytes, &progress)?;
        progress(95)?;
        if let Some(g) = &chart.grid {
            g.reset(self.grid_budget)
        }
        self.chart = Arc::new(chart);
        self.time = 0;
        self.fingerprint = Sha256::digest(bytes).into();
        self.fit();
        Ok(())
    }
    pub fn apply_update(&mut self, bytes: &[u8]) -> Result<()> {
        if self.chart.series.is_empty() || self.chart.withdrawn {
            return Err("Open an active ENC base cell first");
        }
        let mut series: Vec<_> = self.chart.series.iter().map(Vec::as_slice).collect();
        series.push(bytes);
        if series.len() > 256
            || series.iter().map(|s| s.len() as u64).sum::<u64>() > 64 * 1024 * 1024
        {
            return Err("Update series exceeds limits");
        }
        let chart = enc::read(&series)?;
        self.chart = Arc::new(chart);
        self.fingerprint = Sha256::new()
            .chain_update(self.fingerprint)
            .chain_update(bytes)
            .finalize()
            .into();
        self.changed();
        Ok(())
    }
    pub fn set_time(&mut self, index: usize) -> Result<()> {
        let g = self.chart.grid.as_ref().ok_or("No grid")?;
        if index >= g.frames.len() {
            return Err("Time index out of range");
        }
        g.validate(index)?;
        self.time = index;
        self.changed();
        Ok(())
    }
    pub fn demo(&mut self) {
        self.chart = Arc::new(demo::make());
        self.time = 0;
        self.fingerprint = [0; 32];
        self.fit()
    }
    pub fn resize(&mut self, w: u32, h: u32) -> Result<()> {
        if w == 0 || h == 0 || w > 8192 || h > 8192 || w as u64 * h as u64 > 16777216 {
            return Err("Invalid viewport size");
        }
        self.w = w;
        self.h = h;
        self.changed();
        Ok(())
    }
    pub(crate) fn changed(&mut self) {
        self.draw_status.clear();
        self.revision = self.revision.wrapping_add(1)
    }
    pub fn fit(&mut self) {
        let b = self.chart.index.bounds;
        self.center = b.center();
        if self.chart.format == "DEMO" {
            self.center = Point::geo(122.24, 30.1, None).unwrap();
            self.mpp = (10000. / self.w as f64).min(6500. / self.h as f64).max(2.);
            self.changed();
            return;
        }
        self.mpp = (((b.hi.x - b.lo.x) / self.w as f64).max((b.hi.y - b.lo.y) / self.h as f64)
            * 1.06)
            .clamp(0.1, 200000.);
        self.changed()
    }
    pub(crate) fn world(&self, x: f64, y: f64) -> Point {
        Point::xy(
            self.center.x + (x - self.w as f64 / 2.) * self.mpp,
            self.center.y - (y - self.h as f64 / 2.) * self.mpp,
        )
    }
    pub(crate) fn pixel(&self, p: Point) -> (f32, f32) {
        (
            ((p.x - self.center.x) / self.mpp + self.w as f64 / 2.) as f32,
            ((self.center.y - p.y) / self.mpp + self.h as f64 / 2.) as f32,
        )
    }
    pub fn pan(&mut self, dx: f64, dy: f64) {
        if dx.abs() <= 1e6 && dy.abs() <= 1e6 {
            self.center.x = (self.center.x - dx * self.mpp).clamp(-2.004e7, 2.004e7);
            self.center.y = (self.center.y + dy * self.mpp).clamp(-2.004e7, 2.004e7);
            self.changed()
        }
    }
    pub fn zoom(&mut self, factor: f64, x: f64, y: f64) {
        if factor.is_finite() && factor > 0. && x.abs() <= 8192. && y.abs() <= 8192. {
            let p = self.world(x, y);
            self.mpp = (self.mpp / factor).clamp(0.01, 200000.);
            let q = self.world(x, y);
            self.center.x += p.x - q.x;
            self.center.y += p.y - q.y;
            self.pan(0., 0.);
        }
    }
    pub fn style(&mut self, layers: u32, night: bool) {
        self.layers = layers & ALL;
        self.night = night;
        self.changed()
    }
    pub(crate) fn visible(&self, b: Bounds) -> Vec<usize> {
        let mut ids = Vec::new();
        self.chart.index.query(b, &mut ids);
        ids.retain(|&id| {
            let f = &self.chart.items[id];
            self.filter(f).is_none() && f.bounds.intersects(b)
        });
        ids.sort_unstable();
        ids
    }
    pub(crate) fn filter(&self, f: &Feature) -> Option<&'static str> {
        if f.metadata() {
            Some("metadata")
        } else if self.layers & f.layer == 0 {
            Some("layerHidden")
        } else if self.hidden.contains(&f.kind) {
            Some("typeHidden")
        } else if f.shape == Shape::Points
            && f.layer != MARKS
            && f.layer != SOUNDINGS
            && self.mpp > 18.
            && self.chart.format != "DEMO"
        {
            Some("overview")
        } else {
            None
        }
    }
    pub fn info(&self) -> Value {
        json!({"bounds":[self.chart.index.bounds.lo.lon(),self.chart.index.bounds.lo.lat(),self.chart.index.bounds.hi.lon(),self.chart.index.bounds.hi.lat()],"edition":self.chart.edition,"update":self.chart.update,"withdrawn":self.chart.withdrawn,"grid":self.chart.grid.as_ref().map(|g|g.info(self.time)),"name":self.chart.name,"format":self.chart.format,"features":self.chart.items.len(),"skipped":self.chart.skipped,"lon":self.center.lon(),"lat":self.center.lat(),"mpp":self.mpp*self.center.lat().to_radians().cos(),"width":self.w,"height":self.h,"layers":self.layers,"night":self.night,"revision":self.revision})
    }
    pub fn pick(&self, x: f64, y: f64) -> Value {
        let p = self.world(x, y);
        let r = 9. * self.mpp;
        let mut result = json!({"lon":p.lon(),"lat":p.lat(),"revision":self.revision});
        if !self.scene.layers.is_empty() {
            result["overlays"] = Value::Array(
                self.scene
                    .layers
                    .iter()
                    .rev()
                    .filter(|l| l.visible && l.opacity > 0.)
                    .filter_map(|l| {
                        let hit = self.overlay(l).pick(x, y);
                        if hit["feature"].is_null() && hit["error"].is_null() {
                            None
                        } else {
                            Some(json!({"id":l.id,"result":hit}))
                        }
                    })
                    .collect(),
            );
        }
        if let Some(g) = &self.chart.grid {
            if self.layers & DEPTH != 0 {
                let sample = match g.sample(p, self.time) {
                    Ok(a) => a,
                    Err(e) => {
                        result["error"] = json!(e);
                        return result;
                    }
                };
                if !sample.is_null() {
                    result["feature"] = sample;
                }
            }
            return result;
        }
        let mut hits = vec![];
        for &i in self
            .visible(Bounds {
                lo: self.world(x - 9., y + 9.),
                hi: self.world(x + 9., y - 9.),
            })
            .iter()
            .rev()
        {
            let f = &self.chart.items[i];
            let mut inside = false;
            let mut distance = f64::INFINITY;
            let mut depth = None;
            for path in &f.paths {
                if f.shape == Shape::Points {
                    for q in path {
                        let d = (p.x - q.x).hypot(p.y - q.y);
                        if d < distance {
                            distance = d;
                            depth = q.z
                        }
                    }
                } else {
                    for edge in path.windows(2) {
                        let (a, b) = (edge[0], edge[1]);
                        let (dx, dy) = (b.x - a.x, b.y - a.y);
                        if (a.y > p.y) != (b.y > p.y) && p.x < a.x + dx * (p.y - a.y) / dy {
                            inside = !inside
                        }
                        let t = (((p.x - a.x) * dx + (p.y - a.y) * dy)
                            / (dx * dx + dy * dy).max(1e-20))
                        .clamp(0., 1.);
                        distance = distance.min((a.x + t * dx - p.x).hypot(a.y + t * dy - p.y))
                    }
                }
            }
            let score = match f.shape {
                Shape::Points if distance <= r => distance,
                Shape::Line if distance <= r => r + distance,
                Shape::Area if inside => 3. * r,
                _ => continue,
            };
            hits.push((score, i, depth));
        }
        hits.sort_by(|a, b| a.0.total_cmp(&b.0));
        result["hits"] = json!(hits.iter().map(|(_, i, _)| *i).collect::<Vec<_>>());
        if let Some(&(_, i, depth)) = hits.first() {
            let f = &self.chart.items[i];
            result["feature"] = json!({"index":i,"id":f.id,"type":f.kind,"attributes":f.attrs,"depth":depth,"geometry":format!("{:?}",f.shape)});
        }
        result
    }
}
