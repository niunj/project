use soundings::View;
fn render(v: &View) -> Vec<u8> {
    let mut p = vec![0; 517 * 357 * 4];
    v.render(&mut p).unwrap();
    p
}
fn fixture() -> View {
    let mut v = View::default();
    v.resize(517, 357).unwrap();
    v.fit();
    v
}
#[test]
fn reuse_and_styles() {
    let mut v = fixture();
    let a = render(&v);
    let metrics = v.metrics();
    assert!(metrics["misses"].as_u64().unwrap() > 0);
    assert_eq!(a, render(&v));
    let m = v.metrics();
    assert_eq!(m["tiles"], m["reused"]);
    assert!(m["atlas"]["hits"].as_u64().unwrap() > 0);
    v.pan(48., -8.);
    let p = render(&v);
    assert_ne!(a, p);
    assert!(v.metrics()["reused"].as_u64().unwrap() > 0);
    v.clear_cache(false).unwrap();
    assert_eq!(p, render(&v));
    v.style(63, true);
    assert_ne!(p, render(&v));
    assert_eq!(v.metrics()["reused"], 0);
}
#[test]
fn disk_persistence_and_integrity() {
    let path = std::env::temp_dir().join(format!("snd-cache-{}", std::process::id()));
    let mut v = fixture();
    v.configure_cache(0, 1, 0, path.to_str().unwrap(), 8)
        .unwrap();
    let expected = render(&v);
    let mut v = fixture();
    v.configure_cache(1, 1, 0, path.to_str().unwrap(), 8)
        .unwrap();
    assert_eq!(render(&v), expected);
    assert!(v.metrics()["diskHits"].as_u64().unwrap() > 0);
    let dir = path.join("soundings-tiles-v1");
    for p in std::fs::read_dir(&dir).unwrap() {
        std::fs::write(p.unwrap().path(), b"truncated").unwrap();
    }
    v.clear_cache(false).unwrap();
    assert_eq!(render(&v), expected);
    assert_eq!(v.metrics()["diskHits"], 0);
    v.clear_cache(true).unwrap();
    std::fs::remove_dir(dir).unwrap();
    std::fs::remove_dir(path).unwrap();
}
#[cfg(feature = "gpu")]
#[test]
#[ignore = "requires a wgpu adapter"]
fn gpu_parity() {
    let mut v = fixture();
    let a = render(&v);
    v.configure_cache(0, 8, 8, "", 0).unwrap();
    v.backend(1).unwrap();
    let b = render(&v);
    assert_eq!(a.iter().zip(&b).filter(|(x, y)| x != y).count(), 0);
    let _ = render(&v);
    assert_eq!(v.metrics()["tiles"], v.metrics()["reused"]);
    println!("{}", v.metrics());
    assert!(v.metrics()["gpu"]["hits"].as_u64().unwrap() > 0);
    v.pan(-31., 300.);
    let c = render(&v);
    v.backend(0).unwrap();
    assert_eq!(render(&v), c);
}

#[cfg(feature = "gpu")]
#[test]
#[ignore = "requires a wgpu adapter and local ENC / HDF5 fixtures"]
fn gpu_products() {
    let root = std::env::var("ENC_SAMPLES").unwrap_or_else(|_| "build/samples".into());
    let mut gpu = fixture();
    gpu.backend(1).unwrap();
    for name in [
        "1B5X02NE.000",
        "10100AA_X01SW.000",
        "102US005MIACB252257.h5",
        "104US00_Florida_Ovp_20260101_20260110.h5",
        "111US00_Florida_Ovp_20260101_20260110.h5",
        "1242C00SAMPLES3.GML",
    ] {
        let file = std::fs::read(format!("{root}/{name}")).unwrap();
        let mut cpu = fixture();
        gpu.open(&file).unwrap();
        cpu.open(&file).unwrap();
        for night in [false, true] {
            for v in [&mut cpu, &mut gpu] {
                v.style(63, night);
                v.pan(64.5, -11.25);
            }
            let a = render(&cpu);
            let b = render(&gpu);
            assert_eq!(
                a.iter().zip(&b).filter(|(x, y)| x != y).count(),
                0,
                "{name}"
            );
        }
    }
}
