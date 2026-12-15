// Screen-aligned world tiles. Pixel centres map to exact texels without edge filtering.
struct Output {
    @builtin(position) position: vec4<f32>,
    @location(0) uv: vec2<f32>,
}
@vertex fn vs(@location(0) rect:vec4<f32>, @builtin(vertex_index) i:u32) -> Output {
    let uv = vec2<f32>(f32(i & 1u), f32(i >> 1u));
    var out:Output;
    out.position=vec4<f32>(rect.xy + uv * rect.zw,0.,1.);
    out.uv=uv;
    return out;
}
@group(0) @binding(0) var tile: texture_2d<f32>;
@fragment fn fs(in:Output) -> @location(0) vec4<f32> {
    let size=vec2<i32>(textureDimensions(tile));
    return textureLoad(tile,clamp(vec2<i32>(in.uv*vec2<f32>(size)),vec2<i32>(0),size-1),0);
}
