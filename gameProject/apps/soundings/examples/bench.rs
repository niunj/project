//! Median timings in milliseconds, excluding file I/O, UI upload and presentation.
use soundings::View;
use std::time::Instant;
fn main() {
    let gpu = std::env::var_os("SND_GPU").is_some();
    for file in std::env::args().skip(1) {
        let bytes = std::fs::read(&file).unwrap();
        let mut v = View::default();
        v.resize(1280, 800).unwrap();
        if gpu {
            v.backend(1).unwrap();
        }
        let mut buf = vec![0; 1280 * 800 * 4];
        let mut samples = [[0.; 21]; 4];
        let mut reuse = 0.;
        for i in 0..21 {
            v.clear_cache(false).unwrap();
            let t = Instant::now();
            v.open(&bytes).unwrap();
            samples[0][i] = t.elapsed().as_secs_f64() * 1000.;
            for list in &mut samples[1..3] {
                let t = Instant::now();
                v.render(&mut buf).unwrap();
                list[i] = t.elapsed().as_secs_f64() * 1000.;
            }
            for _ in 0..4 {
                v.pan(64., 0.);
                let t = Instant::now();
                v.render(&mut buf).unwrap();
                samples[3][i] += t.elapsed().as_secs_f64() * 250.;
                let m = v.metrics();
                reuse += m["reused"].as_f64().unwrap() / m["tiles"].as_f64().unwrap();
            }
        }
        print!("{file} gpu={gpu}");
        for (label, list) in ["open", "cold", "warm", "pan"].iter().zip(&mut samples) {
            list.sort_by(f64::total_cmp);
            print!(" {label} P50/P95 {:.2}/{:.2}", list[10], list[19]);
        }
        println!(" ms reuse {:.1}%", reuse * 100. / 84.);
    }
}
