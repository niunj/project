use soundings::Chart;
fn main() {
    for path in std::env::args().skip(1) {
        let data = std::fs::read(&path).unwrap();
        let t = std::time::Instant::now();
        match Chart::parse(&data) {
            Ok(c) => println!("{} {:?} {}", path, t.elapsed(), c.summary()),
            Err(e) => println!("{} {}", path, e),
        }
    }
}
