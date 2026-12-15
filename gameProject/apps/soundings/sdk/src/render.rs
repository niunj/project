use super::*;
use ab_glyph::{Font, FontRef, ScaleFont};
use tiny_skia::{
    Color, FillRule, LineCap, LineJoin, Paint, PathBuilder, PixmapMut, Stroke, Transform,
};
type Ink = u32;
struct Canvas<'a> {
    pix: PixmapMut<'a>,
    font: FontRef<'static>,
    night: bool,
    occupied: Vec<bool>,
    atlas: Option<&'a mut atlas::Atlas>,
    vertices: usize,
    source_vertices: usize,
}
fn paint(c: Ink, alpha: u8) -> Paint<'static> {
    let mut p = Paint::default();
    p.set_color_rgba8((c >> 16) as u8, (c >> 8) as u8, c as u8, alpha);
    p
}
impl Canvas<'_> {
    fn color(&self, day: Ink, night: Ink) -> Ink {
        if self.night {
            night
        } else {
            day
        }
    }
    fn stroke(&mut self, p: &tiny_skia::Path, color: Ink, width: f32, alpha: u8) {
        let stroke = Stroke {
            width,
            line_cap: LineCap::Round,
            line_join: LineJoin::Round,
            ..Default::default()
        };
        self.pix.stroke_path(
            p,
            &paint(color, alpha),
            &stroke,
            Transform::identity(),
            None,
        );
    }
    fn line(&mut self, points: &[(f32, f32)], c: Ink, w: f32, a: u8) {
        let mut path = PathBuilder::new();
        path.move_to(points[0].0, points[0].1);
        for &(x, y) in &points[1..] {
            path.line_to(x, y)
        }
        if let Some(p) = path.finish() {
            self.stroke(&p, c, w, a)
        }
    }
    fn dot(&mut self, x: f32, y: f32, r: f32, c: Ink, a: u8) {
        if let Some(p) = PathBuilder::from_circle(x, y, r) {
            self.pix.fill_path(
                &p,
                &paint(c, a),
                FillRule::Winding,
                Transform::identity(),
                None,
            )
        }
    }
    // A coarse cell mask keeps collision checks independent of label count.
    fn reserve(&mut self, rect: (f32, f32, f32, f32)) -> bool {
        let stride = self.pix.width().div_ceil(4) as usize;
        let rows = self.pix.height().div_ceil(4) as usize;
        let x0 = (rect.0 as usize / 4).min(stride);
        let x1 = (rect.2 as usize / 4 + 1).min(stride);
        let y0 = (rect.1 as usize / 4).min(rows);
        let y1 = (rect.3 as usize / 4 + 1).min(rows);
        if (y0..y1).any(|y| self.occupied[y * stride + x0..y * stride + x1].contains(&true)) {
            return false;
        }
        for y in y0..y1 {
            self.occupied[y * stride + x0..y * stride + x1].fill(true)
        }
        true
    }
    fn label(&mut self, x: f32, y: f32, s: &str, size: f32, c: Ink) -> bool {
        if s.is_empty()
            || s.len() > 76
            || x < 0.
            || y < 0.
            || x > self.pix.width() as f32
            || y > self.pix.height() as f32
        {
            return false;
        }
        let face = self.font.clone();
        let font = face.as_scaled(size);
        let width: f32 = s.chars().map(|ch| font.h_advance(font.glyph_id(ch))).sum();
        let mut pen = (x - width * 0.5).round();
        let rect = (pen - 4., y - size * 0.55, pen + width + 4., y + size * 0.55);
        if rect.0 < 0.
            || rect.2 > self.pix.width() as f32
            || rect.1 < 0.
            || rect.3 > self.pix.height() as f32
            || !self.reserve(rect)
        {
            return false;
        }
        let baseline = (y + (font.ascent() + font.descent()) / 2.).round();
        if let Some(sheet) = self.atlas.as_deref_mut() {
            for ch in s.chars() {
                sheet.glyph(&mut self.pix, &font, ch, (pen, baseline), c);
                pen += font.h_advance(font.glyph_id(ch));
            }
        }
        true
    }
    fn sprite(&mut self, f: &Feature, x: f32, y: f32, overview: bool) {
        let night = self.night;
        let font = self.font.clone();
        let code = if overview {
            if f.kind.contains("Light") {
                9
            } else {
                8
            }
        } else if f.kind == "NavwarnPart" {
            1
        } else if f.kind.contains("Light") {
            2
        } else if matches!(
            f.kind.as_str(),
            "Wreck" | "Obstruction" | "UnderwaterAwashRock"
        ) {
            3
        } else if f.layer == MARKS {
            match f.attr("colour").as_bytes().first() {
                Some(b'3') => 4,
                Some(b'4') => 5,
                _ => 6,
            }
        } else {
            7
        };
        if let Some(sheet) = self.atlas.as_deref_mut() {
            sheet.symbol(&mut self.pix, code + 16 * (night as u8), x, y, |surface| {
                let mut c = Canvas {
                    pix: surface,
                    font,
                    night,
                    occupied: vec![],
                    atlas: None,
                    vertices: 0,
                    source_vertices: 0,
                };
                if overview {
                    c.dot(20., 20., 5., c.color(0xffffff, 0x172b39), 255);
                    c.dot(
                        20.,
                        20.,
                        3.6,
                        if code == 9 { 0xe79928 } else { 0x814d7f },
                        255,
                    )
                } else {
                    c.mark(f, 20., 20.)
                }
            })
        }
    }
    fn mark(&mut self, f: &Feature, x: f32, y: f32) {
        let ink = self.color(0x183c50, 0xb5d7de);
        let paper = self.color(0xffffff, 0x102734);
        if f.kind == "NavwarnPart" {
            self.line(
                &[
                    (x, y - 10.),
                    (x + 9., y + 6.),
                    (x - 9., y + 6.),
                    (x, y - 10.),
                ],
                0xed5d26,
                2.4,
                255,
            );
            self.line(&[(x, y - 4.), (x, y)], ink, 2., 255);
            self.dot(x, y + 3., 1., ink, 255);
        } else if f.kind.contains("Light") {
            self.dot(x, y, 13., 0xffb52d, 70);
            self.dot(x, y, 7., paper, 255);
            for i in 0..8 {
                let a = i as f32 * std::f32::consts::FRAC_PI_4;
                self.line(
                    &[
                        (x + 6. * a.cos(), y + 6. * a.sin()),
                        (x + 10. * a.cos(), y + 10. * a.sin()),
                    ],
                    ink,
                    1.3,
                    240,
                )
            }
            self.dot(x, y, 4.7, ink, 255);
            self.dot(x, y, 3.1, 0xffba20, 255);
        } else if matches!(
            f.kind.as_str(),
            "Wreck" | "Obstruction" | "UnderwaterAwashRock"
        ) {
            self.dot(x, y, 5., paper, 255);
            self.line(&[(x - 4., y - 4.), (x + 4., y + 4.)], ink, 1.6, 255);
            self.line(&[(x - 4., y + 4.), (x + 4., y - 4.)], ink, 1.6, 255);
        } else if f.layer == MARKS {
            let red = f.attr("colour").starts_with('3');
            let col = if red {
                0xe74d43
            } else if f.attr("colour").starts_with('4') {
                0x06835d
            } else {
                0x974b8c
            };
            self.dot(x, y, 6., paper, 255);
            self.dot(x, y, 4., ink, 255);
            self.dot(x, y, 2.5, paper, 255);
            self.line(&[(x, y - 3.), (x + 4., y - 13.)], ink, 2., 255);
            self.line(&[(x - 4., y - 6.), (x + 6., y - 3.)], paper, 7., 255);
            self.line(&[(x - 4., y - 6.), (x + 6., y - 3.)], col, 4., 255);
            self.dot(x + 4., y - 13., 2.8, col, 255);
        } else {
            self.dot(x, y, 3.4, paper, 255);
            self.dot(x, y, 2., ink, 255)
        }
    }
    fn geometry(&mut self, v: &View, f: &Feature) {
        let mut pb = PathBuilder::new();
        let lod = v.lod();
        for (path_id, path) in f.paths.iter().enumerate() {
            let (x, y) = v.pixel(path[0]);
            self.vertices += 1;
            self.source_vertices += path.len();
            pb.move_to(x, y);
            for (i, &p) in path.iter().enumerate().skip(1) {
                if f.detail
                    .get(path_id)
                    .and_then(|d| d.get(i))
                    .is_some_and(|&level| i32::from(level) < lod)
                {
                    continue;
                }
                let (x, y) = v.pixel(p);
                pb.line_to(x, y);
                self.vertices += 1;
            }
            if f.shape == Shape::Area {
                pb.close()
            }
        }
        let Some(path) = pb.finish() else { return };
        let coast = self.color(0x48635b, 0x95a383);
        let depth = self.color(0x508f9b, 0x346678);
        if f.shape == Shape::Area {
            let fill = match f.kind.as_str() {
                "LandArea" => self.color(0xefe4c3, 0x41453c),
                "BuiltUpArea" => self.color(0xdbcfae, 0x51483e),
                "DepthArea" | "DredgedArea" => {
                    let z = f
                        .attr("depthRangeMinimumValue")
                        .parse::<f64>()
                        .unwrap_or(20.);
                    if z < 0. {
                        self.color(0xadd1aa, 0x2c5046)
                    } else if z < 5. {
                        self.color(0x7bcfc9, 0x185153)
                    } else if z < 15. {
                        self.color(0xa1dcd9, 0x154554)
                    } else if z < 30. {
                        self.color(0xc3e6e8, 0x143b50)
                    } else {
                        self.color(0xe1f1f4, 0x112b40)
                    }
                }
                "Building" => self.color(0xc3b394, 0x756454),
                "Bridge" | "SpanFixed" | "SpanOpening" => self.color(0x897e70, 0xb6aa96),
                _ => {
                    let (col, alpha) = match f.kind.as_str() {
                        "NavwarnPart" => (0xee5922, 55),
                        "Wreck" | "Obstruction" | "UnderwaterAwashRock" => {
                            (self.color(0x743c65, 0xf09da6), 42)
                        }
                        "Fairway" | "NavigationLine" => (self.color(0x00948b, 0x60d8ce), 22),
                        "RestrictedArea" | "AnchorageArea" => (0xb65d9e, 18),
                        _ => (self.color(0x786783, 0xb995b9), 0),
                    };
                    if alpha > 0 {
                        self.pix.fill_path(
                            &path,
                            &paint(col, alpha),
                            FillRule::EvenOdd,
                            Transform::identity(),
                            None,
                        );
                    }
                    let pattern = match f.kind.as_str() {
                        "RestrictedArea" => Some(0),
                        "AnchorageArea" => Some(1),
                        "Fairway" => Some(2),
                        _ => None,
                    };
                    if let Some(i) = pattern {
                        self.pix.stroke_path(
                            &path,
                            &paint(col, 210),
                            &atlas::lines()[i],
                            Transform::identity(),
                            None,
                        )
                    } else {
                        self.stroke(
                            &path,
                            col,
                            if alpha > 0 { 1.4 } else { 0.8 },
                            if alpha > 0 { 210 } else { 110 },
                        )
                    }
                    return;
                }
            };
            self.pix.fill_path(
                &path,
                &paint(fill, 255),
                FillRule::EvenOdd,
                Transform::identity(),
                None,
            );
            if f.kind == "LandArea" {
                self.stroke(&path, coast, if v.mpp > 15. { 0.95 } else { 1.45 }, 255)
            }
        } else {
            let (col, w, a) = match f.kind.as_str() {
                "DepthContour" => (depth, 0.95, 185),
                "Coastline" | "ShorelineConstruction" => {
                    (coast, if v.mpp > 15. { 0.95 } else { 1.6 }, 255)
                }
                "Road" => (0xb6a583, 0.95, 230),
                _ => (self.color(0x996b95, 0xbc8ab8), 1., 160),
            };
            if f.kind == "DepthContour" {
                self.pix.stroke_path(
                    &path,
                    &paint(col, a),
                    &atlas::lines()[3],
                    Transform::identity(),
                    None,
                )
            } else {
                self.stroke(&path, col, w, a)
            }
        }
    }
    fn raster(&mut self, v: &View, g: &products::Grid) -> Result<()> {
        let mut sample = g.sampler(v.time);
        let lons: Vec<_> = (0..v.w)
            .map(|x| v.world(x as f64 + 0.5, 0.).lon())
            .collect();
        for y in 0..v.h {
            let lat = v.world(0., y as f64 + 0.5).lat();
            for (x, &lon) in lons.iter().enumerate() {
                let Some([a, _]) = sample.at(lon, lat)? else {
                    continue;
                };
                let (start, end, t) = match g.kind {
                    "SurfaceCurrent" => ([192., 239., 229.], [39., 70., 145.], a / 3.),
                    "WaterLevel" => ([23., 92., 163.], [251., 187., 95.], (a + 5.) / 10.),
                    _ => ([204., 242., 228.], [13., 71., 122.], a.max(0.).ln_1p() / 4.),
                };
                let t = t.clamp(0., 1.);
                let i = (y as usize * v.w as usize + x) * 4;
                self.pix.data_mut()[i + 3] = 255;
                for c in 0..3 {
                    self.pix.data_mut()[i + c] = ((start[c] + (end[c] - start[c]) * t)
                        * if v.night { 0.48 } else { 1. })
                        as u8;
                }
            }
        }
        Ok(())
    }
    fn arrows(&mut self, v: &View, g: &products::Grid) -> Result<()> {
        let mut sample = g.sampler(v.time);
        if g.kind == "SurfaceCurrent" {
            for y in (18..v.h).step_by(36) {
                for x in (18..v.w).step_by(36) {
                    let p = v.world(x as f64, y as f64);
                    let Some([speed, bearing]) = sample.at(p.lon(), p.lat())? else {
                        continue;
                    };
                    if !bearing.is_finite() || speed <= 0. {
                        continue;
                    }
                    let (s, c) = bearing.to_radians().sin_cos();
                    let (x, y) = (x as f32, y as f32);
                    let color = self.color(0x162f50, 0xe0f8ff);
                    let len = 4. + speed.min(4.) * 2.;
                    let tip = (x + s * len, y - c * len);
                    self.line(&[(x - s * len, y + c * len), tip], color, 1.6, 230);
                    self.line(
                        &[
                            (tip.0 - 4. * s - 3. * c, tip.1 + 4. * c - 3. * s),
                            tip,
                            (tip.0 - 4. * s + 3. * c, tip.1 + 4. * c + 3. * s),
                        ],
                        color,
                        1.6,
                        230,
                    );
                }
            }
        }
        Ok(())
    }
    fn grid(&mut self, v: &View) {
        let (w, h) = (v.w as f32, v.h as f32);
        let desired = v.mpp * 160. / R * 180. / std::f64::consts::PI;
        let unit = 10f64.powf(desired.log10().floor());
        let step = [1., 2., 5., 10.]
            .into_iter()
            .find(|n| *n * unit >= desired)
            .unwrap_or(10.)
            * unit;
        let a = v.world(0., h as f64);
        let b = v.world(w as f64, 0.);
        let c = self.color(0x446c78, 0x8cb7c4);
        for i in 0..64 {
            let lon = (a.lon() / step).ceil() * step + step * i as f64;
            if lon > b.lon() {
                break;
            }
            if let Ok(p) = Point::geo(lon, 0., None) {
                let x = v.pixel(p).0;
                self.line(&[(x, 0.), (x, h)], c, 0.8, 65);
                self.label(
                    x,
                    14.,
                    &format!("{:.3}°{}", lon.abs(), if lon < 0. { "W" } else { "E" }),
                    12.,
                    c,
                );
            }
        }
        for i in 0..64 {
            let lat = (a.lat() / step).ceil() * step + step * i as f64;
            if lat > b.lat() {
                break;
            }
            if let Ok(p) = Point::geo(0., lat, None) {
                let y = v.pixel(p).1;
                self.line(&[(0., y), (w, y)], c, 0.8, 65);
                self.label(
                    31.,
                    y - 8.,
                    &format!("{:.3}°{}", lat.abs(), if lat < 0. { "S" } else { "N" }),
                    12.,
                    c,
                );
            }
        }
    }
}
impl View {
    pub fn render(&self, buf: &mut [u8]) -> Result<()> {
        self.draw(buf, None, false).map(|_| ())
    }
    pub(super) fn render_traced(&mut self, buf: &mut [u8]) -> Result<()> {
        self.draw_status = self.draw(buf, None, false)?;
        Ok(())
    }
    pub(crate) fn draw(
        &self,
        buf: &mut [u8],
        region: Option<[i32; 4]>,
        overlay_only: bool,
    ) -> Result<Vec<&'static str>> {
        let len = (self.w * self.h * 4) as usize;
        let buf = buf.get_mut(..len).ok_or("RGBA buffer too small")?;
        #[cfg(not(target_arch = "wasm32"))]
        let start = std::time::Instant::now();
        let mut engine = self.engine.lock().map_err(|_| "Renderer unavailable")?;
        let status = self.pass(&mut engine, buf, region, overlay_only)?;
        for l in self
            .scene
            .layers
            .iter()
            .filter(|l| l.visible && l.opacity > 0.)
        {
            let mut layer = vec![0; len];
            self.overlay(l)
                .pass(&mut engine, &mut layer, region, false)?;
            let mut pix = PixmapMut::from_bytes(buf, self.w, self.h).ok_or("Invalid viewport")?;
            let src =
                tiny_skia::PixmapRef::from_bytes(&layer, self.w, self.h).ok_or("Invalid layer")?;
            let paint = tiny_skia::PixmapPaint {
                opacity: l.opacity,
                ..Default::default()
            };
            pix.draw_pixmap(0, 0, src, &paint, Transform::identity(), None);
        }
        if !self.scene.marks.is_empty() {
            let mut c = Canvas {
                pix: PixmapMut::from_bytes(buf, self.w, self.h).ok_or("Invalid viewport")?,
                night: self.night,
                font: face()?,
                occupied: vec![false; (self.w.div_ceil(4) * self.h.div_ceil(4)) as usize],
                atlas: Some(&mut engine.atlas),
                vertices: 0,
                source_vertices: 0,
            };
            for m in &self.scene.marks {
                let points: Vec<_> = m.path.iter().map(|&p| self.pixel(p)).collect();
                let (x, y) = points[0];
                if m.polygon {
                    let mut path = PathBuilder::new();
                    path.move_to(x, y);
                    for &(a, b) in &points[1..] {
                        path.line_to(a, b)
                    }
                    path.close();
                    if let Some(p) = path.finish() {
                        c.pix.fill_path(
                            &p,
                            &paint(m.color, 74),
                            FillRule::EvenOdd,
                            Transform::identity(),
                            None,
                        );
                        c.stroke(&p, m.color, 2., 255);
                    }
                } else if points.len() == 1 {
                    c.dot(x, y, 5., m.color, 255)
                } else {
                    c.line(&points, m.color, 2., 255)
                }
                c.label(x, y - 16., &m.text, 16., m.color);
            }
        }
        #[cfg(not(target_arch = "wasm32"))]
        engine.finished(start.elapsed().as_secs_f64() * 1000.);
        #[cfg(target_arch = "wasm32")]
        engine.finished(0.);
        Ok(status)
    }
    fn pass(
        &self,
        engine: &mut tiles::Engine,
        buf: &mut [u8],
        region: Option<[i32; 4]>,
        overlay_only: bool,
    ) -> Result<Vec<&'static str>> {
        #[cfg(not(target_arch = "wasm32"))]
        if let Some(task) = &self.task {
            task.check()?
        }
        if overlay_only {
            buf.fill(0)
        } else {
            engine.base(self, buf, region)?;
        }
        if self.chart.withdrawn {
            return Ok(vec![]);
        }
        let pix = PixmapMut::from_bytes(buf, self.w, self.h).ok_or("Invalid viewport")?;
        let mut c = Canvas {
            pix,
            night: self.night,
            font: face()?,
            occupied: vec![false; (self.w.div_ceil(4) * self.h.div_ceil(4)) as usize],
            atlas: Some(&mut engine.atlas),
            vertices: 0,
            source_vertices: 0,
        };
        if let Some(g) = &self.chart.grid {
            if self.layers & DEPTH != 0 {
                c.arrows(self, g)?;
            }
        }
        let mut status = vec!["outsideViewport"; self.chart.items.len()];
        let ids = self.visible(Bounds {
            lo: self.world(-24., self.h as f64 + 24.),
            hi: self.world(self.w as f64 + 24., -24.),
        });
        for &id in &ids {
            let f = &self.chart.items[id];
            if f.shape != Shape::Points {
                status[id] = "geometrySubmitted";
            }
        }
        if self.layers & GRID != 0 {
            c.grid(self)
        }
        let ink = c.color(0x274858, 0xc3e1e7);
        for &id in ids.iter().rev() {
            let f = &self.chart.items[id];
            let name = f.attr("name");
            if f.shape == Shape::Points && f.layer != SOUNDINGS {
                for &p in f.paths.iter().flatten() {
                    let (x, y) = self.pixel(p);
                    if x < -15. || x > self.w as f32 + 15. || y < -15. || y > self.h as f32 + 15. {
                        continue;
                    }
                    let overview = self.mpp > 18. && self.chart.format != "DEMO";
                    if overview && f.layer != MARKS {
                        continue;
                    }
                    let radius = if overview {
                        16.
                    } else if f.layer == MARKS {
                        11.
                    } else {
                        4.
                    };
                    if status[id] != "symbolSubmitted" {
                        status[id] = "collision";
                    }
                    if !c.reserve((x - radius, y - radius - 5., x + radius, y + radius)) {
                        continue;
                    }
                    status[id] = "symbolSubmitted";
                    c.sprite(f, x, y, overview);
                    if !overview && !name.is_empty() && (name.len() < 20 || self.mpp < 4.) {
                        c.label(x, y + 23., name, 14., ink);
                    }
                }
            } else if f.kind == "LandArea" && !name.is_empty() {
                let (x, y) = self.pixel(f.bounds.center());
                let x = if self.chart.format == "DEMO" && name == "NORTH CAPE" {
                    x + 100.
                } else if self.chart.format == "DEMO" && name == "EAST HEAD" {
                    x - 92.
                } else {
                    x
                };
                c.label(x, y, name, 18., c.color(0x645941, 0xe1cb95));
            }
        }
        for &id in &ids {
            let f = &self.chart.items[id];
            if f.layer != SOUNDINGS {
                continue;
            }
            for &p in f.paths.iter().flatten() {
                if let Some(z) = p.z {
                    let (x, y) = self.pixel(p);
                    if x >= 0. && y >= 0. && x < self.w as f32 && y < self.h as f32 {
                        if c.label(x, y, &format!("{z:.1}"), 14., c.color(0x356275, 0x8eb8c9)) {
                            status[id] = "labelSubmitted";
                        } else if status[id] != "labelSubmitted" {
                            status[id] = "labelCollisionOrClipping";
                        }
                    }
                }
            }
        }
        Ok(status)
    }
}

fn face() -> Result<FontRef<'static>> {
    static FONT: std::sync::OnceLock<Option<FontRef<'static>>> = std::sync::OnceLock::new();
    FONT.get_or_init(|| {
        FontRef::try_from_slice(include_bytes!("../assets/LiberationSans-Regular.ttf")).ok()
    })
    .clone()
    .ok_or("Invalid font")
}
impl View {
    pub(crate) fn draw_tile(
        &self,
        x: i32,
        y: i32,
    ) -> Result<(soundings_tile_cache::Tile, usize, usize)> {
        use tiles::{GUTTER, SIDE};
        let n = SIDE + GUTTER * 2;
        let mut tile = self.snapshot();
        let top = self.world(0., 0.);
        tile.w = n;
        tile.h = n;
        tile.center = Point::xy(
            ((top.x / self.mpp).round() + x as f64 + SIDE as f64 / 2.) * self.mpp,
            ((top.y / self.mpp).round() - y as f64 - SIDE as f64 / 2.) * self.mpp,
        );
        let mut bytes = vec![0; (n * n * 4) as usize];
        let pix = PixmapMut::from_bytes(&mut bytes, n, n).ok_or("Invalid tile")?;
        let mut c = Canvas {
            pix,
            font: face()?,
            occupied: vec![],
            night: self.night,
            atlas: None,
            vertices: 0,
            source_vertices: 0,
        };
        c.pix.fill(if self.transparent {
            Color::TRANSPARENT
        } else if self.night {
            Color::from_rgba8(16, 39, 56, 255)
        } else if self.chart.format == "DEMO" {
            Color::from_rgba8(224, 241, 246, 255)
        } else {
            Color::from_rgba8(221, 227, 228, 255)
        });
        let rect = Bounds {
            lo: tile.world(0., n as f64),
            hi: tile.world(n as f64, 0.),
        };
        if rect.intersects(self.chart.index.bounds) {
            if let Some(g) = &self.chart.grid {
                if self.layers & DEPTH != 0 {
                    c.raster(&tile, g)?
                }
            }
            for id in tile.visible(rect) {
                let f = &self.chart.items[id];
                if f.shape != Shape::Points {
                    c.geometry(&tile, f)
                }
            }
        }
        let mut data = Vec::with_capacity((SIDE * SIDE * 4) as usize);
        for j in GUTTER..GUTTER + SIDE {
            let i = ((j * n + GUTTER) * 4) as usize;
            data.extend_from_slice(&c.pix.data_mut()[i..i + (SIDE * 4) as usize]);
        }
        Ok((data.into(), c.vertices, c.source_vertices))
    }
}
