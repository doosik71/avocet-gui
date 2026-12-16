// Unified 2D GPU quad/SDF/gradient/texture shader shared by Direct3D 11 and Vulkan 1.1.
// All colors are straight sRGB in inputs and output as premultiplied sRGB BGRA/RGBA.

struct QuadInstance {
    float4 rect;          // x, y, w, h in logical pixels
    float4 xform0;        // xx, xy, dx, radius
    float4 xform1;        // yx, yy, dy, mode (0=solid, 1=linear, 2=radial, 3=texture)
    float4 color;         // solid RGBA or texture tint/opacity in .a
    float4 grad;          // linear: (x0,y0,x1,y1), radial: (cx,cy,radius,0)
    float4 uv_rect;       // u0, v0, u1, v1 for texture mode
};

struct VSInput {
    uint vertex_id : SV_VertexID;
    uint instance_id : SV_InstanceID;
};

struct PSInput {
    float4 position : SV_Position;
    float2 local_pos : TEXCOORD0;
    float2 uv : TEXCOORD1;
    nointerpolation float4 rect : TEXCOORD2;
    nointerpolation float4 color : TEXCOORD3;
    nointerpolation float4 grad : TEXCOORD4;
    nointerpolation float2 radius_mode : TEXCOORD5;
};

#ifdef __spirv__
[[vk::binding(0, 0)]] cbuffer ViewportCB {
    float2 viewport_size;
    float scale;
    uint first_instance;
};
[[vk::binding(1, 0)]] StructuredBuffer<QuadInstance> instances;
[[vk::binding(2, 0)]] Texture2D color_tex;
[[vk::binding(3, 0)]] SamplerState linear_sampler;
#else
cbuffer ViewportCB : register(b0) {
    float2 viewport_size;
    float scale;
    uint first_instance;
};
StructuredBuffer<QuadInstance> instances : register(t0);
Texture2D color_tex : register(t1);
SamplerState linear_sampler : register(s0);
#endif

PSInput VSMain(VSInput input)
{
    QuadInstance q = instances[input.instance_id + first_instance];
    float2 corner = float2((input.vertex_id & 1u) ? 1.0 : 0.0,
                           (input.vertex_id & 2u) ? 1.0 : 0.0);

    // Expand by 1 physical pixel on each side for smooth SDF antialiasing when not textured.
    float aa_pad = (q.xform1.w < 2.5) ? (1.0 / max(scale, 0.5)) : 0.0;
    float2 local_pos = q.rect.xy + lerp(float2(-aa_pad, -aa_pad), q.rect.zw + float2(aa_pad, aa_pad), corner);

    float2 world_pos;
    world_pos.x = q.xform0.x * local_pos.x + q.xform0.y * local_pos.y + q.xform0.z;
    world_pos.y = q.xform1.x * local_pos.x + q.xform1.y * local_pos.y + q.xform1.z;

    float2 px = world_pos * scale;
    float2 ndc;
    ndc.x = (px.x / max(viewport_size.x, 1.0)) * 2.0 - 1.0;
    ndc.y = 1.0 - (px.y / max(viewport_size.y, 1.0)) * 2.0;
#ifdef __spirv__
    // Vulkan NDC Y points downward (matching top-left screen coordinates).
    ndc.y = -ndc.y;
#endif

    PSInput o;
    o.position = float4(ndc, 0.0, 1.0);
    o.local_pos = local_pos;
    o.uv = lerp(q.uv_rect.xy, q.uv_rect.zw, corner);
    o.rect = q.rect;
    o.color = q.color;
    o.grad = q.grad;
    o.radius_mode = float2(q.xform0.w, q.xform1.w);
    return o;
}

float rounded_box_sdf(float2 p, float2 half_size, float radius)
{
    float r = clamp(radius, 0.0, min(half_size.x, half_size.y));
    float2 q = abs(p) - half_size + float2(r, r);
    return length(max(q, float2(0.0, 0.0))) + min(max(q.x, q.y), 0.0) - r;
}

float4 PSMain(PSInput input) : SV_Target
{
    float mode = input.radius_mode.y;
    if (mode > 2.5) {
        // Textured premultiplied quad (images, cached text/vectors, opacity layers).
        float4 texel = color_tex.Sample(linear_sampler, input.uv);
        return texel * input.color.a;
    }

    float2 half_size = input.rect.zw * 0.5;
    float2 center = input.rect.xy + half_size;
    float dist = rounded_box_sdf(input.local_pos - center, half_size, input.radius_mode.x);
    float pixel_width = max(fwidth(dist), 1.0 / max(scale, 1.0));
    float coverage = clamp(0.5 - dist / pixel_width, 0.0, 1.0);
    if (coverage <= 0.0) discard;

    float4 paint = input.color;
    if (mode > 0.5 && mode < 1.5) {
        // Linear gradient: sample 1D premultiplied ramp texture in color_tex (v = 0.5).
        float2 delta = input.grad.zw - input.grad.xy;
        float denom = max(dot(delta, delta), 1e-6);
        float t = clamp(dot(input.local_pos - input.grad.xy, delta) / denom, 0.0, 1.0);
        paint = color_tex.Sample(linear_sampler, float2(t, 0.5));
        return paint * coverage;
    } else if (mode >= 1.5) {
        // Radial gradient: sample 1D premultiplied ramp texture in color_tex (v = 0.5).
        float t = clamp(length(input.local_pos - input.grad.xy) / max(input.grad.z, 1e-6), 0.0, 1.0);
        paint = color_tex.Sample(linear_sampler, float2(t, 0.5));
        return paint * coverage;
    }

    float a = paint.a * coverage;
    return float4(paint.rgb * a, a);
}
