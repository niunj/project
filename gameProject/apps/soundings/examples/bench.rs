//! CPU draw and parse timings, excluding file I/O, UI upload and screen presentation.
use soundings::View;
use std::time::Instant;
fn main() {
    for file in std::env::args().skip(1) {
        let bytes = std::fs::read(&file).unwrap();
        let mut v = View::default();
        v.resize(1280, 800).unwrap();
        let mut buf = vec![0; 1280 * 800 * 4];
        let mut open = vec![];
        let mut render = vec![];
        for _ in 0..21 {
            let t = Instant::now();
            v.open(&bytes).unwrap();
            open.push(t.elapsed().as_secs_f64() * 1000.);
            let t = Instant::now();
            v.render(&mut buf).unwrap();
            render.push(t.elapsed().as_secs_f64() * 1000.);
        }
        open.sort_by(f64::total_cmp);
        render.sort_by(f64::total_cmp);
        println!(
            "{file}  open P50/P95 {:.2}/{:.2} ms  draw P50/P95 {:.2}/{:.2} ms",
            open[10], open[19], render[10], render[19]
        );
    }
}
