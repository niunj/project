//! Host-owned annotations and independent, ordered overlays. No UI toolkit types.
use super::*;
#[derive(Clone, Default)]
pub(crate) struct Scene {
    pub layers: Vec<Layer>,
    next: u32,
    pub marks: Vec<Mark>,
}
#[derive(Clone)]
pub(crate) struct Layer {
    pub id: u32,
    pub visible: bool,
    pub opacity: f32,
    z: i32,
    time: usize,
    chart: Arc<Chart>,
    hash: [u8; 32],
}
#[derive(Clone)]
pub(crate) struct Mark {
    pub path: Path,
    pub text: String,
    pub color: u32,
    pub polygon: bool,
}
impl View {
    pub fn layer_add(&mut self, data: &[u8]) -> Result<u32> {
        if self.scene.layers.len() >= 16 {
            return Err("Overlay limit reached");
        }
        let chart = Chart::parse(data)?;
        if chart.withdrawn {
            return Err("Withdrawn cell");
        }
        if let Some(g) = &chart.grid {
            g.reset(self.grid_budget)
        }
        let s = Arc::make_mut(&mut self.scene);
        s.next = s.next.checked_add(1).ok_or("Layer ID exhausted")?;
        s.layers.push(Layer {
            id: s.next,
            visible: true,
            opacity: 1.,
            z: 0,
            time: 0,
            chart: Arc::new(chart),
            hash: Sha256::digest(data).into(),
        });
        s.layers.sort_by_key(|l| (l.z, l.id));
        let id = s.next;
        self.changed();
        Ok(id)
    }
    pub fn layer_set(&mut self, id: u32, visible: bool, opacity: f32, z: i32) -> Result<()> {
        if !(0.0..=1.0).contains(&opacity) {
            return Err("Invalid opacity");
        }
        let s = Arc::make_mut(&mut self.scene);
        let l = s
            .layers
            .iter_mut()
            .find(|l| l.id == id)
            .ok_or("Unknown layer")?;
        l.opacity = opacity;
        l.visible = visible;
        l.z = z;
        s.layers.sort_by_key(|l| (l.z, l.id));
        self.changed();
        Ok(())
    }
    pub fn layer_time(&mut self, id: u32, time: u32) -> Result<()> {
        let l = Arc::make_mut(&mut self.scene)
            .layers
            .iter_mut()
            .find(|l| l.id == id)
            .ok_or("Unknown layer")?;
        let g = l.chart.grid.as_ref().ok_or("No grid")?;
        if time as usize >= g.frames.len() {
            return Err("Time index out of range");
        }
        g.validate(time as usize)?;
        l.time = time as usize;
        self.changed();
        Ok(())
    }
    pub fn layer_remove(&mut self, id: u32) -> Result<()> {
        let s = Arc::make_mut(&mut self.scene);
        let i = s
            .layers
            .iter()
            .position(|l| l.id == id)
            .ok_or("Unknown layer")?;
        s.layers.remove(i);
        self.changed();
        Ok(())
    }
    pub fn layer_info(&self) -> Value {
        Value::Array(self.scene.layers.iter().map(|l|json!({"id":l.id,"name":l.chart.name,"format":l.chart.format,
        "z":l.z,"opacity":l.opacity,"visible":l.visible,"time":l.time,"grid":l.chart.grid.as_ref().map(|g|g.info(l.time))})).collect())
    }
    pub(crate) fn reset_layers(&self) {
        for l in &self.scene.layers {
            if let Some(g) = &l.chart.grid {
                g.reset(self.grid_budget)
            }
        }
    }
    pub(crate) fn overlay(&self, l: &Layer) -> Self {
        let mut v = self.snapshot();
        v.chart = l.chart.clone();
        v.fingerprint = l.hash;
        v.time = l.time;
        v.scene = Default::default();
        v.layers &= !GRID;
        v.transparent = true;
        v
    }
    pub fn annotate(&mut self, input: &[u8]) -> Result<()> {
        if input.len() > tiles::MIB {
            return Err("Annotations exceed 1 MiB");
        }
        let data: Vec<Value> =
            serde_json::from_slice(input).map_err(|_| "Invalid annotations JSON")?;
        if data.len() > 4096 {
            return Err("Too many annotations");
        }
        let mut marks = vec![];
        for m in data {
            let points = m["points"].as_array().ok_or("Missing points")?;
            let polygon = m
                .get("polygon")
                .map_or(Some(false), Value::as_bool)
                .ok_or("Invalid polygon flag")?;
            if points.is_empty() || polygon && points.len() < 3 {
                return Err("Too few points");
            }
            let mut path = vec![];
            for p in points {
                path.push(Point::geo(
                    p[0].as_f64().ok_or("Invalid longitude")?,
                    p[1].as_f64().ok_or("Invalid latitude")?,
                    None,
                )?);
            }
            let text = m
                .get("text")
                .map_or(Some(""), Value::as_str)
                .ok_or("Invalid text")?;
            let color = m
                .get("color")
                .map_or(Some(0xe0432b), Value::as_u64)
                .ok_or("Invalid color")?;
            if text.len() > 76 || color > 0xffffff {
                return Err("Invalid annotation style");
            }
            marks.push(Mark {
                path,
                text: text.into(),
                color: color as u32,
                polygon,
            });
        }
        Arc::make_mut(&mut self.scene).marks = marks;
        self.changed();
        Ok(())
    }
}
