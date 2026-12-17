#version 450

layout(push_constant) uniform ViewportPC {
    vec2 viewport_size;
    float scale;
    float pad0;
} pc;

layout(set = 0, binding = 1) uniform sampler2D color_tex;

layout(location = 0) in vec2 v_local_pos;
layout(location = 1) in vec2 v_uv;
layout(location = 2) flat in vec4 v_rect;
layout(location = 3) flat in vec4 v_color;
layout(location = 4) flat in vec4 v_grad;
layout(location = 5) flat in vec2 v_radius_mode;

layout(location = 0) out vec4 out_color;

float rounded_box_sdf(vec2 p, vec2 half_size, float radius)
{
    float r = clamp(radius, 0.0, min(half_size.x, half_size.y));
    vec2 q = abs(p) - half_size + vec2(r);
    return length(max(q, vec2(0.0))) + min(max(q.x, q.y), 0.0) - r;
}

void main()
{
    float mode = v_radius_mode.y;
    if (mode > 2.5) {
        vec4 texel = texture(color_tex, v_uv);
        out_color = texel * v_color.a;
        return;
    }

    vec2 half_size = v_rect.zw * 0.5;
    vec2 center = v_rect.xy + half_size;
    float dist = rounded_box_sdf(v_local_pos - center, half_size, v_radius_mode.x);
    float pixel_width = max(fwidth(dist), 1.0 / max(pc.scale, 1.0));
    float coverage = clamp(0.5 - dist / pixel_width, 0.0, 1.0);
    if (coverage <= 0.0) discard;

    vec4 paint = v_color;
    if (mode > 0.5 && mode < 1.5) {
        vec2 delta = v_grad.zw - v_grad.xy;
        float denom = max(dot(delta, delta), 1e-6);
        float t = clamp(dot(v_local_pos - v_grad.xy, delta) / denom, 0.0, 1.0);
        paint = texture(color_tex, vec2(t, 0.5));
        out_color = paint * coverage;
        return;
    } else if (mode >= 1.5) {
        float t = clamp(length(v_local_pos - v_grad.xy) / max(v_grad.z, 1e-6), 0.0, 1.0);
        paint = texture(color_tex, vec2(t, 0.5));
        out_color = paint * coverage;
        return;
    }

    float a = paint.a * coverage;
    out_color = vec4(paint.rgb * a, a);
}
