//! Bounded in-memory LRU and optional content-addressed local store.
#![forbid(unsafe_code)]
use std::{collections::HashMap, hash::Hash, sync::Arc};
pub type Key = [u8; 32];
pub type Tile = Arc<[u8]>;
pub struct Lru<K, V> {
    map: HashMap<K, (u64, usize, V)>,
    clock: u64,
    limit: usize,
    used: usize,
}
impl<K: Copy + Eq + Hash, V> Lru<K, V> {
    pub fn new(limit: usize) -> Self {
        Self {
            map: HashMap::new(),
            clock: 0,
            limit,
            used: 0,
        }
    }
    pub fn bytes(&self) -> usize {
        self.used
    }
    pub fn count(&self) -> usize {
        self.map.len()
    }
    pub fn get(&mut self, key: K) -> Option<&V> {
        let v = self.map.get_mut(&key)?;
        self.clock += 1;
        v.0 = self.clock;
        Some(&v.2)
    }
    pub fn insert(&mut self, key: K, value: V, size: usize) {
        if let Some((_, n, _)) = self.map.remove(&key) {
            self.used -= n
        }
        if size > self.limit || size == 0 {
            return;
        }
        while self.used > self.limit - size {
            let Some(old) = self.map.iter().min_by_key(|(_, v)| v.0).map(|(&k, _)| k) else {
                break;
            };
            self.used -= self.map.remove(&old).unwrap().1;
        }
        self.clock += 1;
        self.map.insert(key, (self.clock, size, value));
        self.used += size;
    }
    pub fn clear(&mut self) {
        self.used = 0;
        self.map.clear()
    }
}
#[cfg(not(target_arch = "wasm32"))]
pub mod disk {
    use super::*;
    use sha2::{Digest, Sha256};
    use std::{
        fs,
        io::{self, Read, Write},
        path::{Path, PathBuf},
        sync::atomic::{AtomicU64, Ordering},
    };
    static SERIAL: AtomicU64 = AtomicU64::new(0);
    pub struct Store {
        root: PathBuf,
        limit: u64,
    }
    impl Store {
        pub fn open(dir: &Path, limit: u64) -> io::Result<Self> {
            let root = dir.join("soundings-tiles-v1");
            fs::create_dir_all(&root)?;
            if !fs::symlink_metadata(&root)?.is_dir() {
                return Err(io::ErrorKind::InvalidInput.into());
            }
            let store = Self { root, limit };
            store.trim(limit)?;
            Ok(store)
        }
        fn file(&self, key: Key) -> PathBuf {
            let mut name = String::with_capacity(68);
            for b in key {
                use std::fmt::Write;
                write!(&mut name, "{b:02x}").unwrap();
            }
            self.root.join(name + ".snd")
        }
        pub fn get(&self, key: Key, n: usize) -> io::Result<Option<Tile>> {
            let path = self.file(key);
            let meta = match fs::symlink_metadata(&path) {
                Ok(v) => v,
                Err(e) if e.kind() == io::ErrorKind::NotFound => return Ok(None),
                Err(e) => return Err(e),
            };
            if !meta.is_file() || meta.len() != n as u64 + 32 {
                return Ok(None);
            }
            let mut f = fs::File::open(path)?;
            let mut checksum = [0; 32];
            let mut data = vec![0; n];
            f.read_exact(&mut checksum)?;
            f.read_exact(&mut data)?;
            if Sha256::new()
                .chain_update(key)
                .chain_update(&data)
                .finalize()[..]
                != checksum
            {
                return Ok(None);
            }
            Ok(Some(data.into()))
        }
        pub fn put(&self, key: Key, data: &[u8]) -> io::Result<()> {
            if data.len() as u64 + 32 > self.limit {
                return Ok(());
            }
            let dest = self.file(key);
            let tmp = self.root.join(format!(
                ".snd-{}-{}.part",
                std::process::id(),
                SERIAL.fetch_add(1, Ordering::Relaxed)
            ));
            let mut opts = fs::OpenOptions::new();
            opts.write(true).create_new(true);
            #[cfg(unix)]
            {
                use std::os::unix::fs::OpenOptionsExt;
                opts.mode(0o600);
            }
            let mut f = opts.open(&tmp)?;
            let result = (|| {
                f.write_all(
                    &Sha256::new()
                        .chain_update(key)
                        .chain_update(data)
                        .finalize(),
                )?;
                f.write_all(data)?;
                f.flush()?;
                drop(f);
                fs::rename(&tmp, dest)
            })();
            if result.is_err() {
                let _ = fs::remove_file(tmp);
            }
            result
        }
        pub fn maintain(&self) -> io::Result<()> {
            self.trim(self.limit)
        }
        pub fn clear(&self) -> io::Result<()> {
            self.trim(0)
        }
        fn trim(&self, limit: u64) -> io::Result<()> {
            let mut entries = vec![];
            let mut total = 0u64;
            for e in fs::read_dir(&self.root)? {
                let e = e?;
                let name = e.file_name();
                let Some(stem) = name.to_str().and_then(|s| s.strip_suffix(".snd")) else {
                    continue;
                };
                if stem.len() != 64
                    || !stem.bytes().all(|b| b.is_ascii_hexdigit())
                    || !e.file_type()?.is_file()
                {
                    continue;
                }
                let Ok(meta) = e.metadata() else { continue };
                total += meta.len();
                entries.push((meta.modified()?, meta.len(), e.path()));
            }
            if total > limit {
                entries.sort_unstable();
                for (_, size, file) in entries {
                    if total <= limit {
                        break;
                    }
                    match fs::remove_file(file) {
                        Ok(()) => {}
                        Err(e) if e.kind() == io::ErrorKind::NotFound => {}
                        Err(e) => return Err(e),
                    }
                    total -= size;
                }
            }
            Ok(())
        }
    }
}
#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn budget() {
        let mut l = Lru::new(8);
        l.insert(1, 1, 4);
        l.insert(2, 2, 4);
        assert_eq!(l.get(1), Some(&1));
        l.insert(3, 3, 4);
        assert!(l.get(2).is_none());
        assert_eq!(l.bytes(), 8);
    }
}
