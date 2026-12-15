use soundings::{View, DEPTH};
fn input(name: &str) -> Vec<u8> {
    let dir = std::env::var("PRODUCT_SAMPLES").unwrap_or_else(|_| "build/samples".into());
    std::fs::read(format!("{dir}/{name}")).unwrap()
}
#[test]
#[ignore = "download the public IHO and GDAL fixtures with tools/samples.py"]
fn products() {
    let mut v = View::default();
    v.resize(320, 240).unwrap();
    for name in [
        "test_s102_v2.1.h5",
        "test_s102_v3.0_with_QualityOfBathymetryCoverage.h5",
        "test_s104_v1.1.h5",
        "test_s111_v1.2.h5",
        "102US005MIACB252257.h5",
        "104US00_Florida_Ovp_20260101_20260110.h5",
        "111US00_Florida_Ovp_20260101_20260110.h5",
        "1242C00SAMPLES3.GML",
    ] {
        v.open(&input(name)).unwrap();
        println!("{} {} {}", name, v.info(), v.pick(160., 120.));
        v.style(DEPTH | 8, false);
        let mut rgba = vec![0; 320 * 240 * 4];
        v.render(&mut rgba).unwrap();
        assert!(rgba.chunks_exact(4).any(|px| px != &rgba[..4]), "{name}");
        if name.starts_with("104") || name.starts_with("111") {
            assert_eq!(v.info()["grid"]["count"], 720);
            v.set_time(719).unwrap();
            assert!(v.set_time(720).is_err());
            assert_eq!(v.info()["grid"]["active"], 719);
        }
        if name.starts_with("124") {
            assert_eq!(
                v.pick(160., 120.)["feature"]["attributes"]["information"],
                "UNCHARTED ROCK REPORTED"
            );
        }
    }
}
#[test]
#[ignore = "IHO S-164 update chain"]
fn series() {
    let mut v = View::default();
    v.open(&input("10100AA_X01SW.000")).unwrap();
    assert!(v.apply_update(&input("10100AA_X01SW.002")).is_err());
    for n in 1..=5 {
        let b = input(&format!("10100AA_X01SW.{n:03}"));
        v.apply_update(&b).unwrap();
        println!("{}", v.info());
        assert_eq!(v.info()["update"], n);
        let before = v.info();
        assert!(v.apply_update(&b).is_err());
        assert_eq!(before, v.info());
    }
}
#[test]
#[ignore = "NOAA historical US5CA13M edition 95, updates 1 and 2"]
fn withdrawal() {
    let mut v = View::default();
    v.open(&input("US5CA13M.000")).unwrap();
    let u1 = input("US5CA13M.001");
    let u2 = input("US5CA13M.002");
    assert!(v.apply_update(&u2).is_err());
    v.apply_update(&u1).unwrap();
    assert_eq!(v.info()["update"], 1);
    assert_eq!(v.info()["features"], 5461);
    v.apply_update(&u2).unwrap();
    assert_eq!(v.info()["withdrawn"], true);
    assert_eq!(v.info()["features"], 0);
    assert!(v.pick(480., 320.)["feature"].is_null());
    let mut rgba = vec![0; 960 * 640 * 4];
    v.render(&mut rgba).unwrap();
    assert!(rgba.chunks_exact(4).all(|px| px == &rgba[..4]));
    assert!(v.apply_update(&u1).is_err());
}
#[test]
#[ignore = "S-104 time-series fixture"]
fn lazy_frames() {
    let mut v = View::default();
    v.resize(420, 320).unwrap();
    v.configure_cache(0, 8, 0, "", 0).unwrap();
    v.open(&input("104US00_Florida_Ovp_20260101_20260110.h5"))
        .unwrap();
    assert_eq!(v.metrics()["raster"]["reads"], 0);
    let mut a = vec![0; 420 * 320 * 4];
    let mut b = a.clone();
    v.render(&mut a).unwrap();
    let first = v.metrics()["raster"]["reads"].as_u64().unwrap();
    assert!(first > 0);
    v.set_time(719).unwrap();
    assert_eq!(v.metrics()["raster"]["reads"], first);
    v.render(&mut b).unwrap();
    assert!(a != b);
    let reads = v.metrics()["raster"]["reads"].as_u64().unwrap();
    assert!(reads > first);
    v.set_time(0).unwrap();
    v.render(&mut b).unwrap();
    assert!(a == b);
    assert_eq!(v.metrics()["raster"]["reads"], reads);
    assert!(v.metrics()["raster"]["bytes"].as_u64().unwrap() <= 8 << 20);
}
