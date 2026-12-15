//! Unsafe code is confined to the host boundary. Handles must be live and
//! exclusively borrowed. The caller owns input and output byte arrays.
use super::*;
mod engine;
use std::{
    ffi::{c_char, CString},
    panic::{catch_unwind, AssertUnwindSafe},
    ptr, slice,
};
pub struct Handle {
    view: View,
    error: CString,
    reply: CString,
    events: u32,
}
#[no_mangle]
pub extern "C" fn snd_abi() -> u32 {
    1
}
#[no_mangle]
pub extern "C" fn snd_create() -> *mut Handle {
    catch_unwind(|| {
        Box::into_raw(Box::new(Handle {
            view: View::default(),
            error: CString::default(),
            reply: CString::default(),
            events: 0,
        }))
    })
    .unwrap_or(ptr::null_mut())
}
#[no_mangle]
pub unsafe extern "C" fn snd_destroy(h: *mut Handle) {
    if !h.is_null() {
        drop(Box::from_raw(h))
    }
}
fn run(h: Option<&mut Handle>, op: impl FnOnce(&mut View) -> Result<()>) -> i32 {
    let Some(h) = h else { return 0 };
    let revision = h.view.revision;
    match catch_unwind(AssertUnwindSafe(|| op(&mut h.view))).unwrap_or(Err("SDK internal error")) {
        Ok(()) => {
            if h.view.revision != revision {
                h.events |= 1;
            }
            h.error = CString::default();
            1
        }
        Err(e) => {
            h.events |= 2;
            h.error = CString::new(e).unwrap_or_default();
            0
        }
    }
}
#[no_mangle]
pub unsafe extern "C" fn snd_open(h: Option<&mut Handle>, data: *const u8, n: u32) -> i32 {
    run(h, |v| {
        if data.is_null() || n == 0 || n > 64 * 1024 * 1024 {
            return Err("Expected a non-empty cell up to 64 MiB");
        }
        v.open(slice::from_raw_parts(data, n as usize))
    })
}
#[no_mangle]
pub extern "C" fn snd_demo(h: Option<&mut Handle>) -> i32 {
    run(h, |v| {
        v.demo();
        Ok(())
    })
}
#[no_mangle]
pub extern "C" fn snd_resize(h: Option<&mut Handle>, w: i32, y: i32) -> i32 {
    run(h, |v| v.resize(w as u32, y as u32))
}
#[no_mangle]
pub extern "C" fn snd_fit(h: Option<&mut Handle>) {
    run(h, |v| {
        v.fit();
        Ok(())
    });
}
#[no_mangle]
pub extern "C" fn snd_pan(h: Option<&mut Handle>, dx: f64, dy: f64) {
    run(h, |v| {
        v.pan(dx, dy);
        Ok(())
    });
}
#[no_mangle]
pub extern "C" fn snd_zoom(h: Option<&mut Handle>, factor: f64, x: f64, y: f64) {
    run(h, |v| {
        v.zoom(factor, x, y);
        Ok(())
    });
}
#[no_mangle]
pub extern "C" fn snd_style(h: Option<&mut Handle>, layers: u32, night: i32) {
    run(h, |v| {
        v.style(layers, night != 0);
        Ok(())
    });
}
#[no_mangle]
pub unsafe extern "C" fn snd_render(h: Option<&mut Handle>, data: *mut u8, n: u32) -> i32 {
    run(h, |v| {
        let len = v.w * v.h * 4;
        if data.is_null() || n < len {
            return Err("RGBA buffer too small");
        }
        v.render_traced(slice::from_raw_parts_mut(data, len as usize))
    })
}
fn query(h: Option<&mut Handle>, f: impl FnOnce(&View) -> Value) -> *const c_char {
    let Some(h) = h else { return c"{}".as_ptr() };
    h.reply = catch_unwind(AssertUnwindSafe(|| {
        CString::new(f(&h.view).to_string()).unwrap_or_default()
    }))
    .unwrap_or_default();
    h.reply.as_ptr()
}
#[no_mangle]
pub extern "C" fn snd_info(h: Option<&mut Handle>) -> *const c_char {
    query(h, View::info)
}
#[no_mangle]
pub extern "C" fn snd_pick(h: Option<&mut Handle>, x: f64, y: f64) -> *const c_char {
    query(h, |v| v.pick(x, y))
}
#[no_mangle]
pub extern "C" fn snd_error(h: Option<&Handle>) -> *const c_char {
    h.map_or(c"Invalid view".as_ptr(), |h| h.error.as_ptr())
}

// A Web Worker owns one view and reuses its linear-memory transfer buffer.
#[cfg(target_arch = "wasm32")]
#[no_mangle]
pub extern "C" fn snd_alloc(n: u32) -> *mut u8 {
    if n == 0 || n > 64 * 1024 * 1024 {
        return ptr::null_mut();
    }
    Box::into_raw(vec![0_u8; n as usize].into_boxed_slice()).cast()
}
#[cfg(target_arch = "wasm32")]
#[no_mangle]
pub unsafe extern "C" fn snd_free(p: *mut u8, n: u32) {
    if !p.is_null() {
        drop(Box::from_raw(ptr::slice_from_raw_parts_mut(p, n as usize)))
    }
}

// ABI 1.1 extensions. No borrowed Rust arrays or implementation types cross the ABI.
#[repr(C)]
#[derive(Clone, Copy)]
pub struct SndPoint {
    x: f64,
    y: f64,
    z: f64,
}
#[repr(C)]
pub struct SndFeature {
    id: u32,
    shape: u32,
    layer: u32,
    paths: u32,
    attributes: u32,
    flags: u32,
    west: f64,
    south: f64,
    east: f64,
    north: f64,
}
impl From<Point> for SndPoint {
    fn from(p: Point) -> Self {
        Self {
            x: p.lon(),
            y: p.lat(),
            z: p.z.unwrap_or(f64::NAN),
        }
    }
}
fn feature(v: &View, i: u32) -> Result<&Feature> {
    v.chart
        .items
        .get(i as usize)
        .ok_or("Feature index out of range")
}
fn path(v: &View, i: u32, j: u32) -> Result<&Path> {
    feature(v, i)?
        .paths
        .get(j as usize)
        .ok_or("Path index out of range")
}
fn checked(h: Option<&mut Handle>, op: impl FnOnce(&View) -> Result<Value>) -> *const c_char {
    let Some(h) = h else { return ptr::null() };
    let mut reply = CString::default();
    if run(Some(h), |v| {
        reply = CString::new(op(v)?.to_string()).map_err(|_| "Failed to encode JSON")?;
        Ok(())
    }) == 0
    {
        return ptr::null();
    }
    h.reply = reply;
    h.reply.as_ptr()
}
unsafe fn utf8<'a>(s: *const u8, n: u32) -> Result<&'a str> {
    if n == 0 {
        return Ok("");
    }
    if s.is_null() || n > 4096 {
        return Err("Invalid UTF-8 buffer or more than 4096 bytes");
    }
    std::str::from_utf8(slice::from_raw_parts(s, n as usize)).map_err(|_| "Invalid UTF-8")
}
#[no_mangle]
pub extern "C" fn snd_api_version() -> u32 {
    0x00010002
}
#[no_mangle]
pub extern "C" fn snd_capabilities(h: Option<&mut Handle>) -> *const c_char {
    checked(h, |_| {
        Ok(
            json!({"abi":"1.2","asyncJobs":cfg!(not(target_arch="wasm32")),"diskCache":cfg!(not(target_arch="wasm32")),"wgpuCompiled":cfg!(all(feature="gpu",not(target_arch="wasm32"))),"tileSize":tiles::SIDE,"overlays":16,"sdk":env!("CARGO_PKG_VERSION"),"navigation":false,"encrypted":false,"maxBytes":67108864,"maxPixels":16777216,"portrayal":"simplified","catalogues":["S-57","S-101 2.0.0"],"products":{"S-57":"base, partial record updates, cancellation","S-101":"2.0 base, insert/delete updates","S-102":"regular bathymetry and uncertainty","S-104":"DCF2 water level and trend","S-111":"DCF2 current speed and direction","S-124":"2.0.0 base GML warning geometry"},"s52":false,"portrayalCatalogue":false,"s98":false}),
        )
    })
}
#[no_mangle]
pub unsafe extern "C" fn snd_apply_update(h: Option<&mut Handle>, data: *const u8, n: u32) -> i32 {
    run(h, |v| {
        if data.is_null() || n == 0 || n > 64 * 1024 * 1024 {
            return Err("Invalid update buffer");
        }
        v.apply_update(slice::from_raw_parts(data, n as usize))
    })
}
#[no_mangle]
pub extern "C" fn snd_feature_count(h: Option<&Handle>) -> u32 {
    h.map_or(0, |h| h.view.chart.items.len() as u32)
}
#[no_mangle]
pub extern "C" fn snd_feature_get(
    h: Option<&mut Handle>,
    index: u32,
    out: Option<&mut SndFeature>,
) -> i32 {
    run(h, |v| {
        let f = feature(v, index)?;
        *out.ok_or("Missing output")? = SndFeature {
            id: f.id,
            shape: f.shape as u32 + 1,
            layer: f.layer,
            paths: f.paths.len() as u32,
            attributes: f.attrs.len() as u32,
            flags: (f.metadata() as u32) | (((v.filter(f).is_none()) as u32) << 1),
            west: f.bounds.lo.lon(),
            south: f.bounds.lo.lat(),
            east: f.bounds.hi.lon(),
            north: f.bounds.hi.lat(),
        };
        Ok(())
    })
}
#[no_mangle]
pub extern "C" fn snd_feature_json(h: Option<&mut Handle>, i: u32) -> *const c_char {
    checked(h, |v| {
        let f = feature(v, i)?;
        Ok(
            json!({"id":f.id,"index":i,"type":f.kind,"geometry":format!("{:?}",f.shape),"layer":f.layer,"attributes":f.attrs,"records":f.records,"filtered":v.filter(f),"draw":v.filter(f).or_else(||v.draw_status.get(i as usize).copied()),"paths":f.paths.iter().map(Vec::len).collect::<Vec<_>>(),"bounds":[f.bounds.lo.lon(),f.bounds.lo.lat(),f.bounds.hi.lon(),f.bounds.hi.lat()]}),
        )
    })
}
#[no_mangle]
pub extern "C" fn snd_path_size(h: Option<&mut Handle>, i: u32, j: u32) -> u32 {
    let mut n = 0;
    run(h, |v| {
        n = path(v, i, j)?.len() as u32;
        Ok(())
    });
    n
}
#[no_mangle]
pub unsafe extern "C" fn snd_path_copy(
    h: Option<&mut Handle>,
    i: u32,
    j: u32,
    out: *mut SndPoint,
    capacity: u32,
) -> i32 {
    run(h, |v| {
        let p = path(v, i, j)?;
        if out.is_null() || (capacity as usize) < p.len() {
            return Err("Point buffer too small");
        }
        for (i, &q) in p.iter().enumerate() {
            out.add(i).write(q.into());
        }
        Ok(())
    })
}
#[no_mangle]
pub extern "C" fn snd_catalogue(
    h: Option<&mut Handle>,
    product: u32,
    section: u32,
) -> *const c_char {
    checked(h, |_| {
        let key = match product {
            57 => "S-57",
            101 => "S-101",
            _ => return Err("Unknown catalogue"),
        };
        let part = match section {
            1 => "features",
            2 => "attributes",
            3 if product == 101 => "information",
            _ => return Err("Unknown section"),
        };
        Ok(catalog::table()[key][part].clone())
    })
}
#[no_mangle]
pub extern "C" fn snd_diagnostics(h: Option<&mut Handle>) -> *const c_char {
    checked(h, |v| {
        let mut counts = BTreeMap::new();
        let mut suppressed = vec![];
        for (i, f) in v.chart.items.iter().enumerate() {
            let state = v
                .filter(f)
                .or_else(|| v.draw_status.get(i).copied())
                .unwrap_or("eligible");
            if !matches!(
                state,
                "eligible" | "geometrySubmitted" | "symbolSubmitted" | "labelSubmitted"
            ) {
                suppressed.push(i);
            }
            *counts.entry(state).or_insert(0usize) += 1;
        }
        Ok(
            json!({"counts":counts,"suppressed":suppressed,"skipped":v.chart.skipped,"omitted":v.chart.omitted,"hiddenTypes":v.hidden,"withdrawn":v.chart.withdrawn}),
        )
    })
}
#[no_mangle]
pub unsafe extern "C" fn snd_set_type_visible(
    h: Option<&mut Handle>,
    data: *const u8,
    n: u32,
    visible: i32,
) -> i32 {
    run(h, |v| {
        let k = utf8(data, n)?;
        if k.is_empty() {
            return Err("Empty feature type");
        }
        if visible != 0 {
            v.hidden.remove(k);
        } else {
            v.hidden.insert(k.to_owned());
        }
        v.changed();
        Ok(())
    })
}
#[no_mangle]
pub unsafe extern "C" fn snd_search(
    h: Option<&mut Handle>,
    data: *const u8,
    n: u32,
    offset: u32,
    limit: u32,
) -> *const c_char {
    checked(h, |v| {
        let term = utf8(data, n)?.to_lowercase();
        if !(1..=4096).contains(&limit) {
            return Err("Page size out of range");
        }
        let mut total = 0;
        let mut indices = vec![];
        for (i, f) in v.chart.items.iter().enumerate() {
            if term.is_empty()
                || f.kind.to_lowercase().contains(&term)
                || f.attrs.values().any(|s| s.to_lowercase().contains(&term))
            {
                if total >= offset && indices.len() < limit as usize {
                    indices.push(i);
                }
                total += 1;
            }
        }
        Ok(json!({"total":total,"indices":indices}))
    })
}
#[no_mangle]
pub extern "C" fn snd_query_bounds(
    h: Option<&mut Handle>,
    west: f64,
    south: f64,
    east: f64,
    north: f64,
) -> *const c_char {
    checked(h, |v| {
        if west > east || south > north {
            return Err("Inverted bounds");
        }
        let b = Bounds {
            lo: Point::geo(west, south, None)?,
            hi: Point::geo(east, north, None)?,
        };
        let mut indices = vec![];
        v.chart.index.query(b, &mut indices);
        indices.retain(|&i| v.chart.items[i].bounds.intersects(b));
        indices.sort_unstable();
        Ok(json!({"indices":indices}))
    })
}
#[no_mangle]
pub extern "C" fn snd_set_camera(h: Option<&mut Handle>, lon: f64, lat: f64, mpp: f64) -> i32 {
    run(h, |v| {
        let center = Point::geo(lon, lat, None)?;
        let scale = mpp / lat.to_radians().cos();
        if !(0.01..=200000.).contains(&scale) {
            return Err("Invalid scale");
        }
        v.center = center;
        v.mpp = scale;
        v.changed();
        Ok(())
    })
}
#[no_mangle]
pub extern "C" fn snd_geo_to_pixel(
    h: Option<&mut Handle>,
    lon: f64,
    lat: f64,
    out: Option<&mut SndPoint>,
) -> i32 {
    run(h, |v| {
        let p = Point::geo(lon, lat, None)?;
        *out.ok_or("Missing output")? = SndPoint {
            x: (p.x - v.center.x) / v.mpp + v.w as f64 / 2.,
            y: (v.center.y - p.y) / v.mpp + v.h as f64 / 2.,
            z: f64::NAN,
        };
        Ok(())
    })
}
#[no_mangle]
pub extern "C" fn snd_pixel_to_geo(
    h: Option<&mut Handle>,
    x: f64,
    y: f64,
    out: Option<&mut SndPoint>,
) -> i32 {
    run(h, |v| {
        if !x.is_finite() || !y.is_finite() {
            return Err("Invalid pixel");
        }
        let p = v.world(x, y);
        Point::geo(p.lon(), p.lat(), None)?;
        *out.ok_or("Missing output")? = p.into();
        Ok(())
    })
}
#[no_mangle]
pub unsafe extern "C" fn snd_render_stride(
    h: Option<&mut Handle>,
    data: *mut u8,
    capacity: u32,
    stride: u32,
) -> i32 {
    run(h, |v| {
        let width = v.w * 4;
        if stride < width
            || data.is_null()
            || u64::from(stride) * u64::from(v.h - 1) + u64::from(width) > u64::from(capacity)
        {
            return Err("Invalid stride or capacity");
        }
        if stride == width {
            return v.render_traced(slice::from_raw_parts_mut(data, (width * v.h) as usize));
        }
        let mut buf = vec![0; (width * v.h) as usize];
        v.render_traced(&mut buf)?;
        for (i, row) in buf.chunks_exact(width as usize).enumerate() {
            ptr::copy_nonoverlapping(row.as_ptr(), data.add(i * stride as usize), row.len());
        }
        Ok(())
    })
}
#[no_mangle]
pub extern "C" fn snd_time_count(h: Option<&Handle>) -> u32 {
    h.and_then(|h| h.view.chart.grid.as_ref())
        .map_or(0, |g| g.frames.len() as u32)
}
#[no_mangle]
pub extern "C" fn snd_time_at(h: Option<&mut Handle>, index: u32) -> *const c_char {
    checked(h, |v| {
        let (t, _) = v
            .chart
            .grid
            .as_ref()
            .and_then(|g| g.frames.get(index as usize))
            .ok_or("Time index out of range")?;
        Ok(json!({"index":index,"time":t}))
    })
}
#[no_mangle]
pub extern "C" fn snd_set_time(h: Option<&mut Handle>, index: u32) -> i32 {
    run(h, |v| v.set_time(index as usize))
}
#[no_mangle]
pub extern "C" fn snd_sample(h: Option<&mut Handle>, lon: f64, lat: f64) -> *const c_char {
    checked(h, |v| {
        let p = Point::geo(lon, lat, None)?;
        v.chart.grid.as_ref().ok_or("No grid")?.sample(p, v.time)
    })
}
#[no_mangle]
pub unsafe extern "C" fn snd_copy_reply(h: Option<&Handle>, out: *mut u8, n: u32) -> u32 {
    let Some(h) = h else { return 0 };
    let src = h.reply.as_bytes_with_nul();
    if !out.is_null() && n as usize >= src.len() {
        ptr::copy_nonoverlapping(src.as_ptr(), out, src.len());
    }
    src.len() as u32
}

#[repr(C)]
pub struct SndCamera {
    lon: f64,
    lat: f64,
    mpp: f64,
    width: u32,
    height: u32,
    layers: u32,
    night: u32,
    revision: u32,
    reserved: u32,
}
#[no_mangle]
pub extern "C" fn snd_get_camera(h: Option<&mut Handle>, out: Option<&mut SndCamera>) -> i32 {
    run(h, |v| {
        *out.ok_or("Missing output")? = SndCamera {
            lon: v.center.lon(),
            lat: v.center.lat(),
            mpp: v.mpp * v.center.lat().to_radians().cos(),
            width: v.w,
            height: v.h,
            layers: v.layers,
            night: v.night as u32,
            revision: v.revision,
            reserved: 0,
        };
        Ok(())
    })
}
#[no_mangle]
pub extern "C" fn snd_attribute(h: Option<&mut Handle>, index: u32, attr: u32) -> *const c_char {
    checked(h, |v| {
        let f = feature(v, index)?;
        let (name, value) = f
            .attrs
            .iter()
            .nth(attr as usize)
            .ok_or("Attribute index out of range")?;
        let records: Vec<_> = f.records.iter().filter(|r| r["name"] == *name).collect();
        Ok(json!({"name":name,"value":value,"records":records}))
    })
}
#[no_mangle]
pub extern "C" fn snd_grid_info(h: Option<&mut Handle>) -> *const c_char {
    checked(h, |v| {
        Ok(v.chart.grid.as_ref().ok_or("No grid")?.info(v.time))
    })
}
#[no_mangle]
pub unsafe extern "C" fn snd_grid_read(
    h: Option<&mut Handle>,
    col: u32,
    row: u32,
    width: u32,
    height: u32,
    out: *mut [f32; 2],
    capacity: u32,
) -> i32 {
    run(h, |v| {
        let g = v.chart.grid.as_ref().ok_or("No grid")?;
        if out.is_null()
            || width == 0
            || height == 0
            || u64::from(width) * u64::from(height) > u64::from(capacity)
            || u64::from(col) + u64::from(width) > g.nx as u64
            || u64::from(row) + u64::from(height) > g.ny as u64
        {
            return Err("Invalid grid window or capacity");
        }
        let mut sample = g.sampler(v.time);
        for y in 0..height as usize {
            for x in 0..width as usize {
                out.add(y * width as usize + x)
                    .write(sample.read(col as usize + x, row as usize + y)?);
            }
        }
        Ok(())
    })
}
