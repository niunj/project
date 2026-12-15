//! Optional native wgpu compositor. No Godot/Qt-specific objects cross the boundary.
use super::{
    json,
    tiles::{Placement, SIDE},
    Result, Value,
};
use soundings_tile_cache::{Key, Lru};
use wgpu::{util::DeviceExt, *};
const FORMAT: TextureFormat = TextureFormat::Rgba8Unorm;
struct Target {
    width: u32,
    height: u32,
    texture: Texture,
    readback: Buffer,
    stride: u32,
}
pub struct Backend {
    device: Device,
    queue: Queue,
    pipeline: RenderPipeline,
    cache: Lru<Key, BindGroup>,
    target: Option<Target>,
    name: String,
    api: String,
    software: bool,
    uploads: u64,
    hits: u64,
}
fn extent(width: u32, height: u32) -> Extent3d {
    Extent3d {
        width,
        height,
        depth_or_array_layers: 1,
    }
}
fn texture(device: &Device, width: u32, height: u32, usage: TextureUsages) -> Texture {
    device.create_texture(&TextureDescriptor {
        label: Some("Soundings RGBA"),
        size: extent(width, height),
        mip_level_count: 1,
        sample_count: 1,
        dimension: TextureDimension::D2,
        format: FORMAT,
        usage,
        view_formats: &[],
    })
}
impl Backend {
    pub fn new(limit: usize) -> Result<Self> {
        let instance = Instance::new(&InstanceDescriptor::from_env_or_default());
        let adapter = pollster::block_on(instance.request_adapter(&RequestAdapterOptions {
            power_preference: PowerPreference::HighPerformance,
            ..Default::default()
        }))
        .map_err(|_| "No compatible GPU adapter")?;
        let info = adapter.get_info();
        let (device, queue) = pollster::block_on(adapter.request_device(&DeviceDescriptor {
            label: Some("Soundings"),
            required_limits: Limits::downlevel_defaults().using_resolution(adapter.limits()),
            ..Default::default()
        }))
        .map_err(|_| "Cannot initialize GPU")?;
        device.push_error_scope(ErrorFilter::Validation);
        let shader = device.create_shader_module(include_wgsl!("tiles.wgsl"));
        let pipeline = device.create_render_pipeline(&RenderPipelineDescriptor {
            label: Some("Soundings tiles"),
            layout: None,
            vertex: VertexState {
                module: &shader,
                entry_point: Some("vs"),
                compilation_options: Default::default(),
                buffers: &[VertexBufferLayout {
                    array_stride: 16,
                    step_mode: VertexStepMode::Instance,
                    attributes: &vertex_attr_array![0=>Float32x4],
                }],
            },
            primitive: PrimitiveState {
                topology: PrimitiveTopology::TriangleStrip,
                ..Default::default()
            },
            depth_stencil: None,
            multisample: Default::default(),
            fragment: Some(FragmentState {
                module: &shader,
                entry_point: Some("fs"),
                compilation_options: Default::default(),
                targets: &[Some(FORMAT.into())],
            }),
            multiview: None,
            cache: None,
        });
        if pollster::block_on(device.pop_error_scope()).is_some() {
            return Err("Tile shader validation failed");
        }
        Ok(Self {
            device,
            queue,
            pipeline,
            cache: Lru::new(limit),
            target: None,
            name: info.name,
            api: format!("{:?}", info.backend),
            software: info.device_type == DeviceType::Cpu,
            uploads: 0,
            hits: 0,
        })
    }
    pub fn metrics(&self) -> Value {
        json!({"adapter":self.name,"api":self.api,"software":self.software,"uploads":self.uploads,"hits":self.hits,"bytes":self.cache.bytes()})
    }
    pub fn lookup(&mut self, key: Key) -> Option<BindGroup> {
        let bg = self.cache.get(key)?.clone();
        self.hits += 1;
        Some(bg)
    }
    pub fn resize_cache(&mut self, limit: usize) {
        self.cache = Lru::new(limit);
        self.target = None
    }
    pub fn draw(&mut self, w: u32, h: u32, tiles: &[Placement], output: &mut [u8]) -> Result<()> {
        if w.max(h) > self.device.limits().max_texture_dimension_2d {
            return Err("GPU texture size limit");
        }
        let stride = (w * 4).next_multiple_of(COPY_BYTES_PER_ROW_ALIGNMENT);
        let size = u64::from(stride) * u64::from(h);
        if size > self.device.limits().max_buffer_size {
            return Err("GPU readback size limit");
        }
        if !self
            .target
            .as_ref()
            .is_some_and(|t| t.width == w && t.height == h)
        {
            let tex = texture(
                &self.device,
                w,
                h,
                TextureUsages::RENDER_ATTACHMENT | TextureUsages::COPY_SRC,
            );
            let readback = self.device.create_buffer(&BufferDescriptor {
                label: Some("Soundings readback"),
                size,
                usage: BufferUsages::COPY_DST | BufferUsages::MAP_READ,
                mapped_at_creation: false,
            });
            self.target = Some(Target {
                width: w,
                height: h,
                texture: tex,
                readback,
                stride,
            });
        }

        let layout = self.pipeline.get_bind_group_layout(0);
        let mut instances = Vec::with_capacity(16 * tiles.len());
        let mut textures = Vec::with_capacity(tiles.len());
        for t in tiles {
            for x in [
                2. * t.x as f32 / w as f32 - 1.,
                1. - 2. * t.y as f32 / h as f32,
                2. * SIDE as f32 / w as f32,
                -2. * SIDE as f32 / h as f32,
            ] {
                instances.extend_from_slice(&x.to_le_bytes());
            }
            if let Some(bg) = t.texture.clone().or_else(|| self.lookup(t.key)) {
                textures.push(bg);
                continue;
            }
            let tex = texture(
                &self.device,
                SIDE,
                SIDE,
                TextureUsages::TEXTURE_BINDING | TextureUsages::COPY_DST,
            );
            self.queue.write_texture(
                tex.as_image_copy(),
                &t.pixels,
                TexelCopyBufferLayout {
                    offset: 0,
                    bytes_per_row: Some(SIDE * 4),
                    rows_per_image: None,
                },
                extent(SIDE, SIDE),
            );
            let view = tex.create_view(&Default::default());
            let bg = self.device.create_bind_group(&BindGroupDescriptor {
                label: None,
                layout: &layout,
                entries: &[BindGroupEntry {
                    binding: 0,
                    resource: BindingResource::TextureView(&view),
                }],
            });
            self.uploads += 1;
            self.cache.insert(t.key, bg.clone(), t.pixels.len());
            textures.push(bg);
        }
        let dst = self.target.as_ref().ok_or("No GPU target")?;
        let vbo = self.device.create_buffer_init(&util::BufferInitDescriptor {
            label: Some("tile rectangles"),
            contents: &instances,
            usage: BufferUsages::VERTEX,
        });
        let mut encoder = self.device.create_command_encoder(&Default::default());
        let target = dst.texture.create_view(&Default::default());
        {
            let mut pass = encoder.begin_render_pass(&RenderPassDescriptor {
                label: Some("Tile pass"),
                color_attachments: &[Some(RenderPassColorAttachment {
                    view: &target,
                    depth_slice: None,
                    resolve_target: None,
                    ops: Operations {
                        load: LoadOp::Clear(Color::TRANSPARENT),
                        store: StoreOp::Store,
                    },
                })],
                ..Default::default()
            });
            pass.set_pipeline(&self.pipeline);
            pass.set_vertex_buffer(0, vbo.slice(..));
            for (i, bg) in textures.iter().enumerate() {
                pass.set_bind_group(0, bg, &[]);
                pass.draw(0..4, i as u32..i as u32 + 1);
            }
        }
        encoder.copy_texture_to_buffer(
            dst.texture.as_image_copy(),
            TexelCopyBufferInfo {
                buffer: &dst.readback,
                layout: TexelCopyBufferLayout {
                    offset: 0,
                    bytes_per_row: Some(dst.stride),
                    rows_per_image: None,
                },
            },
            extent(w, h),
        );
        let token = self.queue.submit([encoder.finish()]);
        let slice = dst.readback.slice(..);
        let (tx, rx) = std::sync::mpsc::sync_channel(1);
        slice.map_async(MapMode::Read, move |v| {
            let _ = tx.send(v);
        });
        self.device
            .poll(PollType::WaitForSubmissionIndex(token))
            .map_err(|_| "GPU poll failed")?;
        rx.recv()
            .map_err(|_| "GPU callback failed")?
            .map_err(|_| "GPU readback failed")?;
        {
            let data = slice.get_mapped_range();
            for (to, from) in output
                .chunks_exact_mut(w as usize * 4)
                .zip(data.chunks_exact(dst.stride as usize))
            {
                to.copy_from_slice(&from[..to.len()]);
            }
        }
        dst.readback.unmap();
        Ok(())
    }
}
