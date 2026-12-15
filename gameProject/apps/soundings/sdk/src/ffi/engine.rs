//! ABI 1.2. All callbacks run synchronously on the caller's thread.
use super::*;
#[no_mangle]
pub extern "C" fn snd_set_backend(h: Option<&mut Handle>, id: u32) -> i32 {
    run(h, |v| v.backend(id))
}
#[no_mangle]
pub unsafe extern "C" fn snd_configure_cache(
    h: Option<&mut Handle>,
    memory: u32,
    grid: u32,
    gpu: u32,
    dir: *const u8,
    n: u32,
    disk: u32,
) -> i32 {
    run(h, |v| {
        v.configure_cache(memory, grid, gpu, utf8(dir, n)?, disk)
    })
}
#[no_mangle]
pub extern "C" fn snd_clear_cache(h: Option<&mut Handle>, disk: i32) -> i32 {
    run(h, |v| v.clear_cache(disk != 0))
}
#[no_mangle]
pub extern "C" fn snd_metrics(h: Option<&mut Handle>) -> *const c_char {
    checked(h, |v| Ok(v.metrics()))
}
#[no_mangle]
pub extern "C" fn snd_take_events(h: Option<&mut Handle>) -> u32 {
    h.map_or(0, |h| std::mem::take(&mut h.events))
}
type TileFn =
    unsafe extern "C" fn(*mut std::ffi::c_void, *const u8, i32, i32, u32, *const u8) -> i32;
#[no_mangle]
pub unsafe extern "C" fn snd_visit_tiles(
    h: Option<&mut Handle>,
    cb: Option<TileFn>,
    user: *mut std::ffi::c_void,
) -> i32 {
    run(h, |v| {
        let cb = cb.ok_or("Missing callback")?;
        let tiles = v
            .engine
            .lock()
            .map_err(|_| "Renderer unavailable")?
            .gather(v, None, false)?;
        for p in tiles {
            if cb(
                user,
                p.key.as_ptr(),
                p.x,
                p.y,
                tiles::SIDE,
                p.pixels.as_ptr(),
            ) == 0
            {
                return Err("Visit stopped");
            }
        }
        Ok(())
    })
}
#[no_mangle]
pub unsafe extern "C" fn snd_render_overlay(h: Option<&mut Handle>, out: *mut u8, n: u32) -> i32 {
    run(h, |v| {
        let len = v.w * v.h * 4;
        if out.is_null() || n < len {
            return Err("RGBA buffer too small");
        }
        v.draw(slice::from_raw_parts_mut(out, len as usize), None, true)?;
        Ok(())
    })
}
#[no_mangle]
pub unsafe extern "C" fn snd_render_region(
    h: Option<&mut Handle>,
    x: u32,
    y: u32,
    w: u32,
    height: u32,
    out: *mut u8,
    n: u32,
    stride: u32,
) -> i32 {
    run(h, |v| {
        if out.is_null()
            || w == 0
            || height == 0
            || x.saturating_add(w) > v.w
            || y.saturating_add(height) > v.h
            || stride < w * 4
            || (stride as u64) * (height - 1) as u64 + (w * 4) as u64 > n as u64
        {
            return Err("Invalid region or buffer");
        }
        let mut buf = vec![0; (v.w * v.h * 4) as usize];
        v.draw(
            &mut buf,
            Some([x as i32, y as i32, (x + w) as i32, (y + height) as i32]),
            false,
        )?;
        for row in 0..height {
            let start = (((y + row) * v.w + x) * 4) as usize;
            ptr::copy_nonoverlapping(
                buf.as_ptr().add(start),
                out.add((stride * row) as usize),
                (w * 4) as usize,
            );
        }
        Ok(())
    })
}
unsafe fn input<'a>(data: *const u8, n: u32) -> Result<&'a [u8]> {
    if data.is_null() || n == 0 || n > 67108864 {
        return Err("Invalid input size");
    }
    Ok(slice::from_raw_parts(data, n as usize))
}
#[no_mangle]
pub unsafe extern "C" fn snd_layer_add(h: Option<&mut Handle>, data: *const u8, n: u32) -> u32 {
    let mut id = 0;
    run(h, |v| {
        id = v.layer_add(input(data, n)?)?;
        Ok(())
    });
    id
}
#[no_mangle]
pub extern "C" fn snd_layers(h: Option<&mut Handle>) -> *const c_char {
    checked(h, |v| Ok(v.layer_info()))
}
#[no_mangle]
pub extern "C" fn snd_layer_set(
    h: Option<&mut Handle>,
    id: u32,
    show: i32,
    opacity: f32,
    z: i32,
) -> i32 {
    run(h, |v| v.layer_set(id, show != 0, opacity, z))
}
#[no_mangle]
pub extern "C" fn snd_layer_time(h: Option<&mut Handle>, id: u32, t: u32) -> i32 {
    run(h, |v| v.layer_time(id, t))
}
#[no_mangle]
pub extern "C" fn snd_layer_remove(h: Option<&mut Handle>, id: u32) -> i32 {
    run(h, |v| v.layer_remove(id))
}
#[no_mangle]
pub unsafe extern "C" fn snd_annotations(h: Option<&mut Handle>, data: *const u8, n: u32) -> i32 {
    run(h, |v| v.annotate(input(data, n)?))
}
#[no_mangle]
pub unsafe extern "C" fn snd_measure(
    h: Option<&mut Handle>,
    data: *const SndPoint,
    n: u32,
) -> *const c_char {
    checked(h, |_| {
        if data.is_null() || !(2..=1000000).contains(&n) {
            return Err("Invalid polyline");
        }
        let points = slice::from_raw_parts(data, n as usize);
        let mut length = 0.;
        let mut area = 0.;
        let radius = 6371008.8;
        for (i, a) in points.iter().enumerate() {
            Point::geo(a.x, a.y, None)?;
            let b = points[(i + 1) % points.len()];
            let dl = ((b.x - a.x + 180.).rem_euclid(360.) - 180.).to_radians();
            let (u, v) = (a.y.to_radians(), b.y.to_radians());
            let d = ((u - v) * 0.5).sin().powi(2) + u.cos() * v.cos() * (dl * 0.5).sin().powi(2);
            if i + 1 < points.len() {
                length += 2. * radius * d.clamp(0., 1.).sqrt().asin()
            }
            area += dl * (u.sin() + v.sin());
        }
        Ok(json!({"lengthM":length,"areaM2":if n<3{0.}else{area.abs()*radius*radius/2.}}))
    })
}
#[cfg(not(target_arch = "wasm32"))]
mod native {
    use super::*;
    use jobs::Job;
    #[no_mangle]
    pub unsafe extern "C" fn snd_scan_directory(
        h: Option<&mut Handle>,
        dir: *const u8,
        n: u32,
    ) -> *const c_char {
        checked(h, |_| {
            let mut files = vec![];
            for entry in std::fs::read_dir(utf8(dir, n)?).map_err(|_| "Cannot open directory")? {
                let e = entry.map_err(|_| "Cannot read entry")?;
                if !e.file_type().map_err(|_| "Missing file type")?.is_file() {
                    continue;
                }
                let Some(name) = e.file_name().to_str().map(str::to_owned) else {
                    continue;
                };
                let ext = e
                    .path()
                    .extension()
                    .and_then(|s| s.to_str())
                    .unwrap_or("")
                    .to_ascii_lowercase();
                if matches!(ext.as_str(), "gml" | "h5" | "hdf5")
                    || (ext.len() == 3 && ext.bytes().all(|b| b.is_ascii_digit()))
                {
                    if files.len() >= 16384 {
                        return Err("Too many files");
                    }
                    files.push(name);
                }
            }
            files.sort();
            Ok(json!(files))
        })
    }
    fn start(h: Option<&mut Handle>, f: impl FnOnce(&View) -> Result<Job>) -> *mut Job {
        let mut job = ptr::null_mut();
        run(h, |v| {
            job = Box::into_raw(Box::new(f(v)?));
            Ok(())
        });
        job
    }
    #[no_mangle]
    pub unsafe extern "C" fn snd_open_async(
        h: Option<&mut Handle>,
        data: *const u8,
        n: u32,
    ) -> *mut Job {
        start(h, |v| Job::open(v, input(data, n)?))
    }
    #[no_mangle]
    pub extern "C" fn snd_render_async(h: Option<&mut Handle>) -> *mut Job {
        start(h, Job::render)
    }
    #[no_mangle]
    pub extern "C" fn snd_job_poll(job: Option<&mut Job>, percent: Option<&mut u32>) -> u32 {
        let Some(j) = job else { return 0 };
        let (state, p) = j.poll();
        if let Some(out) = percent {
            *out = p
        }
        state as u32
    }
    #[no_mangle]
    pub extern "C" fn snd_job_cancel(job: Option<&Job>) {
        if let Some(j) = job {
            j.cancel()
        }
    }
    #[no_mangle]
    pub unsafe extern "C" fn snd_job_finish(
        h: Option<&mut Handle>,
        job: Option<&mut Job>,
        out: *mut u8,
        n: u32,
    ) -> i32 {
        run(h, |v| {
            let dst = if out.is_null() {
                &mut []
            } else {
                slice::from_raw_parts_mut(out, n.min(67108864) as usize)
            };
            job.ok_or("Missing job")?.finish(v, dst)
        })
    }
    #[no_mangle]
    pub unsafe extern "C" fn snd_job_destroy(job: *mut Job) {
        if !job.is_null() {
            drop(Box::from_raw(job))
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn snd_line_atlas(
    mask: *mut u8,
    capacity: u32,
    periods: *mut u8,
    count: u32,
) -> i32 {
    if mask.is_null() || capacity < 64 || periods.is_null() || count < 4 {
        return 0;
    }
    ptr::copy_nonoverlapping(atlas::MASK.as_flattened().as_ptr(), mask, 64);
    for (i, n) in atlas::PERIOD.iter().enumerate() {
        periods.add(i).write(*n as u8)
    }
    1
}
#[repr(C)]
pub struct DatasetBytes {
    data: *const u8,
    length: u32,
}
/// Validate the whole batch on a snapshot before publishing any layer IDs.
#[no_mangle]
pub unsafe extern "C" fn snd_layer_import(
    h: Option<&mut Handle>,
    datasets: *const DatasetBytes,
    count: u32,
    ids: *mut u32,
    capacity: u32,
) -> i32 {
    run(h, |v| {
        if !(1..=16).contains(&count)
            || count > capacity
            || ids.is_null()
            || datasets.is_null()
            || v.scene.layers.len() + count as usize > 16
        {
            return Err("Invalid layer batch or output capacity");
        }
        let mut candidate = v.snapshot();
        let mut result = Vec::with_capacity(count as usize);
        for f in slice::from_raw_parts(datasets, count as usize) {
            result.push(candidate.layer_add(input(f.data, f.length)?)?);
        }
        ptr::copy_nonoverlapping(result.as_ptr(), ids, result.len());
        v.scene = candidate.scene;
        v.changed();
        Ok(())
    })
}
