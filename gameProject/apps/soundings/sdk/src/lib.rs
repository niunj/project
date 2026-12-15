//! Soundings — portable ENC inspection engine. Not for navigation.
mod catalog;
mod demo;
mod enc;
mod ffi;
mod products;
mod render;
use serde_json::{json, Value};
use std::collections::BTreeMap;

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
// Immutable bounding volume tree. Re-sort results by portrayal order after querying.
struct Index {
    bounds: Bounds,
    ids: Vec<usize>,
    children: Option<Box<[Index; 2]>>,
}
impl Index {
    fn build(items: &[Feature], mut ids: Vec<usize>) -> Self {
        let mut bounds = Bounds::empty();
        for &id in &ids {
            bounds.add(items[id].bounds.lo);
            bounds.add(items[id].bounds.hi);
        }
        let children = if ids.len() > 16 {
            let x = bounds.hi.x - bounds.lo.x > bounds.hi.y - bounds.lo.y;
            let key = |i: usize| {
                let c = items[i].bounds.center();
                if x {
                    c.x
                } else {
                    c.y
                }
            };
            let m = ids.len() / 2;
            ids.select_nth_unstable_by(m, |&i, &j| key(i).total_cmp(&key(j)));
            let right = ids.split_off(m);
            Some(Box::new([
                Self::build(items, std::mem::take(&mut ids)),
                Self::build(items, right),
            ]))
        } else {
            None
        };
        Self {
            bounds,
            ids,
            children,
        }
    }
    fn query(&self, b: Bounds, out: &mut Vec<usize>) {
        if !self.bounds.intersects(b) {
            return;
        }
        if let Some(nodes) = &self.children {
            for n in nodes.iter() {
                n.query(b, out)
            }
        } else {
            out.extend(&self.ids)
        }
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
        if bytes.len() > 64 * 1024 * 1024 {
            return Err("Dataset exceeds 64 MiB");
        }
        if bytes.starts_with(b"\x89HDF\r\n\x1a\n") {
            products::grid(bytes)
        } else if bytes
            .strip_prefix(b"\xef\xbb\xbf")
            .unwrap_or(bytes)
            .trim_ascii_start()
            .starts_with(b"<")
        {
            products::warnings(bytes)
        } else {
            enc::read(&[bytes])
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
        for f in &mut items {
            for &p in f.paths.iter().flatten() {
                f.bounds.add(p)
            }
        }
        items.sort_by_key(Feature::order);
        let index = Index::build(&items, (0..items.len()).collect());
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
pub struct View {
    chart: Chart,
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
impl Default for View {
    fn default() -> Self {
        let mut v = Self {
            chart: demo::make(),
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
        let chart = Chart::parse(bytes)?;
        self.chart = chart;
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
        self.chart = enc::read(&series)?;
        self.changed();
        Ok(())
    }
    pub fn set_time(&mut self, index: usize) -> Result<()> {
        let g = self.chart.grid.as_mut().ok_or("No grid")?;
        if index >= g.frames.len() {
            return Err("Time index out of range");
        }
        g.active = index;
        self.changed();
        Ok(())
    }
    pub fn demo(&mut self) {
        self.chart = demo::make();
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
    fn changed(&mut self) {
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
    fn world(&self, x: f64, y: f64) -> Point {
        Point::xy(
            self.center.x + (x - self.w as f64 / 2.) * self.mpp,
            self.center.y - (y - self.h as f64 / 2.) * self.mpp,
        )
    }
    fn pixel(&self, p: Point) -> (f32, f32) {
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
    fn visible(&self, b: Bounds) -> Vec<usize> {
        let mut ids = Vec::new();
        self.chart.index.query(b, &mut ids);
        ids.retain(|&id| {
            let f = &self.chart.items[id];
            self.filter(f).is_none() && f.bounds.intersects(b)
        });
        ids.sort_unstable();
        ids
    }
    fn filter(&self, f: &Feature) -> Option<&'static str> {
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
        json!({"bounds":[self.chart.index.bounds.lo.lon(),self.chart.index.bounds.lo.lat(),self.chart.index.bounds.hi.lon(),self.chart.index.bounds.hi.lat()],"edition":self.chart.edition,"update":self.chart.update,"withdrawn":self.chart.withdrawn,"grid":self.chart.grid.as_ref().map(products::Grid::info),"name":self.chart.name,"format":self.chart.format,"features":self.chart.items.len(),"skipped":self.chart.skipped,"lon":self.center.lon(),"lat":self.center.lat(),"mpp":self.mpp*self.center.lat().to_radians().cos(),"width":self.w,"height":self.h,"layers":self.layers,"night":self.night,"revision":self.revision})
    }
    pub fn pick(&self, x: f64, y: f64) -> Value {
        let p = self.world(x, y);
        let r = 9. * self.mpp;
        let mut result = json!({"lon":p.lon(),"lat":p.lat(),"revision":self.revision});
        if let Some(g) = &self.chart.grid {
            if self.layers & DEPTH != 0 {
                let sample = g.sample(p);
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
impl Chart {
    pub fn summary(&self) -> Value {
        json!({"name":self.name,"format":self.format,"features":self.items.len(),"skipped":self.skipped,"depths":self.items.iter().flat_map(|f|f.paths.iter().flatten()).filter(|p|p.z.is_some()).count()})
    }
}
