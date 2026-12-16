#include "../renderer_backend.h"
#include "avogui.h"

#if defined(AVOGUI_HAS_VULKAN) && AVOGUI_HAS_VULKAN
#define VK_NO_PROTOTYPES
#define VK_USE_PLATFORM_WAYLAND_KHR
#define VK_USE_PLATFORM_XLIB_KHR
#include <vulkan/vulkan.h>
#include <dlfcn.h>

#include "quad_vs_spv.h"
#include "quad_ps_spv.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <unordered_map>
#include <vector>

namespace {

struct ViewportPC {
    float width;
    float height;
    float scale;
    float pad;
};

struct VkTexture {
    VkImage image = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    VkDescriptorSet descriptor = VK_NULL_HANDLE;
    uint64_t last_used = 0;
    size_t bytes = 0;
};

struct VkTargetImage {
    VkImage image = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    VkFramebuffer framebuffer = VK_NULL_HANDLE;
    VkDescriptorSet descriptor = VK_NULL_HANDLE;
    int32_t width = 0;
    int32_t height = 0;
};

struct VkWindowSurface {
    void *display = nullptr;
    uintptr_t handle = 0;
    int32_t kind = 0;
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    VkSwapchainKHR swapchain = VK_NULL_HANDLE;
    VkSwapchainKHR retired_swapchain = VK_NULL_HANDLE;
    VkSemaphore acquire_sem = VK_NULL_HANDLE;
    VkSemaphore render_sem = VK_NULL_HANDLE;
    VkFormat format = VK_FORMAT_B8G8R8A8_UNORM;
    int32_t width = 0;
    int32_t height = 0;
    bool needs_recreate = false;
    std::vector<VkImage> images;
    std::vector<VkImageView> views;
    std::vector<VkFramebuffer> framebuffers;
};

struct VkApi {
    void *lib = nullptr;
    PFN_vkGetInstanceProcAddr get_instance_proc = nullptr;
    PFN_vkGetDeviceProcAddr get_device_proc = nullptr;
    PFN_vkEnumerateInstanceVersion enum_instance_version = nullptr;
    PFN_vkEnumerateInstanceExtensionProperties enum_instance_ext = nullptr;
    PFN_vkCreateInstance create_instance = nullptr;
    PFN_vkDestroyInstance destroy_instance = nullptr;
    PFN_vkEnumeratePhysicalDevices enum_phys = nullptr;
    PFN_vkGetPhysicalDeviceProperties get_phys_props = nullptr;
    PFN_vkGetPhysicalDeviceMemoryProperties get_mem_props = nullptr;
    PFN_vkGetPhysicalDeviceQueueFamilyProperties get_queue_props = nullptr;
    PFN_vkCreateDevice create_device = nullptr;
    PFN_vkDestroyDevice destroy_device = nullptr;
    PFN_vkGetDeviceQueue get_device_queue = nullptr;
    PFN_vkDeviceWaitIdle device_wait_idle = nullptr;
    PFN_vkCreateCommandPool create_cmd_pool = nullptr;
    PFN_vkDestroyCommandPool destroy_cmd_pool = nullptr;
    PFN_vkAllocateCommandBuffers alloc_cmd = nullptr;
    PFN_vkResetCommandBuffer reset_cmd = nullptr;
    PFN_vkBeginCommandBuffer begin_cmd = nullptr;
    PFN_vkEndCommandBuffer end_cmd = nullptr;
    PFN_vkQueueSubmit queue_submit = nullptr;
    PFN_vkQueueWaitIdle queue_wait_idle = nullptr;
    PFN_vkCreateFence create_fence = nullptr;
    PFN_vkDestroyFence destroy_fence = nullptr;
    PFN_vkWaitForFences wait_fences = nullptr;
    PFN_vkResetFences reset_fences = nullptr;
    PFN_vkCreateSemaphore create_sem = nullptr;
    PFN_vkDestroySemaphore destroy_sem = nullptr;
    PFN_vkCreateShaderModule create_shader = nullptr;
    PFN_vkDestroyShaderModule destroy_shader = nullptr;
    PFN_vkCreateDescriptorSetLayout create_ds_layout = nullptr;
    PFN_vkDestroyDescriptorSetLayout destroy_ds_layout = nullptr;
    PFN_vkCreateDescriptorPool create_ds_pool = nullptr;
    PFN_vkDestroyDescriptorPool destroy_ds_pool = nullptr;
    PFN_vkAllocateDescriptorSets alloc_ds = nullptr;
    PFN_vkFreeDescriptorSets free_ds = nullptr;
    PFN_vkUpdateDescriptorSets update_ds = nullptr;
    PFN_vkCreatePipelineLayout create_pipe_layout = nullptr;
    PFN_vkDestroyPipelineLayout destroy_pipe_layout = nullptr;
    PFN_vkCreateRenderPass create_render_pass = nullptr;
    PFN_vkDestroyRenderPass destroy_render_pass = nullptr;
    PFN_vkCreateGraphicsPipelines create_pipelines = nullptr;
    PFN_vkDestroyPipeline destroy_pipeline = nullptr;
    PFN_vkCreateBuffer create_buffer = nullptr;
    PFN_vkDestroyBuffer destroy_buffer = nullptr;
    PFN_vkGetBufferMemoryRequirements get_buf_reqs = nullptr;
    PFN_vkAllocateMemory alloc_mem = nullptr;
    PFN_vkFreeMemory free_mem = nullptr;
    PFN_vkBindBufferMemory bind_buf_mem = nullptr;
    PFN_vkMapMemory map_mem = nullptr;
    PFN_vkUnmapMemory unmap_mem = nullptr;
    PFN_vkCreateImage create_image = nullptr;
    PFN_vkDestroyImage destroy_image = nullptr;
    PFN_vkGetImageMemoryRequirements get_img_reqs = nullptr;
    PFN_vkBindImageMemory bind_img_mem = nullptr;
    PFN_vkCreateImageView create_img_view = nullptr;
    PFN_vkDestroyImageView destroy_img_view = nullptr;
    PFN_vkCreateSampler create_sampler = nullptr;
    PFN_vkDestroySampler destroy_sampler = nullptr;
    PFN_vkCreateFramebuffer create_fb = nullptr;
    PFN_vkDestroyFramebuffer destroy_fb = nullptr;
    PFN_vkCmdPipelineBarrier cmd_barrier = nullptr;
    PFN_vkCmdCopyBufferToImage cmd_copy_buf_img = nullptr;
    PFN_vkCmdCopyImageToBuffer cmd_copy_img_buf = nullptr;
    PFN_vkCmdBeginRenderPass cmd_begin_rp = nullptr;
    PFN_vkCmdEndRenderPass cmd_end_rp = nullptr;
    PFN_vkCmdBindPipeline cmd_bind_pipe = nullptr;
    PFN_vkCmdBindDescriptorSets cmd_bind_ds = nullptr;
    PFN_vkCmdPushConstants cmd_push_const = nullptr;
    PFN_vkCmdSetViewport cmd_set_vp = nullptr;
    PFN_vkCmdSetScissor cmd_set_scissor = nullptr;
    PFN_vkCmdDraw cmd_draw = nullptr;
    PFN_vkDestroySurfaceKHR destroy_surface = nullptr;
    PFN_vkGetPhysicalDeviceSurfaceSupportKHR get_surf_support = nullptr;
    PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR get_surf_caps = nullptr;
    PFN_vkGetPhysicalDeviceSurfaceFormatsKHR get_surf_formats = nullptr;
    PFN_vkCreateSwapchainKHR create_swapchain = nullptr;
    PFN_vkDestroySwapchainKHR destroy_swapchain = nullptr;
    PFN_vkGetSwapchainImagesKHR get_swapchain_imgs = nullptr;
    PFN_vkAcquireNextImageKHR acquire_next = nullptr;
    PFN_vkQueuePresentKHR queue_present = nullptr;
    PFN_vkCreateWaylandSurfaceKHR create_wayland_surface = nullptr;
    PFN_vkCreateXlibSurfaceKHR create_xlib_surface = nullptr;
};

struct VkState {
    bool attempted = false;
    bool ready = false;
    bool has_wayland = false;
    bool has_xlib = false;
    VkApi fn;
    VkInstance instance = VK_NULL_HANDLE;
    VkPhysicalDevice phys = VK_NULL_HANDLE;
    VkPhysicalDeviceMemoryProperties mem_props{};
    uint32_t queue_family = 0;
    VkDevice device = VK_NULL_HANDLE;
    VkQueue queue = VK_NULL_HANDLE;
    VkCommandPool cmd_pool = VK_NULL_HANDLE;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
    VkSemaphore acquire_sem = VK_NULL_HANDLE;
    VkSemaphore render_sem = VK_NULL_HANDLE;
    VkDescriptorSetLayout ds_layout = VK_NULL_HANDLE;
    VkDescriptorPool ds_pool = VK_NULL_HANDLE;
    VkPipelineLayout pipe_layout = VK_NULL_HANDLE;
    VkRenderPass rp_present = VK_NULL_HANDLE;
    VkRenderPass rp_offscreen = VK_NULL_HANDLE;
    VkPipeline pipeline = VK_NULL_HANDLE;
    VkSampler sampler = VK_NULL_HANDLE;

    VkBuffer instance_buf = VK_NULL_HANDLE;
    VkDeviceMemory instance_mem = VK_NULL_HANDLE;
    void *instance_mapped = nullptr;
    size_t instance_capacity = 0;

    VkTexture white;
    VkTargetImage offscreen;
    std::vector<VkTargetImage> layers;
    std::unordered_map<uint64_t, VkTexture> textures;
    std::unordered_map<int64_t, VkWindowSurface> windows;
    uint64_t frame_tick = 0;
    size_t texture_bytes = 0;
};

VkState vk;

constexpr size_t kMaxVkCacheBytes = 48u * 1024u * 1024u;
constexpr size_t kMaxVkCacheEntries = 2048u;

template<typename T>
bool load_inst(T &dst, const char *name)
{
    dst = reinterpret_cast<T>(vk.fn.get_instance_proc(vk.instance, name));
    return dst != nullptr;
}

template<typename T>
bool load_dev(T &dst, const char *name)
{
    dst = reinterpret_cast<T>(vk.fn.get_device_proc(vk.device, name));
    return dst != nullptr;
}

uint32_t find_memory_type(uint32_t type_bits, VkMemoryPropertyFlags required)
{
    for (uint32_t i = 0; i < vk.mem_props.memoryTypeCount; ++i) {
        if ((type_bits & (1u << i)) && (vk.mem_props.memoryTypes[i].propertyFlags & required) == required)
            return i;
    }
    return UINT32_MAX;
}

bool create_buffer(VkDeviceSize size, VkBufferUsageFlags usage, VkMemoryPropertyFlags props,
                   VkBuffer &buf, VkDeviceMemory &mem)
{
    VkBufferCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    info.size = size;
    info.usage = usage;
    info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (vk.fn.create_buffer(vk.device, &info, nullptr, &buf) != VK_SUCCESS) return false;
    VkMemoryRequirements req{};
    vk.fn.get_buf_reqs(vk.device, buf, &req);
    uint32_t mem_type = find_memory_type(req.memoryTypeBits, props);
    if (mem_type == UINT32_MAX) {
        vk.fn.destroy_buffer(vk.device, buf, nullptr);
        buf = VK_NULL_HANDLE;
        return false;
    }
    VkMemoryAllocateInfo alloc{};
    alloc.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    alloc.allocationSize = req.size;
    alloc.memoryTypeIndex = mem_type;
    if (vk.fn.alloc_mem(vk.device, &alloc, nullptr, &mem) != VK_SUCCESS ||
        vk.fn.bind_buf_mem(vk.device, buf, mem, 0) != VK_SUCCESS) {
        if (mem) vk.fn.free_mem(vk.device, mem, nullptr);
        vk.fn.destroy_buffer(vk.device, buf, nullptr);
        buf = VK_NULL_HANDLE;
        mem = VK_NULL_HANDLE;
        return false;
    }
    return true;
}

void write_descriptor(VkDescriptorSet ds, VkImageView view)
{
    VkDescriptorBufferInfo buf_info{ vk.instance_buf, 0, VK_WHOLE_SIZE };
    VkDescriptorImageInfo img_info{ vk.sampler, view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
    VkWriteDescriptorSet writes[2]{};
    writes[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[0].dstSet = ds;
    writes[0].dstBinding = 0;
    writes[0].descriptorCount = 1;
    writes[0].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    writes[0].pBufferInfo = &buf_info;
    writes[1].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[1].dstSet = ds;
    writes[1].dstBinding = 1;
    writes[1].descriptorCount = 1;
    writes[1].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    writes[1].pImageInfo = &img_info;
    vk.fn.update_ds(vk.device, 2, writes, 0, nullptr);
}

void refresh_all_descriptors()
{
    if (vk.white.descriptor && vk.white.view) write_descriptor(vk.white.descriptor, vk.white.view);
    for (auto &pair : vk.textures) {
        if (pair.second.descriptor && pair.second.view)
            write_descriptor(pair.second.descriptor, pair.second.view);
    }
    for (auto &layer : vk.layers) {
        if (layer.descriptor && layer.view) write_descriptor(layer.descriptor, layer.view);
    }
}

bool ensure_instance_buffer(size_t needed)
{
    if (needed < 256) needed = 256;
    if (vk.instance_buf && vk.instance_capacity >= needed) return true;
    vk.fn.device_wait_idle(vk.device);
    if (vk.instance_mapped) {
        vk.fn.unmap_mem(vk.device, vk.instance_mem);
        vk.instance_mapped = nullptr;
    }
    if (vk.instance_buf) vk.fn.destroy_buffer(vk.device, vk.instance_buf, nullptr);
    if (vk.instance_mem) vk.fn.free_mem(vk.device, vk.instance_mem, nullptr);
    vk.instance_buf = VK_NULL_HANDLE;
    vk.instance_mem = VK_NULL_HANDLE;
    size_t cap = std::max<size_t>(256, vk.instance_capacity * 2);
    while (cap < needed) cap *= 2;
    if (!create_buffer(cap * sizeof(ag_gpu_quad), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                       VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                       vk.instance_buf, vk.instance_mem))
        return false;
    if (vk.fn.map_mem(vk.device, vk.instance_mem, 0, VK_WHOLE_SIZE, 0, &vk.instance_mapped) != VK_SUCCESS)
        return false;
    vk.instance_capacity = cap;
    refresh_all_descriptors();
    return true;
}

bool upload_texture(int32_t width, int32_t height, const uint8_t *bgra, VkTexture &out)
{
    const VkDeviceSize byte_size = static_cast<VkDeviceSize>(width) * height * 4;
    VkBuffer staging = VK_NULL_HANDLE;
    VkDeviceMemory staging_mem = VK_NULL_HANDLE;
    if (!create_buffer(byte_size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                       VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                       staging, staging_mem))
        return false;
    void *ptr = nullptr;
    if (vk.fn.map_mem(vk.device, staging_mem, 0, byte_size, 0, &ptr) != VK_SUCCESS) {
        vk.fn.destroy_buffer(vk.device, staging, nullptr);
        vk.fn.free_mem(vk.device, staging_mem, nullptr);
        return false;
    }
    std::memcpy(ptr, bgra, static_cast<size_t>(byte_size));
    vk.fn.unmap_mem(vk.device, staging_mem);

    VkImageCreateInfo img_info{};
    img_info.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    img_info.imageType = VK_IMAGE_TYPE_2D;
    img_info.format = VK_FORMAT_B8G8R8A8_UNORM;
    img_info.extent = { static_cast<uint32_t>(width), static_cast<uint32_t>(height), 1 };
    img_info.mipLevels = 1;
    img_info.arrayLayers = 1;
    img_info.samples = VK_SAMPLE_COUNT_1_BIT;
    img_info.tiling = VK_IMAGE_TILING_OPTIMAL;
    img_info.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    img_info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (vk.fn.create_image(vk.device, &img_info, nullptr, &out.image) != VK_SUCCESS) {
        vk.fn.destroy_buffer(vk.device, staging, nullptr);
        vk.fn.free_mem(vk.device, staging_mem, nullptr);
        return false;
    }
    VkMemoryRequirements req{};
    vk.fn.get_img_reqs(vk.device, out.image, &req);
    uint32_t mem_type = find_memory_type(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    VkMemoryAllocateInfo alloc{ VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, req.size, mem_type };
    if (mem_type == UINT32_MAX || vk.fn.alloc_mem(vk.device, &alloc, nullptr, &out.memory) != VK_SUCCESS ||
        vk.fn.bind_img_mem(vk.device, out.image, out.memory, 0) != VK_SUCCESS) {
        vk.fn.destroy_image(vk.device, out.image, nullptr);
        if (out.memory) vk.fn.free_mem(vk.device, out.memory, nullptr);
        vk.fn.destroy_buffer(vk.device, staging, nullptr);
        vk.fn.free_mem(vk.device, staging_mem, nullptr);
        out = {};
        return false;
    }

    vk.fn.reset_cmd(vk.cmd, 0);
    VkCommandBufferBeginInfo begin{ VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, nullptr,
                                    VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, nullptr };
    vk.fn.begin_cmd(vk.cmd, &begin);

    VkImageMemoryBarrier to_dst{};
    to_dst.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    to_dst.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    to_dst.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    to_dst.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    to_dst.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    to_dst.image = out.image;
    to_dst.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
    to_dst.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    vk.fn.cmd_barrier(vk.cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                      0, 0, nullptr, 0, nullptr, 1, &to_dst);

    VkBufferImageCopy region{};
    region.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
    region.imageExtent = { static_cast<uint32_t>(width), static_cast<uint32_t>(height), 1 };
    vk.fn.cmd_copy_buf_img(vk.cmd, staging, out.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);

    VkImageMemoryBarrier to_read = to_dst;
    to_read.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    to_read.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    to_read.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    to_read.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    vk.fn.cmd_barrier(vk.cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                      0, 0, nullptr, 0, nullptr, 1, &to_read);

    vk.fn.end_cmd(vk.cmd);
    VkSubmitInfo submit{};
    submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &vk.cmd;
    vk.fn.queue_submit(vk.queue, 1, &submit, VK_NULL_HANDLE);
    vk.fn.queue_wait_idle(vk.queue);

    vk.fn.destroy_buffer(vk.device, staging, nullptr);
    vk.fn.free_mem(vk.device, staging_mem, nullptr);

    VkImageViewCreateInfo view_info{};
    view_info.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    view_info.image = out.image;
    view_info.viewType = VK_IMAGE_VIEW_TYPE_2D;
    view_info.format = VK_FORMAT_B8G8R8A8_UNORM;
    view_info.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
    if (vk.fn.create_img_view(vk.device, &view_info, nullptr, &out.view) != VK_SUCCESS) return false;

    VkDescriptorSetAllocateInfo ds_alloc{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, nullptr,
                                          vk.ds_pool, 1, &vk.ds_layout };
    if (vk.fn.alloc_ds(vk.device, &ds_alloc, &out.descriptor) != VK_SUCCESS) return false;
    write_descriptor(out.descriptor, out.view);
    out.bytes = static_cast<size_t>(byte_size);
    return true;
}

void destroy_texture(VkTexture &tex)
{
    if (tex.descriptor) vk.fn.free_ds(vk.device, vk.ds_pool, 1, &tex.descriptor);
    if (tex.view) vk.fn.destroy_img_view(vk.device, tex.view, nullptr);
    if (tex.image) vk.fn.destroy_image(vk.device, tex.image, nullptr);
    if (tex.memory) vk.fn.free_mem(vk.device, tex.memory, nullptr);
    tex = {};
}

void destroy_target(VkTargetImage &t)
{
    if (t.descriptor) vk.fn.free_ds(vk.device, vk.ds_pool, 1, &t.descriptor);
    if (t.framebuffer) vk.fn.destroy_fb(vk.device, t.framebuffer, nullptr);
    if (t.view) vk.fn.destroy_img_view(vk.device, t.view, nullptr);
    if (t.image) vk.fn.destroy_image(vk.device, t.image, nullptr);
    if (t.memory) vk.fn.free_mem(vk.device, t.memory, nullptr);
    t = {};
}

bool ensure_target_image(VkTargetImage &t, int32_t width, int32_t height, bool sampled)
{
    if (t.image && t.width == width && t.height == height) return true;
    vk.fn.device_wait_idle(vk.device);
    destroy_target(t);
    VkImageCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    info.imageType = VK_IMAGE_TYPE_2D;
    info.format = VK_FORMAT_B8G8R8A8_UNORM;
    info.extent = { static_cast<uint32_t>(width), static_cast<uint32_t>(height), 1 };
    info.mipLevels = 1;
    info.arrayLayers = 1;
    info.samples = VK_SAMPLE_COUNT_1_BIT;
    info.tiling = VK_IMAGE_TILING_OPTIMAL;
    info.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                 (sampled ? VK_IMAGE_USAGE_SAMPLED_BIT : 0);
    if (vk.fn.create_image(vk.device, &info, nullptr, &t.image) != VK_SUCCESS) return false;
    VkMemoryRequirements req{};
    vk.fn.get_img_reqs(vk.device, t.image, &req);
    uint32_t mem_type = find_memory_type(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    VkMemoryAllocateInfo alloc{ VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, req.size, mem_type };
    if (mem_type == UINT32_MAX || vk.fn.alloc_mem(vk.device, &alloc, nullptr, &t.memory) != VK_SUCCESS ||
        vk.fn.bind_img_mem(vk.device, t.image, t.memory, 0) != VK_SUCCESS) {
        destroy_target(t);
        return false;
    }
    VkImageViewCreateInfo view_info{ VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, nullptr, 0, t.image,
        VK_IMAGE_VIEW_TYPE_2D, VK_FORMAT_B8G8R8A8_UNORM, {}, { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
    if (vk.fn.create_img_view(vk.device, &view_info, nullptr, &t.view) != VK_SUCCESS) {
        destroy_target(t);
        return false;
    }
    VkFramebufferCreateInfo fb_info{ VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, nullptr, 0,
        vk.rp_offscreen, 1, &t.view, static_cast<uint32_t>(width), static_cast<uint32_t>(height), 1 };
    if (vk.fn.create_fb(vk.device, &fb_info, nullptr, &t.framebuffer) != VK_SUCCESS) {
        destroy_target(t);
        return false;
    }
    if (sampled) {
        VkDescriptorSetAllocateInfo ds_alloc{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, nullptr,
                                              vk.ds_pool, 1, &vk.ds_layout };
        if (vk.fn.alloc_ds(vk.device, &ds_alloc, &t.descriptor) != VK_SUCCESS) {
            destroy_target(t);
            return false;
        }
        write_descriptor(t.descriptor, t.view);
    }
    t.width = width;
    t.height = height;
    return true;
}

void destroy_swapchain_only(VkWindowSurface &w)
{
    for (VkFramebuffer fb : w.framebuffers) vk.fn.destroy_fb(vk.device, fb, nullptr);
    for (VkImageView v : w.views) vk.fn.destroy_img_view(vk.device, v, nullptr);
    w.framebuffers.clear();
    w.views.clear();
    w.images.clear();
    if (w.swapchain) {
        vk.fn.destroy_swapchain(vk.device, w.swapchain, nullptr);
        w.swapchain = VK_NULL_HANDLE;
    }
    if (w.retired_swapchain) {
        vk.fn.destroy_swapchain(vk.device, w.retired_swapchain, nullptr);
        w.retired_swapchain = VK_NULL_HANDLE;
    }
    w.width = w.height = 0;
}

bool create_render_pass(VkImageLayout final_layout, VkRenderPass &out)
{
    VkAttachmentDescription att{};
    att.format = VK_FORMAT_B8G8R8A8_UNORM;
    att.samples = VK_SAMPLE_COUNT_1_BIT;
    att.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    att.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    att.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    att.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    att.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    att.finalLayout = final_layout;

    VkAttachmentReference color_ref{ 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
    VkSubpassDescription sub{};
    sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    sub.colorAttachmentCount = 1;
    sub.pColorAttachments = &color_ref;

    VkSubpassDependency dep{};
    dep.srcSubpass = VK_SUBPASS_EXTERNAL;
    dep.dstSubpass = 0;
    dep.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    dep.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    dep.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;

    VkRenderPassCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
    info.attachmentCount = 1;
    info.pAttachments = &att;
    info.subpassCount = 1;
    info.pSubpasses = &sub;
    info.dependencyCount = 1;
    info.pDependencies = &dep;
    return vk.fn.create_render_pass(vk.device, &info, nullptr, &out) == VK_SUCCESS;
}

bool vulkan_initialize(void)
{
    if (vk.attempted) return vk.ready;
    vk.attempted = true;

    vk.fn.lib = dlopen("libvulkan.so.1", RTLD_NOW | RTLD_LOCAL);
    if (!vk.fn.lib) return false;
    vk.fn.get_instance_proc = reinterpret_cast<PFN_vkGetInstanceProcAddr>(dlsym(vk.fn.lib, "vkGetInstanceProcAddr"));
    if (!vk.fn.get_instance_proc) return false;

    vk.fn.enum_instance_version = reinterpret_cast<PFN_vkEnumerateInstanceVersion>(
        vk.fn.get_instance_proc(VK_NULL_HANDLE, "vkEnumerateInstanceVersion"));
    vk.fn.enum_instance_ext = reinterpret_cast<PFN_vkEnumerateInstanceExtensionProperties>(
        vk.fn.get_instance_proc(VK_NULL_HANDLE, "vkEnumerateInstanceExtensionProperties"));
    vk.fn.create_instance = reinterpret_cast<PFN_vkCreateInstance>(
        vk.fn.get_instance_proc(VK_NULL_HANDLE, "vkCreateInstance"));
    if (!vk.fn.enum_instance_version || !vk.fn.enum_instance_ext || !vk.fn.create_instance) return false;

    uint32_t api_ver = 0;
    if (vk.fn.enum_instance_version(&api_ver) != VK_SUCCESS || api_ver < VK_API_VERSION_1_1) return false;

    uint32_t ext_count = 0;
    vk.fn.enum_instance_ext(nullptr, &ext_count, nullptr);
    std::vector<VkExtensionProperties> available_ext(ext_count);
    vk.fn.enum_instance_ext(nullptr, &ext_count, available_ext.data());

    std::vector<const char *> enabled_ext;
    bool has_surface = false;
    for (const auto &ext : available_ext) {
        if (std::strcmp(ext.extensionName, VK_KHR_SURFACE_EXTENSION_NAME) == 0) has_surface = true;
        if (std::strcmp(ext.extensionName, VK_KHR_WAYLAND_SURFACE_EXTENSION_NAME) == 0) vk.has_wayland = true;
        if (std::strcmp(ext.extensionName, VK_KHR_XLIB_SURFACE_EXTENSION_NAME) == 0) vk.has_xlib = true;
    }
    if (!has_surface) return false;
    enabled_ext.push_back(VK_KHR_SURFACE_EXTENSION_NAME);
    if (vk.has_wayland) enabled_ext.push_back(VK_KHR_WAYLAND_SURFACE_EXTENSION_NAME);
    if (vk.has_xlib) enabled_ext.push_back(VK_KHR_XLIB_SURFACE_EXTENSION_NAME);

    VkApplicationInfo app{ VK_STRUCTURE_TYPE_APPLICATION_INFO, nullptr, "avocet-gui", 1, "avocet-gui", 1, VK_API_VERSION_1_1 };
    VkInstanceCreateInfo inst_info{};
    inst_info.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    inst_info.pApplicationInfo = &app;
    inst_info.enabledExtensionCount = static_cast<uint32_t>(enabled_ext.size());
    inst_info.ppEnabledExtensionNames = enabled_ext.data();
    if (vk.fn.create_instance(&inst_info, nullptr, &vk.instance) != VK_SUCCESS) return false;

    if (!load_inst(vk.fn.destroy_instance, "vkDestroyInstance") ||
        !load_inst(vk.fn.enum_phys, "vkEnumeratePhysicalDevices") ||
        !load_inst(vk.fn.get_phys_props, "vkGetPhysicalDeviceProperties") ||
        !load_inst(vk.fn.get_mem_props, "vkGetPhysicalDeviceMemoryProperties") ||
        !load_inst(vk.fn.get_queue_props, "vkGetPhysicalDeviceQueueFamilyProperties") ||
        !load_inst(vk.fn.create_device, "vkCreateDevice") ||
        !load_inst(vk.fn.get_device_proc, "vkGetDeviceProcAddr") ||
        !load_inst(vk.fn.destroy_surface, "vkDestroySurfaceKHR") ||
        !load_inst(vk.fn.get_surf_support, "vkGetPhysicalDeviceSurfaceSupportKHR") ||
        !load_inst(vk.fn.get_surf_caps, "vkGetPhysicalDeviceSurfaceCapabilitiesKHR") ||
        !load_inst(vk.fn.get_surf_formats, "vkGetPhysicalDeviceSurfaceFormatsKHR"))
        return false;
    if (vk.has_wayland) load_inst(vk.fn.create_wayland_surface, "vkCreateWaylandSurfaceKHR");
    if (vk.has_xlib) load_inst(vk.fn.create_xlib_surface, "vkCreateXlibSurfaceKHR");

    uint32_t phys_count = 0;
    vk.fn.enum_phys(vk.instance, &phys_count, nullptr);
    if (phys_count == 0) return false;
    std::vector<VkPhysicalDevice> devices(phys_count);
    vk.fn.enum_phys(vk.instance, &phys_count, devices.data());

    int best_score = -1;
    for (VkPhysicalDevice dev : devices) {
        VkPhysicalDeviceProperties props{};
        vk.fn.get_phys_props(dev, &props);
        if (props.apiVersion < VK_API_VERSION_1_1) continue;
        uint32_t qcount = 0;
        vk.fn.get_queue_props(dev, &qcount, nullptr);
        std::vector<VkQueueFamilyProperties> qprops(qcount);
        vk.fn.get_queue_props(dev, &qcount, qprops.data());
        for (uint32_t q = 0; q < qcount; ++q) {
            if (!(qprops[q].queueFlags & VK_QUEUE_GRAPHICS_BIT)) continue;
            int score = props.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU ? 100 :
                        props.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU ? 50 : 10;
            if (score > best_score) {
                best_score = score;
                vk.phys = dev;
                vk.queue_family = q;
            }
            break;
        }
    }
    if (!vk.phys) return false;
    vk.fn.get_mem_props(vk.phys, &vk.mem_props);

    const float prio = 1.0f;
    VkDeviceQueueCreateInfo qinfo{ VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, nullptr, 0, vk.queue_family, 1, &prio };
    const char *dev_ext = VK_KHR_SWAPCHAIN_EXTENSION_NAME;
    VkDeviceCreateInfo dev_info{};
    dev_info.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
    dev_info.queueCreateInfoCount = 1;
    dev_info.pQueueCreateInfos = &qinfo;
    dev_info.enabledExtensionCount = 1;
    dev_info.ppEnabledExtensionNames = &dev_ext;
    if (vk.fn.create_device(vk.phys, &dev_info, nullptr, &vk.device) != VK_SUCCESS) return false;

    if (!load_dev(vk.fn.destroy_device, "vkDestroyDevice") ||
        !load_dev(vk.fn.get_device_queue, "vkGetDeviceQueue") ||
        !load_dev(vk.fn.device_wait_idle, "vkDeviceWaitIdle") ||
        !load_dev(vk.fn.create_cmd_pool, "vkCreateCommandPool") ||
        !load_dev(vk.fn.destroy_cmd_pool, "vkDestroyCommandPool") ||
        !load_dev(vk.fn.alloc_cmd, "vkAllocateCommandBuffers") ||
        !load_dev(vk.fn.reset_cmd, "vkResetCommandBuffer") ||
        !load_dev(vk.fn.begin_cmd, "vkBeginCommandBuffer") ||
        !load_dev(vk.fn.end_cmd, "vkEndCommandBuffer") ||
        !load_dev(vk.fn.queue_submit, "vkQueueSubmit") ||
        !load_dev(vk.fn.queue_wait_idle, "vkQueueWaitIdle") ||
        !load_dev(vk.fn.create_fence, "vkCreateFence") ||
        !load_dev(vk.fn.destroy_fence, "vkDestroyFence") ||
        !load_dev(vk.fn.wait_fences, "vkWaitForFences") ||
        !load_dev(vk.fn.reset_fences, "vkResetFences") ||
        !load_dev(vk.fn.create_sem, "vkCreateSemaphore") ||
        !load_dev(vk.fn.destroy_sem, "vkDestroySemaphore") ||
        !load_dev(vk.fn.create_shader, "vkCreateShaderModule") ||
        !load_dev(vk.fn.destroy_shader, "vkDestroyShaderModule") ||
        !load_dev(vk.fn.create_ds_layout, "vkCreateDescriptorSetLayout") ||
        !load_dev(vk.fn.destroy_ds_layout, "vkDestroyDescriptorSetLayout") ||
        !load_dev(vk.fn.create_ds_pool, "vkCreateDescriptorPool") ||
        !load_dev(vk.fn.destroy_ds_pool, "vkDestroyDescriptorPool") ||
        !load_dev(vk.fn.alloc_ds, "vkAllocateDescriptorSets") ||
        !load_dev(vk.fn.free_ds, "vkFreeDescriptorSets") ||
        !load_dev(vk.fn.update_ds, "vkUpdateDescriptorSets") ||
        !load_dev(vk.fn.create_pipe_layout, "vkCreatePipelineLayout") ||
        !load_dev(vk.fn.destroy_pipe_layout, "vkDestroyPipelineLayout") ||
        !load_dev(vk.fn.create_render_pass, "vkCreateRenderPass") ||
        !load_dev(vk.fn.destroy_render_pass, "vkDestroyRenderPass") ||
        !load_dev(vk.fn.create_pipelines, "vkCreateGraphicsPipelines") ||
        !load_dev(vk.fn.destroy_pipeline, "vkDestroyPipeline") ||
        !load_dev(vk.fn.create_buffer, "vkCreateBuffer") ||
        !load_dev(vk.fn.destroy_buffer, "vkDestroyBuffer") ||
        !load_dev(vk.fn.get_buf_reqs, "vkGetBufferMemoryRequirements") ||
        !load_dev(vk.fn.alloc_mem, "vkAllocateMemory") ||
        !load_dev(vk.fn.free_mem, "vkFreeMemory") ||
        !load_dev(vk.fn.bind_buf_mem, "vkBindBufferMemory") ||
        !load_dev(vk.fn.map_mem, "vkMapMemory") ||
        !load_dev(vk.fn.unmap_mem, "vkUnmapMemory") ||
        !load_dev(vk.fn.create_image, "vkCreateImage") ||
        !load_dev(vk.fn.destroy_image, "vkDestroyImage") ||
        !load_dev(vk.fn.get_img_reqs, "vkGetImageMemoryRequirements") ||
        !load_dev(vk.fn.bind_img_mem, "vkBindImageMemory") ||
        !load_dev(vk.fn.create_img_view, "vkCreateImageView") ||
        !load_dev(vk.fn.destroy_img_view, "vkDestroyImageView") ||
        !load_dev(vk.fn.create_sampler, "vkCreateSampler") ||
        !load_dev(vk.fn.destroy_sampler, "vkDestroySampler") ||
        !load_dev(vk.fn.create_fb, "vkCreateFramebuffer") ||
        !load_dev(vk.fn.destroy_fb, "vkDestroyFramebuffer") ||
        !load_dev(vk.fn.cmd_barrier, "vkCmdPipelineBarrier") ||
        !load_dev(vk.fn.cmd_copy_buf_img, "vkCmdCopyBufferToImage") ||
        !load_dev(vk.fn.cmd_copy_img_buf, "vkCmdCopyImageToBuffer") ||
        !load_dev(vk.fn.cmd_begin_rp, "vkCmdBeginRenderPass") ||
        !load_dev(vk.fn.cmd_end_rp, "vkCmdEndRenderPass") ||
        !load_dev(vk.fn.cmd_bind_pipe, "vkCmdBindPipeline") ||
        !load_dev(vk.fn.cmd_bind_ds, "vkCmdBindDescriptorSets") ||
        !load_dev(vk.fn.cmd_push_const, "vkCmdPushConstants") ||
        !load_dev(vk.fn.cmd_set_vp, "vkCmdSetViewport") ||
        !load_dev(vk.fn.cmd_set_scissor, "vkCmdSetScissor") ||
        !load_dev(vk.fn.cmd_draw, "vkCmdDraw") ||
        !load_dev(vk.fn.create_swapchain, "vkCreateSwapchainKHR") ||
        !load_dev(vk.fn.destroy_swapchain, "vkDestroySwapchainKHR") ||
        !load_dev(vk.fn.get_swapchain_imgs, "vkGetSwapchainImagesKHR") ||
        !load_dev(vk.fn.acquire_next, "vkAcquireNextImageKHR") ||
        !load_dev(vk.fn.queue_present, "vkQueuePresentKHR"))
        return false;

    vk.fn.get_device_queue(vk.device, vk.queue_family, 0, &vk.queue);

    VkCommandPoolCreateInfo pool_info{ VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, nullptr,
        VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, vk.queue_family };
    if (vk.fn.create_cmd_pool(vk.device, &pool_info, nullptr, &vk.cmd_pool) != VK_SUCCESS) return false;
    VkCommandBufferAllocateInfo cb_info{ VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, nullptr,
        vk.cmd_pool, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1 };
    if (vk.fn.alloc_cmd(vk.device, &cb_info, &vk.cmd) != VK_SUCCESS) return false;

    VkFenceCreateInfo fence_info{ VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, nullptr, 0 };
    VkSemaphoreCreateInfo sem_info{ VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, nullptr, 0 };
    if (vk.fn.create_fence(vk.device, &fence_info, nullptr, &vk.fence) != VK_SUCCESS ||
        vk.fn.create_sem(vk.device, &sem_info, nullptr, &vk.acquire_sem) != VK_SUCCESS ||
        vk.fn.create_sem(vk.device, &sem_info, nullptr, &vk.render_sem) != VK_SUCCESS)
        return false;

    VkDescriptorSetLayoutBinding bindings[2]{};
    bindings[0] = { 0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT, nullptr };
    bindings[1] = { 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr };
    VkDescriptorSetLayoutCreateInfo dsl_info{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, nullptr, 0, 2, bindings };
    if (vk.fn.create_ds_layout(vk.device, &dsl_info, nullptr, &vk.ds_layout) != VK_SUCCESS) return false;

    VkDescriptorPoolSize pool_sizes[2] = {
        { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, kMaxVkCacheEntries + 64 },
        { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kMaxVkCacheEntries + 64 }
    };
    VkDescriptorPoolCreateInfo dp_info{ VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, nullptr,
        VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT, kMaxVkCacheEntries + 64, 2, pool_sizes };
    if (vk.fn.create_ds_pool(vk.device, &dp_info, nullptr, &vk.ds_pool) != VK_SUCCESS) return false;

    VkPushConstantRange pc_range{ VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(ViewportPC) };
    VkPipelineLayoutCreateInfo pl_info{ VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, nullptr, 0,
        1, &vk.ds_layout, 1, &pc_range };
    if (vk.fn.create_pipe_layout(vk.device, &pl_info, nullptr, &vk.pipe_layout) != VK_SUCCESS) return false;

    if (!create_render_pass(VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, vk.rp_present) ||
        !create_render_pass(VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, vk.rp_offscreen))
        return false;

    VkShaderModule vs_mod = VK_NULL_HANDLE, fs_mod = VK_NULL_HANDLE;
    VkShaderModuleCreateInfo vs_ci{ VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, nullptr, 0,
        sizeof(ag_vulkan_quad_vs_spv), ag_vulkan_quad_vs_spv };
    VkShaderModuleCreateInfo fs_ci{ VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, nullptr, 0,
        sizeof(ag_vulkan_quad_ps_spv), ag_vulkan_quad_ps_spv };
    if (vk.fn.create_shader(vk.device, &vs_ci, nullptr, &vs_mod) != VK_SUCCESS ||
        vk.fn.create_shader(vk.device, &fs_ci, nullptr, &fs_mod) != VK_SUCCESS) {
        if (vs_mod) vk.fn.destroy_shader(vk.device, vs_mod, nullptr);
        if (fs_mod) vk.fn.destroy_shader(vk.device, fs_mod, nullptr);
        return false;
    }

    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0] = { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT, vs_mod, "main", nullptr };
    stages[1] = { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT, fs_mod, "main", nullptr };
    VkPipelineVertexInputStateCreateInfo vi{ VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO, nullptr, 0, 0, nullptr, 0, nullptr };
    VkPipelineInputAssemblyStateCreateInfo ia{ VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, nullptr, 0, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP, VK_FALSE };
    VkPipelineViewportStateCreateInfo vp_st{ VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, nullptr, 0, 1, nullptr, 1, nullptr };
    VkPipelineRasterizationStateCreateInfo rs{ VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, nullptr, 0,
        VK_FALSE, VK_FALSE, VK_POLYGON_MODE_FILL, VK_CULL_MODE_NONE, VK_FRONT_FACE_CLOCKWISE, VK_FALSE, 0, 0, 0, 1.0f };
    VkPipelineMultisampleStateCreateInfo ms{ VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, nullptr, 0,
        VK_SAMPLE_COUNT_1_BIT, VK_FALSE, 0, nullptr, VK_FALSE, VK_FALSE };
    VkPipelineColorBlendAttachmentState cba{};
    cba.blendEnable = VK_TRUE;
    cba.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
    cba.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    cba.colorBlendOp = VK_BLEND_OP_ADD;
    cba.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    cba.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    cba.alphaBlendOp = VK_BLEND_OP_ADD;
    cba.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    VkPipelineColorBlendStateCreateInfo cb{ VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, nullptr, 0,
        VK_FALSE, VK_LOGIC_OP_COPY, 1, &cba, {0, 0, 0, 0} };
    const VkDynamicState dyn_states[2] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
    VkPipelineDynamicStateCreateInfo dyn{ VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, nullptr, 0, 2, dyn_states };

    VkGraphicsPipelineCreateInfo gp{};
    gp.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    gp.stageCount = 2;
    gp.pStages = stages;
    gp.pVertexInputState = &vi;
    gp.pInputAssemblyState = &ia;
    gp.pViewportState = &vp_st;
    gp.pRasterizationState = &rs;
    gp.pMultisampleState = &ms;
    gp.pColorBlendState = &cb;
    gp.pDynamicState = &dyn;
    gp.layout = vk.pipe_layout;
    gp.renderPass = vk.rp_present;
    const bool pipe_ok = vk.fn.create_pipelines(vk.device, VK_NULL_HANDLE, 1, &gp, nullptr, &vk.pipeline) == VK_SUCCESS;
    vk.fn.destroy_shader(vk.device, vs_mod, nullptr);
    vk.fn.destroy_shader(vk.device, fs_mod, nullptr);
    if (!pipe_ok) return false;

    VkSamplerCreateInfo samp{ VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, nullptr, 0,
        VK_FILTER_LINEAR, VK_FILTER_LINEAR, VK_SAMPLER_MIPMAP_MODE_NEAREST,
        VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        0, VK_FALSE, 1, VK_FALSE, VK_COMPARE_OP_ALWAYS, 0, 0, VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK, VK_FALSE };
    if (vk.fn.create_sampler(vk.device, &samp, nullptr, &vk.sampler) != VK_SUCCESS) return false;

    if (!ensure_instance_buffer(256)) return false;
    const uint8_t white_bgra[4] = { 255, 255, 255, 255 };
    if (!upload_texture(1, 1, white_bgra, vk.white)) return false;

    vk.ready = true;
    return true;
}

void evict_vk_textures()
{
    while (vk.texture_bytes > kMaxVkCacheBytes || vk.textures.size() > kMaxVkCacheEntries) {
        auto oldest = vk.textures.end();
        for (auto it = vk.textures.begin(); it != vk.textures.end(); ++it) {
            if (it->second.last_used == vk.frame_tick) continue;
            if (oldest == vk.textures.end() || it->second.last_used < oldest->second.last_used)
                oldest = it;
        }
        if (oldest == vk.textures.end()) break;
        vk.texture_bytes -= oldest->second.bytes;
        destroy_texture(oldest->second);
        vk.textures.erase(oldest);
    }
}

bool upload_frame_textures(const ag_gpu_frame *frame)
{
    for (size_t i = 0; i < frame->upload_count; ++i) {
        const ag_gpu_texture_upload &up = frame->uploads[i];
        if (!up.bgra || up.width <= 0 || up.height <= 0) continue;
        auto existing = vk.textures.find(up.key);
        if (existing != vk.textures.end()) {
            existing->second.last_used = vk.frame_tick;
            continue;
        }
        VkTexture tex;
        if (!upload_texture(up.width, up.height, up.bgra, tex)) return false;
        tex.last_used = vk.frame_tick;
        vk.texture_bytes += tex.bytes;
        vk.textures.emplace(up.key, tex);
    }
    evict_vk_textures();
    return true;
}

int32_t prepare_frame_resources(const ag_gpu_frame *frame)
{
    ++vk.frame_tick;
    if (!upload_frame_textures(frame)) return AG_RENDER;
    if (frame->quad_count > 0) {
        if (!ensure_instance_buffer(frame->quad_count)) return AG_RENDER;
        std::memcpy(vk.instance_mapped, frame->quads, frame->quad_count * sizeof(ag_gpu_quad));
    }
    return 0;
}

int32_t record_and_submit(const ag_gpu_frame *frame, VkRenderPass rp, VkFramebuffer fb,
                          int32_t fb_width, int32_t fb_height,
                          VkSemaphore wait_sem, VkSemaphore signal_sem)
{
    vk.fn.reset_cmd(vk.cmd, 0);
    VkCommandBufferBeginInfo begin{ VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, nullptr,
                                    VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, nullptr };
    vk.fn.begin_cmd(vk.cmd, &begin);

    VkClearValue clear{};
    clear.color = {{ 0.0f, 0.0f, 0.0f, 1.0f }};
    if (rp == vk.rp_present && frame->op_count > 0 && frame->quad_count > 0) {
        for (size_t i = 0; i < frame->op_count; ++i) {
            const ag_gpu_op &op = frame->ops[i];
            if (op.kind != AG_GPU_OP_DRAW_QUADS || op.quad_count == 0) continue;
            if (op.texture_key == 0 && op.first_quad < frame->quad_count) {
                const ag_gpu_quad &q = frame->quads[op.first_quad];
                if (q.xform1[3] == AG_GPU_MODE_SOLID && q.color[3] >= 0.999f &&
                    q.rect[0] <= 0.5f && q.rect[1] <= 0.5f &&
                    q.rect[2] * frame->scale >= static_cast<float>(frame->pixel_width) - 1.5f &&
                    q.rect[3] * frame->scale >= static_cast<float>(frame->pixel_height) - 1.5f) {
                    clear.color = {{ q.color[0], q.color[1], q.color[2], 1.0f }};
                }
            }
            break;
        }
    }
    VkRenderPassBeginInfo rp_begin{ VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, nullptr, rp, fb,
        { { 0, 0 }, { static_cast<uint32_t>(fb_width), static_cast<uint32_t>(fb_height) } },
        1, &clear };
    vk.fn.cmd_begin_rp(vk.cmd, &rp_begin, VK_SUBPASS_CONTENTS_INLINE);
    vk.fn.cmd_bind_pipe(vk.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, vk.pipeline);

    VkViewport vp{ 0.0f, 0.0f, static_cast<float>(fb_width), static_cast<float>(fb_height), 0.0f, 1.0f };
    vk.fn.cmd_set_vp(vk.cmd, 0, 1, &vp);
    ViewportPC pc{ static_cast<float>(fb_width), static_cast<float>(fb_height), frame->scale, 0.0f };
    vk.fn.cmd_push_const(vk.cmd, vk.pipe_layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                         0, sizeof(pc), &pc);

    VkRect2D scissor{ { 0, 0 }, { static_cast<uint32_t>(fb_width), static_cast<uint32_t>(fb_height) } };
    vk.fn.cmd_set_scissor(vk.cmd, 0, 1, &scissor);

    for (size_t i = 0; i < frame->op_count; ++i) {
        const ag_gpu_op &op = frame->ops[i];
        if (op.kind == AG_GPU_OP_SET_SCISSOR) {
            int32_t x = std::clamp(op.scissor[0], 0, fb_width);
            int32_t y = std::clamp(op.scissor[1], 0, fb_height);
            int32_t r = std::clamp(op.scissor[0] + op.scissor[2], x, fb_width);
            int32_t b = std::clamp(op.scissor[1] + op.scissor[3], y, fb_height);
            scissor = { { x, y }, { static_cast<uint32_t>(r - x), static_cast<uint32_t>(b - y) } };
            vk.fn.cmd_set_scissor(vk.cmd, 0, 1, &scissor);
        } else if (op.kind == AG_GPU_OP_DRAW_QUADS && op.quad_count > 0) {
            VkDescriptorSet ds = vk.white.descriptor;
            if (op.texture_key != 0) {
                auto it = vk.textures.find(op.texture_key);
                if (it != vk.textures.end()) {
                    it->second.last_used = vk.frame_tick;
                    ds = it->second.descriptor;
                }
            }
            vk.fn.cmd_bind_ds(vk.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, vk.pipe_layout, 0, 1, &ds, 0, nullptr);
            vk.fn.cmd_draw(vk.cmd, 4, op.quad_count, 0, op.first_quad);
        }
    }

    vk.fn.cmd_end_rp(vk.cmd);
    vk.fn.end_cmd(vk.cmd);

    VkPipelineStageFlags wait_stage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    VkSubmitInfo submit{};
    submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submit.waitSemaphoreCount = wait_sem ? 1u : 0u;
    submit.pWaitSemaphores = wait_sem ? &wait_sem : nullptr;
    submit.pWaitDstStageMask = wait_sem ? &wait_stage : nullptr;
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &vk.cmd;
    submit.signalSemaphoreCount = signal_sem ? 1u : 0u;
    submit.pSignalSemaphores = signal_sem ? &signal_sem : nullptr;

    vk.fn.reset_fences(vk.device, 1, &vk.fence);
    if (vk.fn.queue_submit(vk.queue, 1, &submit, vk.fence) != VK_SUCCESS) return AG_RENDER;
    vk.fn.wait_fences(vk.device, 1, &vk.fence, VK_TRUE, UINT64_MAX);
    return 0;
}

bool ensure_window_surface(const ag_gpu_frame *frame, VkWindowSurface &w)
{
    if (!w.surface || w.handle != frame->native_handle || w.display != frame->native_display) {
        vk.fn.device_wait_idle(vk.device);
        destroy_swapchain_only(w);
        if (w.surface) {
            vk.fn.destroy_surface(vk.instance, w.surface, nullptr);
            w.surface = VK_NULL_HANDLE;
        }
        if (frame->surface_kind == AG_SURFACE_WAYLAND && vk.fn.create_wayland_surface) {
            VkWaylandSurfaceCreateInfoKHR ci{ VK_STRUCTURE_TYPE_WAYLAND_SURFACE_CREATE_INFO_KHR, nullptr, 0,
                static_cast<struct wl_display *>(frame->native_display),
                reinterpret_cast<struct wl_surface *>(frame->native_handle) };
            if (vk.fn.create_wayland_surface(vk.instance, &ci, nullptr, &w.surface) != VK_SUCCESS) return false;
        } else if (frame->surface_kind == AG_SURFACE_X11 && vk.fn.create_xlib_surface) {
            VkXlibSurfaceCreateInfoKHR ci{ VK_STRUCTURE_TYPE_XLIB_SURFACE_CREATE_INFO_KHR, nullptr, 0,
                static_cast<Display *>(frame->native_display),
                static_cast<Window>(frame->native_handle) };
            if (vk.fn.create_xlib_surface(vk.instance, &ci, nullptr, &w.surface) != VK_SUCCESS) return false;
        } else {
            return false;
        }
        VkBool32 supported = VK_FALSE;
        if (vk.fn.get_surf_support(vk.phys, vk.queue_family, w.surface, &supported) != VK_SUCCESS || !supported)
            return false;
        w.display = frame->native_display;
        w.handle = frame->native_handle;
        w.kind = frame->surface_kind;
    }

    VkSemaphoreCreateInfo sem_info{ VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, nullptr, 0 };
    if (!w.acquire_sem && vk.fn.create_sem(vk.device, &sem_info, nullptr, &w.acquire_sem) != VK_SUCCESS)
        return false;
    if (!w.render_sem && vk.fn.create_sem(vk.device, &sem_info, nullptr, &w.render_sem) != VK_SUCCESS)
        return false;

    if (w.swapchain && !w.needs_recreate && w.width == frame->pixel_width && w.height == frame->pixel_height) return true;
    vk.fn.device_wait_idle(vk.device);
    for (VkFramebuffer fb : w.framebuffers) vk.fn.destroy_fb(vk.device, fb, nullptr);
    for (VkImageView v : w.views) vk.fn.destroy_img_view(vk.device, v, nullptr);
    w.framebuffers.clear();
    w.views.clear();
    w.images.clear();
    if (w.retired_swapchain) {
        vk.fn.destroy_swapchain(vk.device, w.retired_swapchain, nullptr);
        w.retired_swapchain = VK_NULL_HANDLE;
    }
    VkSwapchainKHR old_swapchain = w.swapchain;
    w.swapchain = VK_NULL_HANDLE;
    w.width = w.height = 0;

    VkSurfaceCapabilitiesKHR caps{};
    if (vk.fn.get_surf_caps(vk.phys, w.surface, &caps) != VK_SUCCESS) {
        if (old_swapchain) vk.fn.destroy_swapchain(vk.device, old_swapchain, nullptr);
        return false;
    }
    uint32_t img_count = std::max<uint32_t>(2, caps.minImageCount);
    if (caps.maxImageCount > 0 && img_count > caps.maxImageCount) img_count = caps.maxImageCount;

    uint32_t target_w = static_cast<uint32_t>(std::max<int32_t>(1, frame->pixel_width));
    uint32_t target_h = static_cast<uint32_t>(std::max<int32_t>(1, frame->pixel_height));
    if (caps.currentExtent.width != UINT32_MAX && caps.currentExtent.width > 0 && caps.currentExtent.height > 0) {
        target_w = caps.currentExtent.width;
        target_h = caps.currentExtent.height;
    }
    if (caps.minImageExtent.width > 0) target_w = std::max(target_w, caps.minImageExtent.width);
    if (caps.maxImageExtent.width > 0) target_w = std::min(target_w, caps.maxImageExtent.width);
    if (caps.minImageExtent.height > 0) target_h = std::max(target_h, caps.minImageExtent.height);
    if (caps.maxImageExtent.height > 0) target_h = std::min(target_h, caps.maxImageExtent.height);
    if (target_w == 0 || target_h == 0) {
        if (old_swapchain) vk.fn.destroy_swapchain(vk.device, old_swapchain, nullptr);
        return false;
    }

    VkCompositeAlphaFlagBitsKHR alpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    if (!(caps.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR)) {
        if (caps.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR)
            alpha = VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR;
        else if (caps.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR)
            alpha = VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR;
        else if (caps.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR)
            alpha = VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR;
    }

    VkSwapchainCreateInfoKHR sc{};
    sc.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
    sc.surface = w.surface;
    sc.minImageCount = img_count;
    sc.imageFormat = VK_FORMAT_B8G8R8A8_UNORM;
    sc.imageColorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    sc.imageExtent = { target_w, target_h };
    sc.imageArrayLayers = 1;
    sc.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    sc.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    sc.preTransform = caps.currentTransform;
    sc.compositeAlpha = alpha;
    sc.presentMode = VK_PRESENT_MODE_FIFO_KHR;
    sc.clipped = VK_TRUE;
    sc.oldSwapchain = old_swapchain;
    VkResult sc_res = vk.fn.create_swapchain(vk.device, &sc, nullptr, &w.swapchain);
    if (sc_res != VK_SUCCESS) {
        if (old_swapchain) vk.fn.destroy_swapchain(vk.device, old_swapchain, nullptr);
        return false;
    }
    /* Keep old_swapchain alive until the new swapchain presents its first buffer so
     * Wayland WSI does not destroy the currently displayed wl_buffer before attach+commit. */
    w.retired_swapchain = old_swapchain;

    uint32_t count = 0;
    vk.fn.get_swapchain_imgs(vk.device, w.swapchain, &count, nullptr);
    w.images.resize(count);
    vk.fn.get_swapchain_imgs(vk.device, w.swapchain, &count, w.images.data());
    w.views.resize(count, VK_NULL_HANDLE);
    w.framebuffers.resize(count, VK_NULL_HANDLE);
    for (uint32_t i = 0; i < count; ++i) {
        VkImageViewCreateInfo vi{ VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, nullptr, 0, w.images[i],
            VK_IMAGE_VIEW_TYPE_2D, VK_FORMAT_B8G8R8A8_UNORM, {}, { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
        if (vk.fn.create_img_view(vk.device, &vi, nullptr, &w.views[i]) != VK_SUCCESS) return false;
        VkFramebufferCreateInfo fbi{ VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, nullptr, 0, vk.rp_present,
            1, &w.views[i], target_w, target_h, 1 };
        if (vk.fn.create_fb(vk.device, &fbi, nullptr, &w.framebuffers[i]) != VK_SUCCESS) return false;
    }
    w.width = static_cast<int32_t>(target_w);
    w.height = static_cast<int32_t>(target_h);
    w.needs_recreate = false;
    return true;
}

const char *vulkan_name(void) { return "vulkan"; }

bool vulkan_has_texture(uint64_t key)
{
    auto it = vk.textures.find(key);
    if (it == vk.textures.end()) return false;
    it->second.last_used = vk.frame_tick + 1;
    return true;
}

int32_t vulkan_render_window(const ag_gpu_frame *frame)
{
    if (!vk.ready || !frame) return AG_UNAVAILABLE;
    int32_t prep = prepare_frame_resources(frame);
    if (prep < 0) return prep;

    VkWindowSurface &w = vk.windows[frame->window_id];
    for (int attempt = 0; attempt < 2; ++attempt) {
        if (!ensure_window_surface(frame, w)) return AG_UNAVAILABLE;
        uint32_t index = 0;
        VkResult acq = vk.fn.acquire_next(vk.device, w.swapchain, UINT64_MAX, w.acquire_sem, VK_NULL_HANDLE, &index);
        if (acq == VK_ERROR_OUT_OF_DATE_KHR) {
            w.needs_recreate = true;
            continue;
        }
        if (acq != VK_SUCCESS && acq != VK_SUBOPTIMAL_KHR) return AG_RENDER;

        int32_t rc = record_and_submit(frame, vk.rp_present, w.framebuffers[index],
                                       w.width, w.height, w.acquire_sem, w.render_sem);
        if (rc < 0) return rc;
        if (frame->present_window) {
            VkPresentInfoKHR pi{ VK_STRUCTURE_TYPE_PRESENT_INFO_KHR, nullptr, 1, &w.render_sem, 1, &w.swapchain, &index, nullptr };
            VkResult pres = vk.fn.queue_present(vk.queue, &pi);
            if (w.retired_swapchain && (pres == VK_SUCCESS || pres == VK_SUBOPTIMAL_KHR)) {
                vk.fn.destroy_swapchain(vk.device, w.retired_swapchain, nullptr);
                w.retired_swapchain = VK_NULL_HANDLE;
            }
            if (pres == VK_ERROR_OUT_OF_DATE_KHR) {
                w.needs_recreate = true;
                continue;
            }
            if (pres == VK_SUBOPTIMAL_KHR || acq == VK_SUBOPTIMAL_KHR) {
                /* Keep the swapchain alive until the next frame so the presented buffer remains visible. */
                w.needs_recreate = true;
                return 0;
            }
            if (pres != VK_SUCCESS) return AG_RENDER;
        } else {
            if (w.retired_swapchain) {
                vk.fn.destroy_swapchain(vk.device, w.retired_swapchain, nullptr);
                w.retired_swapchain = VK_NULL_HANDLE;
            }
            if (acq == VK_SUBOPTIMAL_KHR) {
                w.needs_recreate = true;
            }
        }
        return 0;
    }
    return 0;
}

int32_t vulkan_render_offscreen(const ag_gpu_frame *frame, uint8_t *rgba_out, int64_t byte_count)
{
    if (!vk.ready || !frame || !rgba_out) return AG_INVALID;
    if (byte_count != static_cast<int64_t>(frame->pixel_width) * frame->pixel_height * 4) return AG_INVALID;
    int32_t prep = prepare_frame_resources(frame);
    if (prep < 0) return prep;
    if (!ensure_target_image(vk.offscreen, frame->pixel_width, frame->pixel_height, false)) return AG_RENDER;
    int32_t rc = record_and_submit(frame, vk.rp_offscreen, vk.offscreen.framebuffer,
                                   frame->pixel_width, frame->pixel_height, VK_NULL_HANDLE, VK_NULL_HANDLE);
    if (rc < 0) return rc;

    VkBuffer staging = VK_NULL_HANDLE;
    VkDeviceMemory staging_mem = VK_NULL_HANDLE;
    if (!create_buffer(static_cast<VkDeviceSize>(byte_count), VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                       VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                       staging, staging_mem))
        return AG_RENDER;

    vk.fn.reset_cmd(vk.cmd, 0);
    VkCommandBufferBeginInfo begin{ VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, nullptr,
                                    VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, nullptr };
    vk.fn.begin_cmd(vk.cmd, &begin);
    VkBufferImageCopy region{};
    region.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
    region.imageExtent = { static_cast<uint32_t>(frame->pixel_width), static_cast<uint32_t>(frame->pixel_height), 1 };
    vk.fn.cmd_copy_img_buf(vk.cmd, vk.offscreen.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, staging, 1, &region);
    vk.fn.end_cmd(vk.cmd);

    VkSubmitInfo submit{ VK_STRUCTURE_TYPE_SUBMIT_INFO, nullptr, 0, nullptr, nullptr, 1, &vk.cmd, 0, nullptr };
    vk.fn.queue_submit(vk.queue, 1, &submit, VK_NULL_HANDLE);
    vk.fn.queue_wait_idle(vk.queue);

    void *ptr = nullptr;
    if (vk.fn.map_mem(vk.device, staging_mem, 0, static_cast<VkDeviceSize>(byte_count), 0, &ptr) == VK_SUCCESS) {
        const auto *src = static_cast<const uint8_t *>(ptr);
        const size_t pixels = static_cast<size_t>(frame->pixel_width) * static_cast<size_t>(frame->pixel_height);
        for (size_t i = 0; i < pixels; ++i) {
            rgba_out[i * 4 + 0] = src[i * 4 + 2];
            rgba_out[i * 4 + 1] = src[i * 4 + 1];
            rgba_out[i * 4 + 2] = src[i * 4 + 0];
            rgba_out[i * 4 + 3] = 255;
        }
        vk.fn.unmap_mem(vk.device, staging_mem);
    }
    vk.fn.destroy_buffer(vk.device, staging, nullptr);
    vk.fn.free_mem(vk.device, staging_mem, nullptr);
    return 0;
}

void vulkan_destroy_window(int64_t window_id)
{
    auto it = vk.windows.find(window_id);
    if (it == vk.windows.end()) return;
    if (vk.device) vk.fn.device_wait_idle(vk.device);
    destroy_swapchain_only(it->second);
    if (it->second.acquire_sem) vk.fn.destroy_sem(vk.device, it->second.acquire_sem, nullptr);
    if (it->second.render_sem) vk.fn.destroy_sem(vk.device, it->second.render_sem, nullptr);
    if (it->second.surface) vk.fn.destroy_surface(vk.instance, it->second.surface, nullptr);
    vk.windows.erase(it);
}

void vulkan_shutdown(void)
{
    if (!vk.ready) return;
    vk.fn.device_wait_idle(vk.device);
    for (auto &pair : vk.windows) {
        destroy_swapchain_only(pair.second);
        if (pair.second.acquire_sem) vk.fn.destroy_sem(vk.device, pair.second.acquire_sem, nullptr);
        if (pair.second.render_sem) vk.fn.destroy_sem(vk.device, pair.second.render_sem, nullptr);
        if (pair.second.surface) vk.fn.destroy_surface(vk.instance, pair.second.surface, nullptr);
    }
    vk.windows.clear();
    for (auto &pair : vk.textures) destroy_texture(pair.second);
    vk.textures.clear();
    destroy_texture(vk.white);
    destroy_target(vk.offscreen);
    for (auto &l : vk.layers) destroy_target(l);
    vk.layers.clear();
    if (vk.instance_mapped) vk.fn.unmap_mem(vk.device, vk.instance_mem);
    if (vk.instance_buf) vk.fn.destroy_buffer(vk.device, vk.instance_buf, nullptr);
    if (vk.instance_mem) vk.fn.free_mem(vk.device, vk.instance_mem, nullptr);
    if (vk.sampler) vk.fn.destroy_sampler(vk.device, vk.sampler, nullptr);
    if (vk.pipeline) vk.fn.destroy_pipeline(vk.device, vk.pipeline, nullptr);
    if (vk.rp_present) vk.fn.destroy_render_pass(vk.device, vk.rp_present, nullptr);
    if (vk.rp_offscreen) vk.fn.destroy_render_pass(vk.device, vk.rp_offscreen, nullptr);
    if (vk.pipe_layout) vk.fn.destroy_pipe_layout(vk.device, vk.pipe_layout, nullptr);
    if (vk.ds_pool) vk.fn.destroy_ds_pool(vk.device, vk.ds_pool, nullptr);
    if (vk.ds_layout) vk.fn.destroy_ds_layout(vk.device, vk.ds_layout, nullptr);
    if (vk.acquire_sem) vk.fn.destroy_sem(vk.device, vk.acquire_sem, nullptr);
    if (vk.render_sem) vk.fn.destroy_sem(vk.device, vk.render_sem, nullptr);
    if (vk.fence) vk.fn.destroy_fence(vk.device, vk.fence, nullptr);
    if (vk.cmd_pool) vk.fn.destroy_cmd_pool(vk.device, vk.cmd_pool, nullptr);
    if (vk.device) vk.fn.destroy_device(vk.device, nullptr);
    if (vk.instance) vk.fn.destroy_instance(vk.instance, nullptr);
    if (vk.fn.lib) dlclose(vk.fn.lib);
    vk = {};
}

const ag_gpu_backend kVulkanBackend = {
    vulkan_name,
    vulkan_initialize,
    vulkan_has_texture,
    vulkan_render_window,
    vulkan_render_offscreen,
    vulkan_destroy_window,
    vulkan_shutdown
};

} // namespace

extern "C" const struct ag_gpu_backend *ag_vulkan_backend(void)
{
    return &kVulkanBackend;
}

#else

namespace {

const char *vulkan_stub_name(void) { return "cpu"; }
bool vulkan_stub_init(void) { return false; }
bool vulkan_stub_has_tex(uint64_t) { return false; }
int32_t vulkan_stub_win(const ag_gpu_frame *) { return AG_UNAVAILABLE; }
int32_t vulkan_stub_off(const ag_gpu_frame *, uint8_t *, int64_t) { return AG_UNAVAILABLE; }
void vulkan_stub_destroy(int64_t) {}
void vulkan_stub_shutdown(void) {}

const ag_gpu_backend kVulkanStub = {
    vulkan_stub_name,
    vulkan_stub_init,
    vulkan_stub_has_tex,
    vulkan_stub_win,
    vulkan_stub_off,
    vulkan_stub_destroy,
    vulkan_stub_shutdown
};

} // namespace

extern "C" const struct ag_gpu_backend *ag_vulkan_backend(void)
{
    return &kVulkanStub;
}

#endif
