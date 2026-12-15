use soundings::{Chart, View, ALL, MARKS};

#[test]
fn camera_anchor_and_layer_pick() {
    let mut v = View::default();
    v.resize(1000, 650).unwrap();
    v.fit();
    let before = v.pick(325., 337.);
    assert_eq!(before["feature"]["type"], "LateralBuoy");
    v.zoom(2.5, 325., 337.);
    let after = v.pick(325., 337.);
    for k in ["lat", "lon"] {
        assert!((before[k].as_f64().unwrap() - after[k].as_f64().unwrap()).abs() < 1e-8);
    }
    v.pan(50., -20.);
    assert_eq!(v.pick(375., 317.)["feature"]["id"], before["feature"]["id"]);
    v.style(ALL ^ MARKS, false);
    assert_ne!(v.pick(375., 317.)["feature"]["type"], "LateralBuoy");
}
#[test]
fn load_and_resize_are_transactional() {
    let mut v = View::default();
    let before = v.info();
    assert!(v.resize(0, 900).is_err());
    assert!(v.resize(8000, 8000).is_err());
    assert!(v.open(b"not a chart").is_err());
    assert_eq!(before, v.info());
    assert!(v.render(&mut [0; 50]).is_err());
}
#[test]
fn isolated_views_and_night_palette() {
    let mut a = View::default();
    let mut b = View::default();
    for v in [&mut a, &mut b] {
        v.resize(480, 320).unwrap();
        v.fit();
    }
    a.style(ALL, true);
    let mut one = vec![0; 480 * 320 * 4];
    let mut two = one.clone();
    a.render(&mut one).unwrap();
    b.render(&mut two).unwrap();
    assert_ne!(one, two);
    assert!(one.chunks_exact(4).all(|p| p[3] == 255));
    a.style(ALL, false);
    a.render(&mut one).unwrap();
    assert_eq!(one, two);
}
#[test]
fn corrupt_leaders_are_rejected() {
    for length in 0..130 {
        let mut b = vec![b'9'; length];
        if length > 6 {
            b[6] = b'L';
        }
        assert!(Chart::parse(&b).is_err());
    }
}
#[test]
#[ignore = "set ENC_SAMPLES to a directory containing the public fixtures"]
fn external_cells() {
    let root = std::path::PathBuf::from(std::env::var_os("ENC_SAMPLES").unwrap());
    for (name, format, features, depths) in [
        ("1B5X02NE", "S-57", 21, 11),
        ("101AA00DS0011", "S-101", 114, 16),
        ("101AA00DS0006", "S-101", 106, 0),
    ] {
        let bytes = std::fs::read(root.join(format!("{name}.000"))).unwrap();
        let info = Chart::parse(&bytes).unwrap().summary();
        assert_eq!(info["format"], format);
        assert_eq!(info["features"], features);
        assert_eq!(info["depths"], depths);
        let mut v = View::default();
        v.open(&bytes).unwrap();
        if name == "101AA00DS0011" {
            let sel = v.pick(480., 320.);
            assert_eq!(sel["feature"]["type"], "DepthContour");
            assert_eq!(sel["feature"]["attributes"]["valueOfDepthContour"], "6");
            assert!((sel["lon"].as_f64().unwrap() - 61.91666635).abs() < 1e-7);
        }
        let mut frame = vec![0; 960 * 640 * 4];
        v.render(&mut frame).unwrap();
        assert!(frame.chunks_exact(4).any(|px| px != &frame[..4]));
        assert!(v.open(&bytes[..bytes.len() - 1]).is_err());
        assert_eq!(v.info()["format"], format);
        for i in (0..bytes.len()).step_by(103) {
            let mut bad = bytes.clone();
            bad[i] ^= 0xff;
            let _ = Chart::parse(&bad);
        }
    }
}
