//! Unencrypted regular-grid products and geographic warning parts.
use super::*;
use hdf5_reader::{group::Group, messages::datatype::Datatype, Hdf5File};
const BAD: &str = "Invalid or unsupported S-100 grid";
type Pair = (f64, f64);
pub struct Grid {
    pub frames: Vec<(String, Group)>,
    pages: Mutex<Pages>,
    crs: u32,
    origin: Pair,
    step: Pair,
    pub nx: usize,
    pub ny: usize,
    fields: [&'static str; 2],
    spec: String,
    datum: Option<f64>,
    pub kind: &'static str,
}
fn number(g: &Group, k: &str) -> Result<f64> {
    g.attribute(k)
        .and_then(|a| a.read_as_f64())
        .ok()
        .filter(|v| v.is_finite())
        .ok_or(BAD)
}
fn string(g: &Group, k: &str) -> Result<String> {
    g.attribute(k)
        .and_then(|a| a.read_string())
        .map_err(|_| BAD)
}
// WGS 84 transverse Mercator within a UTM zone. Invert numerically only for extent corners.
fn project(crs: u32, lon: f64, lat: f64) -> Pair {
    if crs == 4326 {
        return (lon, lat);
    }
    let p = lat.to_radians();
    let dl = (lon - ((crs % 100) as f64 * 6. - 183.)).to_radians();
    let e = 0.0066943799901413165_f64;
    let (s, c) = p.sin_cos();
    let t = p.tan().powi(2);
    let b = e / (1. - e) * c * c;
    let a = c * dl;
    let n = R / (1. - e * s * s).sqrt();
    let m = R
        * ((1. - e / 4. - 3. * e * e / 64. - 5. * e.powi(3) / 256.) * p
            - (3. * e / 8. + 3. * e * e / 32. + 45. * e.powi(3) / 1024.) * (2. * p).sin()
            + (15. * e * e / 256. + 45. * e.powi(3) / 1024.) * (4. * p).sin()
            - 35. * e.powi(3) / 3072. * (6. * p).sin());
    let x = 500000.
        + 0.9996
            * n
            * (a + (1. - t + b) * a.powi(3) / 6.
                + (5. - 18. * t + t * t + 72. * b - 58. * e / (1. - e)) * a.powi(5) / 120.);
    let y = if crs >= 32700 { 1e7 } else { 0. };
    (
        x,
        y + 0.9996
            * (m + n
                * p.tan()
                * (a * a / 2.
                    + (5. - t + 9. * b + 4. * b * b) * a.powi(4) / 24.
                    + (61. - 58. * t + t * t + 600. * b - 330. * e / (1. - e)) * a.powi(6) / 720.)),
    )
}
fn corner(crs: u32, x: f64, y: f64) -> Result<Point> {
    if crs == 4326 {
        return Point::geo(x, y, None);
    }
    let mid = (crs % 100) as f64 * 6. - 183.;
    let mut lon = mid;
    let mut lat = (y - if crs >= 32700 { 1e7 } else { 0. }) / 111100.;
    for _ in 0..10 {
        let (u, v) = project(crs, lon, lat);
        lon += (x - u) / (111320. * lat.to_radians().cos());
        lat += (y - v) / 111100.;
    }
    let (u, v) = project(crs, lon, lat);
    if (x - u).hypot(y - v) > 0.01 || (lon - mid).abs() > 6. {
        return Err(BAD);
    }
    Point::geo(lon, lat, None)
}
// File-backed hyperslabs. Each cursor pins only its most recent block.
use hdf5_reader::{error::Error, H5Type, SliceInfo, SliceInfoElem};
use soundings_tile_cache::Lru;
const PAGE: usize = 256;
#[derive(Clone, Copy)]
struct ValuePair([f32; 2]);
impl H5Type for ValuePair {
    fn hdf5_type() -> Datatype {
        Datatype::Compound {
            size: 8,
            fields: vec![],
        }
    }
    fn element_size(dtype: &Datatype) -> usize {
        if let Datatype::Compound { size, .. } = dtype {
            *size as usize
        } else {
            0
        }
    }
    fn from_bytes(bytes: &[u8], dtype: &Datatype) -> hdf5_reader::error::Result<Self> {
        let bad = || Error::InvalidData("Malformed grid sample".into());
        let Datatype::Compound { fields, .. } = dtype else {
            return Err(bad());
        };
        let mut pair = [f32::NAN; 2];
        for field in fields {
            let key = field.name.as_str();
            let slot = match key {
                "depth" | "surfaceCurrentSpeed" | "waterLevelHeight" => 0,
                "uncertainty" | "waterLevelTrend" | "surfaceCurrentDirection" => 1,
                _ => continue,
            };
            let slice = bytes.get(field.byte_offset as usize..).ok_or_else(bad)?;
            let v = if key == "waterLevelTrend" {
                *slice.first().ok_or_else(bad)? as f32
            } else {
                f32::from_bytes(slice, &field.datatype)?
            };
            if v.is_finite()
                && v.abs() < 1e6
                && v != -9999.
                && !(v == -123. && !matches!(key, "depth" | "uncertainty"))
                && !(key == "waterLevelTrend" && v == 0.)
            {
                pair[slot] = v
            }
        }
        Ok(Self(pair))
    }
}
type Block = Arc<Vec<ValuePair>>;
type SharedBlock = Arc<std::sync::OnceLock<Result<Block>>>;
struct Pages {
    cache: Lru<(usize, usize, usize), SharedBlock>,
    hits: u64,
    reads: u64,
}
impl Pages {
    fn new(n: usize) -> Self {
        Self {
            cache: Lru::new(n),
            hits: 0,
            reads: 0,
        }
    }
}
pub struct Sampler<'a> {
    grid: &'a Grid,
    time: usize,
    x0: usize,
    y0: usize,
    stride: usize,
    data: Option<Block>,
}
impl Sampler<'_> {
    pub fn read(&mut self, x: usize, y: usize) -> Result<[f32; 2]> {
        if self.data.is_none() || x / PAGE != self.x0 / PAGE || y / PAGE != self.y0 / PAGE {
            let x0 = x / PAGE * PAGE;
            let y0 = y / PAGE * PAGE;
            let data = self.grid.block(self.time, x0, y0)?;
            self.x0 = x0;
            self.y0 = y0;
            self.stride = PAGE.min(self.grid.nx - x0);
            self.data = Some(data);
        }
        Ok(self.data.as_ref().ok_or(BAD)?[(y - self.y0) * self.stride + x - self.x0].0)
    }
    pub fn at(&mut self, lon: f64, lat: f64) -> Result<Option<[f32; 2]>> {
        let g = self.grid;
        let (x, y) = project(g.crs, lon, lat);
        let i = ((x - g.origin.0) / g.step.0).round();
        let j = ((y - g.origin.1) / g.step.1).round();
        if !(i >= 0. && i < g.nx as f64 && j >= 0. && j < g.ny as f64) {
            return Ok(None);
        }
        let a = self.read(i as usize, j as usize)?;
        Ok(a[0].is_finite().then_some(a))
    }
}
impl Grid {
    pub fn info(&self, time: usize) -> Value {
        json!({"specification":self.spec,"epsg":self.crs,"verticalDatum":self.datum,"origin":self.origin,"spacing":self.step,"columns":self.nx,"rows":self.ny,"fields":self.fields,"count":self.frames.len(),"active":time,"time":self.frames[time].0})
    }
    fn dataset(&self, index: usize) -> Result<hdf5_reader::Dataset> {
        self.frames
            .get(index)
            .ok_or(BAD)?
            .1
            .dataset("values")
            .map_err(|_| "Missing grid values")
    }
    pub fn validate(&self, index: usize) -> Result<()> {
        let ds = self.dataset(index)?;
        if ds.shape() != [self.ny as u64, self.nx as u64] {
            return Err("Grid shape mismatch");
        }
        let Datatype::Compound { size, fields } = ds.dtype() else {
            return Err(BAD);
        };
        if !(5..=64).contains(size) {
            return Err(BAD);
        }
        for &k in &self.fields {
            let field = fields
                .iter()
                .find(|f| f.name == k)
                .ok_or("Missing grid column")?;
            let ok = if k == "waterLevelTrend" {
                matches!(
                    field.datatype,
                    Datatype::FixedPoint { size: 1, .. } | Datatype::Enum { .. }
                ) && field.byte_offset < *size
            } else {
                matches!(field.datatype, Datatype::FloatingPoint { size: 4, .. })
                    && field.byte_offset <= size - 4
            };
            if !ok {
                return Err(BAD);
            }
        }
        Ok(())
    }
    fn block(&self, t: usize, x: usize, y: usize) -> Result<Block> {
        let key = (t, x, y);
        let mut pages = self.pages.lock().map_err(|_| BAD)?;
        let slot = if let Some(slot) = pages.cache.get(key).cloned() {
            pages.hits += 1;
            slot
        } else {
            let slot = SharedBlock::default();
            pages.reads += 1;
            pages.cache.insert(
                key,
                slot.clone(),
                PAGE.min(self.nx - x) * PAGE.min(self.ny - y) * 8,
            );
            slot
        };
        drop(pages);
        // Decode unrelated pages concurrently, sharing a single in-flight decode per key.
        slot.get_or_init(|| self.decode(t, x, y)).clone()
    }
    fn decode(&self, t: usize, x: usize, y: usize) -> Result<Block> {
        let range = |start: usize, max: usize| SliceInfoElem::Slice {
            start: start as u64,
            end: (start + PAGE).min(max) as u64,
            step: 1,
        };
        let selection = SliceInfo {
            selections: vec![range(y, self.ny), range(x, self.nx)],
        };
        let ds = self.dataset(t)?;
        let values = ds
            .read_slice::<ValuePair>(&selection)
            .map_err(|_| "Could not decode grid block")?;
        let (data, offset) = values.into_raw_vec_and_offset();
        if offset.unwrap_or(0) != 0 || data.len() != PAGE.min(self.nx - x) * PAGE.min(self.ny - y) {
            return Err(BAD);
        }
        Ok(Arc::new(data))
    }
    pub fn stats(&self) -> Value {
        let p = self.pages.lock().unwrap_or_else(|e| e.into_inner());
        json!({"blocks":p.cache.count(),"bytes":p.cache.bytes(),"hits":p.hits,"reads":p.reads,"blockSize":PAGE})
    }
    pub fn reset(&self, limit: usize) {
        *self.pages.lock().unwrap_or_else(|e| e.into_inner()) = Pages::new(limit)
    }
    pub fn sampler(&self, time: usize) -> Sampler<'_> {
        Sampler {
            grid: self,
            time,
            x0: 0,
            y0: 0,
            stride: 0,
            data: None,
        }
    }
    pub fn sample(&self, p: Point, t: usize) -> Result<Value> {
        let Some([a, b]) = self.sampler(t).at(p.lon(), p.lat())? else {
            return Ok(Value::Null);
        };
        Ok(
            json!({"type":self.kind,"id":1,"geometry":"Grid","attributes":{(self.fields[0]):a,(self.fields[1]):b,"time":self.frames[t].0}}),
        )
    }
}

pub fn grid(bytes: &[u8], progress: &dyn Fn(u32) -> Result<()>) -> Result<Chart> {
    let file = Hdf5File::from_bytes_with_options(
        bytes,
        hdf5_reader::OpenOptions::default()
            .with_max_read_bytes(64 << 20)
            .with_max_chunk_bytes(64 << 20),
    )
    .map_err(|_| "Invalid HDF5 file")?;
    let root = file.root_group().map_err(|_| BAD)?;
    let spec = string(&root, "productSpecification")?;
    let (format, kind, fields) = match spec.as_str() {
        "INT.IHO.S-102.2.1"
        | "INT.IHO.S-102.2.1.0"
        | "INT.IHO.S-102.2.2"
        | "INT.IHO.S-102.2.2.0"
        | "INT.IHO.S-102.3.0"
        | "INT.IHO.S-102.3.0.0" => ("S-102", "BathymetryCoverage", ["depth", "uncertainty"]),
        "INT.IHO.S-104.1.1" | "INT.IHO.S-104.2.0" | "INT.IHO.S-104.2.0.0" => (
            "S-104",
            "WaterLevel",
            ["waterLevelHeight", "waterLevelTrend"],
        ),
        "INT.IHO.S-111.1.2" | "INT.IHO.S-111.2.0" | "INT.IHO.S-111.2.0.0" => (
            "S-111",
            "SurfaceCurrent",
            ["surfaceCurrentSpeed", "surfaceCurrentDirection"],
        ),
        _ => return Err("Unsupported HDF5 product or edition"),
    };
    let crs =
        number(&root, "horizontalCRS").or_else(|_| number(&root, "horizontalDatumValue"))? as u32;
    if !matches!(crs,4326|32601..=32660|32701..=32760) {
        return Err("Expected WGS84 geographic or UTM coordinates");
    }
    let coverage = root.group(kind).map_err(|_| BAD)?;
    if number(&coverage, "dataCodingFormat").unwrap_or(2.) != 2. {
        return Err("Only regular DCF2 grids are supported");
    }
    let instances = coverage.groups().map_err(|_| BAD)?;
    let [g] = instances.as_slice() else {
        return Err("Expected one grid instance");
    };
    let origin = (
        number(g, "gridOriginLongitude")?,
        number(g, "gridOriginLatitude")?,
    );
    let step = (
        number(g, "gridSpacingLongitudinal")?,
        number(g, "gridSpacingLatitudinal")?,
    );
    let nx = number(g, "numPointsLongitudinal")? as usize;
    let ny = number(g, "numPointsLatitudinal")? as usize;
    let mut groups = g.groups().map_err(|_| BAD)?;
    groups.retain(|s| {
        s.name()
            .rsplit('/')
            .next()
            .unwrap_or("")
            .starts_with("Group_")
    });
    groups.sort_by_key(|s| {
        s.name()
            .rsplit('_')
            .next()
            .and_then(|n| n.parse::<u32>().ok())
    });
    if step.0 <= 0.
        || step.1 <= 0.
        || nx == 0
        || ny == 0
        || groups.is_empty()
        || groups.len() > 4096
        || nx.saturating_mul(ny) > 268_435_456
    {
        return Err("Invalid grid or frame exceeds 256M samples");
    }
    let mut frames = vec![];
    let count = groups.len();
    for (i, t) in groups.into_iter().enumerate() {
        if i.is_multiple_of(32) {
            progress(20 + (i * 65 / count) as u32)?;
        }
        let time = if format == "S-102" {
            String::new()
        } else {
            string(&t, "timePoint")?
        };
        frames.push((time, t));
    }
    let mut bounds = Bounds::empty();
    for (i, j) in [(0, 0), (nx, 0), (nx, ny), (0, ny)] {
        let p = corner(
            crs,
            origin.0 + (i as f64 - 0.5) * step.0,
            origin.1 + (j as f64 - 0.5) * step.1,
        )?;
        bounds.add(p);
    }
    if bounds.hi.x - bounds.lo.x > R * std::f64::consts::PI {
        return Err(BAD);
    }
    let mut chart = Chart {
        name: kind.into(),
        format,
        items: vec![],
        index: Index {
            bounds,
            tree: Default::default(),
        },
        skipped: 0,
        omitted: vec![],
        edition: 0,
        update: 0,
        withdrawn: false,
        series: vec![],
        grid: None,
    };
    chart.grid = Some(Grid {
        frames,
        pages: Mutex::new(Pages::new(48 << 20)),
        crs,
        origin,
        step,
        nx,
        ny,
        fields,
        spec,
        datum: number(&root, "verticalDatum").ok(),
        kind,
    });
    chart.grid.as_ref().ok_or(BAD)?.validate(0)?;
    Ok(chart)
}
pub fn warnings(bytes: &[u8]) -> Result<Chart> {
    let bad = "Invalid S-124 GML";
    let doc = roxmltree::Document::parse_with_options(
        std::str::from_utf8(bytes).map_err(|_| bad)?,
        roxmltree::ParsingOptions {
            nodes_limit: 200000,
            ..Default::default()
        },
    )
    .map_err(|_| bad)?;
    let root = doc.root_element();
    let get = |key: &str| {
        root.descendants()
            .find(|n| n.tag_name().name() == key)
            .and_then(|n| n.text())
            .unwrap_or("")
    };
    if !root.has_tag_name(("http://www.iho.int/S124/2.0", "Dataset"))
        || get("productIdentifier") != "S-124"
        || get("productEdition") != "2.0.0"
        || get("datasetPurpose") != "base"
    {
        return Err("Expected an S-124 2.0.0 base dataset");
    }
    let mut items = vec![];
    let mut skipped = 0;
    for part in root
        .descendants()
        .filter(|n| n.tag_name().name() == "NavwarnPart")
    {
        let mut paths = vec![];
        let mut shape = None;
        for node in part
            .descendants()
            .filter(|n| matches!(n.tag_name().name(), "posList" | "pos"))
        {
            if node.ancestors().any(|n| {
                n.attribute("srsDimension").is_some_and(|v| v != "2")
                    || n.attribute("srsName").is_some_and(|v| !v.ends_with("4326"))
            }) {
                return Err("Expected 2D latitude/longitude");
            }
            let coords = node
                .text()
                .ok_or(bad)?
                .split_whitespace()
                .map(|s| s.parse::<f64>().map_err(|_| bad))
                .collect::<Result<Vec<_>>>()?;
            if coords.is_empty() || coords.len() % 2 != 0 {
                return Err(bad);
            }
            let path = coords
                .chunks_exact(2)
                .map(|p| Point::geo(p[1], p[0], None))
                .collect::<Result<Vec<_>>>()?;
            let kind = if node
                .ancestors()
                .any(|n| n.tag_name().name() == "LinearRing")
            {
                if path.len() < 4 || !path[0].same(*path.last().unwrap()) {
                    return Err(bad);
                }
                Shape::Area
            } else if path.len() == 1 {
                Shape::Points
            } else {
                Shape::Line
            };
            if shape.replace(kind).is_some_and(|s| s != kind) {
                return Err("Mixed GML geometry");
            }
            paths.push(path);
        }
        let Some(shape) = shape else {
            skipped += 1;
            continue;
        };
        let mut f = Feature::new(items.len() as u32 + 1, "NavwarnPart", shape);
        f.layer = MARKS;
        f.paths = paths;
        for k in [
            "publicationTime",
            "warningNumber",
            "nameOfSeries",
            "year",
            "navwarnTypeGeneral",
        ] {
            f.attrs.insert(k.into(), get(k).into());
        }
        f.attrs.insert(
            "information".into(),
            part.descendants()
                .filter(|n| n.tag_name().name() == "text")
                .filter_map(|n| n.text())
                .collect::<Vec<_>>()
                .join("\n"),
        );
        items.push(f);
    }
    Chart::make(get("datasetFileIdentifier").into(), "S-124", items, skipped)
}
