//! Unencrypted regular-grid products and geographic warning parts.
use super::*;
use hdf5_reader::{group::Group, messages::datatype::Datatype, Hdf5File};
const BAD: &str = "Invalid or unsupported S-100 grid";
type Pair = (f64, f64);
pub struct Grid {
    pub frames: Vec<(String, Vec<[f32; 2]>)>,
    pub active: usize,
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
impl Grid {
    pub fn info(&self) -> Value {
        json!({"specification":self.spec,"epsg":self.crs,"verticalDatum":self.datum,"origin":self.origin,"spacing":self.step,"columns":self.nx,"rows":self.ny,"fields":self.fields,"count":self.frames.len(),"active":self.active,"time":self.frames[self.active].0})
    }
    pub fn at(&self, lon: f64, lat: f64) -> Option<[f32; 2]> {
        let (x, y) = project(self.crs, lon, lat);
        let i = ((x - self.origin.0) / self.step.0).round();
        let j = ((y - self.origin.1) / self.step.1).round();
        if !(i >= 0. && i < self.nx as f64 && j >= 0. && j < self.ny as f64) {
            return None;
        }
        let a = self.frames[self.active].1[j as usize * self.nx + i as usize];
        a[0].is_finite().then_some(a)
    }
    pub(super) fn sample(&self, p: Point) -> Value {
        let Some([a, b]) = self.at(p.lon(), p.lat()) else {
            return Value::Null;
        };
        json!({"type":self.kind,"id":1,"geometry":"Grid","attributes":{(self.fields[0]):a,(self.fields[1]):b,"time":self.frames[self.active].0}})
    }
}
pub fn grid(bytes: &[u8]) -> Result<Chart> {
    let file = Hdf5File::from_bytes(bytes).map_err(|_| "Invalid HDF5 file")?;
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
        || nx.saturating_mul(ny).saturating_mul(groups.len()) > 12_000_000
    {
        return Err("Invalid grid or more than 12M samples");
    }
    let mut frames = vec![];
    for t in groups {
        let ds = t.dataset("values").map_err(|_| "Missing grid values")?;
        if ds.shape() != [ny as u64, nx as u64] {
            return Err("Grid shape mismatch");
        }
        let Datatype::Compound { size, fields: cols } = ds.dtype() else {
            return Err(BAD);
        };
        let size = *size as usize;
        if !(5..=64).contains(&size) {
            return Err(BAD);
        }
        let offset = |name: &str, byte: bool| -> Result<usize> {
            let c = cols
                .iter()
                .find(|c| c.name == name)
                .ok_or("Missing grid column")?;
            let off = c.byte_offset as usize;
            if byte {
                if !matches!(
                    c.datatype,
                    Datatype::FixedPoint { size: 1, .. } | Datatype::Enum { .. }
                ) || off >= size
                {
                    return Err(BAD);
                }
            } else if !matches!(c.datatype, Datatype::FloatingPoint { size: 4, .. })
                || off > size - 4
            {
                return Err(BAD);
            }
            Ok(off)
        };
        let trend = format == "S-104";
        let ia = offset(fields[0], false)?;
        let ib = offset(fields[1], trend)?;
        let raw = ds
            .read_native_bytes()
            .map_err(|_| "Failed to decode HDF5 values")?;
        if raw.len() != nx * ny * size {
            return Err(BAD);
        }
        let data = raw
            .chunks_exact(size)
            .map(|row| {
                let float = |i: usize| {
                    let v = f32::from_ne_bytes(row[i..i + 4].try_into().unwrap());
                    if !v.is_finite()
                        || v.abs() >= 1e6
                        || v == -9999.
                        || (format != "S-102" && v == -123.)
                    {
                        f32::NAN
                    } else {
                        v
                    }
                };
                [
                    float(ia),
                    if trend {
                        if row[ib] == 0 {
                            f32::NAN
                        } else {
                            row[ib] as f32
                        }
                    } else {
                        float(ib)
                    },
                ]
            })
            .collect();
        let time = if format == "S-102" {
            String::new()
        } else {
            string(&t, "timePoint")?
        };
        frames.push((time, data));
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
            ids: vec![],
            children: None,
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
        active: 0,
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
