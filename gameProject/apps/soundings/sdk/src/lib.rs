//! Soundings — portable ENC inspection engine. Not for navigation.
mod atlas;
mod catalog;
mod demo;
mod enc;
mod ffi;
#[cfg(all(feature = "gpu", not(target_arch = "wasm32")))]
mod gpu;
mod products;
mod render;
mod tiles;
use serde_json::{json, Value};
use sha2::{Digest, Sha256};
use std::collections::BTreeMap;
use std::sync::{Arc, Mutex};
#[cfg(not(target_arch = "wasm32"))]
pub mod jobs;
mod scene;
mod view;

pub const LAND: u32 = 1;
pub const DEPTH: u32 = 2;
pub const SOUNDINGS: u32 = 4;
pub const MARKS: u32 = 8;
pub const OTHER: u32 = 16;
pub const GRID: u32 = 32;
pub const ALL: u32 = 63;
const R: f64 = 6378137.;
type Result<T> = std::result::Result<T, &'static str>;

#[derive(Clone, Copy, Debug)]
struct Point {
    x: f64,
    y: f64,
    z: Option<f64>,
}
impl Point {
    fn xy(x: f64, y: f64) -> Self {
        Self { x, y, z: None }
    }
    fn geo(lon: f64, lat: f64, z: Option<f64>) -> Result<Self> {
        if !(lon.abs() <= 180. && lat.abs() <= 85.05113) {
            return Err("Outside supported Mercator extent");
        }
        Ok(Self {
            x: R * lon.to_radians(),
            y: R * lat.to_radians().tan().asinh(),
            z,
        })
    }
    fn lon(self) -> f64 {
        (self.x / R).to_degrees()
    }
    fn lat(self) -> f64 {
        (self.y / R).sinh().atan().to_degrees()
    }
    fn same(self, p: Self) -> bool {
        self.x == p.x && self.y == p.y
    }
}
#[derive(Clone, Copy)]
struct Bounds {
    lo: Point,
    hi: Point,
}
impl Bounds {
    fn empty() -> Self {
        Self {
            lo: Point::xy(1e40, 1e40),
            hi: Point::xy(-1e40, -1e40),
        }
    }
    fn add(&mut self, p: Point) {
        self.lo.x = self.lo.x.min(p.x);
        self.lo.y = self.lo.y.min(p.y);
        self.hi.x = self.hi.x.max(p.x);
        self.hi.y = self.hi.y.max(p.y);
    }
    fn intersects(&self, b: Self) -> bool {
        self.lo.x <= b.hi.x && self.hi.x >= b.lo.x && self.lo.y <= b.hi.y && self.hi.y >= b.lo.y
    }
    fn center(self) -> Point {
        Point::xy((self.lo.x + self.hi.x) / 2., (self.lo.y + self.hi.y) / 2.)
    }
}
#[derive(Clone, Copy, PartialEq, Eq, Debug)]
enum Shape {
    Area,
    Line,
    Points,
}
type Path = Vec<Point>;
struct Feature {
    id: u32,
    kind: String,
    shape: Shape,
    attrs: BTreeMap<String, String>,
    records: Vec<Value>,
    paths: Vec<Path>,
    detail: Vec<Vec<i8>>,
    bounds: Bounds,
    layer: u32,
}
impl Feature {
    fn new(id: u32, kind: &str, shape: Shape) -> Self {
        let layer = match kind {
            "LandArea" | "Coastline" | "ShorelineConstruction" | "Road" | "BuiltUpArea" => LAND,
            "DepthArea" | "DredgedArea" | "DepthContour" => DEPTH,
            "Sounding" => SOUNDINGS,
            "Wreck" | "Obstruction" | "UnderwaterAwashRock" => MARKS,
            x if ["Buoy", "Beacon", "Light"].iter().any(|s| x.contains(s)) => MARKS,
            _ => OTHER,
        };
        Self {
            id,
            kind: kind.into(),
            shape,
            layer,
            attrs: BTreeMap::new(),
            records: vec![],
            paths: vec![],
            detail: vec![],
            bounds: Bounds::empty(),
        }
    }
    fn attr(&self, k: &str) -> &str {
        self.attrs.get(k).map(String::as_str).unwrap_or("")
    }
    fn order(&self) -> u32 {
        self.shape as u32 * 10
            + match self.layer {
                DEPTH => 1,
                LAND => 2,
                MARKS => 5,
                SOUNDINGS => 4,
                _ => 3,
            }
    }
    fn metadata(&self) -> bool {
        matches!(
            self.kind.as_str(),
            "DataCoverage"
                | "QualityOfBathymetricData"
                | "SoundingDatum"
                | "NavigationalSystemOfMarks"
                | "VerticalDatumOfData"
                | "QualityOfSurvey"
                | "QualityOfNonBathymetricData"
                | "TextPlacement"
        ) || self.attr("acronym").starts_with("M_")
    }
}
struct Index {
    bounds: Bounds,
    tree: soundings_spatial::PackedIndex,
}
impl Bounds {
    fn rect(self) -> [f64; 4] {
        [self.lo.x, self.lo.y, self.hi.x, self.hi.y]
    }
}
impl Index {
    fn build(items: &[Feature]) -> Self {
        let mut bounds = Bounds::empty();
        for item in items {
            bounds.add(item.bounds.lo);
            bounds.add(item.bounds.hi);
        }
        Self {
            bounds,
            tree: soundings_spatial::PackedIndex::build(
                items.iter().enumerate().map(|(i, f)| (i, f.bounds.rect())),
            ),
        }
    }
    fn query(&self, b: Bounds, out: &mut Vec<usize>) {
        self.tree.query(b.rect(), out)
    }
}
pub struct Chart {
    name: String,
    format: &'static str,
    items: Vec<Feature>,
    index: Index,
    skipped: usize,
    omitted: Vec<Value>,
    edition: u32,
    update: u32,
    withdrawn: bool,
    series: Vec<Vec<u8>>,
    grid: Option<products::Grid>,
}
impl Chart {
    pub fn parse(bytes: &[u8]) -> Result<Self> {
        Self::parse_with_progress(bytes, &|_| Ok(()))
    }
    fn parse_with_progress(bytes: &[u8], progress: &dyn Fn(u32) -> Result<()>) -> Result<Self> {
        if bytes.len() > 64 * 1024 * 1024 {
            return Err("Dataset exceeds 64 MiB");
        }
        if bytes.starts_with(b"\x89HDF\r\n\x1a\n") {
            products::grid(bytes, progress)
        } else if bytes
            .strip_prefix(b"\xef\xbb\xbf")
            .unwrap_or(bytes)
            .trim_ascii_start()
            .starts_with(b"<")
        {
            products::warnings(bytes)
        } else {
            enc::read_with_progress(&[bytes], progress)
        }
    }
    fn make(
        name: String,
        format: &'static str,
        mut items: Vec<Feature>,
        skipped: usize,
    ) -> Result<Self> {
        if items.is_empty() {
            return Err("No supported ENC geometry");
        }
        let prepare = |f: &mut Feature| {
            if f.shape != Shape::Points {
                f.detail = f
                    .paths
                    .iter()
                    .map(|p| detail_levels(p, f.shape == Shape::Area))
                    .collect();
            }
            for &p in f.paths.iter().flatten() {
                f.bounds.add(p)
            }
        };
        #[cfg(not(target_arch = "wasm32"))]
        let parallel = items.len() >= 1024
            && tiles::workers() > 1
            && rayon::ThreadPoolBuilder::new()
                .num_threads(tiles::workers())
                .thread_name(|i| format!("snd-geometry-{i}"))
                .build_scoped(
                    |thread| thread.run(),
                    |pool| {
                        pool.install(|| {
                            use rayon::prelude::*;
                            items.par_iter_mut().for_each(prepare);
                        })
                    },
                )
                .is_ok();
        #[cfg(target_arch = "wasm32")]
        let parallel = false;
        if !parallel {
            items.iter_mut().for_each(prepare);
        }
        items.sort_by_key(Feature::order);
        let index = Index::build(&items);
        if index.bounds.hi.x - index.bounds.lo.x > R * std::f64::consts::PI {
            return Err("Antimeridian cells are not supported");
        }
        Ok(Self {
            name,
            format,
            items,
            index,
            skipped,
            omitted: vec![],
            edition: 0,
            update: 0,
            withdrawn: false,
            series: vec![],
            grid: None,
        })
    }
}
#[derive(Clone)]
pub struct View {
    chart: Arc<Chart>,
    scene: Arc<scene::Scene>,
    transparent: bool,
    #[cfg(not(target_arch = "wasm32"))]
    task: Option<Arc<jobs::Progress>>,
    engine: Arc<Mutex<tiles::Engine>>,
    grid_budget: usize,
    time: usize,
    fingerprint: [u8; 32],
    w: u32,
    h: u32,
    center: Point,
    mpp: f64,
    layers: u32,
    night: bool,
    revision: u32,
    draw_status: Vec<&'static str>,
    hidden: std::collections::BTreeSet<String>,
}
impl Chart {
    pub fn summary(&self) -> Value {
        json!({"name":self.name,"format":self.format,"features":self.items.len(),"skipped":self.skipped,"depths":self.items.iter().flat_map(|f|f.paths.iter().flatten()).filter(|p|p.z.is_some()).count()})
    }
}

// Nested projected-distance levels retain the end points, closed rings and full query geometry.
fn detail_levels(path: &Path, area: bool) -> Vec<i8> {
    if path.len() < 8 {
        return vec![];
    }
    let mut levels = vec![i8::MAX; path.len()];
    let mut kept: Vec<_> = (0..path.len()).collect();
    for lod in -6..=17 {
        let tolerance = 0.45 * 2f64.powi(lod);
        let mut last = 0;
        let mut next = vec![0];
        for &i in &kept[1..] {
            if i + 1 == path.len()
                || (path[i].x - path[last].x)
                    .abs()
                    .max((path[i].y - path[last].y).abs())
                    >= tolerance
            {
                last = i;
                next.push(i);
            }
        }
        if area && next.len() < 4 {
            break;
        }
        for &i in &kept {
            levels[i] = lod as i8 - 1;
        }
        for &i in &next {
            levels[i] = i8::MAX;
        }
        kept = next;
        if kept.len() <= 2 {
            break;
        }
    }
    levels
}
