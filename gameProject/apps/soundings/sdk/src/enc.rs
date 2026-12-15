//! Bounded ISO 8211 reader and ENC base-cell topology.
use super::*;
use std::collections::HashMap;
const BAD: &str = "Invalid or truncated ISO 8211 record";
type Bytes<'a> = &'a [u8];
type Key = (u8, u32);
type Codes = BTreeMap<u16, String>;
fn take<'a>(b: &mut Bytes<'a>, n: usize) -> Result<Bytes<'a>> {
    let (v, rest) = b.split_at_checked(n).ok_or(BAD)?;
    *b = rest;
    Ok(v)
}
fn num<const N: usize>(b: Bytes, i: usize) -> Result<[u8; N]> {
    b.get(i..i + N).ok_or(BAD)?.try_into().map_err(|_| BAD)
}
fn u16at(b: Bytes, i: usize) -> Result<u16> {
    Ok(u16::from_le_bytes(num(b, i)?))
}
fn u32at(b: Bytes, i: usize) -> Result<u32> {
    Ok(u32::from_le_bytes(num(b, i)?))
}
fn key(b: Bytes) -> Result<Key> {
    Ok((*b.first().ok_or(BAD)?, u32at(b, 1)?))
}
fn digits(b: Bytes) -> Result<usize> {
    b.iter().try_fold(0, |n, &c| {
        if c.is_ascii_digit() {
            Ok(n * 10 + (c - b'0') as usize)
        } else {
            Err(BAD)
        }
    })
}
fn field<'a>(b: &mut Bytes<'a>) -> Result<Bytes<'a>> {
    let n = b.iter().position(|&c| c == 31).ok_or(BAD)?;
    Ok(&take(b, n + 1)?[..n])
}
fn text(b: Bytes) -> String {
    String::from_utf8_lossy(b).into_owned()
}
struct Record<'a>(Vec<(Bytes<'a>, Bytes<'a>)>);
impl<'a> Record<'a> {
    fn get(&self, tag: Bytes) -> Bytes<'a> {
        self.0
            .iter()
            .find(|(t, _)| *t == tag)
            .map_or(&[], |(_, v)| v)
    }
    fn read(all: &mut Bytes<'a>) -> Result<Self> {
        let h = all.get(..24).ok_or(BAD)?;
        let n = digits(&h[..5])?;
        let base = digits(&h[12..17])?;
        let l = digits(&h[20..21])?;
        let o = digits(&h[21..22])?;
        let rec = take(all, n)?;
        let stride = 4 + l + o;
        if h[23] != b'4'
            || l == 0
            || o == 0
            || base < 25
            || base > n
            || rec[base - 1] != 30
            || !(base - 25).is_multiple_of(stride)
        {
            return Err(BAD);
        }
        let mut fields = Vec::new();
        let mut total = 0;
        for d in rec[24..base - 1].chunks_exact(stride) {
            let len = digits(&d[4..4 + l])?;
            let pos = base + digits(&d[4 + l..])?;
            total += len;
            if total > n - base {
                return Err(BAD);
            }
            let data = rec.get(pos..pos + len).ok_or(BAD)?;
            let data = data
                .strip_suffix(&[0])
                .unwrap_or(data)
                .strip_suffix(&[30])
                .ok_or(BAD)?;
            fields.push((&d[..4], data))
        }
        Ok(Self(fields))
    }
}
fn dictionary(mut b: Bytes) -> Result<Codes> {
    let mut map = Codes::new();
    while !b.is_empty() {
        let name = field(&mut b)?;
        if name.len() > 256 {
            return Err(BAD);
        }
        map.insert(u16at(take(&mut b, 2)?, 0)?, text(name));
    }
    Ok(map)
}
fn object(code: u16) -> String {
    match code {
        1 => "AdministrationArea",
        4 => "AnchorageArea",

        10 => "Berth",
        11 => "Bridge",
        12 => "Building",
        13 => "BuiltUpArea",

        30 => "Coastline",
        42 => "DepthArea",
        43 => "DepthContour",
        46 => "DredgedArea",
        51 => "Fairway",
        71 => "LandArea",
        72 => "LandElevation",
        73 => "LandRegion",
        74 => "Landmark",
        75 => "Light",
        84 => "MooringFacility",
        85 => "NavigationLine",
        86 => "Obstruction",
        90 => "Pile",
        112 => "RestrictedArea",
        114 => "River",
        116 => "Road",
        119 => "SeaAreaNamedWaterArea",
        121 => "SeabedArea",
        122 => "ShorelineConstruction",
        129 => "Sounding",
        153 => "UnderwaterAwashRock",
        159 => "Wreck",
        302 => "DataCoverage",

        _ => return catalog::kind(code),
    }
    .into()
}
fn attribute(code: u16) -> String {
    match code {
        75 => "colour",
        87 => "depthRangeMinimumValue",
        88 => "depthRangeMaximumValue",
        102 => "information",
        107 => "lightCharacteristic",
        116 => "name",
        174 => "valueOfDepthContour",
        179 => "valueOfSounding",
        301 => "nameNational",
        _ => {
            return catalog::legacy("attributes", code)["alias"]
                .as_str()
                .map(str::to_owned)
                .unwrap_or_else(|| format!("ATTR_{code}"))
        }
    }
    .into()
}
#[derive(Default, Clone, Copy)]
struct Scale {
    factor: [f64; 3],
    origin: [f64; 3],
}
impl Scale {
    fn point(&self, b: Bytes) -> Result<Point> {
        let value = |i: usize, j| -> Result<f64> {
            if self.factor[i] <= 0. {
                return Err("Missing coordinate multiplier");
            }
            Ok(self.origin[i] + i32::from_le_bytes(num(b, j)?) as f64 / self.factor[i])
        };
        Point::geo(
            value(0, 4)?,
            value(1, 0)?,
            if b.len() == 12 {
                Some(value(2, 8)?)
            } else {
                None
            },
        )
    }
}
#[derive(Clone, Copy)]
struct Link {
    key: Key,
    rev: bool,
}
fn links(b: Bytes, stride: usize) -> Result<Vec<Link>> {
    if !b.len().is_multiple_of(stride) {
        return Err(BAD);
    }
    b.chunks_exact(stride)
        .map(|c| {
            Ok(Link {
                key: key(c)?,
                rev: c[5] == 2,
            })
        })
        .collect()
}
#[derive(Default)]
struct Spatial {
    path: Path,
    refs: Vec<Link>,
}
struct Header {
    edition: u32,
    update: u32,
    delta: bool,
    national: u8,
    modern: bool,
    name: String,
    types: Codes,
    attrs: Codes,
    scale: Scale,
}
impl Header {
    fn read(r: Record) -> Result<Self> {
        let mut b = r.get(b"DSID");
        take(&mut b, 5)?;
        let mut h = Self {
            edition: 0,
            update: 0,
            delta: false,
            national: r.get(b"DSSI").get(2).copied().unwrap_or(1),
            modern: b.starts_with(b"S-100"),
            name: String::new(),
            types: Codes::new(),
            attrs: Codes::new(),
            scale: Scale::default(),
        };
        if h.modern {
            field(&mut b)?;
            field(&mut b)?;
            let prsp = text(field(&mut b)?);
            let edition = field(&mut b)?;
            if !prsp.contains("S-101") || !matches!(edition, b"2.0" | b"2.0.0") {
                return Err("Expected an S-101 2.0 base cell");
            }
            h.delta = match field(&mut b)? {
                b"1" => false,
                b"2" => true,
                _ => return Err("Invalid dataset purpose"),
            };
            h.name = text(field(&mut b)?);
            for _ in 0..3 {
                field(&mut b)?;
            }
            let ver = text(field(&mut b)?);
            let (ed, up) = ver.split_once('.').unwrap_or((&ver, "0"));
            h.edition = ed.parse().map_err(|_| BAD)?;
            h.update = up.parse().map_err(|_| BAD)?;
            h.types = dictionary(r.get(b"FTCS"))?;
            h.attrs = dictionary(r.get(b"ATCS"))?;
            if !h.delta && h.types.is_empty() {
                return Err(BAD);
            }
            let d = r.get(b"DSSI");
            for i in 0..3 {
                let origin = f64::from_le_bytes(num(d, i * 8)?);
                if !origin.is_finite() {
                    return Err(BAD);
                }
                h.scale.origin[i] = origin;
                h.scale.factor[i] = u32at(d, 24 + 4 * i)? as f64;
            }
        } else {
            h.delta = match take(&mut b, 2)?[0] {
                1 => false,
                2 => true,
                _ => return Err("Invalid S-57 purpose"),
            };
            h.name = text(field(&mut b)?);
            h.edition = text(field(&mut b)?).parse().map_err(|_| BAD)?;
            h.update = text(field(&mut b)?).parse().map_err(|_| BAD)?;
        }
        Ok(h)
    }
    fn feature(&self, r: &Record) -> Result<Option<(Feature, Vec<Link>)>> {
        let id = r.get(b"FRID");
        let code = u16at(id, if self.modern { 5 } else { 7 })?;
        let refs = if self.modern {
            links(r.get(b"SPAS"), 15)?
        } else {
            links(r.get(b"FSPT"), 8)?
        };

        let shape = if self.modern {
            match refs.first().map_or(0, |v| v.key.0) {
                110 | 115 => Shape::Points,
                120 | 125 => Shape::Line,
                130 => Shape::Area,
                _ => return Ok(None),
            }
        } else {
            match id[5] {
                1 => Shape::Points,
                2 => Shape::Line,
                3 => Shape::Area,
                _ => return Ok(None),
            }
        };
        let kind = if self.modern {
            self.types
                .get(&code)
                .ok_or("Unknown S-101 type code")?
                .clone()
        } else {
            object(code)
        };
        let mut f = Feature::new(u32at(id, 1)?, &kind, shape);
        if !self.modern {
            f.attrs.insert("OBJL".into(), code.to_string());
            if let Some(alias) = catalog::legacy("features", code)["alias"].as_str() {
                f.attrs.insert("acronym".into(), alias.into());
            }
        } else {
            f.attrs.insert("featureTypeCode".into(), code.to_string());
        }
        for &(tag, mut b) in &r.0 {
            if (self.modern && tag != b"ATTR")
                || (!self.modern && !matches!(tag, b"ATTF" | b"NATF"))
            {
                continue;
            }
            while !b.is_empty() {
                let header = take(&mut b, if self.modern { 7 } else { 2 })?;
                let k = u16at(header, 0)?;
                let name = if self.modern {
                    self.attrs
                        .get(&k)
                        .cloned()
                        .unwrap_or_else(|| format!("ATTR_{k}"))
                } else {
                    attribute(k)
                };
                let value = if tag == b"NATF" && self.national == 2 {
                    let count = b.chunks_exact(2).position(|v| v == [31, 0]).ok_or(BAD)?;
                    let raw = take(&mut b, (count + 1) * 2)?;
                    let units: Vec<_> = raw[..count * 2]
                        .chunks_exact(2)
                        .map(|p| u16::from_le_bytes([p[0], p[1]]))
                        .collect();
                    String::from_utf16_lossy(&units)
                } else {
                    let raw = field(&mut b)?;
                    if self.modern {
                        text(raw)
                    } else {
                        raw.iter().map(|&x| char::from(x)).collect()
                    }
                };
                let row = if self.modern {
                    &catalog::table()["S-101"]["attributes"][&name]
                } else {
                    catalog::legacy("attributes", k)
                };
                let labels: Vec<_> = value
                    .split(',')
                    .filter_map(|v| row["values"][v.trim()].as_str())
                    .collect();
                if self.modern {
                    f.records.push(json!({"code":k,"name":name,"index":u16at(header,2)?,"parent":u16at(header,4)?,"instruction":header[6],"value":value,"labels":labels}));
                } else {
                    f.records.push(json!({"code":k,"name":name,"alias":row["alias"],"value":value,"labels":labels}));
                }
                if !value.is_empty() {
                    f.attrs
                        .entry(name)
                        .and_modify(|v| {
                            v.push_str(", ");
                            v.push_str(&value)
                        })
                        .or_insert(value);
                }
            }
        }
        Ok(Some((f, refs)))
    }
    fn spatial(&self, r: &Record) -> Result<Option<(Key, Spatial)>> {
        let Some((_, id)) = r.0.iter().find(|(tag, _)| {
            if self.modern {
                matches!(*tag, b"PRID" | b"MRID" | b"CRID" | b"CCID" | b"SRID")
            } else {
                *tag == b"VRID"
            }
        }) else {
            return Ok(None);
        };
        let mut s = Spatial::default();
        for &(tag, mut b) in &r.0 {
            match tag {
                b"SG2D" | b"C2IT" | b"C2IL" | b"SG3D" | b"C3IT" | b"C3IL" => {
                    // S-101 puts one vertical CRS identifier before the entire tuple list.
                    if matches!(tag, b"C3IT" | b"C3IL") {
                        take(&mut b, 1)?;
                    }
                    let stride = if matches!(tag, b"C3IT" | b"C3IL" | b"SG3D") {
                        12
                    } else {
                        8
                    };
                    if !b.len().is_multiple_of(stride) {
                        return Err(BAD);
                    }
                    for chunk in b.chunks_exact(stride) {
                        s.path.push(self.scale.point(chunk)?)
                    }
                }
                b"CUCO" => s.refs.extend(links(b, 6)?),
                b"RIAS" => s.refs.extend(links(b, 8)?),
                b"VRPT" => s.refs.extend(links(b, 9)?),
                _ => {}
            }
        }
        Ok(Some((key(id)?, s)))
    }
}
struct Topology {
    nodes: HashMap<Key, Spatial>,
    budget: usize,
    modern: bool,
}
impl Topology {
    fn append(&mut self, f: &mut Feature, link: Link, depth: usize) -> Result<bool> {
        if depth >= 16 {
            return Err("Cyclic or deeply nested topology");
        }
        self.budget = self.budget.checked_sub(1).ok_or("Topology limit")?;
        let Some(s) = self.nodes.get(&link.key) else {
            return Ok(false);
        };
        let mut edge = Vec::new();
        let path = if !self.modern && link.key.0 == 130 {
            if s.refs.len() != 2 {
                return Ok(false);
            }
            let node = |i: usize| {
                self.nodes
                    .get(&s.refs[i].key)
                    .and_then(|n| n.path.first())
                    .copied()
            };
            let (Some(a), Some(b)) = (node(0), node(1)) else {
                return Ok(false);
            };
            edge.push(a);
            edge.extend_from_slice(&s.path);
            edge.push(b);
            &edge
        } else if !s.refs.is_empty() {
            let count = s.refs.len();
            for j in 0..count {
                let mut child =
                    self.nodes[&link.key].refs[if link.rev { count - 1 - j } else { j }];
                child.rev ^= link.rev;
                if !self.append(f, child, depth + 1)? {
                    return Ok(false);
                }
            }
            return Ok(true);
        } else {
            &s.path
        };
        if path.is_empty() {
            return Ok(false);
        }
        self.budget = self
            .budget
            .checked_sub(path.len())
            .ok_or("Geometry limit")?;
        let first = if link.rev {
            path[path.len() - 1]
        } else {
            path[0]
        };
        let join = f.shape != Shape::Points
            && f.paths.last().is_some_and(|p| {
                p.last().is_some_and(|q| q.same(first))
                    && !(f.shape == Shape::Area && p.len() > 2 && p[0].same(first))
            });
        if !join {
            f.paths.push(vec![])
        }
        let dest = f.paths.last_mut().ok_or(BAD)?;
        if link.rev {
            dest.extend(path.iter().rev().skip(join as usize))
        } else {
            dest.extend_from_slice(&path[join as usize..])
        }
        Ok(true)
    }
}

fn patch<T>(dest: &mut Vec<T>, src: Vec<T>, ctl: Bytes) -> Result<()> {
    if ctl.len() != 5 {
        return Err("Missing or repeated S-57 update control");
    }
    let at = (u16at(ctl, 1)? as usize).checked_sub(1).ok_or(BAD)?;
    let count = u16at(ctl, 3)? as usize;
    let end = match ctl[0] {
        1 => at,
        2 | 3 => at + count,
        _ => return Err(BAD),
    };
    if count == 0 || end > dest.len() || src.len() != if ctl[0] == 2 { 0 } else { count } {
        return Err("Invalid update range");
    }
    dest.splice(at..end, src);
    Ok(())
}
fn header<'a>(b: &mut Bytes<'a>) -> Result<Header> {
    if b.len() > 64 * 1024 * 1024
        || b.get(6) != Some(&b'L')
        || Record::read(b)?.get(b"DSID").is_empty()
    {
        return Err("Expected an unencrypted ENC base cell");
    }
    Header::read(Record::read(b)?)
}
pub fn read(series: &[&[u8]]) -> Result<Chart> {
    read_with_progress(series, &|_| Ok(()))
}
pub fn read_with_progress(series: &[&[u8]], progress: &dyn Fn(u32) -> Result<()>) -> Result<Chart> {
    let base = header(&mut &series[0][..])?;
    if base.delta || base.edition == 0 {
        return Err("Open a valid base cell first");
    }
    let mut topo = Topology {
        modern: base.modern,
        nodes: HashMap::new(),
        budget: 5_000_000,
    };
    let mut pending: BTreeMap<u32, Option<(Feature, Vec<Link>)>> = BTreeMap::new();
    let mut versions = HashMap::new();
    let mut skipped = 0;
    let mut scale = Scale::default();
    let mut withdrawn = false;
    let mut update = base.update;
    for (i, &mut_bytes) in series.iter().enumerate() {
        let mut b = mut_bytes;
        let mut h = header(&mut b)?;
        if i > 0 {
            let stem = |v: &str| v.rsplit_once('.').map(|(n, _)| n.to_owned());
            if !h.delta
                || h.modern != base.modern
                || stem(&h.name).is_none()
                || stem(&h.name) != stem(&base.name)
                || withdrawn
            {
                return Err("Wrong cell or update purpose");
            }
            if h.update != update.checked_add(1).ok_or(BAD)? {
                return Err("Missing, duplicate or out-of-order update");
            }
            if h.edition != base.edition {
                if !h.modern && h.edition == 0 && b.is_empty() {
                    withdrawn = true;
                    update = h.update;
                    break;
                }
                return Err("Edition mismatch");
            }
            update = h.update;
            if !h.modern {
                h.scale = scale;
            }
        }
        let mut records = 0usize;
        while !b.is_empty() {
            if records.is_multiple_of(256) {
                progress(
                    10 + ((mut_bytes.len() - b.len()) as u64 * 55 / mut_bytes.len() as u64) as u32,
                )?;
            }
            records += 1;
            let r = Record::read(&mut b)?;
            let d = r.get(b"DSPM");
            if !d.is_empty() && !h.modern {
                if d.get(5) != Some(&2) || d.get(15) != Some(&1) {
                    return Err("Unsupported S-57 coordinate system");
                }
                let xy = u32at(d, 16)? as f64;
                h.scale.factor = [xy, xy, u32at(d, 20)? as f64];
                scale = h.scale;
                continue;
            }
            let Some(&(tag, id)) = r.0.iter().find(|(t, _)| {
                matches!(
                    *t,
                    b"FRID" | b"VRID" | b"PRID" | b"MRID" | b"CRID" | b"CCID" | b"SRID"
                )
            }) else {
                if h.delta {
                    return Err("Unsupported ENC update record");
                }
                continue;
            };
            let k = key(id)?;
            if id.len() < 8 {
                return Err(BAD);
            }
            let version = u16at(id, id.len() - 3)?;
            let op = id[id.len() - 1];
            if !h.delta && op != 1 {
                return Err("Non-insert in base cell");
            }
            let prev = versions.get(&k).copied();
            match op {
                1 if prev.is_none() && (!h.delta || version == 1) => {
                    versions.insert(k, version);
                }
                2 | 3
                    if prev.is_some()
                        && (prev.and_then(|n: u16| n.checked_add(1)) == Some(version)
                            || (h.modern && op == 2 && version == 0)) =>
                {
                    if op == 2 {
                        versions.remove(&k);
                        if tag == b"FRID" {
                            pending.remove(&k.1);
                        } else {
                            topo.nodes.remove(&k);
                        }
                        continue;
                    }
                    versions.insert(k, version);
                }
                _ => return Err("Invalid record version or operation"),
            }
            if op == 3 && h.modern {
                return Err("S-101 modify instruction is unsupported");
            }
            if tag == b"FRID" {
                let feature = h.feature(&r)?;
                if op == 1 {
                    pending.insert(k.1, feature);
                } else {
                    if r.0.iter().any(|(t, _)| {
                        !matches!(
                            *t,
                            b"0001" | b"FRID" | b"FOID" | b"ATTF" | b"FSPT" | b"FSPC"
                        )
                    }) {
                        return Err("Unsupported feature update field");
                    }
                    let (f, refs) = pending.get_mut(&k.1).and_then(Option::as_mut).ok_or(BAD)?;
                    let (delta, links) = feature.ok_or(BAD)?;
                    if delta.attr("OBJL") != f.attr("OBJL") || delta.shape != f.shape {
                        return Err("Changed object class");
                    }
                    for record in delta.records {
                        f.records.retain(|old| old["code"] != record["code"]);
                        if record["value"] != "\x7f" {
                            f.records.push(record);
                        }
                    }
                    for (a, v) in delta.attrs {
                        if v == "\x7f" {
                            f.attrs.remove(&a);
                        } else {
                            f.attrs.insert(a, v);
                        }
                    }
                    if !links.is_empty() || !r.get(b"FSPC").is_empty() {
                        patch(refs, links, r.get(b"FSPC"))?;
                    }
                }
            } else {
                let (_, s) = h.spatial(&r)?.ok_or(BAD)?;
                if op == 1 {
                    topo.nodes.insert(k, s);
                } else {
                    if r.0.iter().any(|(t, _)| {
                        !matches!(
                            *t,
                            b"0001" | b"VRID" | b"VRPT" | b"VRPC" | b"SG2D" | b"SG3D" | b"SGCC"
                        )
                    }) {
                        return Err("Unsupported spatial update field");
                    }
                    let old = topo.nodes.get_mut(&k).ok_or(BAD)?;
                    if !s.path.is_empty() || !r.get(b"SGCC").is_empty() {
                        patch(&mut old.path, s.path, r.get(b"SGCC"))?;
                    }
                    if !s.refs.is_empty() || !r.get(b"VRPC").is_empty() {
                        patch(&mut old.refs, s.refs, r.get(b"VRPC"))?;
                    }
                }
            }
            if versions.len() > 500000 {
                return Err("Too many records");
            }
        }
    }
    let mut items = vec![];
    let mut omitted = vec![];
    let total = pending.len();
    for (i, (id, entry)) in pending.into_iter().enumerate() {
        if i.is_multiple_of(256) {
            progress(65 + (i * 20 / total) as u32)?;
        }
        let Some((mut f, refs)) = entry else {
            skipped += 1;
            omitted.push(json!({"id":id,"reason":"nonSpatialOrUnsupportedPrimitive"}));
            continue;
        };
        let mut valid = true;
        for link in refs {
            if !topo.append(&mut f, link, 0)? {
                valid = false;
                break;
            }
        }
        if f.shape == Shape::Area
            && f.paths
                .iter()
                .any(|p| p.len() < 4 || !p[0].same(p[p.len() - 1]))
        {
            valid = false
        }
        if valid && !f.paths.is_empty() {
            items.push(f)
        } else {
            if series.len() > 1 {
                return Err("Update produced incomplete geometry");
            }
            skipped += 1;
            omitted.push(json!({"id":id,"type":f.kind,"reason":"incompleteGeometry"}));
        }
    }
    progress(85)?;
    let mut chart = Chart::make(
        base.name,
        if base.modern { "S-101" } else { "S-57" },
        items,
        skipped,
    )?;
    chart.edition = base.edition;
    chart.update = update;
    chart.withdrawn = withdrawn;
    chart.omitted = omitted;
    if withdrawn {
        chart.items.clear();
        chart.index.tree = Default::default();
    }
    chart.series = series.iter().map(|b| b.to_vec()).collect();
    Ok(chart)
}
