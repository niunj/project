//! Fictional archipelago, generated locally. No third-party chart data.
use super::*;
use std::f64::consts::TAU;
fn coast(angle: f64, seed: f64) -> f64 {
    1. + 0.12 * (angle * 3. + seed).cos()
        + 0.075 * (angle * 5. - seed).sin()
        + 0.06 * (angle * 8. + seed).sin()
        + 0.029 * (angle * 16. - seed).cos()
        + 0.018 * (angle * 25. + seed).sin()
        + 0.012 * (angle * 51. + seed).cos()
}
pub fn make() -> Chart {
    let origin = Point::geo(122.24, 30.1, None).unwrap();
    let pt = |x: f64, y: f64| Point::xy(origin.x + x * 10., origin.y + y * 10.);
    let mut features = vec![];
    fn add<'a>(
        features: &'a mut Vec<Feature>,
        kind: &str,
        shape: Shape,
        path: Path,
        name: &str,
    ) -> &'a mut Feature {
        let mut f = Feature::new(features.len() as u32 + 1, kind, shape);
        f.paths.push(path);
        if !name.is_empty() {
            f.attrs.insert("name".into(), name.into());
        }
        features.push(f);
        features.last_mut().unwrap()
    }
    let islands: [(f64, f64, f64, f64, f64, &str); 10] = [
        (-465., 215., 315., 203., 1.2, "NORTH CAPE"),
        (455., -252., 319., 188., 2.3, "EAST HEAD"),
        (-264., -157., 97., 61., 4.6, "Gull Island"),
        (84., 108., 88., 46., 7.4, "Seal Island"),
        (194., 164., 39., 24., 8.7, ""),
        (-81., -204., 32., 24., 9.5, ""),
        (337., 47., 23., 16., 6.4, ""),
        (-153., -100., 19., 10., 3.7, ""),
        (-320., -59., 28., 13., 3.5, ""),
        (-412., -151., 20., 14., 4.5, ""),
    ];
    for offset in [85., 45., 20., 0.] {
        for &(x, y, a, b, seed, name) in &islands {
            let mut ring = vec![];
            for i in 0..360 {
                let t = i as f64 * TAU / 360.;
                let r = coast(t, seed);
                let pad =
                    offset * (a / 85_f64).clamp(0.26, 1.3) * (1. + 0.12 * (t * 4. + seed).cos());
                ring.push(pt(
                    x + (a * r + pad) * t.cos(),
                    y + (b * r + pad * 0.75) * t.sin() + 0.17 * a * t.cos(),
                ))
            }
            ring.push(ring[0]);
            if offset == 0. {
                add(&mut features, "LandArea", Shape::Area, ring, name);
            } else {
                let depth = if offset > 50. {
                    "20"
                } else if offset > 25. {
                    "10"
                } else {
                    "2"
                };
                add(&mut features, "DepthArea", Shape::Area, ring.clone(), "")
                    .attrs
                    .insert("depthRangeMinimumValue".into(), depth.into());
                add(&mut features, "DepthContour", Shape::Line, ring, "")
                    .attrs
                    .insert("valueOfDepthContour".into(), depth.into());
            }
        }
    }
    let mut depths = Vec::new();
    for i in -10..=10 {
        for j in -6..=6 {
            let n = (i * 47 + j * 97) as f64;
            let (x, y) = (
                i as f64 * 52. + 14. * n.sin(),
                j as f64 * 48. + 12. * (n * 3.).cos(),
            );
            let mut d = 1e3_f64;
            for &(cx, cy, a, b, seed, _) in &islands {
                let dx = (x - cx) / a;
                let dy = (y - cy - 0.17 * (x - cx)) / b;
                d = d.min((dx.hypot(dy) - coast(dy.atan2(dx), seed)) * b);
            }
            if d > 8. {
                let mut p = pt(x, y);
                p.z = Some((d * 0.42 + 2. * n.cos()).min(56. + n.sin() * 4.));
                depths.push(p)
            }
        }
    }
    add(&mut features, "Sounding", Shape::Points, depths, "");
    for (x, y, col, name) in [
        (-175., -12., "3", "R 2"),
        (-51., -48., "4", "G 3"),
        (43., 14., "3", "R 4"),
        (137., -36., "4", "G 5"),
        (220., 55., "3", "R 6"),
        (268., 8., "4", "G 7"),
        (-332., -12., "4", "G 1"),
    ] {
        add(
            &mut features,
            "LateralBuoy",
            Shape::Points,
            vec![pt(x, y)],
            name,
        )
        .attrs
        .insert("colour".into(), col.into());
    }
    for (x, y, name) in [
        (-180., 149., "Fl  6s"),
        (-178., -137., "Fl  4s"),
        (4., 92., "Fl  3s"),
        (266., -96., "Fl  8s"),
    ] {
        add(&mut features, "Light", Shape::Points, vec![pt(x, y)], name);
    }
    Chart::make("Silver Bay".into(), "DEMO", features, 0).unwrap()
}
