//! Flat, immutable STR-packed R-tree. Leaves carry host IDs, never feature payloads.
#![forbid(unsafe_code)]
pub type Rect = [f64; 4];
const FAN: usize = 16;
#[derive(Clone, Copy)]
struct Entry {
    rect: Rect,
    first: usize,
    count: usize,
}
fn overlaps(a: Rect, b: Rect) -> bool {
    a[0] <= b[2] && a[1] <= b[3] && a[2] >= b[0] && a[3] >= b[1]
}
fn union(rows: &[Entry]) -> Rect {
    let mut r = rows[0].rect;
    for e in &rows[1..] {
        for i in 0..2 {
            r[i] = r[i].min(e.rect[i]);
            r[i + 2] = r[i + 2].max(e.rect[i + 2]);
        }
    }
    r
}
#[derive(Default)]
pub struct PackedIndex {
    storage: Vec<Entry>,
}
impl PackedIndex {
    pub fn build(input: impl Iterator<Item = (usize, Rect)>) -> Self {
        let mut level: Vec<_> = input
            .map(|(first, rect)| Entry {
                rect,
                first,
                count: 0,
            })
            .collect();
        let mut storage = Vec::new();
        while level.len() > 1 {
            let columns = (level.len().div_ceil(FAN) as f64).sqrt().ceil() as usize;
            let sort = |data: &mut [Entry], axis: usize| {
                data.sort_unstable_by(|a, b| {
                    let key = |e: &Entry| e.rect[axis] + e.rect[axis + 2];
                    key(a).total_cmp(&key(b))
                })
            };
            sort(&mut level, 0);
            let mut parent = Vec::with_capacity(level.len().div_ceil(FAN));
            let n = level.len().div_ceil(columns * FAN) * FAN;
            for col in level.chunks_mut(n) {
                sort(col, 1);
                for group in col.chunks(FAN) {
                    parent.push(Entry {
                        rect: union(group),
                        first: storage.len(),
                        count: group.len(),
                    });
                    storage.extend_from_slice(group);
                }
            }
            level = parent;
        }
        storage.extend(level);
        Self { storage }
    }
    pub fn entries(&self) -> usize {
        self.storage.len()
    }
    pub fn query(&self, rect: Rect, out: &mut Vec<usize>) {
        fn visit(all: &[Entry], node: &Entry, rect: Rect, out: &mut Vec<usize>) {
            if !overlaps(rect, node.rect) {
                return;
            }
            if node.count == 0 {
                out.push(node.first);
                return;
            }
            for child in &all[node.first..node.first + node.count] {
                visit(all, child, rect, out)
            }
        }
        if let Some(root) = self.storage.last() {
            visit(&self.storage, root, rect, out)
        }
    }
}
#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn matches_full_scan() {
        let items: Vec<_> = (0..100_000usize)
            .map(|i| {
                let x = (i * 379 % 1009) as f64;
                let y = (i * 217 % 997) as f64;
                [x, y, x + 4., y + 5.]
            })
            .collect();
        let tree = PackedIndex::build(items.iter().copied().enumerate());
        for n in [0., 19., 714., 1001., 4000.] {
            let r = [n, n, n + 30., n + 20.];
            let mut ids = vec![];
            tree.query(r, &mut ids);
            ids.sort_unstable();
            assert_eq!(
                ids,
                items
                    .iter()
                    .enumerate()
                    .filter(|(_, b)| overlaps(**b, r))
                    .map(|(i, _)| i)
                    .collect::<Vec<_>>()
            );
        }
    }
}
