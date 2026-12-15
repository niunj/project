//! Native snapshot jobs. No borrowed data, UI objects or host callbacks on worker threads.
use super::*;
use std::{
    sync::atomic::{AtomicBool, AtomicU32, Ordering::SeqCst},
    thread,
};
const CANCELLED: &str = "Job cancelled";
static LIVE: AtomicU32 = AtomicU32::new(0);
struct Permit;
impl Drop for Permit {
    fn drop(&mut self) {
        LIVE.fetch_sub(1, SeqCst);
    }
}
#[derive(Default)]
pub(crate) struct Progress {
    cancelled: AtomicBool,
    percent: AtomicU32,
    tiles: AtomicU32,
}
impl Progress {
    pub fn check(&self) -> Result<()> {
        if self.cancelled.load(SeqCst) {
            Err(CANCELLED)
        } else {
            Ok(())
        }
    }
    pub fn stage(&self, percent: u32) -> Result<()> {
        self.check()?;
        self.percent.fetch_max(percent.min(99), SeqCst);
        Ok(())
    }
    pub fn tile(&self, n: usize) {
        let k = self.tiles.fetch_add(1, SeqCst) + 1;
        self.percent
            .fetch_max((10 + 80 * k / n as u32).min(90), SeqCst);
    }
}
enum Output {
    Open(Arc<Chart>, [u8; 32]),
    Render(Vec<u8>, Vec<&'static str>),
}
#[repr(u32)]
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum State {
    Running = 1,
    Ready = 2,
    Failed = 3,
    Cancelled = 4,
    Consumed = 5,
}
pub struct Job {
    _permit: Permit,
    worker: Option<thread::JoinHandle<Result<Output>>>,
    output: Option<Result<Output>>,
    progress: Arc<Progress>,
    engine: Arc<Mutex<tiles::Engine>>,
    source: Arc<Chart>,
    revision: u32,
}
impl Job {
    fn start(v: &View, bytes: Option<&[u8]>) -> Result<Self> {
        if bytes.is_some_and(|b| b.is_empty() || b.len() > 64 * tiles::MIB) {
            return Err("Invalid input size");
        }
        LIVE.fetch_update(SeqCst, SeqCst, |n| (n < 8).then_some(n + 1))
            .map_err(|_| "Too many outstanding jobs")?;
        let permit = Permit;
        let data = bytes.map(<[u8]>::to_vec);
        let progress = Arc::new(Progress::default());
        let task = progress.clone();
        let mut snapshot = v.snapshot();
        snapshot.task = Some(task.clone());
        let worker = thread::Builder::new()
            .name("snd-job".into())
            .spawn(move || {
                task.check()?;
                task.percent.store(10, SeqCst);
                let result = if let Some(data) = data {
                    snapshot.open(&data)?;
                    Output::Open(snapshot.chart, snapshot.fingerprint)
                } else {
                    let mut pixels = vec![0; (snapshot.w * snapshot.h * 4) as usize];
                    snapshot.render_traced(&mut pixels)?;
                    Output::Render(pixels, snapshot.draw_status)
                };
                task.check()?;
                Ok(result)
            })
            .map_err(|_| "Cannot start worker")?;
        Ok(Self {
            _permit: permit,
            worker: Some(worker),
            output: None,
            progress,
            engine: v.engine.clone(),
            source: v.chart.clone(),
            revision: v.revision,
        })
    }
    pub fn open(v: &View, data: &[u8]) -> Result<Self> {
        Self::start(v, Some(data))
    }
    pub fn render(v: &View) -> Result<Self> {
        Self::start(v, None)
    }
    pub fn cancel(&self) {
        self.progress.cancelled.store(true, SeqCst);
    }
    pub fn poll(&mut self) -> (State, u32) {
        if let Some(w) = &self.worker {
            if !w.is_finished() {
                return (State::Running, self.progress.percent.load(SeqCst));
            }
            self.output = Some(
                self.worker
                    .take()
                    .unwrap()
                    .join()
                    .unwrap_or(Err("Worker panicked")),
            );
        }
        let s = match &self.output {
            None => State::Consumed,
            _ if self.progress.check().is_err() => State::Cancelled,
            Some(Err(_)) => State::Failed,
            Some(Ok(_)) => State::Ready,
        };
        (s, 100)
    }
    pub fn finish(&mut self, v: &mut View, dst: &mut [u8]) -> Result<()> {
        if !Arc::ptr_eq(&self.engine, &v.engine) {
            return Err("Wrong view");
        }
        if self.poll().0 == State::Running {
            return Err("Job still running");
        }
        self.progress.check()?;
        match self
            .output
            .as_mut()
            .ok_or("Job consumed")?
            .as_mut()
            .map_err(|e| *e)?
        {
            Output::Open(chart, hash) => {
                if !Arc::ptr_eq(&v.chart, &self.source) {
                    return Err("Chart changed during load");
                }
                if let Some(g) = &chart.grid {
                    g.reset(v.grid_budget)
                }
                v.chart = chart.clone();
                v.fingerprint = *hash;
                v.time = 0;
                v.fit();
            }
            Output::Render(pixels, status) => {
                if v.revision != self.revision {
                    return Err("Stale frame");
                }
                dst.get_mut(..pixels.len())
                    .ok_or("RGBA buffer too small")?
                    .copy_from_slice(pixels);
                v.draw_status = std::mem::take(status);
            }
        }
        self.output = None;
        Ok(())
    }
}
impl Drop for Job {
    fn drop(&mut self) {
        self.cancel();
        if let Some(w) = self.worker.take() {
            let _ = w.join();
        }
    }
}
