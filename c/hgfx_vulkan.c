#define _GNU_SOURCE
#define VK_NO_PROTOTYPES
#define VK_USE_PLATFORM_WAYLAND_KHR
#include <vulkan/vulkan.h>

#include "hgfx_internal.h"
#include "hgfx_abi.h"

/* The ABI section stores exactly the declaration bytes, without a NUL. */
#if defined(__clang__)
#pragma clang diagnostic push
#if __has_warning("-Wunterminated-string-initialization")
#pragma clang diagnostic ignored "-Wunterminated-string-initialization"
#endif
#endif
HIRSEL_ABI_TEXT
#if defined(__clang__)
#pragma clang diagnostic pop
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*
 * Direct Vulkan 1.3 backend for hirsel.ai/gfx (Linux x86_64).
 *
 * Imports ONLY the 6 bootstrap symbols from libvulkan.so.1;
 * every Vulkan 1.3 core & extension entrypoint is loaded via
 * vkGetInstanceProcAddr / vkGetDeviceProcAddr (zero dlopen).
 *
 * Implements:
 *   - Vulkan 1.3 Dynamic Rendering, Synchronization2, Timeline Semaphores
 *   - Bindless Set 0 (UPDATE_AFTER_BIND + PARTIALLY_BOUND) + 128-byte push constants
 *   - Persistent mapped ReBAR/UMA host ring + batched staging copies
 *   - Persistent VkPipelineCache
 *   - Opportunistic VK_EXT_present_timing (Spec v3) & VK_EXT_graphics_pipeline_library
 *   - 4x MSAA forward rendering + alpha-to-coverage (zero depth prepass, zero TAA)
 *   - Late-latched 64-byte view uniform + in-engine empty-queue pacer
 *   - Single paged instanced draw (`vkCmdDrawIndexedIndirect` + indirect-count for bench)
 */

/* Exactly the 6 bootstrap symbols allowed in libvulkan.so.1 L1 list */
extern VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetInstanceProcAddr(VkInstance, const char *);
extern VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetDeviceProcAddr(VkDevice, const char *);
extern VKAPI_ATTR VkResult VKAPI_CALL vkCreateInstance(const VkInstanceCreateInfo *, const VkAllocationCallbacks *, VkInstance *);
extern VKAPI_ATTR VkResult VKAPI_CALL vkEnumerateInstanceVersion(uint32_t *);
extern VKAPI_ATTR VkResult VKAPI_CALL vkEnumerateInstanceExtensionProperties(const char *, uint32_t *, VkExtensionProperties *);
extern VKAPI_ATTR VkResult VKAPI_CALL vkEnumerateInstanceLayerProperties(uint32_t *, VkLayerProperties *);

#define HGFX_VK_LOAD_INST(ctx, name) (ctx)->fn.name = (PFN_##name)vkGetInstanceProcAddr((ctx)->instance, #name)
#define HGFX_VK_LOAD_DEV(ctx, name)  (ctx)->fn.name = (PFN_##name)vkGetDeviceProcAddr((ctx)->device, #name)

typedef struct HgfxVkFns {
    /* Instance */
    PFN_vkDestroyInstance                          vkDestroyInstance;
    PFN_vkEnumeratePhysicalDevices                 vkEnumeratePhysicalDevices;
    PFN_vkGetPhysicalDeviceProperties              vkGetPhysicalDeviceProperties;
    PFN_vkGetPhysicalDeviceFeatures2               vkGetPhysicalDeviceFeatures2;
    PFN_vkGetPhysicalDeviceMemoryProperties        vkGetPhysicalDeviceMemoryProperties;
    PFN_vkGetPhysicalDeviceQueueFamilyProperties   vkGetPhysicalDeviceQueueFamilyProperties;
    PFN_vkEnumerateDeviceExtensionProperties       vkEnumerateDeviceExtensionProperties;
    PFN_vkCreateDevice                             vkCreateDevice;
    PFN_vkCreateWaylandSurfaceKHR                  vkCreateWaylandSurfaceKHR;
    PFN_vkDestroySurfaceKHR                        vkDestroySurfaceKHR;
    PFN_vkGetPhysicalDeviceSurfaceSupportKHR       vkGetPhysicalDeviceSurfaceSupportKHR;
    PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR  vkGetPhysicalDeviceSurfaceCapabilitiesKHR;
    PFN_vkGetPhysicalDeviceSurfaceFormatsKHR       vkGetPhysicalDeviceSurfaceFormatsKHR;
    PFN_vkGetPhysicalDeviceSurfacePresentModesKHR  vkGetPhysicalDeviceSurfacePresentModesKHR;
    PFN_vkCreateDebugUtilsMessengerEXT             vkCreateDebugUtilsMessengerEXT;
    PFN_vkDestroyDebugUtilsMessengerEXT            vkDestroyDebugUtilsMessengerEXT;

    /* Device */
    PFN_vkDestroyDevice                            vkDestroyDevice;
    PFN_vkGetDeviceQueue                           vkGetDeviceQueue;
    PFN_vkDeviceWaitIdle                           vkDeviceWaitIdle;
    PFN_vkCreateCommandPool                        vkCreateCommandPool;
    PFN_vkDestroyCommandPool                       vkDestroyCommandPool;
    PFN_vkResetCommandPool                         vkResetCommandPool;
    PFN_vkAllocateCommandBuffers                   vkAllocateCommandBuffers;
    PFN_vkBeginCommandBuffer                       vkBeginCommandBuffer;
    PFN_vkEndCommandBuffer                         vkEndCommandBuffer;
    PFN_vkQueueSubmit2                             vkQueueSubmit2;
    PFN_vkCreateSemaphore                          vkCreateSemaphore;
    PFN_vkDestroySemaphore                         vkDestroySemaphore;
    PFN_vkWaitSemaphores                           vkWaitSemaphores;
    PFN_vkGetSemaphoreCounterValue                 vkGetSemaphoreCounterValue;
    PFN_vkCreateBuffer                             vkCreateBuffer;
    PFN_vkDestroyBuffer                            vkDestroyBuffer;
    PFN_vkGetBufferMemoryRequirements              vkGetBufferMemoryRequirements;
    PFN_vkBindBufferMemory                         vkBindBufferMemory;
    PFN_vkAllocateMemory                           vkAllocateMemory;
    PFN_vkFreeMemory                               vkFreeMemory;
    PFN_vkMapMemory                                vkMapMemory;
    PFN_vkUnmapMemory                              vkUnmapMemory;
    PFN_vkCreateImage                              vkCreateImage;
    PFN_vkDestroyImage                             vkDestroyImage;
    PFN_vkGetImageMemoryRequirements               vkGetImageMemoryRequirements;
    PFN_vkBindImageMemory                          vkBindImageMemory;
    PFN_vkCreateImageView                          vkCreateImageView;
    PFN_vkDestroyImageView                         vkDestroyImageView;
    PFN_vkCreateSampler                            vkCreateSampler;
    PFN_vkDestroySampler                           vkDestroySampler;
    PFN_vkCreateDescriptorSetLayout                vkCreateDescriptorSetLayout;
    PFN_vkDestroyDescriptorSetLayout               vkDestroyDescriptorSetLayout;
    PFN_vkCreateDescriptorPool                     vkCreateDescriptorPool;
    PFN_vkDestroyDescriptorPool                    vkDestroyDescriptorPool;
    PFN_vkAllocateDescriptorSets                   vkAllocateDescriptorSets;
    PFN_vkUpdateDescriptorSets                     vkUpdateDescriptorSets;
    PFN_vkCreatePipelineLayout                     vkCreatePipelineLayout;
    PFN_vkDestroyPipelineLayout                    vkDestroyPipelineLayout;
    PFN_vkCreatePipelineCache                      vkCreatePipelineCache;
    PFN_vkDestroyPipelineCache                     vkDestroyPipelineCache;
    PFN_vkGetPipelineCacheData                     vkGetPipelineCacheData;
    PFN_vkCreateShaderModule                       vkCreateShaderModule;
    PFN_vkDestroyShaderModule                      vkDestroyShaderModule;
    PFN_vkCreateComputePipelines                   vkCreateComputePipelines;
    PFN_vkCreateGraphicsPipelines                  vkCreateGraphicsPipelines;
    PFN_vkDestroyPipeline                          vkDestroyPipeline;
    PFN_vkCreateQueryPool                          vkCreateQueryPool;
    PFN_vkDestroyQueryPool                         vkDestroyQueryPool;
    PFN_vkCmdResetQueryPool                        vkCmdResetQueryPool;
    PFN_vkCmdWriteTimestamp2                       vkCmdWriteTimestamp2;
    PFN_vkCmdPipelineBarrier2                      vkCmdPipelineBarrier2;
    PFN_vkCmdCopyBuffer                            vkCmdCopyBuffer;
    PFN_vkCmdCopyBufferToImage                     vkCmdCopyBufferToImage;
    PFN_vkCmdCopyImageToBuffer                     vkCmdCopyImageToBuffer;
    PFN_vkCmdFillBuffer                            vkCmdFillBuffer;
    PFN_vkCmdBindPipeline                          vkCmdBindPipeline;
    PFN_vkCmdBindDescriptorSets                    vkCmdBindDescriptorSets;
    PFN_vkCmdPushConstants                         vkCmdPushConstants;
    PFN_vkCmdDispatch                              vkCmdDispatch;
    PFN_vkCmdDispatchIndirect                      vkCmdDispatchIndirect;
    PFN_vkCmdBeginRendering                        vkCmdBeginRendering;
    PFN_vkCmdEndRendering                          vkCmdEndRendering;
    PFN_vkCmdSetViewport                           vkCmdSetViewport;
    PFN_vkCmdSetScissor                            vkCmdSetScissor;
    PFN_vkCmdSetCullMode                           vkCmdSetCullMode;
    PFN_vkCmdSetFrontFace                          vkCmdSetFrontFace;
    PFN_vkCmdSetDepthBias                          vkCmdSetDepthBias;
    PFN_vkCmdBindIndexBuffer                       vkCmdBindIndexBuffer;
    PFN_vkCmdDrawIndexed                           vkCmdDrawIndexed;
    PFN_vkCmdDrawIndexedIndirect                   vkCmdDrawIndexedIndirect;
    PFN_vkCmdDrawIndexedIndirectCount              vkCmdDrawIndexedIndirectCount;

    /* Swapchain + optional VK_EXT_present_timing */
    PFN_vkCreateSwapchainKHR                       vkCreateSwapchainKHR;
    PFN_vkDestroySwapchainKHR                      vkDestroySwapchainKHR;
    PFN_vkGetSwapchainImagesKHR                    vkGetSwapchainImagesKHR;
    PFN_vkAcquireNextImageKHR                      vkAcquireNextImageKHR;
    PFN_vkQueuePresentKHR                          vkQueuePresentKHR;
#ifdef VK_EXT_present_timing
    PFN_vkSetSwapchainPresentTimingQueueSizeEXT    vkSetSwapchainPresentTimingQueueSizeEXT;
    PFN_vkGetSwapchainTimingPropertiesEXT          vkGetSwapchainTimingPropertiesEXT;
    PFN_vkGetPastPresentationTimingEXT             vkGetPastPresentationTimingEXT;
#endif
} HgfxVkFns;

struct HgfxBuffer {
    HgfxContext   *ctx;
    VkBuffer       buffer;
    VkDeviceMemory memory;
    void          *mapped;
    uint64_t       size;
    uint32_t       usage_flags;
    uint32_t       slot_id;
    uint32_t       scatter_slot;
    uint64_t       scatter_token;
    uint64_t       copy_begin; /* bytes copied since the last barrier of copy_batch */
    uint64_t       copy_end;
    uint64_t       copy_batch;
    uint64_t       retire_value;
    HgfxBuffer    *next_retired;
};

struct HgfxTexture {
    HgfxContext   *ctx;
    VkImage        image;
    VkDeviceMemory memory;
    VkImageView    view;
    VkFormat       vk_format;
    VkImageLayout  layout;
    uint32_t       width;
    uint32_t       height;
    uint32_t       mips;
    uint32_t       layers;
    uint32_t       samples;
    uint32_t       usage_flags;
    uint32_t       slot_id;
    uint32_t       texel_bytes;
    VkImageLayout  submitted_layout; /* restored when encode encode_serial is discarded */
    uint64_t       encode_serial;
    uint64_t       retire_value;
    HgfxTexture   *next_retired;
};

struct HgfxPipeline {
    HgfxContext *ctx;
    VkPipeline   pipeline;
    int          is_compute;
    uint32_t     slot_id; /* zero after public destruction */
    VkCullModeFlags cull_mode;
    uint32_t     frame_mask;
};

#define HGFX_MAX_SWAPCHAIN_IMAGES 8u
#define HGFX_STAGING_RING_SIZE    (16u * 1024u * 1024u)

struct HgfxContext {
    HgfxVkFns        fn;
    VkInstance       instance;
    VkDebugUtilsMessengerEXT debug_messenger;
    VkPhysicalDevice phys;
    VkPhysicalDeviceProperties phys_props;
    VkPhysicalDeviceMemoryProperties mem_props;
    VkDevice         device;
    VkQueue          queue;
    uint32_t         queue_family;

    int              headless;
    uint32_t         create_flags;
    uint32_t         present_mode;
    uint32_t         caps_bits;
    int              has_present_timing;
    int              has_draw_indirect_count;

    HgfxWindow      *window;
    VkSurfaceKHR     surface;
    VkSwapchainKHR   swapchain;
    VkFormat         swapchain_format;
    uint32_t         swapchain_w;
    uint32_t         headless_scale_x120; /* set by headless placement */
    uint32_t         swapchain_h;
    uint32_t         swapchain_image_count;
    VkImage          swapchain_images[HGFX_MAX_SWAPCHAIN_IMAGES];
    VkImageView      swapchain_views[HGFX_MAX_SWAPCHAIN_IMAGES];
    VkImageLayout    swapchain_layouts[HGFX_MAX_SWAPCHAIN_IMAGES];
    VkSemaphore      present_sems[HGFX_MAX_SWAPCHAIN_IMAGES]; /* per swapchain image (Niagara rule) */
    uint32_t         acquired_image_idx;
    int              has_acquired_image;
    uint64_t         presents_queued;
    uint64_t         presents_rejected;
    int              swapchain_needs_recreate;
    int              swapchain_pending_resize;

    /* Per frame-in-flight command pools & timeline semaphore */
    VkCommandPool    cmd_pools[HGFX_FRAMES_IN_FLIGHT];
    VkCommandBuffer  cmd_bufs[HGFX_FRAMES_IN_FLIGHT];
    VkSemaphore      acquire_sems[HGFX_FRAMES_IN_FLIGHT];
    uint32_t         abandoned_acquires; /* slots whose acquire semaphore no submit waited on */
    VkSemaphore      timeline_sem;
    uint64_t         timeline_value;
    uint64_t         frame_slot_values[HGFX_FRAMES_IN_FLIGHT];
    uint64_t         frame_submit_ns[HGFX_FRAMES_IN_FLIGHT];
    HgfxPipeline    *frame_pipelines[HGFX_FRAMES_IN_FLIGHT][HGFX_MAX_PIPELINES];
    uint32_t         frame_pipeline_counts[HGFX_FRAMES_IN_FLIGHT];
    uint32_t         frame_slot;
    int              frame_active;
    int              frame_encoded;
    uint64_t         frame_begin_ns;

    /* Global Set 0 bindless + pipeline layout + cache */
    VkDescriptorSetLayout desc_layout;
    VkDescriptorPool      desc_pool;
    VkDescriptorSet       desc_set;
    VkPipelineLayout      pipe_layout;
    VkPipelineCache       pipe_cache;
    VkSampler             samplers[2]; /* 0 = linear clamp, 1 = nearest clamp */
    VkQueryPool           timestamp_pool;

    /* Staging ring for DEVICE_ONLY buffer/texture uploads. staging_head and staging_tail count
     * bytes since creation; a byte's place in the ring is its count modulo the ring size. */
    VkBuffer         staging_buf;
    VkDeviceMemory   staging_mem;
    uint8_t         *staging_mapped;
    uint64_t         staging_head;
    uint64_t         staging_tail;
    uint64_t         staging_encoded_end;
    uint64_t         frame_staging_end[HGFX_FRAMES_IN_FLIGHT];
    VkBufferCopy    *pending_copies;
    HgfxBuffer     **copy_targets;
    uint32_t         pending_copy_count;
    uint32_t         pending_copy_cap;
    uint32_t         encoded_copy_count; /* leading pending copies in the encoded frame */
    uint64_t         copy_batch;

    /* Destroyed while a submitted or active frame could still use them */
    HgfxBuffer      *retired_buffers;
    HgfxTexture     *retired_textures;
    uint8_t          retired_buffer_slots[HGFX_MAX_BUFFERS];
    uint8_t          retired_texture_slots[HGFX_MAX_TEXTURES];

    /* Dense slot tables */
    HgfxBuffer      *buffers[HGFX_MAX_BUFFERS];
    HgfxTexture     *textures[HGFX_MAX_TEXTURES];
    HgfxPipeline    *pipelines[HGFX_MAX_PIPELINES];
    uint32_t         next_buf_slot;
    uint32_t         next_tex_slot;
    uint32_t         next_pso_slot;

    /* Active render pass state during hgfx_frame_encode */
    int              in_render_pass;
    uint32_t         active_stored_color;
    uint32_t         last_stored_color;
    VkCommandBuffer  active_cmd;
    HgfxPipeline    *last_compute_pso;
    HgfxPipeline    *last_graphics_pso;
    uint32_t         dynamic_state_set;
    uint64_t         encode_serial;
    int              encode_unsubmitted;
    VkImageLayout    submitted_image_layout;

    /* Shared input and pacer */
    HgfxInputState   input;
    HgfxPacer        pacer;
    _Atomic uint64_t refcount;
    _Atomic uint64_t validation_errors;
    _Atomic uint64_t validation_warnings;
    _Atomic uint64_t validation_info;
    uint64_t validation_info_enabled;
};

#include "hgfx_scatter.h"

static void hgfx_ctx_finalize(HgfxContext *ctx);

static inline void hgfx_ctx_retain(HgfxContext *ctx) {
    atomic_fetch_add_explicit(&ctx->refcount, 1u, memory_order_relaxed);
}

static inline void hgfx_ctx_release(HgfxContext *ctx) {
    if (atomic_fetch_sub_explicit(&ctx->refcount, 1u, memory_order_acq_rel) == 1u) {
        hgfx_ctx_finalize(ctx);
    }
}

static void free_pipeline(HgfxContext *ctx, HgfxPipeline *pso) {
    ctx->fn.vkDestroyPipeline(ctx->device, pso->pipeline, NULL);
    free(pso);
}

static void release_frame_pipelines(HgfxContext *ctx, uint32_t slot) {
    for (uint32_t i = 0; i < ctx->frame_pipeline_counts[slot]; ++i) {
        HgfxPipeline *pso = ctx->frame_pipelines[slot][i];
        pso->frame_mask &= ~(1u << slot);
        if (pso->frame_mask == 0 && pso->slot_id == 0) free_pipeline(ctx, pso);
    }
    ctx->frame_pipeline_counts[slot] = 0;
}

static void free_buffer(HgfxContext *ctx, HgfxBuffer *buf) {
    if (buf->mapped) ctx->fn.vkUnmapMemory(ctx->device, buf->memory);
    ctx->fn.vkDestroyBuffer(ctx->device, buf->buffer, NULL);
    ctx->fn.vkFreeMemory(ctx->device, buf->memory, NULL);
    ctx->retired_buffer_slots[buf->slot_id] = 0;
    free(buf);
}

static void free_texture(HgfxContext *ctx, HgfxTexture *tex) {
    ctx->fn.vkDestroyImageView(ctx->device, tex->view, NULL);
    ctx->fn.vkDestroyImage(ctx->device, tex->image, NULL);
    ctx->fn.vkFreeMemory(ctx->device, tex->memory, NULL);
    ctx->retired_texture_slots[tex->slot_id] = 0;
    free(tex);
}

static void release_retired(HgfxContext *ctx, uint64_t completed) {
    for (HgfxBuffer **at = &ctx->retired_buffers; *at;) {
        HgfxBuffer *buf = *at;
        if (buf->retire_value > completed) {
            at = &buf->next_retired;
        } else {
            *at = buf->next_retired;
            free_buffer(ctx, buf);
        }
    }
    for (HgfxTexture **at = &ctx->retired_textures; *at;) {
        HgfxTexture *tex = *at;
        if (tex->retire_value > completed) {
            at = &tex->next_retired;
        } else {
            *at = tex->next_retired;
            free_texture(ctx, tex);
        }
    }
}

/* Releases what submissions up to timeline value `completed` were using. */
static void release_completed(HgfxContext *ctx, uint64_t completed) {
    for (uint32_t slot = 0; slot < HGFX_FRAMES_IN_FLIGHT; ++slot) {
        uint64_t submitted = ctx->frame_slot_values[slot];
        if (submitted == 0 || submitted > completed) continue;
        release_frame_pipelines(ctx, slot);
        if (ctx->frame_staging_end[slot] > ctx->staging_tail) {
            ctx->staging_tail = ctx->frame_staging_end[slot];
        }
        ctx->frame_staging_end[slot] = 0;
    }
    release_retired(ctx, completed);
}

static uint64_t completed_value(HgfxContext *ctx) {
    uint64_t completed = 0;
    if (ctx->fn.vkGetSemaphoreCounterValue(ctx->device, ctx->timeline_sem, &completed) != VK_SUCCESS) return 0;
    return completed;
}

/* The last timeline value whose submission can use an object destroyed now. An active frame has
 * no value until it is submitted. */
static uint64_t last_use_value(const HgfxContext *ctx) {
    return ctx->frame_active ? UINT64_MAX : ctx->timeline_value;
}

static void end_active_frame(HgfxContext *ctx) {
    for (HgfxBuffer *buf = ctx->retired_buffers; buf; buf = buf->next_retired) {
        if (buf->retire_value == UINT64_MAX) buf->retire_value = ctx->timeline_value;
    }
    for (HgfxTexture *tex = ctx->retired_textures; tex; tex = tex->next_retired) {
        if (tex->retire_value == UINT64_MAX) tex->retire_value = ctx->timeline_value;
    }
    ctx->has_acquired_image = 0;
    ctx->frame_active       = 0;
    ctx->frame_encoded      = 0;
}

static void set_encoded_layout(HgfxContext *ctx, HgfxTexture *tex, VkImageLayout layout) {
    if (tex->encode_serial != ctx->encode_serial) {
        tex->encode_serial    = ctx->encode_serial;
        tex->submitted_layout = tex->layout;
    }
    tex->layout = layout;
}

/* Forgets what a recording that will never be submitted did to image layouts. */
static void discard_encode(HgfxContext *ctx) {
    if (!ctx->encode_unsubmitted) return;
    for (uint32_t i = 1; i < HGFX_MAX_TEXTURES; ++i) {
        HgfxTexture *tex = ctx->textures[i];
        if (tex && tex->encode_serial == ctx->encode_serial) tex->layout = tex->submitted_layout;
    }
    if (ctx->has_acquired_image) {
        ctx->swapchain_layouts[ctx->acquired_image_idx] = ctx->submitted_image_layout;
    }
    ctx->encode_unsubmitted = 0;
    ctx->encoded_copy_count = 0;
    ctx->frame_encoded      = 0;
}

static int32_t vk_error(VkResult vr) {
    return (vr == VK_ERROR_OUT_OF_HOST_MEMORY || vr == VK_ERROR_OUT_OF_DEVICE_MEMORY)
        ? HGFX_ERR_OOM : HGFX_ERR_DEVICE_LOST;
}

static VKAPI_ATTR VkBool32 VKAPI_CALL hgfx_vk_debug_cb(
    VkDebugUtilsMessageSeverityFlagBitsEXT severity,
    VkDebugUtilsMessageTypeFlagsEXT type,
    const VkDebugUtilsMessengerCallbackDataEXT *cb,
    void *user)
{
    (void)type;
    HgfxContext *ctx = (HgfxContext *)user;
    const char *level;
    switch (severity) {
    case VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT:
        atomic_fetch_add_explicit(&ctx->validation_errors, 1u, memory_order_relaxed);
        level = "ERROR";
        break;
    case VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT:
        atomic_fetch_add_explicit(&ctx->validation_warnings, 1u, memory_order_relaxed);
        level = "WARN";
        break;
    case VK_DEBUG_UTILS_MESSAGE_SEVERITY_INFO_BIT_EXT:
        atomic_fetch_add_explicit(&ctx->validation_info, 1u, memory_order_relaxed);
        level = "INFO";
        break;
    default:
        return VK_FALSE;
    }
    fprintf(stderr, "[hgfx-vk-validation %s] %s\n", level,
            cb && cb->pMessage ? cb->pMessage : "(null)");
    return VK_FALSE;
}

static VkFormat to_vk_format(uint32_t fmt) {
    switch (fmt) {
    case HGFX_FORMAT_RGBA8_UNORM:  return VK_FORMAT_R8G8B8A8_UNORM;
    case HGFX_FORMAT_RGBA8_SRGB:   return VK_FORMAT_R8G8B8A8_SRGB;
    case HGFX_FORMAT_BGRA8_UNORM:  return VK_FORMAT_B8G8R8A8_UNORM;
    case HGFX_FORMAT_BGRA8_SRGB:   return VK_FORMAT_B8G8R8A8_SRGB;
    case HGFX_FORMAT_R32_FLOAT:    return VK_FORMAT_R32_SFLOAT;
    case HGFX_FORMAT_D32_FLOAT:    return VK_FORMAT_D32_SFLOAT;
    case HGFX_FORMAT_R8_UNORM:     return VK_FORMAT_R8_UNORM;
    case HGFX_FORMAT_RGBA16_FLOAT: return VK_FORMAT_R16G16B16A16_SFLOAT;
    default:                       return VK_FORMAT_UNDEFINED;
    }
}

static int find_memory_type(
    const VkPhysicalDeviceMemoryProperties *mp,
    uint32_t type_bits,
    VkMemoryPropertyFlags required,
    VkMemoryPropertyFlags preferred)
{
    for (uint32_t i = 0; i < mp->memoryTypeCount; ++i) {
        if ((type_bits & (1u << i)) &&
            (mp->memoryTypes[i].propertyFlags & (required | preferred)) == (required | preferred))
        {
            return (int)i;
        }
    }
    for (uint32_t i = 0; i < mp->memoryTypeCount; ++i) {
        if ((type_bits & (1u << i)) &&
            (mp->memoryTypes[i].propertyFlags & required) == required)
        {
            return (int)i;
        }
    }
    return -1;
}

/* Parse SPIR-V OpEntryPoint (opcode 15) so Vulkan loads Slang's entrypoint name automatically */
static void spirv_extract_entry_name(const uint8_t *spv, uint64_t len, char *out, size_t out_cap) {
    snprintf(out, out_cap, "main");
    if (!spv || len < 20u || (len & 3u) != 0) return;
    const uint32_t *w = (const uint32_t *)spv;
    if (w[0] != 0x07230203u) return;
    uint64_t wc = len / 4u;
    uint64_t pos = 5u;
    while (pos < wc) {
        uint32_t hdr = w[pos];
        uint32_t op = hdr & 0xFFFFu;
        uint32_t cnt = hdr >> 16;
        if (cnt == 0 || pos + cnt > wc) break;
        if (op == 15u && cnt >= 4u) { /* OpEntryPoint */
            const char *name = (const char *)&w[pos + 3u];
            size_t max_bytes = (size_t)((cnt - 3u) * 4u);
            size_t n = strnlen(name, max_bytes);
            if (n > 0 && n < out_cap) {
                memcpy(out, name, n);
                out[n] = '\0';
            }
            return;
        }
        pos += cnt;
    }
}

static void vk_transition_image(
    HgfxContext *ctx, VkCommandBuffer cmd,
    VkImage img, VkImageAspectFlags aspect,
    VkImageLayout old_layout, VkImageLayout new_layout,
    VkPipelineStageFlags2 src_stage, VkAccessFlags2 src_access,
    VkPipelineStageFlags2 dst_stage, VkAccessFlags2 dst_access)
{
    if (old_layout == new_layout && src_access == 0) return;
    VkImageMemoryBarrier2 b;
    memset(&b, 0, sizeof(b));
    b.sType               = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
    b.srcStageMask        = src_stage;
    b.srcAccessMask       = src_access;
    b.dstStageMask        = dst_stage;
    b.dstAccessMask       = dst_access;
    b.oldLayout           = old_layout;
    b.newLayout           = new_layout;
    b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image               = img;
    b.subresourceRange.aspectMask     = aspect;
    b.subresourceRange.baseMipLevel   = 0;
    b.subresourceRange.levelCount     = VK_REMAINING_MIP_LEVELS;
    b.subresourceRange.baseArrayLayer = 0;
    b.subresourceRange.layerCount     = VK_REMAINING_ARRAY_LAYERS;

    VkDependencyInfo dep;
    memset(&dep, 0, sizeof(dep));
    dep.sType                   = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    dep.imageMemoryBarrierCount = 1;
    dep.pImageMemoryBarriers    = &b;
    ctx->fn.vkCmdPipelineBarrier2(cmd, &dep);
}

static void destroy_swapchain(HgfxContext *ctx) {
    if (!ctx->swapchain) return;
    for (uint32_t i = 0; i < ctx->swapchain_image_count; ++i) {
        if (ctx->swapchain_views[i]) {
            ctx->fn.vkDestroyImageView(ctx->device, ctx->swapchain_views[i], NULL);
            ctx->swapchain_views[i] = VK_NULL_HANDLE;
        }
        if (ctx->present_sems[i]) {
            ctx->fn.vkDestroySemaphore(ctx->device, ctx->present_sems[i], NULL);
            ctx->present_sems[i] = VK_NULL_HANDLE;
        }
    }
    ctx->fn.vkDestroySwapchainKHR(ctx->device, ctx->swapchain, NULL);
    ctx->swapchain = VK_NULL_HANDLE;
    ctx->swapchain_image_count = 0;
}

static int32_t create_swapchain(HgfxContext *ctx, uint32_t req_w, uint32_t req_h) {
    if (ctx->headless || !ctx->surface) return HGFX_OK;

    VkSurfaceCapabilitiesKHR caps;
    VkResult vr = ctx->fn.vkGetPhysicalDeviceSurfaceCapabilitiesKHR(ctx->phys, ctx->surface, &caps);
    if (vr != VK_SUCCESS) return vk_error(vr);

    uint32_t w = (caps.currentExtent.width != 0xFFFFFFFFu) ? caps.currentExtent.width : req_w;
    uint32_t h = (caps.currentExtent.height != 0xFFFFFFFFu) ? caps.currentExtent.height : req_h;
    if (w == 0 || h == 0) {
        return HGFX_STATUS_OCCLUDED;
    }

    uint32_t fmt_cnt = 0;
    ctx->fn.vkGetPhysicalDeviceSurfaceFormatsKHR(ctx->phys, ctx->surface, &fmt_cnt, NULL);
    if (fmt_cnt == 0) return HGFX_ERR_UNSUPPORTED;
    VkSurfaceFormatKHR *fmts = (VkSurfaceFormatKHR *)malloc(fmt_cnt * sizeof(*fmts));
    ctx->fn.vkGetPhysicalDeviceSurfaceFormatsKHR(ctx->phys, ctx->surface, &fmt_cnt, fmts);
    VkSurfaceFormatKHR chosen_fmt = fmts[0];
    for (uint32_t i = 0; i < fmt_cnt; ++i) {
        if (fmts[i].format == VK_FORMAT_B8G8R8A8_SRGB &&
            fmts[i].colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR)
        {
            chosen_fmt = fmts[i];
            break;
        }
    }
    free(fmts);

    uint32_t pm_cnt = 0;
    ctx->fn.vkGetPhysicalDeviceSurfacePresentModesKHR(ctx->phys, ctx->surface, &pm_cnt, NULL);
    VkPresentModeKHR *pms = (VkPresentModeKHR *)malloc((pm_cnt ? pm_cnt : 1u) * sizeof(*pms));
    ctx->fn.vkGetPhysicalDeviceSurfacePresentModesKHR(ctx->phys, ctx->surface, &pm_cnt, pms);
    int has_mailbox = 0, has_immediate = 0;
    for (uint32_t i = 0; i < pm_cnt; ++i) {
        if (pms[i] == VK_PRESENT_MODE_MAILBOX_KHR) has_mailbox = 1;
        if (pms[i] == VK_PRESENT_MODE_IMMEDIATE_KHR) has_immediate = 1;
    }
    free(pms);

    VkPresentModeKHR pm = VK_PRESENT_MODE_FIFO_KHR;
    if (ctx->present_mode == HGFX_PRESENT_IMMEDIATE_TEAR && has_immediate) {
        pm = VK_PRESENT_MODE_IMMEDIATE_KHR;
    } else if (ctx->present_mode == HGFX_PRESENT_LOW_LATENCY_PACED && has_mailbox) {
        pm = VK_PRESENT_MODE_MAILBOX_KHR;
    }

    uint32_t min_images = caps.minImageCount;
    /* MAILBOX needs >= 3 images */
    if (pm == VK_PRESENT_MODE_MAILBOX_KHR && min_images < 3u) min_images = 3u;
    if (caps.maxImageCount > 0 && min_images > caps.maxImageCount) min_images = caps.maxImageCount;
    if (min_images > HGFX_MAX_SWAPCHAIN_IMAGES) min_images = HGFX_MAX_SWAPCHAIN_IMAGES;

    VkSwapchainKHR old_sc = ctx->swapchain;
    VkSwapchainCreateInfoKHR sci;
    memset(&sci, 0, sizeof(sci));
    sci.sType            = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
    sci.surface          = ctx->surface;
    sci.minImageCount    = min_images;
    sci.imageFormat      = chosen_fmt.format;
    sci.imageColorSpace  = chosen_fmt.colorSpace;
    sci.imageExtent.width  = w;
    sci.imageExtent.height = h;
    sci.imageArrayLayers = 1;
    sci.imageUsage       = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    sci.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    sci.preTransform     = caps.currentTransform;
    sci.compositeAlpha   = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    sci.presentMode      = pm;
    sci.clipped          = VK_TRUE;
    sci.oldSwapchain     = old_sc;

    VkSwapchainKHR new_sc = VK_NULL_HANDLE;
    vr = ctx->fn.vkCreateSwapchainKHR(ctx->device, &sci, NULL, &new_sc);
    /* A failed creation retires the old swapchain too, so neither outcome may use it again. */
    destroy_swapchain(ctx);
    ctx->swapchain_needs_recreate = 1;
    if (vr != VK_SUCCESS) return vk_error(vr);

    ctx->swapchain = new_sc;
    ctx->swapchain_format = chosen_fmt.format;
    ctx->swapchain_w = w;
    ctx->swapchain_h = h;

    uint32_t img_cnt = HGFX_MAX_SWAPCHAIN_IMAGES;
    vr = ctx->fn.vkGetSwapchainImagesKHR(ctx->device, new_sc, &img_cnt, ctx->swapchain_images);
    if (vr != VK_SUCCESS) {
        destroy_swapchain(ctx);
        return vr == VK_INCOMPLETE ? HGFX_ERR_UNSUPPORTED : vk_error(vr);
    }
    ctx->swapchain_image_count = img_cnt;

    for (uint32_t i = 0; i < img_cnt; ++i) {
        VkImageViewCreateInfo ivci;
        memset(&ivci, 0, sizeof(ivci));
        ivci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        ivci.image = ctx->swapchain_images[i];
        ivci.viewType = VK_IMAGE_VIEW_TYPE_2D;
        ivci.format = chosen_fmt.format;
        ivci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        ivci.subresourceRange.levelCount = 1;
        ivci.subresourceRange.layerCount = 1;
        vr = ctx->fn.vkCreateImageView(ctx->device, &ivci, NULL, &ctx->swapchain_views[i]);
        ctx->swapchain_layouts[i] = VK_IMAGE_LAYOUT_UNDEFINED;

        VkSemaphoreCreateInfo smci;
        memset(&smci, 0, sizeof(smci));
        smci.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
        if (vr == VK_SUCCESS) {
            vr = ctx->fn.vkCreateSemaphore(ctx->device, &smci, NULL, &ctx->present_sems[i]);
        }
        if (vr != VK_SUCCESS) {
            destroy_swapchain(ctx);
            return vk_error(vr);
        }
    }

    for (uint32_t slot = 0; slot < HGFX_FRAMES_IN_FLIGHT; ++slot) {
        if (!(ctx->abandoned_acquires & (1u << slot))) continue;
        VkSemaphoreCreateInfo smci;
        memset(&smci, 0, sizeof(smci));
        smci.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
        VkSemaphore fresh = VK_NULL_HANDLE;
        vr = ctx->fn.vkCreateSemaphore(ctx->device, &smci, NULL, &fresh);
        if (vr != VK_SUCCESS) {
            destroy_swapchain(ctx);
            return vk_error(vr);
        }
        ctx->fn.vkDestroySemaphore(ctx->device, ctx->acquire_sems[slot], NULL);
        ctx->acquire_sems[slot] = fresh;
        ctx->abandoned_acquires &= ~(1u << slot);
    }

#ifdef VK_EXT_present_timing
    if (ctx->has_present_timing && ctx->fn.vkSetSwapchainPresentTimingQueueSizeEXT) {
        ctx->fn.vkSetSwapchainPresentTimingQueueSizeEXT(ctx->device, new_sc, 8u);
        if (ctx->fn.vkGetSwapchainTimingPropertiesEXT) {
            VkSwapchainTimingPropertiesEXT tp;
            memset(&tp, 0, sizeof(tp));
            tp.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_TIMING_PROPERTIES_EXT;
            uint64_t counter = 0;
            if (ctx->fn.vkGetSwapchainTimingPropertiesEXT(ctx->device, new_sc, &tp, &counter) == VK_SUCCESS &&
                tp.refreshDuration > 0)
            {
                ctx->pacer.refresh_period_ns = tp.refreshDuration;
            }
        }
    }
#endif
    ctx->swapchain_needs_recreate = 0;
    return HGFX_OK;
}

static int has_inst_ext(const VkExtensionProperties *exts, uint32_t n, const char *name) {
    for (uint32_t i = 0; i < n; ++i) {
        if (strcmp(exts[i].extensionName, name) == 0) return 1;
    }
    return 0;
}

static int has_layer(const VkLayerProperties *layers, uint32_t n, const char *name) {
    for (uint32_t i = 0; i < n; ++i) {
        if (strcmp(layers[i].layerName, name) == 0) return 1;
    }
    return 0;
}

void *hgfx_create(
    uint32_t width, uint32_t height, uint32_t flags,
    const uint8_t *title_utf8, uint64_t title_len,
    const uint8_t *pso_cache_ptr, uint64_t pso_cache_len)
{
    hgfx_clear_create_error();
    HgfxContext *ctx = (HgfxContext *)calloc(1, sizeof(HgfxContext));
    if (!ctx) return NULL;
    atomic_init(&ctx->refcount, 1u);
    atomic_init(&ctx->validation_errors, 0u);
    atomic_init(&ctx->validation_warnings, 0u);
    atomic_init(&ctx->validation_info, 0u);
    ctx->headless     = (flags & HGFX_FLAG_HEADLESS) ? 1 : 0;
    ctx->headless_scale_x120 = 120u;
    ctx->create_flags = flags;
    ctx->present_mode = HGFX_PRESENT_LOW_LATENCY_PACED;
    ctx->next_buf_slot = 1u;
    ctx->next_tex_slot = 1u;
    ctx->next_pso_slot = 1u;
    ctx->swapchain_w   = width ? width : 1280u;
    ctx->swapchain_h   = height ? height : 720u;
    hgfx_pacer_init(&ctx->pacer, 16666667ull);

    if (!ctx->headless) {
        char title_buf[256];
        size_t tlen = (title_utf8 && title_len > 0) ? (size_t)(title_len < 255u ? title_len : 255u) : 0u;
        if (tlen > 0) {
            memcpy(title_buf, title_utf8, tlen);
            title_buf[tlen] = '\0';
        } else {
            snprintf(title_buf, sizeof(title_buf), "hgfx");
        }
        ctx->window = hgfx_win_create(width, height, title_buf, &ctx->input);
        if (!ctx->window) {
            free(ctx);
            return NULL;
        }
    }

    uint32_t api_ver = 0;
    if (vkEnumerateInstanceVersion(&api_ver) != VK_SUCCESS || api_ver < VK_API_VERSION_1_3) {
        hgfx_destroy(ctx);
        return NULL;
    }

    uint32_t iext_cnt = 0;
    vkEnumerateInstanceExtensionProperties(NULL, &iext_cnt, NULL);
    VkExtensionProperties *iexts = (VkExtensionProperties *)calloc(iext_cnt ? iext_cnt : 1u, sizeof(*iexts));
    vkEnumerateInstanceExtensionProperties(NULL, &iext_cnt, iexts);

    uint32_t layer_cnt = 0;
    vkEnumerateInstanceLayerProperties(&layer_cnt, NULL);
    VkLayerProperties *layers = (VkLayerProperties *)calloc(layer_cnt ? layer_cnt : 1u, sizeof(*layers));
    vkEnumerateInstanceLayerProperties(&layer_cnt, layers);

    const char *req_iexts[8];
    uint32_t req_iext_cnt = 0;
    if (!ctx->headless) {
        req_iexts[req_iext_cnt++] = VK_KHR_SURFACE_EXTENSION_NAME;
        req_iexts[req_iext_cnt++] = VK_KHR_WAYLAND_SURFACE_EXTENSION_NAME;
    }
    int enable_info = (flags & HGFX_FLAG_VALIDATION_INFO) != 0;
    int enable_validation = ((flags & HGFX_FLAG_VALIDATION) || enable_info) &&
                            has_layer(layers, layer_cnt, "VK_LAYER_KHRONOS_validation");
    int enable_debug_utils = enable_validation &&
                             has_inst_ext(iexts, iext_cnt, VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
    if (enable_debug_utils) {
        req_iexts[req_iext_cnt++] = VK_EXT_DEBUG_UTILS_EXTENSION_NAME;
    }
    int enable_val_features = 0;
    if (enable_validation) {
        enable_val_features = has_inst_ext(iexts, iext_cnt, VK_EXT_VALIDATION_FEATURES_EXTENSION_NAME);
        if (!enable_val_features) {
            uint32_t vext_cnt = 0;
            vkEnumerateInstanceExtensionProperties("VK_LAYER_KHRONOS_validation", &vext_cnt, NULL);
            if (vext_cnt > 0) {
                VkExtensionProperties *vexts = (VkExtensionProperties *)calloc(vext_cnt, sizeof(*vexts));
                if (vexts) {
                    vkEnumerateInstanceExtensionProperties("VK_LAYER_KHRONOS_validation", &vext_cnt, vexts);
                    enable_val_features = has_inst_ext(vexts, vext_cnt, VK_EXT_VALIDATION_FEATURES_EXTENSION_NAME);
                    free(vexts);
                }
            }
        }
    }
    if (enable_val_features) {
        req_iexts[req_iext_cnt++] = VK_EXT_VALIDATION_FEATURES_EXTENSION_NAME;
    }

    const char *req_layers[1] = { "VK_LAYER_KHRONOS_validation" };

    VkApplicationInfo app;
    memset(&app, 0, sizeof(app));
    app.sType              = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    app.pApplicationName   = "hgfx";
    app.applicationVersion = VK_MAKE_VERSION(1, 0, 0);
    app.pEngineName        = "hirsel.ai/gfx";
    app.engineVersion      = VK_MAKE_VERSION(1, 0, 0);
    app.apiVersion         = VK_API_VERSION_1_3;

    VkValidationFeatureEnableEXT val_enables[1] = {
        VK_VALIDATION_FEATURE_ENABLE_SYNCHRONIZATION_VALIDATION_EXT
    };
    VkValidationFeaturesEXT val_feat;
    memset(&val_feat, 0, sizeof(val_feat));
    val_feat.sType                         = VK_STRUCTURE_TYPE_VALIDATION_FEATURES_EXT;
    val_feat.enabledValidationFeatureCount = 1;
    val_feat.pEnabledValidationFeatures    = val_enables;

    VkInstanceCreateInfo ici;
    memset(&ici, 0, sizeof(ici));
    ici.sType                   = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    ici.pApplicationInfo        = &app;
    ici.enabledExtensionCount   = req_iext_cnt;
    ici.ppEnabledExtensionNames = req_iexts;
    ici.enabledLayerCount       = enable_validation ? 1u : 0u;
    ici.ppEnabledLayerNames     = enable_validation ? req_layers : NULL;
    ici.pNext                   = enable_val_features ? &val_feat : NULL;

    VkResult vr = vkCreateInstance(&ici, NULL, &ctx->instance);
    free(iexts);
    free(layers);
    if (vr != VK_SUCCESS) {
        hgfx_destroy(ctx);
        return NULL;
    }

    HGFX_VK_LOAD_INST(ctx, vkDestroyInstance);
    HGFX_VK_LOAD_INST(ctx, vkEnumeratePhysicalDevices);
    HGFX_VK_LOAD_INST(ctx, vkGetPhysicalDeviceProperties);
    HGFX_VK_LOAD_INST(ctx, vkGetPhysicalDeviceFeatures2);
    HGFX_VK_LOAD_INST(ctx, vkGetPhysicalDeviceMemoryProperties);
    HGFX_VK_LOAD_INST(ctx, vkGetPhysicalDeviceQueueFamilyProperties);
    HGFX_VK_LOAD_INST(ctx, vkEnumerateDeviceExtensionProperties);
    HGFX_VK_LOAD_INST(ctx, vkCreateDevice);
    HGFX_VK_LOAD_INST(ctx, vkCreateWaylandSurfaceKHR);
    HGFX_VK_LOAD_INST(ctx, vkDestroySurfaceKHR);
    HGFX_VK_LOAD_INST(ctx, vkGetPhysicalDeviceSurfaceSupportKHR);
    HGFX_VK_LOAD_INST(ctx, vkGetPhysicalDeviceSurfaceCapabilitiesKHR);
    HGFX_VK_LOAD_INST(ctx, vkGetPhysicalDeviceSurfaceFormatsKHR);
    HGFX_VK_LOAD_INST(ctx, vkGetPhysicalDeviceSurfacePresentModesKHR);
    HGFX_VK_LOAD_INST(ctx, vkCreateDebugUtilsMessengerEXT);
    HGFX_VK_LOAD_INST(ctx, vkDestroyDebugUtilsMessengerEXT);

    if (enable_debug_utils && ctx->fn.vkCreateDebugUtilsMessengerEXT &&
        ctx->fn.vkDestroyDebugUtilsMessengerEXT) {
        VkDebugUtilsMessengerCreateInfoEXT dmci;
        memset(&dmci, 0, sizeof(dmci));
        dmci.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT;
        dmci.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT |
                               VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT;
        if (enable_info) dmci.messageSeverity |= VK_DEBUG_UTILS_MESSAGE_SEVERITY_INFO_BIT_EXT;
        dmci.messageType     = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT |
                               VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
                               VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
        dmci.pfnUserCallback = hgfx_vk_debug_cb;
        dmci.pUserData       = ctx;
        VkDebugUtilsMessengerEXT messenger;
        if (ctx->fn.vkCreateDebugUtilsMessengerEXT(ctx->instance, &dmci, NULL, &messenger) == VK_SUCCESS) {
            ctx->debug_messenger = messenger;
            ctx->validation_info_enabled = (uint64_t)enable_info;
        }
    }

    if (!ctx->headless) {
        VkWaylandSurfaceCreateInfoKHR wsci;
        memset(&wsci, 0, sizeof(wsci));
        wsci.sType   = VK_STRUCTURE_TYPE_WAYLAND_SURFACE_CREATE_INFO_KHR;
        wsci.display = hgfx_win_wayland_display(ctx->window);
        wsci.surface = hgfx_win_wayland_surface(ctx->window);
        if (ctx->fn.vkCreateWaylandSurfaceKHR(ctx->instance, &wsci, NULL, &ctx->surface) != VK_SUCCESS) {
            hgfx_destroy(ctx);
            return NULL;
        }
    }

    uint32_t pd_cnt = 0;
    ctx->fn.vkEnumeratePhysicalDevices(ctx->instance, &pd_cnt, NULL);
    if (pd_cnt == 0) {
        hgfx_destroy(ctx);
        return NULL;
    }
    VkPhysicalDevice *pds = (VkPhysicalDevice *)malloc(pd_cnt * sizeof(*pds));
    ctx->fn.vkEnumeratePhysicalDevices(ctx->instance, &pd_cnt, pds);

    /* Prefer discrete -> integrated -> CPU (lavapipe) with Vulkan 1.3 support */
    int best_score = -1;
    for (uint32_t i = 0; i < pd_cnt; ++i) {
        VkPhysicalDeviceProperties props;
        ctx->fn.vkGetPhysicalDeviceProperties(pds[i], &props);
        if (props.apiVersion < VK_API_VERSION_1_3) continue;

        uint32_t qf_cnt = 0;
        ctx->fn.vkGetPhysicalDeviceQueueFamilyProperties(pds[i], &qf_cnt, NULL);
        VkQueueFamilyProperties *qfs = (VkQueueFamilyProperties *)malloc(qf_cnt * sizeof(*qfs));
        ctx->fn.vkGetPhysicalDeviceQueueFamilyProperties(pds[i], &qf_cnt, qfs);
        int found_qf = -1;
        for (uint32_t q = 0; q < qf_cnt; ++q) {
            if ((qfs[q].queueFlags & (VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT)) !=
                (VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT))
            {
                continue;
            }
            if (!ctx->headless) {
                VkBool32 sup = VK_FALSE;
                ctx->fn.vkGetPhysicalDeviceSurfaceSupportKHR(pds[i], q, ctx->surface, &sup);
                if (!sup) continue;
            }
            found_qf = (int)q;
            break;
        }
        free(qfs);
        if (found_qf < 0) continue;

        int score = 10;
        if (props.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) score = 100;
        else if (props.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU) score = 50;
        if (score > best_score) {
            best_score = score;
            ctx->phys = pds[i];
            ctx->phys_props = props;
            ctx->queue_family = (uint32_t)found_qf;
        }
    }
    free(pds);
    if (!ctx->phys) {
        hgfx_destroy(ctx);
        return NULL;
    }

    ctx->fn.vkGetPhysicalDeviceMemoryProperties(ctx->phys, &ctx->mem_props);

    /* Query Vulkan 1.2 + 1.3 features */
    VkPhysicalDeviceVulkan13Features feat13;
    memset(&feat13, 0, sizeof(feat13));
    feat13.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES;

    VkPhysicalDeviceVulkan12Features feat12;
    memset(&feat12, 0, sizeof(feat12));
    feat12.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
    feat12.pNext = &feat13;

    VkPhysicalDeviceFeatures2 feat2;
    memset(&feat2, 0, sizeof(feat2));
    feat2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
    VkPhysicalDeviceVulkan11Features feat11 = {0};
    feat11.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES;
    feat11.pNext = &feat12;
    feat2.pNext = &feat11;
    ctx->fn.vkGetPhysicalDeviceFeatures2(ctx->phys, &feat2);

    if (!feat13.dynamicRendering || !feat13.synchronization2 || !feat12.timelineSemaphore ||
        !feat12.descriptorIndexing ||
        ((flags & HGFX_FLAG_SHADER_F16) && (!feat12.shaderFloat16 || !feat11.storageBuffer16BitAccess)))
    {
        hgfx_destroy(ctx);
        return NULL;
    }

    /* Check device extensions */
    uint32_t dext_cnt = 0;
    ctx->fn.vkEnumerateDeviceExtensionProperties(ctx->phys, NULL, &dext_cnt, NULL);
    VkExtensionProperties *dexts = (VkExtensionProperties *)calloc(dext_cnt ? dext_cnt : 1u, sizeof(*dexts));
    ctx->fn.vkEnumerateDeviceExtensionProperties(ctx->phys, NULL, &dext_cnt, dexts);

    const char *req_dexts[8];
    uint32_t req_dext_cnt = 0;
    if (!ctx->headless) {
        req_dexts[req_dext_cnt++] = VK_KHR_SWAPCHAIN_EXTENSION_NAME;
    }
#ifdef VK_EXT_present_timing
    if (!ctx->headless && has_inst_ext(dexts, dext_cnt, VK_EXT_PRESENT_TIMING_EXTENSION_NAME)) {
        req_dexts[req_dext_cnt++] = VK_EXT_PRESENT_TIMING_EXTENSION_NAME;
        ctx->has_present_timing = 1;
        ctx->caps_bits |= HGFX_CAP_PRESENT_TIMING;
    }
#endif
    if (has_inst_ext(dexts, dext_cnt, VK_EXT_GRAPHICS_PIPELINE_LIBRARY_EXTENSION_NAME)) {
        ctx->caps_bits |= HGFX_CAP_PIPELINE_LIBRARY;
    }
    free(dexts);

    VkPhysicalDeviceVulkan13Features en13;
    memset(&en13, 0, sizeof(en13));
    en13.sType            = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES;
    en13.dynamicRendering = VK_TRUE;
    en13.synchronization2 = VK_TRUE;

    VkPhysicalDeviceVulkan12Features en12;
    memset(&en12, 0, sizeof(en12));
    en12.sType                                    = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
    en12.pNext                                    = &en13;
    en12.timelineSemaphore                        = VK_TRUE;
    en12.descriptorIndexing                       = VK_TRUE;
    en12.runtimeDescriptorArray                   = feat12.runtimeDescriptorArray;
    en12.descriptorBindingPartiallyBound          = feat12.descriptorBindingPartiallyBound;
    en12.descriptorBindingUpdateUnusedWhilePending = feat12.descriptorBindingUpdateUnusedWhilePending;
    en12.descriptorBindingStorageBufferUpdateAfterBind = feat12.descriptorBindingStorageBufferUpdateAfterBind;
    en12.descriptorBindingSampledImageUpdateAfterBind  = feat12.descriptorBindingSampledImageUpdateAfterBind;
    en12.shaderStorageBufferArrayNonUniformIndexing    = feat12.shaderStorageBufferArrayNonUniformIndexing;
    en12.shaderSampledImageArrayNonUniformIndexing     = feat12.shaderSampledImageArrayNonUniformIndexing;
    en12.scalarBlockLayout                        = feat12.scalarBlockLayout;
    en12.drawIndirectCount                        = feat12.drawIndirectCount;
    en12.bufferDeviceAddress                      = feat12.bufferDeviceAddress;
    if (en12.drawIndirectCount) {
        ctx->has_draw_indirect_count = 1;
        ctx->caps_bits |= HGFX_CAP_DRAW_INDIRECT_COUNT;
    }
    ctx->caps_bits |= HGFX_CAP_ALPHA_TO_COVERAGE | HGFX_CAP_MSAA_4X;
    if (ctx->headless) ctx->caps_bits |= HGFX_CAP_HEADLESS;

    VkPhysicalDeviceVulkan11Features en11;
    memset(&en11, 0, sizeof(en11));
    en11.sType                = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES;
    en11.pNext                = &en12;
    en11.shaderDrawParameters = VK_TRUE;
    if (flags & HGFX_FLAG_SHADER_F16) {
        en11.storageBuffer16BitAccess = VK_TRUE;
        en12.shaderFloat16 = VK_TRUE;
    }

    VkPhysicalDeviceFeatures2 en2;
    memset(&en2, 0, sizeof(en2));
    en2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
    en2.pNext = &en11;
    en2.features.multiDrawIndirect = feat2.features.multiDrawIndirect;

    float qprio = 1.0f;
    VkDeviceQueueCreateInfo dqci;
    memset(&dqci, 0, sizeof(dqci));
    dqci.sType            = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
    dqci.queueFamilyIndex = ctx->queue_family;
    dqci.queueCount       = 1;
    dqci.pQueuePriorities = &qprio;

    VkDeviceCreateInfo dci;
    memset(&dci, 0, sizeof(dci));
    dci.sType                   = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
    dci.pNext                   = &en2;
    dci.queueCreateInfoCount    = 1;
    dci.pQueueCreateInfos       = &dqci;
    dci.enabledExtensionCount   = req_dext_cnt;
    dci.ppEnabledExtensionNames = req_dexts;

    if (ctx->fn.vkCreateDevice(ctx->phys, &dci, NULL, &ctx->device) != VK_SUCCESS) {
        hgfx_destroy(ctx);
        return NULL;
    }

    HGFX_VK_LOAD_DEV(ctx, vkDestroyDevice);
    HGFX_VK_LOAD_DEV(ctx, vkGetDeviceQueue);
    HGFX_VK_LOAD_DEV(ctx, vkDeviceWaitIdle);
    HGFX_VK_LOAD_DEV(ctx, vkCreateCommandPool);
    HGFX_VK_LOAD_DEV(ctx, vkDestroyCommandPool);
    HGFX_VK_LOAD_DEV(ctx, vkResetCommandPool);
    HGFX_VK_LOAD_DEV(ctx, vkAllocateCommandBuffers);
    HGFX_VK_LOAD_DEV(ctx, vkBeginCommandBuffer);
    HGFX_VK_LOAD_DEV(ctx, vkEndCommandBuffer);
    HGFX_VK_LOAD_DEV(ctx, vkQueueSubmit2);
    HGFX_VK_LOAD_DEV(ctx, vkCreateSemaphore);
    HGFX_VK_LOAD_DEV(ctx, vkDestroySemaphore);
    HGFX_VK_LOAD_DEV(ctx, vkWaitSemaphores);
    HGFX_VK_LOAD_DEV(ctx, vkGetSemaphoreCounterValue);
    HGFX_VK_LOAD_DEV(ctx, vkCreateBuffer);
    HGFX_VK_LOAD_DEV(ctx, vkDestroyBuffer);
    HGFX_VK_LOAD_DEV(ctx, vkGetBufferMemoryRequirements);
    HGFX_VK_LOAD_DEV(ctx, vkBindBufferMemory);
    HGFX_VK_LOAD_DEV(ctx, vkAllocateMemory);
    HGFX_VK_LOAD_DEV(ctx, vkFreeMemory);
    HGFX_VK_LOAD_DEV(ctx, vkMapMemory);
    HGFX_VK_LOAD_DEV(ctx, vkUnmapMemory);
    HGFX_VK_LOAD_DEV(ctx, vkCreateImage);
    HGFX_VK_LOAD_DEV(ctx, vkDestroyImage);
    HGFX_VK_LOAD_DEV(ctx, vkGetImageMemoryRequirements);
    HGFX_VK_LOAD_DEV(ctx, vkBindImageMemory);
    HGFX_VK_LOAD_DEV(ctx, vkCreateImageView);
    HGFX_VK_LOAD_DEV(ctx, vkDestroyImageView);
    HGFX_VK_LOAD_DEV(ctx, vkCreateSampler);
    HGFX_VK_LOAD_DEV(ctx, vkDestroySampler);
    HGFX_VK_LOAD_DEV(ctx, vkCreateDescriptorSetLayout);
    HGFX_VK_LOAD_DEV(ctx, vkDestroyDescriptorSetLayout);
    HGFX_VK_LOAD_DEV(ctx, vkCreateDescriptorPool);
    HGFX_VK_LOAD_DEV(ctx, vkDestroyDescriptorPool);
    HGFX_VK_LOAD_DEV(ctx, vkAllocateDescriptorSets);
    HGFX_VK_LOAD_DEV(ctx, vkUpdateDescriptorSets);
    HGFX_VK_LOAD_DEV(ctx, vkCreatePipelineLayout);
    HGFX_VK_LOAD_DEV(ctx, vkDestroyPipelineLayout);
    HGFX_VK_LOAD_DEV(ctx, vkCreatePipelineCache);
    HGFX_VK_LOAD_DEV(ctx, vkDestroyPipelineCache);
    HGFX_VK_LOAD_DEV(ctx, vkGetPipelineCacheData);
    HGFX_VK_LOAD_DEV(ctx, vkCreateShaderModule);
    HGFX_VK_LOAD_DEV(ctx, vkDestroyShaderModule);
    HGFX_VK_LOAD_DEV(ctx, vkCreateComputePipelines);
    HGFX_VK_LOAD_DEV(ctx, vkCreateGraphicsPipelines);
    HGFX_VK_LOAD_DEV(ctx, vkDestroyPipeline);
    HGFX_VK_LOAD_DEV(ctx, vkCreateQueryPool);
    HGFX_VK_LOAD_DEV(ctx, vkDestroyQueryPool);
    HGFX_VK_LOAD_DEV(ctx, vkCmdResetQueryPool);
    HGFX_VK_LOAD_DEV(ctx, vkCmdWriteTimestamp2);
    HGFX_VK_LOAD_DEV(ctx, vkCmdPipelineBarrier2);
    HGFX_VK_LOAD_DEV(ctx, vkCmdCopyBuffer);
    HGFX_VK_LOAD_DEV(ctx, vkCmdCopyBufferToImage);
    HGFX_VK_LOAD_DEV(ctx, vkCmdCopyImageToBuffer);
    HGFX_VK_LOAD_DEV(ctx, vkCmdFillBuffer);
    HGFX_VK_LOAD_DEV(ctx, vkCmdBindPipeline);
    HGFX_VK_LOAD_DEV(ctx, vkCmdBindDescriptorSets);
    HGFX_VK_LOAD_DEV(ctx, vkCmdPushConstants);
    HGFX_VK_LOAD_DEV(ctx, vkCmdDispatch);
    HGFX_VK_LOAD_DEV(ctx, vkCmdDispatchIndirect);
    HGFX_VK_LOAD_DEV(ctx, vkCmdBeginRendering);
    HGFX_VK_LOAD_DEV(ctx, vkCmdEndRendering);
    HGFX_VK_LOAD_DEV(ctx, vkCmdSetViewport);
    HGFX_VK_LOAD_DEV(ctx, vkCmdSetScissor);
    HGFX_VK_LOAD_DEV(ctx, vkCmdSetCullMode);
    HGFX_VK_LOAD_DEV(ctx, vkCmdSetFrontFace);
    HGFX_VK_LOAD_DEV(ctx, vkCmdSetDepthBias);
    HGFX_VK_LOAD_DEV(ctx, vkCmdBindIndexBuffer);
    HGFX_VK_LOAD_DEV(ctx, vkCmdDrawIndexed);
    HGFX_VK_LOAD_DEV(ctx, vkCmdDrawIndexedIndirect);
    HGFX_VK_LOAD_DEV(ctx, vkCmdDrawIndexedIndirectCount);
    HGFX_VK_LOAD_DEV(ctx, vkCreateSwapchainKHR);
    HGFX_VK_LOAD_DEV(ctx, vkDestroySwapchainKHR);
    HGFX_VK_LOAD_DEV(ctx, vkGetSwapchainImagesKHR);
    HGFX_VK_LOAD_DEV(ctx, vkAcquireNextImageKHR);
    HGFX_VK_LOAD_DEV(ctx, vkQueuePresentKHR);
#ifdef VK_EXT_present_timing
    if (ctx->has_present_timing) {
        HGFX_VK_LOAD_DEV(ctx, vkSetSwapchainPresentTimingQueueSizeEXT);
        HGFX_VK_LOAD_DEV(ctx, vkGetSwapchainTimingPropertiesEXT);
        HGFX_VK_LOAD_DEV(ctx, vkGetPastPresentationTimingEXT);
    }
#endif

    ctx->fn.vkGetDeviceQueue(ctx->device, ctx->queue_family, 0, &ctx->queue);

    /* Timeline semaphore (replaces per-frame fences) */
    VkSemaphoreTypeCreateInfo stci;
    memset(&stci, 0, sizeof(stci));
    stci.sType         = VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO;
    stci.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
    stci.initialValue  = 0;

    VkSemaphoreCreateInfo sci;
    memset(&sci, 0, sizeof(sci));
    sci.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
    sci.pNext = &stci;
    ctx->fn.vkCreateSemaphore(ctx->device, &sci, NULL, &ctx->timeline_sem);

    /* Per-frame command pools + acquire semaphores */
    for (uint32_t i = 0; i < HGFX_FRAMES_IN_FLIGHT; ++i) {
        VkCommandPoolCreateInfo cpci;
        memset(&cpci, 0, sizeof(cpci));
        cpci.sType            = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
        cpci.flags            = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
        cpci.queueFamilyIndex = ctx->queue_family;
        ctx->fn.vkCreateCommandPool(ctx->device, &cpci, NULL, &ctx->cmd_pools[i]);

        VkCommandBufferAllocateInfo cbai;
        memset(&cbai, 0, sizeof(cbai));
        cbai.sType              = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        cbai.commandPool        = ctx->cmd_pools[i];
        cbai.level              = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        cbai.commandBufferCount = 1;
        ctx->fn.vkAllocateCommandBuffers(ctx->device, &cbai, &ctx->cmd_bufs[i]);

        VkSemaphoreCreateInfo asci;
        memset(&asci, 0, sizeof(asci));
        asci.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
        ctx->fn.vkCreateSemaphore(ctx->device, &asci, NULL, &ctx->acquire_sems[i]);
    }

    /* Pipeline cache */
    VkPipelineCacheCreateInfo pcci;
    memset(&pcci, 0, sizeof(pcci));
    pcci.sType           = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO;
    pcci.initialDataSize = (pso_cache_ptr && pso_cache_len > 0) ? (size_t)pso_cache_len : 0u;
    pcci.pInitialData    = (pso_cache_ptr && pso_cache_len > 0) ? pso_cache_ptr : NULL;
    ctx->fn.vkCreatePipelineCache(ctx->device, &pcci, NULL, &ctx->pipe_cache);

    /* Global Set 0 Bindless Descriptor Set Layout:
     *   binding 0: STORAGE_BUFFER[4096]
     *   binding 1: SAMPLED_IMAGE[4096]
     *   binding 2: SAMPLER[32]
     */
    VkDescriptorSetLayoutBinding bindings[3];
    memset(bindings, 0, sizeof(bindings));
    bindings[0].binding         = 0;
    bindings[0].descriptorType  = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    bindings[0].descriptorCount = HGFX_MAX_BUFFERS;
    bindings[0].stageFlags      = VK_SHADER_STAGE_ALL;

    bindings[1].binding         = 1;
    bindings[1].descriptorType  = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
    bindings[1].descriptorCount = HGFX_MAX_TEXTURES;
    bindings[1].stageFlags      = VK_SHADER_STAGE_ALL;

    bindings[2].binding         = 2;
    bindings[2].descriptorType  = VK_DESCRIPTOR_TYPE_SAMPLER;
    bindings[2].descriptorCount = 32u;
    bindings[2].stageFlags      = VK_SHADER_STAGE_ALL;

    VkDescriptorBindingFlags bflags[3] = {
        VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT | VK_DESCRIPTOR_BINDING_UPDATE_AFTER_BIND_BIT,
        VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT | VK_DESCRIPTOR_BINDING_UPDATE_AFTER_BIND_BIT,
        VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT
    };
    VkDescriptorSetLayoutBindingFlagsCreateInfo bfci;
    memset(&bfci, 0, sizeof(bfci));
    bfci.sType         = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO;
    bfci.bindingCount  = 3;
    bfci.pBindingFlags = bflags;

    VkDescriptorSetLayoutCreateInfo dslci;
    memset(&dslci, 0, sizeof(dslci));
    dslci.sType        = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    dslci.pNext        = &bfci;
    dslci.flags        = VK_DESCRIPTOR_SET_LAYOUT_CREATE_UPDATE_AFTER_BIND_POOL_BIT;
    dslci.bindingCount = 3;
    dslci.pBindings    = bindings;
    ctx->fn.vkCreateDescriptorSetLayout(ctx->device, &dslci, NULL, &ctx->desc_layout);

    VkDescriptorPoolSize psizes[3] = {
        { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, HGFX_MAX_BUFFERS },
        { VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,  HGFX_MAX_TEXTURES },
        { VK_DESCRIPTOR_TYPE_SAMPLER,        32u },
    };
    VkDescriptorPoolCreateInfo dpci;
    memset(&dpci, 0, sizeof(dpci));
    dpci.sType         = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    dpci.flags         = VK_DESCRIPTOR_POOL_CREATE_UPDATE_AFTER_BIND_BIT;
    dpci.maxSets       = 1;
    dpci.poolSizeCount = 3;
    dpci.pPoolSizes    = psizes;
    ctx->fn.vkCreateDescriptorPool(ctx->device, &dpci, NULL, &ctx->desc_pool);

    VkDescriptorSetAllocateInfo dsai;
    memset(&dsai, 0, sizeof(dsai));
    dsai.sType              = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    dsai.descriptorPool     = ctx->desc_pool;
    dsai.descriptorSetCount = 1;
    dsai.pSetLayouts        = &ctx->desc_layout;
    ctx->fn.vkAllocateDescriptorSets(ctx->device, &dsai, &ctx->desc_set);

    /* Default linear & nearest samplers at slots 0 and 1 */
    for (uint32_t s = 0; s < 2u; ++s) {
        VkSamplerCreateInfo smci;
        memset(&smci, 0, sizeof(smci));
        smci.sType        = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
        smci.magFilter    = (s == 0u) ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
        smci.minFilter    = (s == 0u) ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
        smci.mipmapMode   = VK_SAMPLER_MIPMAP_MODE_LINEAR;
        smci.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        smci.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        smci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        ctx->fn.vkCreateSampler(ctx->device, &smci, NULL, &ctx->samplers[s]);

        VkDescriptorImageInfo dii;
        memset(&dii, 0, sizeof(dii));
        dii.sampler = ctx->samplers[s];

        VkWriteDescriptorSet wds;
        memset(&wds, 0, sizeof(wds));
        wds.sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        wds.dstSet          = ctx->desc_set;
        wds.dstBinding      = 2;
        wds.dstArrayElement = s;
        wds.descriptorCount = 1;
        wds.descriptorType  = VK_DESCRIPTOR_TYPE_SAMPLER;
        wds.pImageInfo      = &dii;
        ctx->fn.vkUpdateDescriptorSets(ctx->device, 1, &wds, 0, NULL);
    }

    /* Global pipeline layout: Set 0 bindless + 128-byte push constants */
    VkPushConstantRange pcr;
    pcr.stageFlags = VK_SHADER_STAGE_ALL;
    pcr.offset     = 0;
    pcr.size       = 128u;

    VkPipelineLayoutCreateInfo plci;
    memset(&plci, 0, sizeof(plci));
    plci.sType                  = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    plci.setLayoutCount         = 1;
    plci.pSetLayouts            = &ctx->desc_layout;
    plci.pushConstantRangeCount = 1;
    plci.pPushConstantRanges    = &pcr;
    ctx->fn.vkCreatePipelineLayout(ctx->device, &plci, NULL, &ctx->pipe_layout);

    /* Timestamp query pool (64 queries per frame-in-flight slot) */
    VkQueryPoolCreateInfo qpci;
    memset(&qpci, 0, sizeof(qpci));
    qpci.sType      = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
    qpci.queryType  = VK_QUERY_TYPE_TIMESTAMP;
    qpci.queryCount = 64u * HGFX_FRAMES_IN_FLIGHT;
    ctx->fn.vkCreateQueryPool(ctx->device, &qpci, NULL, &ctx->timestamp_pool);

    /* Persistent mapped staging ring for DEVICE_ONLY uploads */
    VkBufferCreateInfo sbci;
    memset(&sbci, 0, sizeof(sbci));
    sbci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    sbci.size  = HGFX_STAGING_RING_SIZE;
    sbci.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    if (ctx->fn.vkCreateBuffer(ctx->device, &sbci, NULL, &ctx->staging_buf) == VK_SUCCESS) {
        VkMemoryRequirements mr;
        ctx->fn.vkGetBufferMemoryRequirements(ctx->device, ctx->staging_buf, &mr);
        int mt = find_memory_type(&ctx->mem_props, mr.memoryTypeBits,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
            VK_MEMORY_PROPERTY_HOST_CACHED_BIT);
        if (mt >= 0) {
            VkMemoryAllocateInfo mai;
            memset(&mai, 0, sizeof(mai));
            mai.sType           = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
            mai.allocationSize  = mr.size;
            mai.memoryTypeIndex = (uint32_t)mt;
            if (ctx->fn.vkAllocateMemory(ctx->device, &mai, NULL, &ctx->staging_mem) == VK_SUCCESS) {
                ctx->fn.vkBindBufferMemory(ctx->device, ctx->staging_buf, ctx->staging_mem, 0);
                ctx->fn.vkMapMemory(ctx->device, ctx->staging_mem, 0, VK_WHOLE_SIZE, 0, (void **)&ctx->staging_mapped);
            }
        }
    }

    if (!ctx->headless) {
        uint32_t pw = width, ph = height;
        hgfx_win_get_info(ctx->window, &pw, &ph, NULL, NULL, NULL, NULL);
        if (create_swapchain(ctx, pw, ph) < 0) {
            hgfx_destroy(ctx);
            return NULL;
        }
    }

    return ctx;
}

static void hgfx_ctx_finalize(HgfxContext *ctx) {
    if (ctx->device) {
        ctx->fn.vkDeviceWaitIdle(ctx->device);
        for (uint32_t slot = 0; slot < HGFX_FRAMES_IN_FLIGHT; ++slot) {
            release_frame_pipelines(ctx, slot);
        }
        release_retired(ctx, UINT64_MAX);
        destroy_swapchain(ctx);

        if (ctx->staging_mapped) ctx->fn.vkUnmapMemory(ctx->device, ctx->staging_mem);
        if (ctx->staging_buf)    ctx->fn.vkDestroyBuffer(ctx->device, ctx->staging_buf, NULL);
        if (ctx->staging_mem)    ctx->fn.vkFreeMemory(ctx->device, ctx->staging_mem, NULL);
        if (ctx->timestamp_pool) ctx->fn.vkDestroyQueryPool(ctx->device, ctx->timestamp_pool, NULL);
        for (uint32_t s = 0; s < 2u; ++s) {
            if (ctx->samplers[s]) ctx->fn.vkDestroySampler(ctx->device, ctx->samplers[s], NULL);
        }
        if (ctx->pipe_layout) ctx->fn.vkDestroyPipelineLayout(ctx->device, ctx->pipe_layout, NULL);
        if (ctx->pipe_cache)  ctx->fn.vkDestroyPipelineCache(ctx->device, ctx->pipe_cache, NULL);
        if (ctx->desc_pool)   ctx->fn.vkDestroyDescriptorPool(ctx->device, ctx->desc_pool, NULL);
        if (ctx->desc_layout) ctx->fn.vkDestroyDescriptorSetLayout(ctx->device, ctx->desc_layout, NULL);
        for (uint32_t i = 0; i < HGFX_FRAMES_IN_FLIGHT; ++i) {
            if (ctx->cmd_pools[i])    ctx->fn.vkDestroyCommandPool(ctx->device, ctx->cmd_pools[i], NULL);
            if (ctx->acquire_sems[i]) ctx->fn.vkDestroySemaphore(ctx->device, ctx->acquire_sems[i], NULL);
        }
        if (ctx->timeline_sem) ctx->fn.vkDestroySemaphore(ctx->device, ctx->timeline_sem, NULL);
        ctx->fn.vkDestroyDevice(ctx->device, NULL);
    }
    if (ctx->surface && ctx->instance) {
        ctx->fn.vkDestroySurfaceKHR(ctx->instance, ctx->surface, NULL);
    }
    if (ctx->debug_messenger && ctx->instance && ctx->fn.vkDestroyDebugUtilsMessengerEXT) {
        ctx->fn.vkDestroyDebugUtilsMessengerEXT(ctx->instance, ctx->debug_messenger, NULL);
    }
    if (ctx->instance) {
        ctx->fn.vkDestroyInstance(ctx->instance, NULL);
    }
    if (ctx->window) {
        hgfx_win_destroy(ctx->window);
    }
    free(ctx->pending_copies);
    free(ctx->copy_targets);
    free(ctx);
}

int32_t hgfx_destroy(void *ctx_handle) {
    HgfxContext *ctx = ctx_handle;
    if (!ctx) return HGFX_OK;
    if (ctx->device) {
        hgfx_wait_idle(ctx);
    }
    hgfx_ctx_release(ctx);
    return HGFX_OK;
}

int32_t hgfx_set_present_mode(void *ctx_handle, uint32_t mode) {
    HgfxContext *ctx = ctx_handle;
    if (!ctx) return HGFX_ERR_INVALID_ARG;
    if (mode > HGFX_PRESENT_FIFO_VSYNC) return HGFX_ERR_INVALID_ARG;
    if (ctx->present_mode != mode) {
        ctx->present_mode = mode;
        ctx->swapchain_needs_recreate = 1;
    }
    return HGFX_OK;
}

int32_t hgfx_get_displays(void *ctx_handle, uint32_t *out_u32, uint64_t out_len) {
    HgfxContext *ctx = ctx_handle;
    if (!ctx) return HGFX_ERR_INVALID_ARG;
    return hgfx_display_get_displays(ctx->window, out_u32, out_len);
}

int32_t hgfx_get_display_modes(void *ctx_handle, uint32_t display_id,
                               uint32_t *out_u32, uint64_t out_len) {
    HgfxContext *ctx = ctx_handle;
    if (!ctx) return HGFX_ERR_INVALID_ARG;
    return hgfx_display_get_modes(ctx->window, display_id, out_u32, out_len);
}

int32_t hgfx_set_window_placement(void *ctx_handle, uint32_t kind, uint32_t display_id,
                                  uint32_t width, uint32_t height, uint32_t refresh_mhz) {
    HgfxContext *ctx = ctx_handle;
    if (!ctx) return HGFX_ERR_INVALID_ARG;
    return hgfx_display_place(ctx->window, &ctx->input, kind, display_id, width, height,
                              refresh_mhz, &ctx->swapchain_w, &ctx->swapchain_h,
                              &ctx->headless_scale_x120);
}

int32_t hgfx_set_clipboard_text(void *ctx_handle, const uint8_t *text, uint64_t text_len) {
    HgfxContext *ctx = ctx_handle;
    if (!ctx) return HGFX_ERR_INVALID_ARG;
    return hgfx_clipboard_set(ctx->window, text, text_len);
}

int32_t hgfx_get_clipboard_text(void *ctx_handle, uint8_t *out, uint64_t out_len,
                                uint64_t *len_out, uint64_t len_words) {
    HgfxContext *ctx = ctx_handle;
    if (!ctx) return HGFX_ERR_INVALID_ARG;
    return hgfx_clipboard_get(ctx->window, out, out_len, len_out, len_words);
}

int32_t hgfx_set_cursor_locked(void *ctx_handle, uint32_t locked) {
    HgfxContext *ctx = ctx_handle;
    if (!ctx) return HGFX_ERR_INVALID_ARG;
    if (ctx->headless) return HGFX_OK;
    return hgfx_win_set_cursor_locked(ctx->window, locked);
}

int32_t hgfx_get_surface_info(void *ctx_handle, uint32_t *out_u32, uint64_t out_len) {
    HgfxContext *ctx = ctx_handle;
    if (!ctx || !out_u32 || out_len < 6u) return HGFX_ERR_INVALID_ARG;
    uint32_t pw = ctx->swapchain_w, ph = ctx->swapchain_h;
    uint32_t scale = ctx->headless_scale_x120, refresh = 60000u;
    if (ctx->window) {
        hgfx_win_get_info(ctx->window, &pw, &ph, &scale, &refresh, NULL, NULL);
    }
    out_u32[0] = pw;
    out_u32[1] = ph;
    out_u32[2] = scale;
    out_u32[3] = refresh;
    out_u32[4] = HGFX_BACKEND_VULKAN;
    out_u32[5] = ctx->caps_bits;
    return HGFX_OK;
}

int32_t hgfx_poll_input(
    void *ctx_handle,
    uint8_t *events_out, uint64_t events_cap,
    int64_t *raw_mouse_out, uint64_t raw_mouse_len)
{
    HgfxContext *ctx = ctx_handle;
    if (!ctx) return HGFX_ERR_INVALID_ARG;
    if (ctx->window) {
        int32_t rc = hgfx_win_poll(ctx->window);
        if (rc < 0) return rc;
    }
    if (raw_mouse_out && raw_mouse_len >= 6u) {
        hgfx_input_drain_mouse(&ctx->input, raw_mouse_out, raw_mouse_len);
    }
    return hgfx_input_drain_events(&ctx->input, events_out, events_cap);
}

int32_t hgfx_poll_pointer_samples(void *handle, uint8_t *samples, uint64_t sample_bytes,
                                   uint64_t *meta, uint64_t meta_words) {
    HgfxContext *ctx = handle;
    if (!ctx) return HGFX_ERR_INVALID_ARG;
    if (ctx->window) {
        int32_t rc = hgfx_win_poll(ctx->window);
        if (rc < 0) return rc;
    }
    return hgfx_pointer_drain(&ctx->input, samples, sample_bytes, meta, meta_words);
}

int32_t hgfx_drain_raw_mouse(void *ctx_handle, int64_t *raw_mouse_out, uint64_t raw_mouse_len) {
    HgfxContext *ctx = ctx_handle;
    if (!ctx) return HGFX_ERR_INVALID_ARG;
    return hgfx_input_drain_mouse(&ctx->input, raw_mouse_out, raw_mouse_len);
}

int32_t hgfx_load_shader_library(void *ctx_handle, const uint8_t *blob_ptr, uint64_t blob_len) {
    HgfxContext *ctx = ctx_handle;
    (void)blob_ptr; (void)blob_len;
    if (!ctx) return HGFX_ERR_INVALID_ARG;
    /* Vulkan takes SPIR-V per stage in create_*_pipeline; no-op here */
    return HGFX_OK;
}

static uint32_t alloc_pso_slot(HgfxContext *ctx, uint32_t requested) {
    if (requested > 0 && requested < HGFX_MAX_PIPELINES && ctx->pipelines[requested] == NULL) {
        return requested;
    }
    for (uint32_t i = 0; i < HGFX_MAX_PIPELINES - 1u; ++i) {
        uint32_t s = 1u + ((ctx->next_pso_slot - 1u + i) % (HGFX_MAX_PIPELINES - 1u));
        if (ctx->pipelines[s] == NULL) {
            ctx->next_pso_slot = s + 1u;
            return s;
        }
    }
    return 0;
}

void *hgfx_create_compute_pipeline(
    void *ctx_handle,
    const uint8_t *shader_or_entry, uint64_t shader_len,
    const uint32_t *spec_u32, uint64_t spec_len,
    uint32_t push_const_bytes)
{
    HgfxContext *ctx = ctx_handle;
    (void)push_const_bytes;
    if (!ctx || !shader_or_entry || shader_len == 0 || (shader_len & 3u) != 0) return NULL;
    uint32_t req_slot = (spec_u32 && spec_len >= 1u) ? spec_u32[0] : 0u;
    uint32_t slot = alloc_pso_slot(ctx, req_slot);
    if (slot == 0) return NULL;

    VkShaderModuleCreateInfo smci;
    memset(&smci, 0, sizeof(smci));
    smci.sType    = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    smci.codeSize = (size_t)shader_len;
    smci.pCode    = (const uint32_t *)shader_or_entry;

    VkShaderModule mod = VK_NULL_HANDLE;
    if (ctx->fn.vkCreateShaderModule(ctx->device, &smci, NULL, &mod) != VK_SUCCESS) {
        return NULL;
    }

    char entry[128];
    spirv_extract_entry_name(shader_or_entry, shader_len, entry, sizeof(entry));

    VkComputePipelineCreateInfo cpci;
    memset(&cpci, 0, sizeof(cpci));
    cpci.sType              = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
    cpci.stage.sType        = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    cpci.stage.stage        = VK_SHADER_STAGE_COMPUTE_BIT;
    cpci.stage.module       = mod;
    cpci.stage.pName        = entry;
    cpci.layout             = ctx->pipe_layout;

    VkPipeline pipe = VK_NULL_HANDLE;
    VkResult vr = ctx->fn.vkCreateComputePipelines(ctx->device, ctx->pipe_cache, 1, &cpci, NULL, &pipe);
    ctx->fn.vkDestroyShaderModule(ctx->device, mod, NULL);
    if (vr != VK_SUCCESS) return NULL;

    HgfxPipeline *pso = (HgfxPipeline *)calloc(1, sizeof(HgfxPipeline));
    if (!pso) {
        ctx->fn.vkDestroyPipeline(ctx->device, pipe, NULL);
        return NULL;
    }
    pso->ctx        = ctx;
    pso->pipeline   = pipe;
    pso->is_compute = 1;
    pso->slot_id    = slot;
    ctx->pipelines[slot] = pso;
    hgfx_ctx_retain(ctx);
    return pso;
}

void *hgfx_create_graphics_pipeline(
    void *ctx_handle,
    const uint8_t *vs_ptr, uint64_t vs_len,
    const uint8_t *fs_ptr, uint64_t fs_len,
    const uint32_t *desc_u32, uint64_t desc_len)
{
    HgfxContext *ctx = ctx_handle;
    if (!ctx || !vs_ptr || vs_len == 0 || (vs_len & 3u) != 0 ||
        !fs_ptr || fs_len == 0 || (fs_len & 3u) != 0 ||
        !desc_u32 || desc_len < 6u)
    {
        return NULL;
    }
    uint32_t slot = alloc_pso_slot(ctx, desc_u32[0]);
    if (slot == 0) return NULL;

    VkFormat color_fmt = to_vk_format(desc_u32[1]);
    VkFormat depth_fmt = to_vk_format(desc_u32[2]);
    uint32_t samples   = (desc_u32[3] == 4u) ? 4u : 1u;
    uint32_t flags     = desc_u32[4];

    VkShaderModule vs_mod = VK_NULL_HANDLE, fs_mod = VK_NULL_HANDLE;
    VkShaderModuleCreateInfo smci;
    memset(&smci, 0, sizeof(smci));
    smci.sType    = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    smci.codeSize = (size_t)vs_len;
    smci.pCode    = (const uint32_t *)vs_ptr;
    if (ctx->fn.vkCreateShaderModule(ctx->device, &smci, NULL, &vs_mod) != VK_SUCCESS) return NULL;

    smci.codeSize = (size_t)fs_len;
    smci.pCode    = (const uint32_t *)fs_ptr;
    if (ctx->fn.vkCreateShaderModule(ctx->device, &smci, NULL, &fs_mod) != VK_SUCCESS) {
        ctx->fn.vkDestroyShaderModule(ctx->device, vs_mod, NULL);
        return NULL;
    }

    char vs_entry[128], fs_entry[128];
    spirv_extract_entry_name(vs_ptr, vs_len, vs_entry, sizeof(vs_entry));
    spirv_extract_entry_name(fs_ptr, fs_len, fs_entry, sizeof(fs_entry));

    VkPipelineShaderStageCreateInfo stages[2];
    memset(stages, 0, sizeof(stages));
    stages[0].sType  = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage  = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vs_mod;
    stages[0].pName  = vs_entry;
    stages[1].sType  = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[1].stage  = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = fs_mod;
    stages[1].pName  = fs_entry;

    VkPipelineVertexInputStateCreateInfo vi;
    memset(&vi, 0, sizeof(vi));
    vi.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;

    VkPipelineInputAssemblyStateCreateInfo ia;
    memset(&ia, 0, sizeof(ia));
    ia.sType    = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

    VkPipelineViewportStateCreateInfo vp;
    memset(&vp, 0, sizeof(vp));
    vp.sType         = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    vp.viewportCount = 1;
    vp.scissorCount  = 1;

    VkPipelineRasterizationStateCreateInfo rs;
    memset(&rs, 0, sizeof(rs));
    rs.sType       = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    rs.polygonMode = VK_POLYGON_MODE_FILL;
    rs.cullMode    = (flags & HGFX_PSO_CULL_BACK)  ? VK_CULL_MODE_BACK_BIT :
                     (flags & HGFX_PSO_CULL_FRONT) ? VK_CULL_MODE_FRONT_BIT : VK_CULL_MODE_NONE;
    rs.frontFace       = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    rs.depthBiasEnable = (flags & HGFX_PSO_DEPTH_BIAS) ? VK_TRUE : VK_FALSE;
    rs.lineWidth       = 1.0f;

    VkPipelineMultisampleStateCreateInfo ms;
    memset(&ms, 0, sizeof(ms));
    ms.sType                 = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    ms.rasterizationSamples  = (samples == 4u) ? VK_SAMPLE_COUNT_4_BIT : VK_SAMPLE_COUNT_1_BIT;
    ms.alphaToCoverageEnable = (flags & HGFX_PSO_ALPHA_TO_COVERAGE) ? VK_TRUE : VK_FALSE;

    VkPipelineDepthStencilStateCreateInfo ds;
    memset(&ds, 0, sizeof(ds));
    ds.sType            = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    ds.depthTestEnable  = (flags & HGFX_PSO_DEPTH_TEST) ? VK_TRUE : VK_FALSE;
    ds.depthWriteEnable = (flags & HGFX_PSO_DEPTH_WRITE) ? VK_TRUE : VK_FALSE;
    ds.depthCompareOp   = (flags & HGFX_PSO_REVERSE_Z) ? VK_COMPARE_OP_GREATER_OR_EQUAL
                                                       : VK_COMPARE_OP_LESS_OR_EQUAL;

    VkPipelineColorBlendAttachmentState cba;
    memset(&cba, 0, sizeof(cba));
    cba.colorWriteMask      = 0xFu;
    cba.blendEnable         = (flags & HGFX_PSO_BLEND_ENABLE) ? VK_TRUE : VK_FALSE;
    cba.srcColorBlendFactor = (flags & HGFX_PSO_PREMULTIPLIED_ALPHA)
        ? VK_BLEND_FACTOR_ONE : VK_BLEND_FACTOR_SRC_ALPHA;
    cba.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    cba.colorBlendOp        = VK_BLEND_OP_ADD;
    cba.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    cba.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    cba.alphaBlendOp        = VK_BLEND_OP_ADD;

    VkPipelineColorBlendStateCreateInfo cb;
    memset(&cb, 0, sizeof(cb));
    cb.sType           = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    cb.attachmentCount = (color_fmt != VK_FORMAT_UNDEFINED) ? 1u : 0u;
    cb.pAttachments    = &cba;

    VkDynamicState dyn_states[5] = {
        VK_DYNAMIC_STATE_VIEWPORT,
        VK_DYNAMIC_STATE_SCISSOR,
        VK_DYNAMIC_STATE_CULL_MODE,
        VK_DYNAMIC_STATE_FRONT_FACE,
        VK_DYNAMIC_STATE_DEPTH_BIAS,
    };
    VkPipelineDynamicStateCreateInfo dyn;
    memset(&dyn, 0, sizeof(dyn));
    dyn.sType             = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    dyn.dynamicStateCount = 5;
    dyn.pDynamicStates    = dyn_states;

    VkPipelineRenderingCreateInfo prci;
    memset(&prci, 0, sizeof(prci));
    prci.sType                   = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO;
    prci.colorAttachmentCount    = (color_fmt != VK_FORMAT_UNDEFINED) ? 1u : 0u;
    prci.pColorAttachmentFormats = (color_fmt != VK_FORMAT_UNDEFINED) ? &color_fmt : NULL;
    prci.depthAttachmentFormat   = depth_fmt;

    VkGraphicsPipelineCreateInfo gpci;
    memset(&gpci, 0, sizeof(gpci));
    gpci.sType               = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    gpci.pNext               = &prci;
    gpci.stageCount          = 2;
    gpci.pStages             = stages;
    gpci.pVertexInputState   = &vi;
    gpci.pInputAssemblyState = &ia;
    gpci.pViewportState      = &vp;
    gpci.pRasterizationState = &rs;
    gpci.pMultisampleState   = &ms;
    gpci.pDepthStencilState  = &ds;
    gpci.pColorBlendState    = &cb;
    gpci.pDynamicState       = &dyn;
    gpci.layout              = ctx->pipe_layout;

    VkPipeline pipe = VK_NULL_HANDLE;
    VkResult vr = ctx->fn.vkCreateGraphicsPipelines(ctx->device, ctx->pipe_cache, 1, &gpci, NULL, &pipe);
    ctx->fn.vkDestroyShaderModule(ctx->device, vs_mod, NULL);
    ctx->fn.vkDestroyShaderModule(ctx->device, fs_mod, NULL);
    if (vr != VK_SUCCESS) return NULL;

    HgfxPipeline *pso = (HgfxPipeline *)calloc(1, sizeof(HgfxPipeline));
    if (!pso) {
        ctx->fn.vkDestroyPipeline(ctx->device, pipe, NULL);
        return NULL;
    }
    pso->ctx        = ctx;
    pso->pipeline   = pipe;
    pso->is_compute = 0;
    pso->cull_mode  = rs.cullMode;
    pso->slot_id    = slot;
    ctx->pipelines[slot] = pso;
    hgfx_ctx_retain(ctx);
    return pso;
}

int32_t hgfx_destroy_pipeline(void *pso_handle) {
    HgfxPipeline *pso = pso_handle;
    if (!pso) return HGFX_OK;
    HgfxContext *ctx = pso->ctx;
    if (pso->frame_mask != 0) {
        uint64_t completed;
        if (ctx->fn.vkGetSemaphoreCounterValue(ctx->device, ctx->timeline_sem, &completed) == VK_SUCCESS) {
            release_completed(ctx, completed);
        }
    }
    ctx->pipelines[pso->slot_id] = NULL;
    pso->slot_id = 0;
    if (pso->frame_mask == 0) free_pipeline(ctx, pso);
    hgfx_ctx_release(ctx);
    return HGFX_OK;
}

int64_t hgfx_save_pso_cache(void *ctx_handle, uint8_t *out_ptr, uint64_t out_cap) {
    HgfxContext *ctx = ctx_handle;
    if (!ctx || !ctx->pipe_cache) return HGFX_ERR_INVALID_ARG;
    size_t sz = 0;
    if (ctx->fn.vkGetPipelineCacheData(ctx->device, ctx->pipe_cache, &sz, NULL) != VK_SUCCESS) {
        return HGFX_ERR_DEVICE_LOST;
    }
    if (out_ptr == NULL || out_cap < (uint64_t)sz) {
        return (int64_t)sz;
    }
    size_t written = (size_t)out_cap;
    if (ctx->fn.vkGetPipelineCacheData(ctx->device, ctx->pipe_cache, &written, out_ptr) != VK_SUCCESS) {
        return HGFX_ERR_DEVICE_LOST;
    }
    return (int64_t)written;
}

static uint32_t free_buffer_slot(HgfxContext *ctx) {
    for (uint32_t i = 0; i < HGFX_MAX_BUFFERS - 1u; ++i) {
        uint32_t s = 1u + ((ctx->next_buf_slot - 1u + i) % (HGFX_MAX_BUFFERS - 1u));
        if (ctx->buffers[s] == NULL && !ctx->retired_buffer_slots[s]) {
            ctx->next_buf_slot = s + 1u;
            return s;
        }
    }
    return 0;
}

void *hgfx_create_buffer(void *ctx_handle, uint64_t size_bytes, uint32_t usage_flags) {
    HgfxContext *ctx = ctx_handle;
    if (!ctx || size_bytes == 0) return NULL;
    uint32_t slot = free_buffer_slot(ctx);
    if (slot == 0 && ctx->retired_buffers && hgfx_wait_idle(ctx) == HGFX_OK) {
        slot = free_buffer_slot(ctx);
    }
    if (slot == 0) return NULL;

    VkBufferUsageFlags vk_usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT |
                                  VK_BUFFER_USAGE_TRANSFER_DST_BIT |
                                  VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    if (usage_flags & HGFX_USAGE_INDEX)    vk_usage |= VK_BUFFER_USAGE_INDEX_BUFFER_BIT;
    if (usage_flags & HGFX_USAGE_INDIRECT) vk_usage |= VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT;
    if (usage_flags & HGFX_USAGE_UNIFORM)  vk_usage |= VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;

    VkBufferCreateInfo bci;
    memset(&bci, 0, sizeof(bci));
    bci.sType       = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bci.size        = size_bytes;
    bci.usage       = vk_usage;
    bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

    VkBuffer buf = VK_NULL_HANDLE;
    if (ctx->fn.vkCreateBuffer(ctx->device, &bci, NULL, &buf) != VK_SUCCESS) return NULL;

    VkMemoryRequirements mr;
    ctx->fn.vkGetBufferMemoryRequirements(ctx->device, buf, &mr);

    VkMemoryPropertyFlags req = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    VkMemoryPropertyFlags pref = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
    if (usage_flags & HGFX_USAGE_DEVICE_ONLY) {
        req = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
        pref = 0;
    } else if (usage_flags & HGFX_USAGE_READBACK) {
        pref = VK_MEMORY_PROPERTY_HOST_CACHED_BIT;
    }

    int mt = find_memory_type(&ctx->mem_props, mr.memoryTypeBits, req, pref);
    if (mt < 0) {
        ctx->fn.vkDestroyBuffer(ctx->device, buf, NULL);
        return NULL;
    }

    VkMemoryAllocateInfo mai;
    memset(&mai, 0, sizeof(mai));
    mai.sType           = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    mai.allocationSize  = mr.size;
    mai.memoryTypeIndex = (uint32_t)mt;

    VkDeviceMemory mem = VK_NULL_HANDLE;
    if (ctx->fn.vkAllocateMemory(ctx->device, &mai, NULL, &mem) != VK_SUCCESS) {
        ctx->fn.vkDestroyBuffer(ctx->device, buf, NULL);
        return NULL;
    }
    ctx->fn.vkBindBufferMemory(ctx->device, buf, mem, 0);

    void *mapped = NULL;
    if (!(usage_flags & HGFX_USAGE_DEVICE_ONLY)) {
        if (ctx->fn.vkMapMemory(ctx->device, mem, 0, VK_WHOLE_SIZE, 0, &mapped) != VK_SUCCESS) {
            ctx->fn.vkFreeMemory(ctx->device, mem, NULL);
            ctx->fn.vkDestroyBuffer(ctx->device, buf, NULL);
            return NULL;
        }
    }

    HgfxBuffer *hb = (HgfxBuffer *)calloc(1, sizeof(HgfxBuffer));
    if (!hb) {
        if (mapped) ctx->fn.vkUnmapMemory(ctx->device, mem);
        ctx->fn.vkFreeMemory(ctx->device, mem, NULL);
        ctx->fn.vkDestroyBuffer(ctx->device, buf, NULL);
        return NULL;
    }
    hb->ctx         = ctx;
    hb->buffer      = buf;
    hb->memory      = mem;
    hb->mapped      = mapped;
    hb->size        = size_bytes;
    hb->usage_flags = usage_flags;
    hb->slot_id     = slot;
    ctx->buffers[slot] = hb;

    /* Update bindless Set 0 binding 0 immediately (UPDATE_AFTER_BIND) */
    VkDescriptorBufferInfo dbi;
    dbi.buffer = buf;
    dbi.offset = 0;
    dbi.range  = size_bytes;

    VkWriteDescriptorSet wds;
    memset(&wds, 0, sizeof(wds));
    wds.sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    wds.dstSet          = ctx->desc_set;
    wds.dstBinding      = 0;
    wds.dstArrayElement = slot;
    wds.descriptorCount = 1;
    wds.descriptorType  = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    wds.pBufferInfo     = &dbi;
    ctx->fn.vkUpdateDescriptorSets(ctx->device, 1, &wds, 0, NULL);

    hgfx_ctx_retain(ctx);
    return hb;
}

int32_t hgfx_destroy_buffer(void *buf_handle) {
    HgfxBuffer *buf = buf_handle;
    if (!buf) return HGFX_OK;
    HgfxContext *ctx = buf->ctx;
    ctx->buffers[buf->slot_id] = NULL;
    uint32_t kept = 0, kept_encoded = 0;
    for (uint32_t i = 0; i < ctx->pending_copy_count; ++i) {
        if (ctx->copy_targets[i] == buf) continue;
        if (i < ctx->encoded_copy_count) kept_encoded++;
        ctx->copy_targets[kept] = ctx->copy_targets[i];
        ctx->pending_copies[kept++] = ctx->pending_copies[i];
    }
    ctx->pending_copy_count = kept;
    ctx->encoded_copy_count = kept_encoded;
    buf->retire_value = last_use_value(ctx);
    buf->next_retired = ctx->retired_buffers;
    ctx->retired_buffers = buf;
    ctx->retired_buffer_slots[buf->slot_id] = 1;
    release_completed(ctx, completed_value(ctx));
    hgfx_ctx_release(ctx);
    return HGFX_OK;
}

uint32_t hgfx_buffer_bindless_id(void *ctx_handle, void *buf_handle) {
    HgfxContext *ctx = ctx_handle;
    HgfxBuffer *buf = buf_handle;
    (void)ctx;
    return buf ? buf->slot_id : 0u;
}

static int32_t wait_timeline(HgfxContext *ctx, uint64_t value) {
    VkSemaphoreWaitInfo wi;
    memset(&wi, 0, sizeof(wi));
    wi.sType          = VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO;
    wi.semaphoreCount = 1;
    wi.pSemaphores    = &ctx->timeline_sem;
    wi.pValues        = &value;
    VkResult vr = ctx->fn.vkWaitSemaphores(ctx->device, &wi, UINT64_MAX);
    if (vr != VK_SUCCESS) return vk_error(vr);
    release_completed(ctx, value);
    return HGFX_OK;
}

/* Starts a command buffer that neither a submitted frame nor the active frame is using. */
static int32_t begin_upload(HgfxContext *ctx, VkCommandBuffer *cmd) {
    int32_t rc = hgfx_wait_idle(ctx);
    if (rc != HGFX_OK) return rc;
    uint32_t slot = ctx->frame_active ? (ctx->frame_slot + 1u) % HGFX_FRAMES_IN_FLIGHT : 0u;
    VkResult vr = ctx->fn.vkResetCommandPool(ctx->device, ctx->cmd_pools[slot], 0);
    if (vr != VK_SUCCESS) return vk_error(vr);
    VkCommandBufferBeginInfo bi;
    memset(&bi, 0, sizeof(bi));
    bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    *cmd = ctx->cmd_bufs[slot];
    vr = ctx->fn.vkBeginCommandBuffer(*cmd, &bi);
    return vr == VK_SUCCESS ? HGFX_OK : vk_error(vr);
}

static int32_t finish_upload(HgfxContext *ctx, VkCommandBuffer cmd) {
    VkResult vr = ctx->fn.vkEndCommandBuffer(cmd);
    if (vr != VK_SUCCESS) return vk_error(vr);

    uint64_t value = ctx->timeline_value + 1u;
    VkCommandBufferSubmitInfo cbsi;
    memset(&cbsi, 0, sizeof(cbsi));
    cbsi.sType         = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO;
    cbsi.commandBuffer = cmd;

    VkSemaphoreSubmitInfo sig;
    memset(&sig, 0, sizeof(sig));
    sig.sType     = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
    sig.semaphore = ctx->timeline_sem;
    sig.value     = value;
    sig.stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;

    VkSubmitInfo2 si;
    memset(&si, 0, sizeof(si));
    si.sType                    = VK_STRUCTURE_TYPE_SUBMIT_INFO_2;
    si.commandBufferInfoCount   = 1;
    si.pCommandBufferInfos      = &cbsi;
    si.signalSemaphoreInfoCount = 1;
    si.pSignalSemaphoreInfos    = &sig;
    vr = ctx->fn.vkQueueSubmit2(ctx->queue, 1, &si, VK_NULL_HANDLE);
    if (vr != VK_SUCCESS) return vk_error(vr);
    ctx->timeline_value = value;
    return wait_timeline(ctx, value);
}

static void copy_barrier(HgfxContext *ctx, VkCommandBuffer cmd,
                         VkPipelineStageFlags2 dst_stage, VkAccessFlags2 dst_access) {
    VkMemoryBarrier2 mb;
    memset(&mb, 0, sizeof(mb));
    mb.sType         = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
    mb.srcStageMask  = VK_PIPELINE_STAGE_2_COPY_BIT;
    mb.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    mb.dstStageMask  = dst_stage;
    mb.dstAccessMask = dst_access;
    VkDependencyInfo dep;
    memset(&dep, 0, sizeof(dep));
    dep.sType              = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    dep.memoryBarrierCount = 1;
    dep.pMemoryBarriers    = &mb;
    ctx->fn.vkCmdPipelineBarrier2(cmd, &dep);
}

static void record_pending_copies(HgfxContext *ctx, VkCommandBuffer cmd) {
    if (ctx->pending_copy_count == 0) return;
    ctx->copy_batch++;
    uint32_t first = 0;
    for (uint32_t i = 0; i < ctx->pending_copy_count; ++i) {
        const VkBufferCopy *pc = &ctx->pending_copies[i];
        HgfxBuffer *dst = ctx->copy_targets[i];
        uint64_t end = pc->dstOffset + pc->size;
        /* A later upload to the same bytes must land after the earlier one. */
        int overlap = dst->copy_batch == ctx->copy_batch &&
            pc->dstOffset < dst->copy_end && end > dst->copy_begin;
        if (i > first && (overlap || ctx->copy_targets[first] != dst)) {
            ctx->fn.vkCmdCopyBuffer(cmd, ctx->staging_buf, ctx->copy_targets[first]->buffer,
                i - first, ctx->pending_copies + first);
            first = i;
        }
        if (overlap) {
            copy_barrier(ctx, cmd, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
            ctx->copy_batch++;
        }
        if (dst->copy_batch != ctx->copy_batch) {
            dst->copy_batch = ctx->copy_batch;
            dst->copy_begin = pc->dstOffset;
            dst->copy_end   = end;
        } else {
            if (pc->dstOffset < dst->copy_begin) dst->copy_begin = pc->dstOffset;
            if (end > dst->copy_end) dst->copy_end = end;
        }
    }
    ctx->fn.vkCmdCopyBuffer(cmd, ctx->staging_buf, ctx->copy_targets[first]->buffer,
        ctx->pending_copy_count - first, ctx->pending_copies + first);
    copy_barrier(ctx, cmd, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
        VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT |
        VK_ACCESS_2_UNIFORM_READ_BIT | VK_ACCESS_2_INDEX_READ_BIT |
        VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_2_TRANSFER_READ_BIT |
        VK_ACCESS_2_TRANSFER_WRITE_BIT);
}

static int32_t flush_pending_copies(HgfxContext *ctx) {
    VkCommandBuffer cmd;
    int32_t rc = begin_upload(ctx, &cmd);
    if (rc != HGFX_OK) return rc;
    record_pending_copies(ctx, cmd);
    rc = finish_upload(ctx, cmd);
    if (rc != HGFX_OK) return rc;
    ctx->pending_copy_count = 0;
    ctx->staging_tail = ctx->staging_head;
    return HGFX_OK;
}

/* Reserves len <= HGFX_STAGING_RING_SIZE contiguous ring bytes. When the ring is full this waits
 * for frames in flight, then submits the queued copies early. Copies already in an encoded frame
 * cannot be submitted early, so a ring full of those is HGFX_ERR_OOM. */
static int32_t stage(HgfxContext *ctx, const void *src, uint64_t len, uint64_t *offset) {
    if (!ctx->staging_mapped) return HGFX_ERR_OOM;
    for (;;) {
        uint64_t start = (ctx->staging_head + 15u) & ~15ull;
        uint64_t at = start % HGFX_STAGING_RING_SIZE;
        if (at + len > HGFX_STAGING_RING_SIZE) {
            start += HGFX_STAGING_RING_SIZE - at;
            at = 0;
        }
        if (start + len - ctx->staging_tail <= HGFX_STAGING_RING_SIZE) {
            memcpy(ctx->staging_mapped + at, src, (size_t)len);
            ctx->staging_head = start + len;
            *offset = at;
            return HGFX_OK;
        }
        uint64_t oldest = 0;
        for (uint32_t slot = 0; slot < HGFX_FRAMES_IN_FLIGHT; ++slot) {
            uint64_t value = ctx->frame_slot_values[slot];
            if (ctx->frame_staging_end[slot] && (!oldest || value < oldest)) oldest = value;
        }
        if (oldest) {
            int32_t rc = wait_timeline(ctx, oldest);
            if (rc != HGFX_OK) return rc;
        } else if (ctx->frame_encoded && ctx->encoded_copy_count) {
            return HGFX_ERR_OOM;
        } else if (ctx->pending_copy_count) {
            int32_t rc = flush_pending_copies(ctx);
            if (rc != HGFX_OK) return rc;
        } else {
            /* No queued copy and no frame reads the ring, so restart it. */
            ctx->staging_head = 0;
            ctx->staging_tail = 0;
        }
    }
}

static int32_t upload_bytes(HgfxContext *ctx, HgfxBuffer *dst, uint64_t dst_off, const void *src, uint64_t len) {
    if (!ctx || !dst || dst->ctx != ctx || (!src && len) ||
        dst_off > dst->size || len > dst->size - dst_off) return HGFX_ERR_INVALID_ARG;
    if (len == 0) return HGFX_OK;
    if (dst->mapped) {
        memcpy((uint8_t *)dst->mapped + dst_off, src, (size_t)len);
        return HGFX_OK;
    }
    for (uint64_t done = 0; done < len;) {
        uint64_t size = len - done;
        if (size > HGFX_STAGING_RING_SIZE) size = HGFX_STAGING_RING_SIZE;
        if (ctx->pending_copy_count == ctx->pending_copy_cap) {
            if (ctx->pending_copy_cap > UINT32_MAX / 2u) return HGFX_ERR_OOM;
            uint32_t cap = ctx->pending_copy_cap ? ctx->pending_copy_cap * 2u : 64u;
            if (SIZE_MAX / cap < sizeof(VkBufferCopy)) return HGFX_ERR_OOM;
            VkBufferCopy *grown = realloc(ctx->pending_copies, cap * sizeof(*grown));
            if (!grown) return HGFX_ERR_OOM;
            ctx->pending_copies = grown;
            HgfxBuffer **targets = realloc(ctx->copy_targets, cap * sizeof(*targets));
            if (!targets) return HGFX_ERR_OOM;
            ctx->copy_targets = targets;
            ctx->pending_copy_cap = cap;
        }
        uint64_t src_off = 0;
        int32_t rc = stage(ctx, (const uint8_t *)src + done, size, &src_off);
        if (rc != HGFX_OK) return rc;
        uint32_t i = ctx->pending_copy_count++;
        ctx->copy_targets[i] = dst;
        ctx->pending_copies[i] = (VkBufferCopy){src_off, dst_off + done, size};
        done += size;
    }
    return HGFX_OK;
}

int32_t hgfx_upload_u8(void *ctx_handle, void *dst_handle, uint64_t dst_off, const uint8_t *src, uint64_t len) {
    HgfxContext *ctx = ctx_handle;
    HgfxBuffer *dst = dst_handle;
    return upload_bytes(ctx, dst, dst_off, src, len);
}

int32_t hgfx_upload_u32(void *ctx_handle, void *dst_handle, uint64_t dst_off, const uint32_t *src, uint64_t count) {
    HgfxContext *ctx = ctx_handle;
    HgfxBuffer *dst = dst_handle;
    if (count > UINT64_MAX / sizeof(uint32_t)) return HGFX_ERR_INVALID_ARG;
    return upload_bytes(ctx, dst, dst_off, src, count * sizeof(uint32_t));
}

int32_t hgfx_upload_f32(void *ctx_handle, void *dst_handle, uint64_t dst_off, const float *src, uint64_t count) {
    HgfxContext *ctx = ctx_handle;
    HgfxBuffer *dst = dst_handle;
    if (count > UINT64_MAX / sizeof(float)) return HGFX_ERR_INVALID_ARG;
    return upload_bytes(ctx, dst, dst_off, src, count * sizeof(float));
}

static uint32_t free_texture_slot(HgfxContext *ctx) {
    for (uint32_t i = 0; i < HGFX_MAX_TEXTURES - 1u; ++i) {
        uint32_t s = 1u + ((ctx->next_tex_slot - 1u + i) % (HGFX_MAX_TEXTURES - 1u));
        if (ctx->textures[s] == NULL && !ctx->retired_texture_slots[s]) {
            ctx->next_tex_slot = s + 1u;
            return s;
        }
    }
    return 0;
}

void *hgfx_create_texture(void *ctx_handle, const uint32_t *desc_u32, uint64_t desc_len) {
    HgfxContext *ctx = ctx_handle;
    if (!ctx || !desc_u32 || desc_len < 6u) return NULL;
    uint32_t w      = desc_u32[0];
    uint32_t h      = desc_u32[1];
    uint32_t mips   = desc_u32[2] ? desc_u32[2] : 1u;
    uint32_t layers = desc_u32[3] ? desc_u32[3] : 1u;
    VkFormat fmt    = to_vk_format(desc_u32[4]);
    uint32_t uflags = desc_u32[5];
    if (w == 0 || h == 0 || fmt == VK_FORMAT_UNDEFINED) return NULL;

    uint32_t slot = free_texture_slot(ctx);
    if (slot == 0 && ctx->retired_textures && hgfx_wait_idle(ctx) == HGFX_OK) {
        slot = free_texture_slot(ctx);
    }
    if (slot == 0) return NULL;

    uint32_t samples = (desc_len >= 7u && desc_u32[6] > 0u)
        ? desc_u32[6] : ((uflags & HGFX_TEX_MSAA_4X) ? 4u : 1u);
    VkImageUsageFlags usage = 0;
    if (uflags & HGFX_TEX_SAMPLED)      usage |= VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    if (uflags & HGFX_TEX_STORAGE)      usage |= VK_IMAGE_USAGE_STORAGE_BIT;
    if (uflags & HGFX_TEX_RT)           usage |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    if (uflags & HGFX_TEX_DEPTH)        usage |= VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
    if (uflags & HGFX_TEX_TRANSFER_SRC) usage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    if (usage == 0)                     usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;

    VkImageCreateInfo ici;
    memset(&ici, 0, sizeof(ici));
    ici.sType         = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    ici.imageType     = VK_IMAGE_TYPE_2D;
    ici.format        = fmt;
    ici.extent.width  = w;
    ici.extent.height = h;
    ici.extent.depth  = 1;
    ici.mipLevels     = mips;
    ici.arrayLayers   = layers;
    ici.samples       = (samples == 4u) ? VK_SAMPLE_COUNT_4_BIT : VK_SAMPLE_COUNT_1_BIT;
    ici.tiling        = VK_IMAGE_TILING_OPTIMAL;
    ici.usage         = usage;
    ici.sharingMode   = VK_SHARING_MODE_EXCLUSIVE;
    ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

    VkImage img = VK_NULL_HANDLE;
    if (ctx->fn.vkCreateImage(ctx->device, &ici, NULL, &img) != VK_SUCCESS) return NULL;

    VkMemoryRequirements mr;
    ctx->fn.vkGetImageMemoryRequirements(ctx->device, img, &mr);
    int mt = find_memory_type(&ctx->mem_props, mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0);
    if (mt < 0) {
        ctx->fn.vkDestroyImage(ctx->device, img, NULL);
        return NULL;
    }

    VkMemoryAllocateInfo mai;
    memset(&mai, 0, sizeof(mai));
    mai.sType           = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    mai.allocationSize  = mr.size;
    mai.memoryTypeIndex = (uint32_t)mt;

    VkDeviceMemory mem = VK_NULL_HANDLE;
    if (ctx->fn.vkAllocateMemory(ctx->device, &mai, NULL, &mem) != VK_SUCCESS) {
        ctx->fn.vkDestroyImage(ctx->device, img, NULL);
        return NULL;
    }
    ctx->fn.vkBindImageMemory(ctx->device, img, mem, 0);

    VkImageAspectFlags aspect = (uflags & HGFX_TEX_DEPTH) ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
    VkImageViewCreateInfo ivci;
    memset(&ivci, 0, sizeof(ivci));
    ivci.sType                           = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    ivci.image                           = img;
    ivci.viewType                        = VK_IMAGE_VIEW_TYPE_2D;
    ivci.format                          = fmt;
    ivci.subresourceRange.aspectMask     = aspect;
    ivci.subresourceRange.baseMipLevel   = 0;
    ivci.subresourceRange.levelCount     = mips;
    ivci.subresourceRange.baseArrayLayer = 0;
    ivci.subresourceRange.layerCount     = layers;

    VkImageView view = VK_NULL_HANDLE;
    if (ctx->fn.vkCreateImageView(ctx->device, &ivci, NULL, &view) != VK_SUCCESS) {
        ctx->fn.vkFreeMemory(ctx->device, mem, NULL);
        ctx->fn.vkDestroyImage(ctx->device, img, NULL);
        return NULL;
    }

    HgfxTexture *ht = (HgfxTexture *)calloc(1, sizeof(HgfxTexture));
    if (!ht) {
        ctx->fn.vkDestroyImageView(ctx->device, view, NULL);
        ctx->fn.vkFreeMemory(ctx->device, mem, NULL);
        ctx->fn.vkDestroyImage(ctx->device, img, NULL);
        return NULL;
    }
    ht->ctx         = ctx;
    ht->image       = img;
    ht->memory      = mem;
    ht->view        = view;
    ht->vk_format   = fmt;
    ht->layout      = VK_IMAGE_LAYOUT_UNDEFINED;
    ht->width       = w;
    ht->height      = h;
    ht->mips        = mips;
    ht->layers      = layers;
    ht->samples     = samples;
    ht->usage_flags = uflags;
    ht->slot_id     = slot;
    ht->texel_bytes = hgfx_color_texel_bytes(desc_u32[4]);
    ctx->textures[slot] = ht;

    if (uflags & HGFX_TEX_SAMPLED) {
        VkDescriptorImageInfo dii;
        memset(&dii, 0, sizeof(dii));
        dii.imageView   = view;
        dii.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

        VkWriteDescriptorSet wds;
        memset(&wds, 0, sizeof(wds));
        wds.sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        wds.dstSet          = ctx->desc_set;
        wds.dstBinding      = 1;
        wds.dstArrayElement = slot;
        wds.descriptorCount = 1;
        wds.descriptorType  = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
        wds.pImageInfo      = &dii;
        ctx->fn.vkUpdateDescriptorSets(ctx->device, 1, &wds, 0, NULL);
    }

    hgfx_ctx_retain(ctx);
    return ht;
}

int32_t hgfx_destroy_texture(void *tex_handle) {
    HgfxTexture *tex = tex_handle;
    if (!tex) return HGFX_OK;
    HgfxContext *ctx = tex->ctx;
    ctx->textures[tex->slot_id] = NULL;
    tex->retire_value = last_use_value(ctx);
    tex->next_retired = ctx->retired_textures;
    ctx->retired_textures = tex;
    ctx->retired_texture_slots[tex->slot_id] = 1;
    release_completed(ctx, completed_value(ctx));
    hgfx_ctx_release(ctx);
    return HGFX_OK;
}

uint32_t hgfx_texture_bindless_id(void *ctx_handle, void *tex_handle, uint32_t mip_or_all) {
    HgfxContext *ctx = ctx_handle;
    HgfxTexture *tex = tex_handle;
    (void)ctx; (void)mip_or_all;
    return tex ? tex->slot_id : 0u;
}

int32_t hgfx_upload_texture_u8(
    void *ctx_handle, void *dst_handle, uint32_t mip, uint32_t layer,
    const uint8_t *src, uint64_t len)
{
    HgfxContext *ctx = ctx_handle;
    HgfxTexture *dst = dst_handle;
    if (!ctx || !dst || dst->ctx != ctx || !src || mip >= dst->mips || layer >= dst->layers ||
        dst->samples != 1u || dst->texel_bytes == 0u || !(dst->usage_flags & HGFX_TEX_SAMPLED) ||
        ctx->frame_active) {
        return HGFX_ERR_INVALID_ARG;
    }
    uint32_t width = hgfx_mip_extent(dst->width, mip);
    uint32_t height = hgfx_mip_extent(dst->height, mip);
    uint64_t row_bytes = (uint64_t)width * dst->texel_bytes;
    if (len / height != row_bytes || len % height != 0u) return HGFX_ERR_INVALID_ARG;

    /* One-shot synchronized upload for asset load, in whole rows that fit the staging ring */
    uint32_t max_rows = (uint32_t)(HGFX_STAGING_RING_SIZE / row_bytes);
    if (max_rows == 0u) return HGFX_ERR_UNSUPPORTED;
    for (uint32_t row = 0; row < height;) {
        uint32_t rows = height - row < max_rows ? height - row : max_rows;
        uint64_t head = ctx->staging_head;
        uint64_t src_off = 0;
        int32_t rc = stage(ctx, src + row * row_bytes, rows * row_bytes, &src_off);
        if (rc != HGFX_OK) return rc;
        VkCommandBuffer cmd;
        rc = begin_upload(ctx, &cmd);
        if (rc != HGFX_OK) return rc;

        vk_transition_image(ctx, cmd, dst->image, VK_IMAGE_ASPECT_COLOR_BIT,
            dst->layout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0,
            VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);

        VkBufferImageCopy region;
        memset(&region, 0, sizeof(region));
        region.bufferOffset                    = src_off;
        region.imageSubresource.aspectMask     = VK_IMAGE_ASPECT_COLOR_BIT;
        region.imageSubresource.mipLevel       = mip;
        region.imageSubresource.baseArrayLayer = layer;
        region.imageSubresource.layerCount     = 1;
        region.imageOffset.y      = (int32_t)row;
        region.imageExtent.width  = width;
        region.imageExtent.height = rows;
        region.imageExtent.depth  = 1;
        ctx->fn.vkCmdCopyBufferToImage(cmd, ctx->staging_buf, dst->image,
            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);

        vk_transition_image(ctx, cmd, dst->image, VK_IMAGE_ASPECT_COLOR_BIT,
            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
            VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT |
            VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        rc = finish_upload(ctx, cmd);
        if (rc != HGFX_OK) return rc;
        dst->layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        if (ctx->pending_copy_count) ctx->staging_head = head;
        else ctx->staging_tail = ctx->staging_head;
        row += rows;
    }
    return HGFX_OK;
}

static int32_t frame_begin(HgfxContext *ctx, uint64_t *timing_out, uint64_t timing_len,
                           int try_only) {
    if (!ctx || ctx->frame_active) return HGFX_ERR_INVALID_ARG;

    if (ctx->window) {
        int occluded = 0, resized = 0;
        uint32_t pw = 0, ph = 0;
        hgfx_win_get_info(ctx->window, &pw, &ph, NULL, NULL, &occluded, &resized);
        if (resized) {
            ctx->swapchain_needs_recreate = 1;
            ctx->swapchain_pending_resize = 1;
        }
        if (occluded) return HGFX_STATUS_OCCLUDED;
        if (ctx->swapchain_needs_recreate) {
            if (try_only) return HGFX_STATUS_RECREATE;
            int32_t rc = hgfx_wait_idle(ctx);
            if (rc == HGFX_OK) rc = create_swapchain(ctx, pw, ph);
            if (rc != HGFX_OK) return rc;
            if (ctx->swapchain_pending_resize) {
                ctx->swapchain_pending_resize = 0;
                return HGFX_STATUS_RESIZED;
            }
        }
    }

    /* Delay before sampling input so GPU queue drains */
    uint64_t now = hgfx_mono_ns();
    uint64_t delay_ns = hgfx_pacer_compute_delay_ns(&ctx->pacer, now, ctx->present_mode, ctx->headless);
    if (!try_only && delay_ns > 0) {
        hgfx_sleep_ns(delay_ns);
        now = hgfx_mono_ns();
    }

    uint32_t slot = (uint32_t)(ctx->pacer.frame_id % HGFX_FRAMES_IN_FLIGHT);
    uint64_t wait_val = ctx->frame_slot_values[slot];
    if (wait_val > 0) {
        VkSemaphoreWaitInfo wi;
        memset(&wi, 0, sizeof(wi));
        wi.sType          = VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO;
        wi.semaphoreCount = 1;
        wi.pSemaphores    = &ctx->timeline_sem;
        wi.pValues        = &wait_val;
        VkResult wr = ctx->fn.vkWaitSemaphores(ctx->device, &wi, try_only ? 0u : UINT64_MAX);
        if (wr == VK_TIMEOUT) return HGFX_STATUS_BUSY;
        if (wr != VK_SUCCESS) return vk_error(wr);
        release_completed(ctx, wait_val);
        ctx->frame_slot_values[slot] = 0;
        uint64_t done_ns = hgfx_mono_ns();
        hgfx_pacer_record_completion(&ctx->pacer, ctx->frame_submit_ns[slot], done_ns);
        now = done_ns;
    }

#ifdef VK_EXT_present_timing
    if (ctx->has_present_timing && ctx->swapchain && ctx->fn.vkGetPastPresentationTimingEXT) {
        VkPastPresentationTimingEXT past[4];
        memset(past, 0, sizeof(past));
        for (uint32_t i = 0; i < 4u; ++i) past[i].sType = VK_STRUCTURE_TYPE_PAST_PRESENTATION_TIMING_EXT;
        VkPastPresentationTimingInfoEXT pti;
        memset(&pti, 0, sizeof(pti));
        pti.sType     = VK_STRUCTURE_TYPE_PAST_PRESENTATION_TIMING_INFO_EXT;
        pti.swapchain = ctx->swapchain;
        pti.flags     = VK_PAST_PRESENTATION_TIMING_ALLOW_PARTIAL_RESULTS_BIT_EXT;

        VkPastPresentationTimingPropertiesEXT props;
        memset(&props, 0, sizeof(props));
        props.sType                    = VK_STRUCTURE_TYPE_PAST_PRESENTATION_TIMING_PROPERTIES_EXT;
        props.presentationTimingCount  = 4u;
        props.pPresentationTimings     = past;
        if (ctx->fn.vkGetPastPresentationTimingEXT(ctx->device, &pti, &props) == VK_SUCCESS &&
            props.presentationTimingCount > 0)
        {
            const VkPastPresentationTimingEXT *last = &past[props.presentationTimingCount - 1u];
            if (last->presentStageCount > 0 && last->pPresentStages) {
                ctx->pacer.last_on_glass_ns = last->pPresentStages[0].time;
            }
        }
    }
#endif

    ctx->has_acquired_image = 0;
    if (!ctx->headless && ctx->swapchain) {
        uint32_t img_idx = 0;
        VkResult ar = ctx->fn.vkAcquireNextImageKHR(
            ctx->device, ctx->swapchain, try_only ? 0u : UINT64_MAX, ctx->acquire_sems[slot],
            VK_NULL_HANDLE, &img_idx);
        if (ar == VK_NOT_READY || ar == VK_TIMEOUT) return HGFX_STATUS_BUSY;
        if (ar == VK_ERROR_OUT_OF_DATE_KHR) {
            ctx->swapchain_needs_recreate = 1;
            if (try_only) return HGFX_STATUS_RECREATE;
            int32_t rc = hgfx_wait_idle(ctx);
            if (rc == HGFX_OK) rc = create_swapchain(ctx, ctx->swapchain_w, ctx->swapchain_h);
            if (rc != HGFX_OK) return rc;
            return HGFX_STATUS_RESIZED;
        }
        if (ar == VK_SUBOPTIMAL_KHR) {
            /* Render this image, then recreate next frame */
            ctx->swapchain_needs_recreate = 1;
        } else if (ar != VK_SUCCESS) {
            return vk_error(ar);
        }
        ctx->acquired_image_idx = img_idx;
        ctx->has_acquired_image = 1;
    }

    ctx->frame_slot     = slot;
    ctx->frame_active   = 1;
    ctx->frame_encoded  = 0;
    ctx->frame_begin_ns = now;
    ctx->pacer.frame_id++;

    if (timing_out && timing_len >= 7u) {
        timing_out[0] = ctx->pacer.frame_id;
        timing_out[1] = now;
        timing_out[2] = now + ctx->pacer.refresh_period_ns;
        timing_out[3] = ctx->pacer.last_on_glass_ns;
        timing_out[4] = ctx->pacer.last_gpu_ns;
        timing_out[5] = ctx->pacer.refresh_period_ns;
        timing_out[6] = ctx->caps_bits;
    }
    return HGFX_OK;
}

int32_t hgfx_frame_begin(void *ctx, uint64_t *timing_out, uint64_t timing_len) {
    return frame_begin(ctx, timing_out, timing_len, 0);
}

int32_t hgfx_try_frame_begin(void *ctx, uint64_t *timing_out, uint64_t timing_len) {
    return frame_begin(ctx, timing_out, timing_len, 1);
}

static VkAttachmentLoadOp to_load_op(uint32_t op) {
    if (op == HGFX_LOAD_CLEAR) return VK_ATTACHMENT_LOAD_OP_CLEAR;
    if (op == HGFX_LOAD_LOAD)  return VK_ATTACHMENT_LOAD_OP_LOAD;
    return VK_ATTACHMENT_LOAD_OP_DONT_CARE;
}

static VkAttachmentStoreOp to_store_op(uint32_t op) {
    if (op == HGFX_STORE_DONT_CARE) return VK_ATTACHMENT_STORE_OP_DONT_CARE;
    return VK_ATTACHMENT_STORE_OP_STORE;
}

static void bind_pipeline(HgfxContext *ctx, VkCommandBuffer cmd, HgfxPipeline *pso,
                          VkPipelineBindPoint bind_point) {
    HgfxPipeline **last = pso->is_compute ? &ctx->last_compute_pso : &ctx->last_graphics_pso;
    if (*last == pso) return;
    uint32_t slot = ctx->frame_slot;
    uint32_t bit = 1u << slot;
    if ((pso->frame_mask & bit) == 0) {
        /* Record the object so reuse of its public ID cannot change this frame. */
        ctx->frame_pipelines[slot][ctx->frame_pipeline_counts[slot]++] = pso;
        pso->frame_mask |= bit;
    }
    ctx->fn.vkCmdBindPipeline(cmd, bind_point, pso->pipeline);
    if (!pso->is_compute && !(ctx->dynamic_state_set & HGFX_DYN_CULL_MODE)) {
        ctx->fn.vkCmdSetCullMode(cmd, pso->cull_mode);
    }
    if (!*last) {
        ctx->fn.vkCmdBindDescriptorSets(cmd, bind_point, ctx->pipe_layout, 0, 1, &ctx->desc_set, 0, NULL);
    }
    *last = pso;
}

static int buffer_range(const HgfxBuffer *buf, uint64_t off, uint64_t size) {
    return buf && off <= buf->size && size <= buf->size - off;
}

static int indirect_range(const HgfxBuffer *buf, uint64_t off, uint32_t count, uint32_t stride,
                          int counted) {
    if (off % 4 || ((counted || count > 1) &&
        (stride % 4 || stride < sizeof(VkDrawIndexedIndirectCommand)))) return 0;
    uint64_t size = count ? (uint64_t)(count - 1u) * stride + sizeof(VkDrawIndexedIndirectCommand) : 0;
    return buffer_range(buf, off, size);
}

static int32_t vk_exec_cmd(void *user, const HgfxCmdDecoded *c) {
    HgfxContext *ctx = (HgfxContext *)user;
    VkCommandBuffer cmd = ctx->active_cmd;

    switch (c->opcode) {
    case HGFX_OP_BARRIER: {
        VkMemoryBarrier2 mb;
        memset(&mb, 0, sizeof(mb));
        mb.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
        uint32_t f = c->u.barrier.flags;
        if (f & HGFX_BARRIER_RENDER_TO_SAMPLED) {
            if (ctx->in_render_pass) return HGFX_ERR_INVALID_CMD;
            uint32_t id = ctx->last_stored_color;
            ctx->last_stored_color = HGFX_TEX_ID_NONE;
            HgfxTexture *tex = id < HGFX_MAX_TEXTURES ? ctx->textures[id] : NULL;
            if (tex) {
                int from_color = tex->layout == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
                vk_transition_image(ctx, cmd, tex->image, VK_IMAGE_ASPECT_COLOR_BIT,
                    tex->layout, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                    from_color ? VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT : VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                    from_color ? VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT : VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
                    VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
                set_encoded_layout(ctx, tex, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
            }
        }
        if (f & HGFX_BARRIER_COMPUTE_TO_DRAW) {
            mb.srcStageMask  |= VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
            mb.srcAccessMask |= VK_ACCESS_2_SHADER_WRITE_BIT;
            mb.dstStageMask  |= VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT;
            mb.dstAccessMask |= VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_2_SHADER_READ_BIT;
        }
        if (f & HGFX_BARRIER_TRANSFER_TO_SHADER) {
            mb.srcStageMask  |= VK_PIPELINE_STAGE_2_COPY_BIT | VK_PIPELINE_STAGE_2_CLEAR_BIT;
            mb.srcAccessMask |= VK_ACCESS_2_TRANSFER_WRITE_BIT;
            mb.dstStageMask  |= VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT;
            mb.dstAccessMask |= VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT | VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT;
        }
        if (f & HGFX_BARRIER_COMPUTE_TO_COMPUTE) {
            mb.srcStageMask  |= VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
            mb.srcAccessMask |= VK_ACCESS_2_SHADER_WRITE_BIT;
            mb.dstStageMask  |= VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
            mb.dstAccessMask |= VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT;
        }
        if (f & HGFX_BARRIER_RENDER_TO_TRANSFER) {
            mb.srcStageMask  |= VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
            mb.srcAccessMask |= VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
            mb.dstStageMask  |= VK_PIPELINE_STAGE_2_COPY_BIT;
            mb.dstAccessMask |= VK_ACCESS_2_TRANSFER_READ_BIT;
        }
        if (mb.srcStageMask == 0) {
            if (f & HGFX_BARRIER_RENDER_TO_SAMPLED) return HGFX_OK;
            mb.srcStageMask  = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
            mb.srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT;
            mb.dstStageMask  = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
            mb.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
        }
        VkDependencyInfo dep;
        memset(&dep, 0, sizeof(dep));
        dep.sType              = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
        dep.memoryBarrierCount = 1;
        dep.pMemoryBarriers    = &mb;
        ctx->fn.vkCmdPipelineBarrier2(cmd, &dep);
        return HGFX_OK;
    }

    case HGFX_OP_COPY_BUFFER: {
        if (c->u.copy_buffer.src_buf_id >= HGFX_MAX_BUFFERS ||
            c->u.copy_buffer.dst_buf_id >= HGFX_MAX_BUFFERS) return HGFX_ERR_INVALID_CMD;
        HgfxBuffer *sb = ctx->buffers[c->u.copy_buffer.src_buf_id];
        HgfxBuffer *db = ctx->buffers[c->u.copy_buffer.dst_buf_id];
        if (!buffer_range(sb, c->u.copy_buffer.src_off, c->u.copy_buffer.size) ||
            !buffer_range(db, c->u.copy_buffer.dst_off, c->u.copy_buffer.size)) return HGFX_ERR_INVALID_CMD;
        if (c->u.copy_buffer.size == 0u) return HGFX_OK;
        VkBufferMemoryBarrier2 bmb;
        memset(&bmb, 0, sizeof(bmb));
        bmb.sType               = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2;
        bmb.srcStageMask        = VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT |
                                  VK_PIPELINE_STAGE_2_INDEX_INPUT_BIT |
                                  VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT |
                                  VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT |
                                  VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT |
                                  VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
        bmb.srcAccessMask       = VK_ACCESS_2_SHADER_WRITE_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT;
        bmb.dstStageMask        = VK_PIPELINE_STAGE_2_COPY_BIT;
        bmb.dstAccessMask       = VK_ACCESS_2_TRANSFER_WRITE_BIT;
        bmb.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        bmb.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        bmb.buffer              = db->buffer;
        bmb.offset              = c->u.copy_buffer.dst_off;
        bmb.size                = c->u.copy_buffer.size;
        VkDependencyInfo dep;
        memset(&dep, 0, sizeof(dep));
        dep.sType                    = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
        dep.bufferMemoryBarrierCount = 1;
        dep.pBufferMemoryBarriers    = &bmb;
        ctx->fn.vkCmdPipelineBarrier2(cmd, &dep);
        VkBufferCopy reg;
        reg.srcOffset = c->u.copy_buffer.src_off;
        reg.dstOffset = c->u.copy_buffer.dst_off;
        reg.size      = c->u.copy_buffer.size;
        ctx->fn.vkCmdCopyBuffer(cmd, sb->buffer, db->buffer, 1, &reg);
        return HGFX_OK;
    }

    case HGFX_OP_FILL_ZERO: {
        if (c->u.fill_zero.dst_buf_id >= HGFX_MAX_BUFFERS) return HGFX_ERR_INVALID_CMD;
        HgfxBuffer *db = ctx->buffers[c->u.fill_zero.dst_buf_id];
        if (!buffer_range(db, c->u.fill_zero.dst_off, c->u.fill_zero.size)) return HGFX_ERR_INVALID_CMD;
        if (c->u.fill_zero.size == 0u) return HGFX_OK;
        if (c->u.fill_zero.dst_off % 4 || c->u.fill_zero.size % 4) return HGFX_ERR_INVALID_CMD;
        /* Order fill writes after prior-frame and earlier-in-frame reads/writes on this buffer */
        VkBufferMemoryBarrier2 bmb;
        memset(&bmb, 0, sizeof(bmb));
        bmb.sType               = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2;
        bmb.srcStageMask        = VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT |
                                  VK_PIPELINE_STAGE_2_INDEX_INPUT_BIT |
                                  VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT |
                                  VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT |
                                  VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT |
                                  VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
        bmb.srcAccessMask       = VK_ACCESS_2_SHADER_WRITE_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT;
        bmb.dstStageMask        = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
        bmb.dstAccessMask       = VK_ACCESS_2_TRANSFER_WRITE_BIT;
        bmb.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        bmb.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        bmb.buffer              = db->buffer;
        bmb.offset              = c->u.fill_zero.dst_off;
        bmb.size                = c->u.fill_zero.size;
        VkDependencyInfo dep;
        memset(&dep, 0, sizeof(dep));
        dep.sType                    = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
        dep.bufferMemoryBarrierCount = 1;
        dep.pBufferMemoryBarriers    = &bmb;
        ctx->fn.vkCmdPipelineBarrier2(cmd, &dep);
        ctx->fn.vkCmdFillBuffer(cmd, db->buffer, c->u.fill_zero.dst_off, c->u.fill_zero.size, 0u);
        return HGFX_OK;
    }

    case HGFX_OP_BIND_COMPUTE: {
        if (c->u.bind_pipeline.pso_id >= HGFX_MAX_PIPELINES) return HGFX_ERR_INVALID_CMD;
        HgfxPipeline *pso = ctx->pipelines[c->u.bind_pipeline.pso_id];
        if (!pso || !pso->is_compute) return HGFX_ERR_INVALID_CMD;
        bind_pipeline(ctx, cmd, pso, VK_PIPELINE_BIND_POINT_COMPUTE);
        return HGFX_OK;
    }

    case HGFX_OP_BIND_GRAPHICS: {
        if (c->u.bind_pipeline.pso_id >= HGFX_MAX_PIPELINES) return HGFX_ERR_INVALID_CMD;
        HgfxPipeline *pso = ctx->pipelines[c->u.bind_pipeline.pso_id];
        if (!pso || pso->is_compute) return HGFX_ERR_INVALID_CMD;
        bind_pipeline(ctx, cmd, pso, VK_PIPELINE_BIND_POINT_GRAPHICS);
        return HGFX_OK;
    }

    case HGFX_OP_PUSH_CONST: {
        ctx->fn.vkCmdPushConstants(cmd, ctx->pipe_layout, VK_SHADER_STAGE_ALL,
            c->u.push_const.offset, c->u.push_const.data_len, c->u.push_const.data);
        return HGFX_OK;
    }

    case HGFX_OP_DISPATCH:
        ctx->fn.vkCmdDispatch(cmd, c->u.dispatch.group_x, c->u.dispatch.group_y, c->u.dispatch.group_z);
        return HGFX_OK;

    case HGFX_OP_DISPATCH_INDIRECT: {
        if (c->u.dispatch_indirect.buf_id >= HGFX_MAX_BUFFERS) return HGFX_ERR_INVALID_CMD;
        HgfxBuffer *b = ctx->buffers[c->u.dispatch_indirect.buf_id];
        if (c->u.dispatch_indirect.offset % 4 ||
            !buffer_range(b, c->u.dispatch_indirect.offset, sizeof(VkDispatchIndirectCommand)))
            return HGFX_ERR_INVALID_CMD;
        ctx->fn.vkCmdDispatchIndirect(cmd, b->buffer, c->u.dispatch_indirect.offset);
        return HGFX_OK;
    }

    case HGFX_OP_BEGIN_RENDER: {
        const HgfxCmdBeginRender *br = &c->u.begin_render;
        uint32_t cl = br->load_store_flags & 3u;
        uint32_t cs = (br->load_store_flags >> 2) & 3u;
        uint32_t dl = (br->load_store_flags >> 4) & 3u;
        uint32_t ds = (br->load_store_flags >> 6) & 3u;

        VkRenderingAttachmentInfo color_att;
        memset(&color_att, 0, sizeof(color_att));
        int has_color = 0;
        uint32_t rw = br->render_w, rh = br->render_h;

        if (br->color_tex_id == HGFX_TEX_ID_SWAPCHAIN) {
            if (!ctx->has_acquired_image) return HGFX_ERR_INVALID_CMD;
            uint32_t idx = ctx->acquired_image_idx;
            VkAccessFlags2 src_access = (ctx->swapchain_layouts[idx] == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL)
                ? VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT : 0;
            vk_transition_image(ctx, cmd, ctx->swapchain_images[idx], VK_IMAGE_ASPECT_COLOR_BIT,
                ctx->swapchain_layouts[idx], VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, src_access,
                VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
            ctx->swapchain_layouts[idx] = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            color_att.imageView = ctx->swapchain_views[idx];
            if (rw == 0) rw = ctx->swapchain_w;
            if (rh == 0) rh = ctx->swapchain_h;
            has_color = 1;
        } else if (br->color_tex_id != HGFX_TEX_ID_NONE && br->color_tex_id < HGFX_MAX_TEXTURES) {
            HgfxTexture *ct = ctx->textures[br->color_tex_id];
            if (!ct) return HGFX_ERR_INVALID_CMD;
            vk_transition_image(ctx, cmd, ct->image, VK_IMAGE_ASPECT_COLOR_BIT,
                ct->layout, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
                VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
            set_encoded_layout(ctx, ct, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
            color_att.imageView = ct->view;
            if (rw == 0) rw = ct->width;
            if (rh == 0) rh = ct->height;
            has_color = 1;
        }

        if (has_color) {
            color_att.sType       = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
            color_att.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            color_att.loadOp      = to_load_op(cl);
            color_att.storeOp     = to_store_op(cs);
            color_att.clearValue.color.float32[0] = br->clear_rgba[0];
            color_att.clearValue.color.float32[1] = br->clear_rgba[1];
            color_att.clearValue.color.float32[2] = br->clear_rgba[2];
            color_att.clearValue.color.float32[3] = br->clear_rgba[3];

            /* 4x MSAA resolve target */
            if (cs == HGFX_STORE_RESOLVE && br->resolve_tex_id != HGFX_TEX_ID_NONE) {
                color_att.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
                color_att.resolveMode = VK_RESOLVE_MODE_AVERAGE_BIT;
                color_att.resolveImageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
                if (br->resolve_tex_id == HGFX_TEX_ID_SWAPCHAIN) {
                    if (!ctx->has_acquired_image) return HGFX_ERR_INVALID_CMD;
                    uint32_t idx = ctx->acquired_image_idx;
                    VkAccessFlags2 src_access = (ctx->swapchain_layouts[idx] == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL)
                        ? VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT : 0;
                    vk_transition_image(ctx, cmd, ctx->swapchain_images[idx], VK_IMAGE_ASPECT_COLOR_BIT,
                        ctx->swapchain_layouts[idx], VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                        VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, src_access,
                        VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                        VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
                    ctx->swapchain_layouts[idx] = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
                    color_att.resolveImageView = ctx->swapchain_views[idx];
                } else if (br->resolve_tex_id < HGFX_MAX_TEXTURES && ctx->textures[br->resolve_tex_id]) {
                    HgfxTexture *rt = ctx->textures[br->resolve_tex_id];
                    vk_transition_image(ctx, cmd, rt->image, VK_IMAGE_ASPECT_COLOR_BIT,
                        rt->layout, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                        VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
                        VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
                    set_encoded_layout(ctx, rt, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
                    color_att.resolveImageView = rt->view;
                }
            }
        }

        VkRenderingAttachmentInfo depth_att;
        memset(&depth_att, 0, sizeof(depth_att));
        int has_depth = 0;
        if (br->depth_tex_id != HGFX_TEX_ID_NONE && br->depth_tex_id < HGFX_MAX_TEXTURES) {
            HgfxTexture *dt = ctx->textures[br->depth_tex_id];
            if (!dt) return HGFX_ERR_INVALID_CMD;
            vk_transition_image(ctx, cmd, dt->image, VK_IMAGE_ASPECT_DEPTH_BIT,
                dt->layout, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
                VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT);
            set_encoded_layout(ctx, dt, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL);
            depth_att.sType       = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
            depth_att.imageView   = dt->view;
            depth_att.imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
            depth_att.loadOp      = to_load_op(dl);
            depth_att.storeOp     = to_store_op(ds);
            depth_att.clearValue.depthStencil.depth = br->clear_depth;
            has_depth = 1;
        }

        VkRenderingInfo ri;
        memset(&ri, 0, sizeof(ri));
        ri.sType                = VK_STRUCTURE_TYPE_RENDERING_INFO;
        ri.renderArea.extent.width  = rw;
        ri.renderArea.extent.height = rh;
        ri.layerCount           = 1;
        ri.colorAttachmentCount = has_color ? 1u : 0u;
        ri.pColorAttachments    = has_color ? &color_att : NULL;
        ri.pDepthAttachment     = has_depth ? &depth_att : NULL;

        ctx->fn.vkCmdBeginRendering(cmd, &ri);
        ctx->in_render_pass = 1;
        if (!(ctx->dynamic_state_set & HGFX_DYN_VIEWPORT)) {
            VkViewport vp = { 0.0f, (float)rh, (float)rw, -(float)rh, 0.0f, 1.0f };
            ctx->fn.vkCmdSetViewport(cmd, 0, 1, &vp);
        }
        if (!(ctx->dynamic_state_set & HGFX_DYN_SCISSOR)) {
            ctx->fn.vkCmdSetScissor(cmd, 0, 1, &ri.renderArea);
        }
        uint32_t id = has_color ? hgfx_stored_color_id(br) : HGFX_TEX_ID_NONE;
        HgfxTexture *stored = id < HGFX_MAX_TEXTURES ? ctx->textures[id] : NULL;
        ctx->active_stored_color = stored && hgfx_color_can_publish(stored->usage_flags)
            ? id : HGFX_TEX_ID_NONE;
        return HGFX_OK;
    }

    case HGFX_OP_SET_DYNAMIC_STATE: {
        const HgfxCmdDynamicState *ds = &c->u.dynamic_state;
        ctx->dynamic_state_set |= ds->state_mask;
        if (ds->state_mask & HGFX_DYN_VIEWPORT) {
            /* Vulkan 1.1+ negative viewport height matches Metal Y-up NDC identically */
            VkViewport vp;
            vp.x        = ds->vp_x;
            vp.y        = ds->vp_y + ds->vp_h;
            vp.width    = ds->vp_w;
            vp.height   = -ds->vp_h;
            vp.minDepth = ds->min_depth;
            vp.maxDepth = ds->max_depth;
            ctx->fn.vkCmdSetViewport(cmd, 0, 1, &vp);
        }
        if (ds->state_mask & HGFX_DYN_SCISSOR) {
            VkRect2D sc;
            sc.offset.x      = ds->sc_x;
            sc.offset.y      = ds->sc_y;
            sc.extent.width  = ds->sc_w;
            sc.extent.height = ds->sc_h;
            ctx->fn.vkCmdSetScissor(cmd, 0, 1, &sc);
        }
        if (ds->state_mask & HGFX_DYN_CULL_MODE) {
            uint32_t cm = ds->cull_front_flags & 3u;
            VkCullModeFlags vk_cm = (cm == 1u) ? VK_CULL_MODE_FRONT_BIT :
                                    (cm == 2u) ? VK_CULL_MODE_BACK_BIT : VK_CULL_MODE_NONE;
            VkFrontFace vk_ff = (ds->cull_front_flags & 4u) ? VK_FRONT_FACE_CLOCKWISE
                                                            : VK_FRONT_FACE_COUNTER_CLOCKWISE;
            ctx->fn.vkCmdSetCullMode(cmd, vk_cm);
            ctx->fn.vkCmdSetFrontFace(cmd, vk_ff);
        }
        if (ds->state_mask & HGFX_DYN_DEPTH_BIAS) {
            ctx->fn.vkCmdSetDepthBias(cmd, ds->depth_bias_const, 0.0f, 0.0f);
        }
        return HGFX_OK;
    }

    case HGFX_OP_BIND_INDEX: {
        if (c->u.bind_index.buf_id >= HGFX_MAX_BUFFERS) return HGFX_ERR_INVALID_CMD;
        HgfxBuffer *b = ctx->buffers[c->u.bind_index.buf_id];
        uint32_t width = c->u.bind_index.index_type == HGFX_INDEX_U32 ? 4u : 2u;
        if (c->u.bind_index.offset % width || !buffer_range(b, c->u.bind_index.offset, width))
            return HGFX_ERR_INVALID_CMD;
        VkIndexType it = (c->u.bind_index.index_type == HGFX_INDEX_U32) ? VK_INDEX_TYPE_UINT32 : VK_INDEX_TYPE_UINT16;
        ctx->fn.vkCmdBindIndexBuffer(cmd, b->buffer, c->u.bind_index.offset, it);
        return HGFX_OK;
    }

    case HGFX_OP_DRAW_INDEXED:
        ctx->fn.vkCmdDrawIndexed(cmd,
            c->u.draw_indexed.index_count,
            c->u.draw_indexed.instance_count,
            c->u.draw_indexed.first_index,
            c->u.draw_indexed.vertex_offset,
            c->u.draw_indexed.first_instance);
        return HGFX_OK;

    case HGFX_OP_DRAW_INDEXED_INDIRECT: {
        if (c->u.draw_indexed_indirect.buf_id >= HGFX_MAX_BUFFERS) return HGFX_ERR_INVALID_CMD;
        HgfxBuffer *b = ctx->buffers[c->u.draw_indexed_indirect.buf_id];
        uint32_t stride = c->u.draw_indexed_indirect.stride;
        if (!stride) stride = sizeof(VkDrawIndexedIndirectCommand);
        if (!indirect_range(b, c->u.draw_indexed_indirect.offset,
                c->u.draw_indexed_indirect.draw_count, stride, 0)) return HGFX_ERR_INVALID_CMD;
        ctx->fn.vkCmdDrawIndexedIndirect(cmd, b->buffer, c->u.draw_indexed_indirect.offset,
            c->u.draw_indexed_indirect.draw_count, stride);
        return HGFX_OK;
    }

    case HGFX_OP_DRAW_INDEXED_INDIRECT_COUNT: {
        if (!ctx->has_draw_indirect_count) return HGFX_ERR_UNSUPPORTED;
        const HgfxCmdDrawIndexedIndirectCount *d = &c->u.draw_indexed_indirect_count;
        if (d->draw_buf_id >= HGFX_MAX_BUFFERS || d->count_buf_id >= HGFX_MAX_BUFFERS)
            return HGFX_ERR_INVALID_CMD;
        HgfxBuffer *db = ctx->buffers[d->draw_buf_id];
        HgfxBuffer *cb = ctx->buffers[d->count_buf_id];
        if (!indirect_range(db, d->draw_offset, d->max_draw_count, d->stride, 1) ||
            d->count_offset % 4 || !buffer_range(cb, d->count_offset, sizeof(uint32_t)))
            return HGFX_ERR_INVALID_CMD;
        ctx->fn.vkCmdDrawIndexedIndirectCount(cmd, db->buffer, d->draw_offset,
            cb->buffer, d->count_offset, d->max_draw_count, d->stride);
        return HGFX_OK;
    }

    case HGFX_OP_END_RENDER:
        if (ctx->in_render_pass) {
            ctx->fn.vkCmdEndRendering(cmd);
            ctx->in_render_pass = 0;
            ctx->last_stored_color = ctx->active_stored_color;
        }
        return HGFX_OK;

    case HGFX_OP_TIMESTAMP:
        if (ctx->timestamp_pool && c->u.timestamp.query_slot < 64u) {
            ctx->fn.vkCmdWriteTimestamp2(cmd, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                ctx->timestamp_pool, ctx->frame_slot * 64u + c->u.timestamp.query_slot);
        }
        return HGFX_OK;

    case HGFX_OP_COPY_TEXTURE_TO_BUFFER: {
        const HgfxCmdCopyTextureToBuffer *copy = &c->u.copy_texture_to_buffer;
        if (copy->src_tex_id >= HGFX_MAX_TEXTURES || copy->dst_buf_id >= HGFX_MAX_BUFFERS)
            return HGFX_ERR_INVALID_CMD;
        HgfxTexture *st = ctx->textures[copy->src_tex_id];
        HgfxBuffer *db = ctx->buffers[copy->dst_buf_id];
        uint32_t mip = copy->mip_layer & 0xFFFFu, layer = copy->mip_layer >> 16;
        if (!st || !db || !(st->usage_flags & HGFX_TEX_TRANSFER_SRC)) return HGFX_ERR_INVALID_CMD;
        const int depth = st->vk_format == VK_FORMAT_D32_SFLOAT;
        const uint32_t bytes = depth ? 4u : st->texel_bytes;
        const VkImageAspectFlags aspect = depth ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
        if (!bytes || st->samples != 1 || mip >= st->mips || layer >= st->layers ||
            !copy->width || copy->width > hgfx_mip_extent(st->width, mip) ||
            !copy->height || copy->height > hgfx_mip_extent(st->height, mip) ||
            copy->dst_off % bytes || copy->dst_off > db->size ||
            (uint64_t)copy->width * copy->height > (db->size - copy->dst_off) / bytes)
            return HGFX_ERR_INVALID_CMD;
        vk_transition_image(ctx, cmd, st->image, aspect,
            st->layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
            VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
        set_encoded_layout(ctx, st, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);

        VkBufferImageCopy reg;
        memset(&reg, 0, sizeof(reg));
        reg.bufferOffset                    = copy->dst_off;
        reg.imageSubresource.aspectMask     = aspect;
        reg.imageSubresource.mipLevel       = mip;
        reg.imageSubresource.baseArrayLayer = layer;
        reg.imageSubresource.layerCount     = 1;
        reg.imageExtent.width               = copy->width;
        reg.imageExtent.height              = copy->height;
        reg.imageExtent.depth               = 1;
        ctx->fn.vkCmdCopyImageToBuffer(cmd, st->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            db->buffer, 1, &reg);

        /* Ensure host visibility after timeline wait */
        VkMemoryBarrier2 mb;
        memset(&mb, 0, sizeof(mb));
        mb.sType         = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
        mb.srcStageMask  = VK_PIPELINE_STAGE_2_COPY_BIT;
        mb.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
        mb.dstStageMask  = VK_PIPELINE_STAGE_2_HOST_BIT;
        mb.dstAccessMask = VK_ACCESS_2_HOST_READ_BIT;
        VkDependencyInfo dep;
        memset(&dep, 0, sizeof(dep));
        dep.sType              = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
        dep.memoryBarrierCount = 1;
        dep.pMemoryBarriers    = &mb;
        ctx->fn.vkCmdPipelineBarrier2(cmd, &dep);
        return HGFX_OK;
    }

    case HGFX_OP_DRAW_SDF_DECALS: {
        const HgfxCmdDrawSdfDecals *d = &c->u.draw_sdf_decals;
        if (d->pso_id >= HGFX_MAX_PIPELINES || d->index_buf_id >= HGFX_MAX_BUFFERS ||
            d->decal_buf_id >= HGFX_MAX_BUFFERS || d->camera_ubo_id >= HGFX_MAX_BUFFERS ||
            d->atlas_tex_id >= HGFX_MAX_TEXTURES) {
            return HGFX_ERR_INVALID_CMD;
        }
        HgfxPipeline *pso = ctx->pipelines[d->pso_id];
        HgfxBuffer   *ib  = ctx->buffers[d->index_buf_id];
        if (!pso || pso->is_compute || !ib) return HGFX_ERR_INVALID_CMD;
        if (d->decal_count == 0u) return HGFX_OK;

        bind_pipeline(ctx, cmd, pso, VK_PIPELINE_BIND_POINT_GRAPHICS);
        ctx->fn.vkCmdSetDepthBias(cmd, d->depth_bias_const, 0.0f, d->depth_bias_slope);

        uint32_t pc[8] = {
            d->decal_buf_id, d->atlas_tex_id, d->sampler_id, d->camera_ubo_id,
            d->camera_ubo_off, d->first_decal, 0u, 0u
        };
        ctx->fn.vkCmdPushConstants(cmd, ctx->pipe_layout,
            VK_SHADER_STAGE_ALL, 0u, sizeof(pc), pc);
        ctx->fn.vkCmdBindIndexBuffer(cmd, ib->buffer, 0u, VK_INDEX_TYPE_UINT16);
        ctx->fn.vkCmdDrawIndexed(cmd, 6u, d->decal_count, 0u, 0, d->first_decal);
        ctx->fn.vkCmdSetDepthBias(cmd, 0.0f, 0.0f, 0.0f);
        return HGFX_OK;
    }

    default:
        return HGFX_ERR_INVALID_CMD;
    }
}

int32_t hgfx_frame_encode(void *ctx_handle, const uint8_t *cmd_bytes, uint64_t cmd_len) {
    HgfxContext *ctx = ctx_handle;
    if (!ctx || !ctx->frame_active) return HGFX_ERR_INVALID_ARG;

    uint32_t slot = ctx->frame_slot;
    VkCommandPool pool = ctx->cmd_pools[slot];
    VkCommandBuffer cmd = ctx->cmd_bufs[slot];
    discard_encode(ctx);
    VkResult vr = ctx->fn.vkResetCommandPool(ctx->device, pool, 0);
    if (vr != VK_SUCCESS) return vk_error(vr);
    release_frame_pipelines(ctx, slot);

    VkCommandBufferBeginInfo bi;
    memset(&bi, 0, sizeof(bi));
    bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vr = ctx->fn.vkBeginCommandBuffer(cmd, &bi);
    if (vr != VK_SUCCESS) return vk_error(vr);

    if (ctx->timestamp_pool) {
        ctx->fn.vkCmdResetQueryPool(cmd, ctx->timestamp_pool, slot * 64u, 64u);
    }

    /* Batched DEVICE_ONLY uploads go first; they stay queued until this recording is submitted. */
    record_pending_copies(ctx, cmd);

    ctx->fn.vkCmdSetFrontFace(cmd, VK_FRONT_FACE_COUNTER_CLOCKWISE);
    ctx->fn.vkCmdSetDepthBias(cmd, 0.0f, 0.0f, 0.0f);
    ctx->dynamic_state_set = 0;
    ctx->last_compute_pso = NULL;
    ctx->last_graphics_pso = NULL;
    ctx->encode_serial++;
    ctx->encode_unsubmitted = 1;
    if (ctx->has_acquired_image) {
        ctx->submitted_image_layout = ctx->swapchain_layouts[ctx->acquired_image_idx];
    }
    ctx->active_cmd     = cmd;
    ctx->in_render_pass = 0;
    ctx->last_stored_color = HGFX_TEX_ID_NONE;
    int32_t rc = hgfx_cmd_decode(cmd_bytes, cmd_len, vk_exec_cmd, ctx);
    if (ctx->in_render_pass) {
        ctx->fn.vkCmdEndRendering(cmd);
        ctx->in_render_pass = 0;
    }

    if (rc == HGFX_OK && ctx->has_acquired_image) {
        uint32_t idx = ctx->acquired_image_idx;
        VkAccessFlags2 src_access = (ctx->swapchain_layouts[idx] == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL)
            ? VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT : 0;
        /* dstStageMask matches present_sems[idx] signal stageMask so the layout
         * transition is in the signal semaphore's first sync scope before vkQueuePresentKHR. */
        vk_transition_image(ctx, cmd, ctx->swapchain_images[idx], VK_IMAGE_ASPECT_COLOR_BIT,
            ctx->swapchain_layouts[idx], VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
            VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, src_access,
            VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, 0);
        ctx->swapchain_layouts[idx] = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    }

    ctx->active_cmd = VK_NULL_HANDLE;
    vr = ctx->fn.vkEndCommandBuffer(cmd);
    if (rc == HGFX_OK && vr != VK_SUCCESS) rc = vk_error(vr);
    if (rc != HGFX_OK) {
        discard_encode(ctx);
        return rc;
    }
    ctx->frame_encoded = 1;
    ctx->encoded_copy_count = ctx->pending_copy_count;
    ctx->staging_encoded_end = ctx->staging_head;
    return HGFX_OK;
}

int32_t hgfx_frame_latch_and_submit(
    void *ctx_handle,
    void *camera_ubo_handle, uint64_t camera_off,
    const float *camera_f32, uint64_t camera_len)
{
    HgfxContext *ctx = ctx_handle;
    HgfxBuffer *camera_ubo = camera_ubo_handle;
    if (!ctx || !ctx->frame_active || !ctx->frame_encoded) return HGFX_ERR_INVALID_ARG;

    /* Late latch: overwrite the 64-byte view uniform after all draws are encoded and before submit. */
    if (camera_ubo && camera_f32 && camera_len > 0) {
        if (camera_len > UINT64_MAX / sizeof(float)) return HGFX_ERR_INVALID_ARG;
        uint64_t bytes = camera_len * sizeof(float);
        if (camera_ubo->ctx != ctx || !camera_ubo->mapped ||
            camera_off > camera_ubo->size || bytes > camera_ubo->size - camera_off) {
            return HGFX_ERR_INVALID_ARG;
        }
        memcpy((uint8_t *)camera_ubo->mapped + camera_off, camera_f32, (size_t)bytes);
    }

    uint32_t slot = ctx->frame_slot;
    uint64_t prev_val = ctx->timeline_value;
    uint64_t sig_val  = prev_val + 1u;

    VkCommandBufferSubmitInfo cbsi;
    memset(&cbsi, 0, sizeof(cbsi));
    cbsi.sType         = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO;
    cbsi.commandBuffer = ctx->cmd_bufs[slot];

    VkSemaphoreSubmitInfo wait_sems[2];
    memset(wait_sems, 0, sizeof(wait_sems));
    uint32_t wait_cnt = 0u;
    if (prev_val > 0u) {
        /* GPU-side cross-frame ordering: wait on prior frame's completion without stalling CPU */
        wait_sems[wait_cnt].sType     = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
        wait_sems[wait_cnt].semaphore = ctx->timeline_sem;
        wait_sems[wait_cnt].value     = prev_val;
        wait_sems[wait_cnt].stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
        wait_cnt++;
    }
    if (ctx->has_acquired_image) {
        wait_sems[wait_cnt].sType     = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
        wait_sems[wait_cnt].semaphore = ctx->acquire_sems[slot];
        wait_sems[wait_cnt].stageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
        wait_cnt++;
    }

    VkSemaphoreSubmitInfo sig_sems[2];
    memset(sig_sems, 0, sizeof(sig_sems));
    sig_sems[0].sType     = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
    sig_sems[0].semaphore = ctx->timeline_sem;
    sig_sems[0].value     = sig_val;
    sig_sems[0].stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    uint32_t sig_cnt = 1u;

    if (ctx->has_acquired_image) {
        sig_sems[1].sType     = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
        sig_sems[1].semaphore = ctx->present_sems[ctx->acquired_image_idx];
        sig_sems[1].stageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
        sig_cnt = 2u;
    }

    VkSubmitInfo2 si;
    memset(&si, 0, sizeof(si));
    si.sType                    = VK_STRUCTURE_TYPE_SUBMIT_INFO_2;
    si.waitSemaphoreInfoCount   = wait_cnt;
    si.pWaitSemaphoreInfos      = wait_cnt ? wait_sems : NULL;
    si.commandBufferInfoCount   = 1u;
    si.pCommandBufferInfos      = &cbsi;
    si.signalSemaphoreInfoCount = sig_cnt;
    si.pSignalSemaphoreInfos    = sig_sems;

    uint64_t submit_ns = hgfx_mono_ns();
    hgfx_pacer_record_cpu_encode(&ctx->pacer, submit_ns - ctx->frame_begin_ns);
    ctx->pacer.last_submit_ns = submit_ns;
    ctx->frame_submit_ns[slot] = submit_ns;

    VkResult sr = ctx->fn.vkQueueSubmit2(ctx->queue, 1, &si, VK_NULL_HANDLE);
    if (sr != VK_SUCCESS) {
        if (ctx->has_acquired_image) {
            /* Nothing will wait on the acquire semaphore or present the image. */
            ctx->abandoned_acquires |= 1u << slot;
            ctx->swapchain_needs_recreate = 1;
        }
        discard_encode(ctx);
        end_active_frame(ctx);
        return vk_error(sr);
    }
    ctx->encode_unsubmitted = 0;
    ctx->timeline_value = sig_val;
    ctx->frame_slot_values[slot] = sig_val;
    if (ctx->encoded_copy_count) {
        ctx->frame_staging_end[slot] = ctx->staging_encoded_end;
        ctx->pending_copy_count -= ctx->encoded_copy_count;
        memmove(ctx->copy_targets, ctx->copy_targets + ctx->encoded_copy_count,
            ctx->pending_copy_count * sizeof(*ctx->copy_targets));
        memmove(ctx->pending_copies, ctx->pending_copies + ctx->encoded_copy_count,
            ctx->pending_copy_count * sizeof(*ctx->pending_copies));
        ctx->encoded_copy_count = 0;
    }

    int32_t rc = HGFX_OK;
    if (ctx->has_acquired_image && ctx->swapchain) {
        VkPresentInfoKHR pi;
        memset(&pi, 0, sizeof(pi));
        pi.sType              = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
        pi.waitSemaphoreCount = 1;
        pi.pWaitSemaphores    = &ctx->present_sems[ctx->acquired_image_idx];
        pi.swapchainCount     = 1;
        pi.pSwapchains        = &ctx->swapchain;
        pi.pImageIndices      = &ctx->acquired_image_idx;

        VkResult pr = ctx->fn.vkQueuePresentKHR(ctx->queue, &pi);
        if (pr == VK_SUCCESS || pr == VK_SUBOPTIMAL_KHR) ctx->presents_queued++;
        if (pr == VK_ERROR_OUT_OF_DATE_KHR) ctx->presents_rejected++;
        if (pr == VK_ERROR_OUT_OF_DATE_KHR || pr == VK_SUBOPTIMAL_KHR) {
            ctx->swapchain_needs_recreate = 1;
        } else if (pr != VK_SUCCESS) {
            rc = vk_error(pr);
        }
    }

    end_active_frame(ctx);
    return rc;
}

int32_t hgfx_present_counts(void *ctx_handle, uint64_t *out, uint64_t out_len) {
    HgfxContext *ctx = ctx_handle;
    if (!ctx || !out || out_len < 2u) return HGFX_ERR_INVALID_ARG;
    out[0] = ctx->presents_queued;
    out[1] = ctx->presents_rejected;
    return HGFX_OK;
}

int32_t hgfx_wait_idle(void *ctx_handle) {
    HgfxContext *ctx = ctx_handle;
    if (!ctx || !ctx->device) return HGFX_ERR_INVALID_ARG;
    VkResult vr = ctx->fn.vkDeviceWaitIdle(ctx->device);
    if (vr != VK_SUCCESS) return vk_error(vr);
    release_completed(ctx, ctx->timeline_value);
    return HGFX_OK;
}

int32_t hgfx_validation_counts(void *ctx_handle, uint64_t *out, uint64_t out_len) {
    HgfxContext *ctx = ctx_handle;
    if (!ctx || !out || out_len < 4u) return HGFX_ERR_INVALID_ARG;
    if (!ctx->debug_messenger) return HGFX_ERR_UNSUPPORTED;
    out[0] = atomic_load_explicit(&ctx->validation_errors, memory_order_relaxed);
    out[1] = atomic_load_explicit(&ctx->validation_warnings, memory_order_relaxed);
    out[2] = atomic_load_explicit(&ctx->validation_info, memory_order_relaxed);
    out[3] = ctx->validation_info_enabled;
    return HGFX_OK;
}

/* Internal test helpers (localized out of shipped archive) */
int32_t hgfx_download_u8(void *ctx_handle, void *src_handle, uint64_t src_off, uint8_t *dst, uint64_t len) {
    HgfxBuffer *src = src_handle;
    if (!src || !(src->usage_flags & HGFX_USAGE_READBACK)) return HGFX_ERR_INVALID_ARG;
    return hgfx_internal_readback_buffer(ctx_handle, src, src_off, dst, len);
}

int32_t hgfx_internal_readback_buffer(
    HgfxContext *ctx, HgfxBuffer *buf, uint64_t offset, void *dst, uint64_t size)
{
    if (!ctx || !buf || buf->ctx != ctx || !buf->mapped || (!dst && size) ||
        offset > buf->size || size > buf->size - offset) return HGFX_ERR_INVALID_ARG;
    if (size == 0) return HGFX_OK;
    int32_t rc = hgfx_wait_idle(ctx);
    if (rc != HGFX_OK) return rc;
    memcpy(dst, (const uint8_t *)buf->mapped + offset, (size_t)size);
    return HGFX_OK;
}

uint32_t hgfx_internal_validation_error_count(HgfxContext *ctx) {
    return ctx ? atomic_load_explicit(&ctx->validation_errors, memory_order_relaxed) : 0u;
}

uint32_t hgfx_pipeline_id(void *pso_handle) {
    HgfxPipeline *pso = pso_handle;
    return pso ? pso->slot_id : 0u;
}
