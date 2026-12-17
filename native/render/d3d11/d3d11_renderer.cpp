#include "../renderer_backend.h"
#include "avogui.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include "quad_vs_dxbc.h"
#include "quad_ps_dxbc.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

namespace {

template<typename T>
void safe_release(T *&ptr)
{
    if (ptr) {
        ptr->Release();
        ptr = nullptr;
    }
}

struct ViewportCB {
    float width;
    float height;
    float scale;
    uint32_t first_instance;
};

struct CachedTexture {
    ID3D11Texture2D *texture = nullptr;
    ID3D11ShaderResourceView *srv = nullptr;
    uint64_t last_used = 0;
    size_t bytes = 0;
};

struct LayerTarget {
    ID3D11Texture2D *texture = nullptr;
    ID3D11RenderTargetView *rtv = nullptr;
    ID3D11ShaderResourceView *srv = nullptr;
    int32_t width = 0;
    int32_t height = 0;
};

struct WindowSwapChain {
    HWND hwnd = nullptr;
    IDXGISwapChain1 *swap_chain = nullptr;
    ID3D11RenderTargetView *rtv = nullptr;
    int32_t width = 0;
    int32_t height = 0;
};

struct D3D11State {
    bool attempted = false;
    bool ready = false;
    bool warp = false;
    ID3D11Device *device = nullptr;
    ID3D11DeviceContext *context = nullptr;
    IDXGIFactory2 *dxgi_factory = nullptr;
    ID3D11VertexShader *vs = nullptr;
    ID3D11PixelShader *ps = nullptr;
    ID3D11BlendState *blend_state = nullptr;
    ID3D11RasterizerState *rasterizer = nullptr;
    ID3D11SamplerState *sampler = nullptr;
    ID3D11Buffer *viewport_cb = nullptr;
    ID3D11Buffer *instance_buffer = nullptr;
    ID3D11ShaderResourceView *instance_srv = nullptr;
    size_t instance_capacity = 0;
    ID3D11Buffer *layer_quad_buffer = nullptr;
    ID3D11ShaderResourceView *layer_quad_srv = nullptr;
    ID3D11Texture2D *white_tex = nullptr;
    ID3D11ShaderResourceView *white_srv = nullptr;

    ID3D11Texture2D *offscreen_tex = nullptr;
    ID3D11RenderTargetView *offscreen_rtv = nullptr;
    ID3D11Texture2D *staging_tex = nullptr;
    int32_t offscreen_w = 0;
    int32_t offscreen_h = 0;

    std::unordered_map<int64_t, WindowSwapChain> windows;
    std::unordered_map<uint64_t, CachedTexture> textures;
    std::vector<LayerTarget> layer_pool;
    uint64_t frame_tick = 0;
    size_t texture_bytes = 0;
};

D3D11State d3d;

constexpr size_t kMaxTextureCacheBytes = 48u * 1024u * 1024u;
constexpr size_t kMaxTextureCacheEntries = 2048u;

void release_window(WindowSwapChain &target)
{
    safe_release(target.rtv);
    safe_release(target.swap_chain);
    target.width = target.height = 0;
}

void release_layer(LayerTarget &layer)
{
    safe_release(layer.srv);
    safe_release(layer.rtv);
    safe_release(layer.texture);
    layer.width = layer.height = 0;
}

bool ensure_instance_buffer(size_t needed)
{
    if (needed == 0) needed = 1;
    if (d3d.instance_buffer && d3d.instance_capacity >= needed) return true;
    safe_release(d3d.instance_srv);
    safe_release(d3d.instance_buffer);
    size_t capacity = std::max<size_t>(256, d3d.instance_capacity * 2);
    while (capacity < needed) capacity *= 2;

    D3D11_BUFFER_DESC desc{};
    desc.ByteWidth = static_cast<UINT>(capacity * sizeof(ag_gpu_quad));
    desc.Usage = D3D11_USAGE_DYNAMIC;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    desc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
    desc.StructureByteStride = sizeof(ag_gpu_quad);
    if (FAILED(d3d.device->CreateBuffer(&desc, nullptr, &d3d.instance_buffer))) return false;

    D3D11_SHADER_RESOURCE_VIEW_DESC srv_desc{};
    srv_desc.Format = DXGI_FORMAT_UNKNOWN;
    srv_desc.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
    srv_desc.Buffer.FirstElement = 0;
    srv_desc.Buffer.NumElements = static_cast<UINT>(capacity);
    if (FAILED(d3d.device->CreateShaderResourceView(d3d.instance_buffer, &srv_desc, &d3d.instance_srv))) {
        safe_release(d3d.instance_buffer);
        return false;
    }
    d3d.instance_capacity = capacity;
    return true;
}

bool create_layer_quad_buffer()
{
    D3D11_BUFFER_DESC desc{};
    desc.ByteWidth = sizeof(ag_gpu_quad);
    desc.Usage = D3D11_USAGE_DYNAMIC;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    desc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
    desc.StructureByteStride = sizeof(ag_gpu_quad);
    if (FAILED(d3d.device->CreateBuffer(&desc, nullptr, &d3d.layer_quad_buffer))) return false;

    D3D11_SHADER_RESOURCE_VIEW_DESC srv_desc{};
    srv_desc.Format = DXGI_FORMAT_UNKNOWN;
    srv_desc.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
    srv_desc.Buffer.FirstElement = 0;
    srv_desc.Buffer.NumElements = 1;
    return SUCCEEDED(d3d.device->CreateShaderResourceView(d3d.layer_quad_buffer, &srv_desc, &d3d.layer_quad_srv));
}

bool d3d11_initialize()
{
    if (d3d.attempted) return d3d.ready;
    d3d.attempted = true;

    const D3D_FEATURE_LEVEL levels[] = { D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0 };
    UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
    D3D_FEATURE_LEVEL chosen = D3D_FEATURE_LEVEL_11_0;

    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags,
                                   levels, 2, D3D11_SDK_VERSION, &d3d.device, &chosen, &d3d.context);
    if (FAILED(hr)) {
        hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, flags,
                               levels, 2, D3D11_SDK_VERSION, &d3d.device, &chosen, &d3d.context);
        d3d.warp = SUCCEEDED(hr);
    }
    if (FAILED(hr) || !d3d.device || !d3d.context) return false;

    IDXGIDevice *dxgi_device = nullptr;
    IDXGIAdapter *adapter = nullptr;
    if (SUCCEEDED(d3d.device->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void **>(&dxgi_device))) &&
        dxgi_device && SUCCEEDED(dxgi_device->GetAdapter(&adapter)) && adapter) {
        adapter->GetParent(__uuidof(IDXGIFactory2), reinterpret_cast<void **>(&d3d.dxgi_factory));
    }
    safe_release(adapter);
    safe_release(dxgi_device);
    if (!d3d.dxgi_factory) return false;

    const bool shaders_ok =
        SUCCEEDED(d3d.device->CreateVertexShader(kQuadVsDxbc, sizeof(kQuadVsDxbc), nullptr, &d3d.vs)) &&
        SUCCEEDED(d3d.device->CreatePixelShader(kQuadPsDxbc, sizeof(kQuadPsDxbc), nullptr, &d3d.ps));
    if (!shaders_ok) return false;

    D3D11_BLEND_DESC blend{};
    blend.RenderTarget[0].BlendEnable = TRUE;
    blend.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE;
    blend.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
    blend.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
    blend.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
    blend.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
    blend.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    blend.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    if (FAILED(d3d.device->CreateBlendState(&blend, &d3d.blend_state))) return false;

    D3D11_RASTERIZER_DESC rast{};
    rast.FillMode = D3D11_FILL_SOLID;
    rast.CullMode = D3D11_CULL_NONE;
    rast.ScissorEnable = TRUE;
    rast.DepthClipEnable = TRUE;
    if (FAILED(d3d.device->CreateRasterizerState(&rast, &d3d.rasterizer))) return false;

    D3D11_SAMPLER_DESC samp{};
    samp.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    samp.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
    samp.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
    samp.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    samp.MaxLOD = D3D11_FLOAT32_MAX;
    if (FAILED(d3d.device->CreateSamplerState(&samp, &d3d.sampler))) return false;

    D3D11_BUFFER_DESC cb_desc{};
    cb_desc.ByteWidth = sizeof(ViewportCB);
    cb_desc.Usage = D3D11_USAGE_DYNAMIC;
    cb_desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    cb_desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    if (FAILED(d3d.device->CreateBuffer(&cb_desc, nullptr, &d3d.viewport_cb))) return false;

    const uint32_t white_pixel = 0xFFFFFFFFu;
    D3D11_TEXTURE2D_DESC tex_desc{};
    tex_desc.Width = 1;
    tex_desc.Height = 1;
    tex_desc.MipLevels = 1;
    tex_desc.ArraySize = 1;
    tex_desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    tex_desc.SampleDesc.Count = 1;
    tex_desc.Usage = D3D11_USAGE_IMMUTABLE;
    tex_desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA init_data{ &white_pixel, 4, 0 };
    if (FAILED(d3d.device->CreateTexture2D(&tex_desc, &init_data, &d3d.white_tex)) ||
        FAILED(d3d.device->CreateShaderResourceView(d3d.white_tex, nullptr, &d3d.white_srv)))
        return false;

    if (!ensure_instance_buffer(256) || !create_layer_quad_buffer()) return false;

    d3d.ready = true;
    return true;
}

void evict_textures_if_needed()
{
    while (d3d.texture_bytes > kMaxTextureCacheBytes || d3d.textures.size() > kMaxTextureCacheEntries) {
        auto oldest = d3d.textures.end();
        for (auto it = d3d.textures.begin(); it != d3d.textures.end(); ++it) {
            if (it->second.last_used == d3d.frame_tick) continue;
            if (oldest == d3d.textures.end() || it->second.last_used < oldest->second.last_used)
                oldest = it;
        }
        if (oldest == d3d.textures.end()) break;
        d3d.texture_bytes -= oldest->second.bytes;
        safe_release(oldest->second.srv);
        safe_release(oldest->second.texture);
        d3d.textures.erase(oldest);
    }
}

bool upload_textures(const ag_gpu_frame *frame)
{
    for (size_t i = 0; i < frame->upload_count; ++i) {
        const ag_gpu_texture_upload &up = frame->uploads[i];
        if (!up.bgra || up.width <= 0 || up.height <= 0) continue;
        auto existing = d3d.textures.find(up.key);
        if (existing != d3d.textures.end()) {
            existing->second.last_used = d3d.frame_tick;
            continue;
        }
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = static_cast<UINT>(up.width);
        desc.Height = static_cast<UINT>(up.height);
        desc.MipLevels = 1;
        desc.ArraySize = 1;
        desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.Usage = D3D11_USAGE_IMMUTABLE;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA data{ up.bgra, static_cast<UINT>(up.width * 4), 0 };

        CachedTexture entry;
        entry.last_used = d3d.frame_tick;
        entry.bytes = static_cast<size_t>(up.width) * static_cast<size_t>(up.height) * 4;
        if (FAILED(d3d.device->CreateTexture2D(&desc, &data, &entry.texture)) ||
            FAILED(d3d.device->CreateShaderResourceView(entry.texture, nullptr, &entry.srv))) {
            safe_release(entry.srv);
            safe_release(entry.texture);
            return false;
        }
        d3d.texture_bytes += entry.bytes;
        d3d.textures.emplace(up.key, entry);
    }
    evict_textures_if_needed();
    return true;
}

LayerTarget *acquire_layer(size_t depth, int32_t width, int32_t height)
{
    if (d3d.layer_pool.size() <= depth) d3d.layer_pool.resize(depth + 1);
    LayerTarget &layer = d3d.layer_pool[depth];
    if (layer.texture && layer.width == width && layer.height == height) return &layer;
    release_layer(layer);

    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = static_cast<UINT>(width);
    desc.Height = static_cast<UINT>(height);
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    if (FAILED(d3d.device->CreateTexture2D(&desc, nullptr, &layer.texture)) ||
        FAILED(d3d.device->CreateRenderTargetView(layer.texture, nullptr, &layer.rtv)) ||
        FAILED(d3d.device->CreateShaderResourceView(layer.texture, nullptr, &layer.srv))) {
        release_layer(layer);
        return nullptr;
    }
    layer.width = width;
    layer.height = height;
    return &layer;
}

int32_t execute_frame(const ag_gpu_frame *frame, ID3D11RenderTargetView *root_rtv)
{
    ++d3d.frame_tick;
    if (!upload_textures(frame)) return AG_RENDER;
    if (frame->quad_count > 0) {
        if (!ensure_instance_buffer(frame->quad_count)) return AG_RENDER;
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (FAILED(d3d.context->Map(d3d.instance_buffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
            return AG_RENDER;
        std::memcpy(mapped.pData, frame->quads, frame->quad_count * sizeof(ag_gpu_quad));
        d3d.context->Unmap(d3d.instance_buffer, 0);
    }

    auto set_viewport_cb = [&](uint32_t first_instance) -> bool {
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (FAILED(d3d.context->Map(d3d.viewport_cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
            return false;
        ViewportCB cb{ static_cast<float>(frame->pixel_width), static_cast<float>(frame->pixel_height),
                       frame->scale, first_instance };
        std::memcpy(mapped.pData, &cb, sizeof(cb));
        d3d.context->Unmap(d3d.viewport_cb, 0);
        return true;
    };
    if (!set_viewport_cb(0)) return AG_RENDER;

    const float clear_color[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
    d3d.context->ClearRenderTargetView(root_rtv, clear_color);

    D3D11_VIEWPORT vp{};
    vp.Width = static_cast<float>(frame->pixel_width);
    vp.Height = static_cast<float>(frame->pixel_height);
    vp.MinDepth = 0.0f;
    vp.MaxDepth = 1.0f;
    d3d.context->RSSetViewports(1, &vp);
    d3d.context->RSSetState(d3d.rasterizer);

    const float blend_factor[4] = { 0, 0, 0, 0 };
    d3d.context->OMSetBlendState(d3d.blend_state, blend_factor, 0xFFFFFFFFu);
    d3d.context->IASetInputLayout(nullptr);
    d3d.context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    d3d.context->VSSetShader(d3d.vs, nullptr, 0);
    d3d.context->PSSetShader(d3d.ps, nullptr, 0);
    d3d.context->VSSetConstantBuffers(0, 1, &d3d.viewport_cb);
    d3d.context->PSSetConstantBuffers(0, 1, &d3d.viewport_cb);
    d3d.context->PSSetSamplers(0, 1, &d3d.sampler);
    d3d.context->VSSetShaderResources(0, 1, &d3d.instance_srv);

    D3D11_RECT current_scissor{ 0, 0, frame->pixel_width, frame->pixel_height };
    d3d.context->RSSetScissorRects(1, &current_scissor);

    std::vector<ID3D11RenderTargetView *> rtv_stack;
    std::vector<LayerTarget *> active_layers;
    rtv_stack.push_back(root_rtv);
    d3d.context->OMSetRenderTargets(1, &root_rtv, nullptr);

    ID3D11ShaderResourceView *null_srv = nullptr;
    for (size_t i = 0; i < frame->op_count; ++i) {
        const ag_gpu_op &op = frame->ops[i];
        switch (op.kind) {
        case AG_GPU_OP_SET_SCISSOR: {
            current_scissor.left = std::clamp<LONG>(op.scissor[0], 0, frame->pixel_width);
            current_scissor.top = std::clamp<LONG>(op.scissor[1], 0, frame->pixel_height);
            current_scissor.right = std::clamp<LONG>(op.scissor[0] + op.scissor[2], current_scissor.left, frame->pixel_width);
            current_scissor.bottom = std::clamp<LONG>(op.scissor[1] + op.scissor[3], current_scissor.top, frame->pixel_height);
            d3d.context->RSSetScissorRects(1, &current_scissor);
            break;
        }
        case AG_GPU_OP_DRAW_QUADS: {
            if (op.quad_count == 0) break;
            if (!set_viewport_cb(op.first_quad)) return AG_RENDER;
            ID3D11ShaderResourceView *tex_srv = d3d.white_srv;
            if (op.texture_key != 0) {
                auto it = d3d.textures.find(op.texture_key);
                if (it != d3d.textures.end()) {
                    it->second.last_used = d3d.frame_tick;
                    tex_srv = it->second.srv;
                }
            }
            d3d.context->PSSetShaderResources(1, 1, &tex_srv);
            d3d.context->DrawInstanced(4, op.quad_count, 0, 0);
            break;
        }
        case AG_GPU_OP_PUSH_LAYER: {
            LayerTarget *layer = acquire_layer(active_layers.size(), frame->pixel_width, frame->pixel_height);
            if (!layer) return AG_RENDER;
            d3d.context->PSSetShaderResources(1, 1, &null_srv);
            const float transparent[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
            d3d.context->ClearRenderTargetView(layer->rtv, transparent);
            rtv_stack.push_back(layer->rtv);
            active_layers.push_back(layer);
            d3d.context->OMSetRenderTargets(1, &layer->rtv, nullptr);
            break;
        }
        case AG_GPU_OP_POP_LAYER: {
            if (active_layers.empty() || rtv_stack.size() < 2) return AG_INVALID;
            LayerTarget *layer = active_layers.back();
            active_layers.pop_back();
            rtv_stack.pop_back();
            ID3D11RenderTargetView *parent = rtv_stack.back();
            d3d.context->OMSetRenderTargets(1, &parent, nullptr);

            ag_gpu_quad quad{};
            quad.rect[0] = 0.0f;
            quad.rect[1] = 0.0f;
            quad.rect[2] = static_cast<float>(frame->pixel_width) / frame->scale;
            quad.rect[3] = static_cast<float>(frame->pixel_height) / frame->scale;
            quad.xform0[0] = 1.0f;
            quad.xform1[1] = 1.0f;
            quad.xform1[3] = AG_GPU_MODE_TEXTURE;
            quad.color[0] = quad.color[1] = quad.color[2] = 1.0f;
            quad.color[3] = op.opacity;
            quad.uv_rect[0] = 0.0f;
            quad.uv_rect[1] = 0.0f;
            quad.uv_rect[2] = 1.0f;
            quad.uv_rect[3] = 1.0f;

            D3D11_MAPPED_SUBRESOURCE mapped{};
            if (FAILED(d3d.context->Map(d3d.layer_quad_buffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
                return AG_RENDER;
            std::memcpy(mapped.pData, &quad, sizeof(quad));
            d3d.context->Unmap(d3d.layer_quad_buffer, 0);

            if (!set_viewport_cb(0)) return AG_RENDER;
            d3d.context->VSSetShaderResources(0, 1, &d3d.layer_quad_srv);
            d3d.context->PSSetShaderResources(1, 1, &layer->srv);
            d3d.context->DrawInstanced(4, 1, 0, 0);
            d3d.context->PSSetShaderResources(1, 1, &null_srv);
            d3d.context->VSSetShaderResources(0, 1, &d3d.instance_srv);
            break;
        }
        }
    }

    d3d.context->PSSetShaderResources(1, 1, &null_srv);
    return active_layers.empty() ? 0 : AG_INVALID;
}

bool ensure_window_swap_chain(const ag_gpu_frame *frame, WindowSwapChain &target)
{
    HWND hwnd = reinterpret_cast<HWND>(frame->native_handle);
    if (!hwnd) return false;
    if (target.swap_chain && target.hwnd == hwnd) {
        if (target.width != frame->pixel_width || target.height != frame->pixel_height) {
            d3d.context->OMSetRenderTargets(0, nullptr, nullptr);
            safe_release(target.rtv);
            if (FAILED(target.swap_chain->ResizeBuffers(0, static_cast<UINT>(frame->pixel_width),
                                                        static_cast<UINT>(frame->pixel_height),
                                                        DXGI_FORMAT_UNKNOWN, 0))) {
                release_window(target);
            } else {
                ID3D11Texture2D *back = nullptr;
                if (SUCCEEDED(target.swap_chain->GetBuffer(0, __uuidof(ID3D11Texture2D),
                                                           reinterpret_cast<void **>(&back))) && back) {
                    d3d.device->CreateRenderTargetView(back, nullptr, &target.rtv);
                    back->Release();
                }
                target.width = frame->pixel_width;
                target.height = frame->pixel_height;
            }
        }
        if (target.rtv) return true;
    }

    release_window(target);
    DXGI_SWAP_CHAIN_DESC1 desc{};
    desc.Width = static_cast<UINT>(frame->pixel_width);
    desc.Height = static_cast<UINT>(frame->pixel_height);
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = 2;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    desc.Scaling = DXGI_SCALING_STRETCH;
    desc.AlphaMode = DXGI_ALPHA_MODE_IGNORE;

    HRESULT hr = d3d.dxgi_factory->CreateSwapChainForHwnd(d3d.device, hwnd, &desc, nullptr, nullptr, &target.swap_chain);
    if (FAILED(hr)) {
        desc.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
        hr = d3d.dxgi_factory->CreateSwapChainForHwnd(d3d.device, hwnd, &desc, nullptr, nullptr, &target.swap_chain);
    }
    if (FAILED(hr) || !target.swap_chain) return false;

    d3d.dxgi_factory->MakeWindowAssociation(hwnd, DXGI_MWA_NO_ALT_ENTER);
    ID3D11Texture2D *back = nullptr;
    if (FAILED(target.swap_chain->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void **>(&back))) || !back) {
        release_window(target);
        return false;
    }
    hr = d3d.device->CreateRenderTargetView(back, nullptr, &target.rtv);
    back->Release();
    if (FAILED(hr) || !target.rtv) {
        release_window(target);
        return false;
    }
    target.hwnd = hwnd;
    target.width = frame->pixel_width;
    target.height = frame->pixel_height;
    return true;
}

bool ensure_offscreen_target(int32_t width, int32_t height)
{
    if (d3d.offscreen_tex && d3d.offscreen_w == width && d3d.offscreen_h == height) return true;
    safe_release(d3d.offscreen_rtv);
    safe_release(d3d.offscreen_tex);
    safe_release(d3d.staging_tex);

    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = static_cast<UINT>(width);
    desc.Height = static_cast<UINT>(height);
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_RENDER_TARGET;
    if (FAILED(d3d.device->CreateTexture2D(&desc, nullptr, &d3d.offscreen_tex)) ||
        FAILED(d3d.device->CreateRenderTargetView(d3d.offscreen_tex, nullptr, &d3d.offscreen_rtv))) {
        safe_release(d3d.offscreen_rtv);
        safe_release(d3d.offscreen_tex);
        return false;
    }

    desc.Usage = D3D11_USAGE_STAGING;
    desc.BindFlags = 0;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    if (FAILED(d3d.device->CreateTexture2D(&desc, nullptr, &d3d.staging_tex))) {
        safe_release(d3d.offscreen_rtv);
        safe_release(d3d.offscreen_tex);
        return false;
    }
    d3d.offscreen_w = width;
    d3d.offscreen_h = height;
    return true;
}

const char *d3d11_name(void)
{
    return d3d.warp ? "d3d11-warp" : "d3d11";
}

bool d3d11_has_texture(uint64_t key)
{
    auto it = d3d.textures.find(key);
    if (it == d3d.textures.end()) return false;
    it->second.last_used = d3d.frame_tick + 1;
    return true;
}

int32_t d3d11_render_window(const ag_gpu_frame *frame)
{
    if (!d3d.ready || !frame || frame->surface_kind != AG_SURFACE_WIN32) return AG_UNAVAILABLE;
    WindowSwapChain &target = d3d.windows[frame->window_id];
    if (!ensure_window_swap_chain(frame, target)) return AG_RENDER;
    int32_t rc = execute_frame(frame, target.rtv);
    if (rc < 0) return rc;
    if (frame->present_window) {
        HRESULT hr = target.swap_chain->Present(0, 0);
        if (FAILED(hr)) return AG_RENDER;
    }
    return 0;
}

int32_t d3d11_render_offscreen(const ag_gpu_frame *frame, uint8_t *rgba_out, int64_t byte_count)
{
    if (!d3d.ready || !frame || !rgba_out) return AG_INVALID;
    if (byte_count != static_cast<int64_t>(frame->pixel_width) * frame->pixel_height * 4) return AG_INVALID;
    if (!ensure_offscreen_target(frame->pixel_width, frame->pixel_height)) return AG_RENDER;
    int32_t rc = execute_frame(frame, d3d.offscreen_rtv);
    if (rc < 0) return rc;

    d3d.context->CopyResource(d3d.staging_tex, d3d.offscreen_tex);
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(d3d.context->Map(d3d.staging_tex, 0, D3D11_MAP_READ, 0, &mapped))) return AG_RENDER;
    const auto *src = static_cast<const uint8_t *>(mapped.pData);
    for (int32_t y = 0; y < frame->pixel_height; ++y) {
        const uint8_t *row = src + static_cast<size_t>(y) * mapped.RowPitch;
        uint8_t *dst = rgba_out + static_cast<size_t>(y) * static_cast<size_t>(frame->pixel_width) * 4;
        for (int32_t x = 0; x < frame->pixel_width; ++x) {
            dst[x * 4 + 0] = row[x * 4 + 2];
            dst[x * 4 + 1] = row[x * 4 + 1];
            dst[x * 4 + 2] = row[x * 4 + 0];
            dst[x * 4 + 3] = 255;
        }
    }
    d3d.context->Unmap(d3d.staging_tex, 0);
    return 0;
}

void d3d11_destroy_window(int64_t window_id)
{
    auto it = d3d.windows.find(window_id);
    if (it == d3d.windows.end()) return;
    release_window(it->second);
    d3d.windows.erase(it);
}

void d3d11_shutdown(void)
{
    for (auto &pair : d3d.windows) release_window(pair.second);
    d3d.windows.clear();
    for (auto &pair : d3d.textures) {
        safe_release(pair.second.srv);
        safe_release(pair.second.texture);
    }
    d3d.textures.clear();
    d3d.texture_bytes = 0;
    for (auto &layer : d3d.layer_pool) release_layer(layer);
    d3d.layer_pool.clear();
    safe_release(d3d.staging_tex);
    safe_release(d3d.offscreen_rtv);
    safe_release(d3d.offscreen_tex);
    safe_release(d3d.white_srv);
    safe_release(d3d.white_tex);
    safe_release(d3d.layer_quad_srv);
    safe_release(d3d.layer_quad_buffer);
    safe_release(d3d.instance_srv);
    safe_release(d3d.instance_buffer);
    safe_release(d3d.viewport_cb);
    safe_release(d3d.sampler);
    safe_release(d3d.rasterizer);
    safe_release(d3d.blend_state);
    safe_release(d3d.ps);
    safe_release(d3d.vs);
    safe_release(d3d.dxgi_factory);
    safe_release(d3d.context);
    safe_release(d3d.device);
    d3d.ready = false;
    d3d.attempted = false;
}

const ag_gpu_backend kD3D11Backend = {
    d3d11_name,
    d3d11_initialize,
    d3d11_has_texture,
    d3d11_render_window,
    d3d11_render_offscreen,
    d3d11_destroy_window,
    d3d11_shutdown
};

} // namespace

extern "C" const struct ag_gpu_backend *ag_d3d11_backend(void)
{
    return &kD3D11Backend;
}
