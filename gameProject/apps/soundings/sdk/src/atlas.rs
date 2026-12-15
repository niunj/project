//! A bounded 40 x 40 slot sheet for premultiplied sprites and white glyph masks.
use super::*;
use ab_glyph::{point, Font, FontRef, PxScaleFont, ScaleFont};
use tiny_skia::{LineCap, LineJoin, Pixmap, PixmapMut, Stroke, StrokeDash};
const SLOT: usize = 40;
const ROW: usize = 16;
const WIDTH: usize = SLOT * ROW;
#[derive(Clone, Copy)]
struct Slot {
    offset: usize,
    left: i32,
    top: i32,
    w: usize,
    h: usize,
}
#[derive(Default)]
pub struct Atlas {
    pixels: Vec<u8>,
    slots: std::collections::HashMap<u64, Slot>,
    hits: u64,
    misses: u64,
}
impl Atlas {
    pub fn metrics(&self) -> Value {
        json!({"entries":self.slots.len(),"bytes":self.pixels.len(),"hits":self.hits,"misses":self.misses,"lineStyles":lines().len()})
    }
    fn load(
        &mut self,
        key: u64,
        build: impl FnOnce() -> Option<(Pixmap, i32, i32)>,
    ) -> Option<Slot> {
        if let Some(slot) = self.slots.get(&key) {
            self.hits += 1;
            return Some(*slot);
        }
        let (image, left, top) = build()?;
        let (w, h) = (image.width() as usize, image.height() as usize);
        if w > SLOT || h > SLOT {
            return None;
        }
        if self.slots.len() >= ROW * ROW {
            self.slots.clear()
        }
        let id = self.slots.len();
        let offset = ((id / ROW) * WIDTH + id % ROW) * SLOT * 4;
        self.pixels.resize(WIDTH * WIDTH * 4, 0);
        for (j, row) in image.data().chunks_exact(w * 4).enumerate() {
            let i = offset + j * WIDTH * 4;
            self.pixels[i..i + row.len()].copy_from_slice(row);
        }
        let slot = Slot {
            offset,
            left,
            top,
            w,
            h,
        };
        self.slots.insert(key, slot);
        self.misses += 1;
        Some(slot)
    }
    fn blit(&self, pix: &mut PixmapMut, slot: Slot, x: f32, y: f32, color: u32) {
        let (w, h) = (pix.width() as i32, pix.height() as i32);
        let data = pix.data_mut();
        let x = x.round() as i32 + slot.left;
        let y = y.round() as i32 + slot.top;
        let tint = [(color >> 16) & 255, (color >> 8) & 255, color & 255];
        for j in 0..slot.h {
            let py = y + j as i32;
            if !(0..h).contains(&py) {
                continue;
            }
            let start = slot.offset + j * WIDTH * 4;
            for i in 0..slot.w {
                let px = x + i as i32;
                if !(0..w).contains(&px) {
                    continue;
                }
                let src = &self.pixels[start + i * 4..][..4];
                let a = src[3] as u32;
                if a == 0 {
                    continue;
                }
                let k = (py * w + px) as usize * 4;
                data[k + 3] = (a + (data[k + 3] as u32 * (255 - a) + 127) / 255) as u8;
                for c in 0..3 {
                    data[k + c] = ((src[c] as u32 * tint[c] + data[k + c] as u32 * (255 - a) + 127)
                        / 255)
                        .min(255) as u8
                }
            }
        }
    }
    pub fn glyph(
        &mut self,
        pix: &mut PixmapMut,
        font: &PxScaleFont<&FontRef>,
        ch: char,
        at: (f32, f32),
        color: u32,
    ) {
        let key = (font.scale().y.to_bits() as u64) << 32 | ch as u64;
        if let Some(slot) = self.load(key, || {
            let mut glyph = font.scaled_glyph(ch);
            glyph.position = point(0., 0.);
            let shape = font.font().outline_glyph(glyph)?;
            let bounds = shape.px_bounds();
            let mut image = Pixmap::new(bounds.width() as u32, bounds.height() as u32)?;
            let w = image.width();
            shape.draw(|x, y, t| {
                let i = ((y * w + x) * 4) as usize;
                image.data_mut()[i..i + 4].fill((t * 255.).round() as u8)
            });
            Some((image, bounds.min.x as i32, bounds.min.y as i32))
        }) {
            self.blit(pix, slot, at.0, at.1, color)
        }
    }
    pub fn symbol(
        &mut self,
        pix: &mut PixmapMut,
        code: u8,
        x: f32,
        y: f32,
        draw: impl FnOnce(PixmapMut),
    ) {
        if let Some(slot) = self.load(u64::MAX - code as u64, || {
            let mut image = Pixmap::new(SLOT as u32, SLOT as u32)?;
            draw(image.as_mut());
            Some((image, -20, -20))
        }) {
            self.blit(pix, slot, x, y, 0xffffff)
        }
    }
}
// Four R8 texture rows, one texel per pixel of arc length. Only the first
// PERIOD[i] columns repeat. Compile vector pens from the identical masks.
pub const PERIOD: [usize; 4] = [11, 16, 7, 1];
pub const MASK: [[u8; 16]; 4] = [
    [255, 255, 255, 255, 255, 255, 255, 0, 0, 0, 0, 0, 0, 0, 0, 0],
    [
        255, 255, 255, 255, 255, 255, 255, 255, 0, 0, 0, 255, 255, 0, 0, 0,
    ],
    [255, 255, 255, 255, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0],
    [255, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0],
];
pub fn lines() -> &'static [Stroke; 4] {
    static SET: std::sync::OnceLock<[Stroke; 4]> = std::sync::OnceLock::new();
    SET.get_or_init(|| {
        std::array::from_fn(|i| {
            let mut runs = vec![];
            let mut active = 255;
            let mut n = 0;
            for &v in &MASK[i][..PERIOD[i]] {
                if v != active {
                    runs.push(n as f32);
                    n = 0;
                    active = v;
                }
                n += 1;
            }
            runs.push(n as f32);
            Stroke {
                width: [1.4, 1.4, 1., 0.95][i],
                line_cap: LineCap::Round,
                line_join: LineJoin::Round,
                dash: if runs.len() > 1 {
                    StrokeDash::new(runs, 0.)
                } else {
                    None
                },
                ..Default::default()
            }
        })
    })
}
