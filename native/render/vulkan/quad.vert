#version 450

struct QuadInstance {
    vec4 rect;
    vec4 xform0;
    vec4 xform1;
    vec4 color;
    vec4 grad;
    vec4 uv_rect;
};

layout(push_constant) uniform ViewportPC {
    vec2 viewport_size;
    float scale;
    float pad0;
} pc;

layout(std430, set = 0, binding = 0) readonly buffer Instances {
    QuadInstance items[];
} instances;

layout(location = 0) out vec2 v_local_pos;
layout(location = 1) out vec2 v_uv;
layout(location = 2) flat out vec4 v_rect;
layout(location = 3) flat out vec4 v_color;
layout(location = 4) flat out vec4 v_grad;
layout(location = 5) flat out vec2 v_radius_mode;

void main()
{
    QuadInstance q = instances.items[gl_InstanceIndex];
    vec2 corner = vec2((gl_VertexIndex & 1) != 0 ? 1.0 : 0.0,
                       (gl_VertexIndex & 2) != 0 ? 1.0 : 0.0);

    float aa_pad = (q.xform1.w < 2.5) ? (1.0 / max(pc.scale, 0.5)) : 0.0;
    vec2 local_pos = q.rect.xy + mix(vec2(-aa_pad), q.rect.zw + vec2(aa_pad), corner);

    vec2 world_pos;
    world_pos.x = q.xform0.x * local_pos.x + q.xform0.y * local_pos.y + q.xform0.z;
    world_pos.y = q.xform1.x * local_pos.x + q.xform1.y * local_pos.y + q.xform1.z;

    vec2 px = world_pos * pc.scale;
    vec2 ndc;
    ndc.x = (px.x / max(pc.viewport_size.x, 1.0)) * 2.0 - 1.0;
    ndc.y = (px.y / max(pc.viewport_size.y, 1.0)) * 2.0 - 1.0;

    gl_Position = vec4(ndc, 0.0, 1.0);
    v_local_pos = local_pos;
    v_uv = mix(q.uv_rect.xy, q.uv_rect.zw, corner);
    v_rect = q.rect;
    v_color = q.color;
    v_grad = q.grad;
    v_radius_mode = vec2(q.xform0.w, q.xform1.w);
}
