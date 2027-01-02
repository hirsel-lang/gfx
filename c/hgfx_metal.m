/*
 * Direct Metal 3 backend for hirsel.ai/gfx (macOS Apple Silicon / aarch64-apple-darwin).
 *
 * Compiled with `-fno-objc-arc -fno-objc-msgsend-selector-stubs`.
 * Zero `@interface` / `@implementation` definitions.
 *
 * Implements:
 *   - Unified-memory zero-copy shared ring (`MTLResourceStorageModeShared | WriteCombined`)
 *   - Tier-2 Argument Buffer bindless table at `[[buffer(1)]]` + `useResource:` residency
 *   - Precompiled `.metallib` loading via `dispatch_data_create` + `newLibraryWithData:error:`
 *   - `MTLBinaryArchive` + `MTLPipelineOptionFailOnBinaryArchiveMiss`
 *   - Forward 4x MSAA with `MTLStorageModeMemoryless` depth & MSAA color attachments,
 *         zero depth prepass, zero TAA, alpha-to-coverage for cutouts
 *   - Late-latched 64-byte view uniform overwritten before `[cmdBuf commit]`,
 *         in-engine empty-queue pacer from `[cmdBuf addCompletedHandler:]`,
 *         direct `[layer nextDrawable]` — ZERO `CAMetalDisplayLink` and ZERO runloop thread
 *   - Single paged instanced indirect draw (`drawIndexedPrimitives:... indirectBuffer:`)
 */

#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#import <QuartzCore/CAMetalLayer.h>
#include <dispatch/dispatch.h>
#include <stdlib.h>
#include <string.h>

#include "hgfx_internal.h"
#include "hgfx_abi.h"

/* Matches Slang's generated `BindlessHeap_default_0` layout byte-for-byte */
typedef struct HgfxMetalBindlessHeap {
    uint64_t buffers[HGFX_MAX_BUFFERS];   /* MTLBuffer.gpuAddress */
    uint64_t textures[HGFX_MAX_TEXTURES]; /* MTLTexture.gpuResourceID._impl */
    uint64_t samplers[32];                /* MTLSamplerState.gpuResourceID._impl */
} HgfxMetalBindlessHeap;

struct HgfxBuffer {
    HgfxContext   *ctx;
    id<MTLBuffer>  buffer;
    void          *mapped;
    uint64_t       size;
    uint32_t       usage_flags;
    uint32_t       slot_id;
    uint32_t       scatter_slot;
    uint64_t       scatter_token;
};

struct HgfxTexture {
    HgfxContext    *ctx;
    id<MTLTexture>  texture;
    MTLPixelFormat  pixel_format;
    uint32_t        width;
    uint32_t        height;
    uint32_t        mips;
    uint32_t        layers;
    uint32_t        samples;
    uint32_t        usage_flags;
    uint32_t        slot_id;
    uint32_t        texel_bytes;
};

struct HgfxPipeline {
    HgfxContext              *ctx;
    id<MTLComputePipelineState> compute_pso;
    id<MTLRenderPipelineState>  render_pso;
    id<MTLDepthStencilState>    depth_state;
    int                       is_compute;
    uint32_t                  slot_id;
    MTLCullMode               cull_mode;
};

struct HgfxContext {
    id<MTLDevice>        device;
    id<MTLCommandQueue>  queue;
    id<MTLLibrary>       shader_lib;
    id<MTLBinaryArchive> binary_archive;
    id<MTLBuffer>        bindless_buf;
    HgfxMetalBindlessHeap *bindless_map;
    id<MTLSamplerState>  samplers[2];

    HgfxWindow          *window;
    CAMetalLayer        *layer;
    id<CAMetalDrawable>  current_drawable;
    uint64_t             presents_queued;
    dispatch_queue_t    drawable_queue;
    dispatch_semaphore_t drawable_ready;
    id<CAMetalDrawable>  staged_drawable;
    int                 drawable_pending;
    int                 pending_resize; /* the drawable size changed; frame_begin says so once */
    id<MTLCommandBuffer> current_cmd;

    dispatch_semaphore_t in_flight_sem[HGFX_FRAMES_IN_FLIGHT];
    uint32_t             frame_slot;
    _Atomic uint64_t     last_gpu_complete_ns;
    _Atomic uint64_t     last_gpu_submit_ns;
    NSMutableData       *presentation_stamp;

    int                  headless;
    uint32_t             create_flags;
    uint32_t             present_mode;
    uint32_t             caps_bits;
    uint32_t             width;
    uint32_t             height;
    uint32_t             headless_scale_x120; /* set by headless placement */
    int                  frame_active;
    int                  frame_encoded;
    uint64_t             frame_begin_ns;

    /* Active encoders while decoding command stream */
    id<MTLComputeCommandEncoder> compute_enc;
    id<MTLRenderCommandEncoder>  render_enc;
    int                          dynamic_cull;
    id<MTLBlitCommandEncoder>    blit_enc;
    uint32_t                     active_stored_color;
    uint32_t                     last_stored_color;
    uint8_t                      unpublished_color[HGFX_MAX_TEXTURES];
    id<MTLBuffer>                bound_index_buf;
    uint64_t                     bound_index_off;
    MTLIndexType                 bound_index_type;
    uint8_t                      push_const_cache[128];
    uint8_t                      push_const_len;

    HgfxBuffer          *buffers[HGFX_MAX_BUFFERS];
    HgfxTexture         *textures[HGFX_MAX_TEXTURES];
    HgfxPipeline        *pipelines[HGFX_MAX_PIPELINES];
    uint32_t             next_buf_slot;
    uint32_t             next_tex_slot;
    uint32_t             next_pso_slot;

    HgfxInputState       input;
    HgfxPacer            pacer;
    _Atomic uint64_t     refcount;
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

static MTLPixelFormat to_mtl_format(uint32_t fmt) {
    switch (fmt) {
    case HGFX_FORMAT_RGBA8_UNORM:  return MTLPixelFormatRGBA8Unorm;
    case HGFX_FORMAT_RGBA8_SRGB:   return MTLPixelFormatRGBA8Unorm_sRGB;
    case HGFX_FORMAT_BGRA8_UNORM:  return MTLPixelFormatBGRA8Unorm;
    case HGFX_FORMAT_BGRA8_SRGB:   return MTLPixelFormatBGRA8Unorm_sRGB;
    case HGFX_FORMAT_R32_FLOAT:    return MTLPixelFormatR32Float;
    case HGFX_FORMAT_D32_FLOAT:    return MTLPixelFormatDepth32Float;
    case HGFX_FORMAT_R8_UNORM:     return MTLPixelFormatR8Unorm;
    case HGFX_FORMAT_RGBA16_FLOAT: return MTLPixelFormatRGBA16Float;
    default:                       return MTLPixelFormatInvalid;
    }
}

static void end_active_encoders(HgfxContext *ctx) {
    if (ctx->compute_enc) {
        [ctx->compute_enc endEncoding];
        [ctx->compute_enc release];
        ctx->compute_enc = nil;
    }
    if (ctx->render_enc) {
        [ctx->render_enc endEncoding];
        [ctx->render_enc release];
        ctx->render_enc = nil;
    }
    if (ctx->blit_enc) {
        [ctx->blit_enc endEncoding];
        [ctx->blit_enc release];
        ctx->blit_enc = nil;
    }
}

static void mark_residency_compute(HgfxContext *ctx, id<MTLComputeCommandEncoder> enc) {
    for (uint32_t i = 1; i < HGFX_MAX_BUFFERS; ++i) {
        if (ctx->buffers[i]) {
            [enc useResource:ctx->buffers[i]->buffer usage:MTLResourceUsageRead | MTLResourceUsageWrite];
        }
    }
    for (uint32_t i = 1; i < HGFX_MAX_TEXTURES; ++i) {
        if (ctx->textures[i] && !(ctx->textures[i]->usage_flags & HGFX_TEX_MEMORYLESS)) {
            [enc useResource:ctx->textures[i]->texture usage:MTLResourceUsageRead];
        }
    }
}

static void mark_residency_render(HgfxContext *ctx, id<MTLRenderCommandEncoder> enc) {
    for (uint32_t i = 1; i < HGFX_MAX_BUFFERS; ++i) {
        if (ctx->buffers[i]) {
            [enc useResource:ctx->buffers[i]->buffer
                       usage:MTLResourceUsageRead
                      stages:MTLRenderStageVertex | MTLRenderStageFragment];
        }
    }
    for (uint32_t i = 1; i < HGFX_MAX_TEXTURES; ++i) {
        if (ctx->textures[i] && !ctx->unpublished_color[i] &&
            hgfx_color_can_publish(ctx->textures[i]->usage_flags)) {
            [enc useResource:ctx->textures[i]->texture
                       usage:MTLResourceUsageRead
                      stages:MTLRenderStageFragment];
        }
    }
}

void *hgfx_create(
    uint32_t width, uint32_t height, uint32_t flags,
    const uint8_t *title_utf8, uint64_t title_len,
    const uint8_t *pso_cache_ptr, uint64_t pso_cache_len)
{
    (void)pso_cache_ptr; (void)pso_cache_len;
    hgfx_clear_create_error();
    @autoreleasepool {
        id<MTLDevice> dev = MTLCreateSystemDefaultDevice();
        if (!dev) return NULL;

        HgfxContext *ctx = (HgfxContext *)calloc(1, sizeof(HgfxContext));
        if (!ctx) {
            [dev release];
            return NULL;
        }
        atomic_init(&ctx->refcount, 1u);
        ctx->device        = dev;
        ctx->queue         = [dev newCommandQueue];
        ctx->headless      = (flags & HGFX_FLAG_HEADLESS) ? 1 : 0;
        ctx->create_flags  = flags;
        ctx->present_mode  = HGFX_PRESENT_LOW_LATENCY_PACED;
        ctx->width         = width ? width : 1280u;
        ctx->height        = height ? height : 720u;
        ctx->headless_scale_x120 = 120u;
        ctx->next_buf_slot = 1u;
        ctx->next_tex_slot = 1u;
        ctx->next_pso_slot = 1u;
        for (uint32_t slot = 0; slot < HGFX_FRAMES_IN_FLIGHT; ++slot) {
            ctx->in_flight_sem[slot] = dispatch_semaphore_create(1);
        }
        ctx->presentation_stamp = [[NSMutableData alloc] initWithLength:sizeof(_Atomic uint64_t)];
        if (!ctx->presentation_stamp) {
            hgfx_destroy(ctx);
            return NULL;
        }
        atomic_init((_Atomic uint64_t *)[ctx->presentation_stamp mutableBytes], 0);
        hgfx_pacer_init(&ctx->pacer, 16666667ull);

        ctx->caps_bits = HGFX_CAP_ALPHA_TO_COVERAGE | HGFX_CAP_MSAA_4X;
        if ([dev hasUnifiedMemory]) ctx->caps_bits |= HGFX_CAP_UNIFIED_MEMORY;
        if (ctx->headless)          ctx->caps_bits |= HGFX_CAP_HEADLESS;

        /* Tier-2 Argument Buffer bindless table (StorageModeShared) */
        ctx->bindless_buf = [dev newBufferWithLength:sizeof(HgfxMetalBindlessHeap)
                                             options:MTLResourceStorageModeShared];
        ctx->bindless_map = (HgfxMetalBindlessHeap *)[ctx->bindless_buf contents];
        memset(ctx->bindless_map, 0, sizeof(HgfxMetalBindlessHeap));

        /* Default linear & nearest samplers */
        for (uint32_t s = 0; s < 2u; ++s) {
            MTLSamplerDescriptor *sd = [[MTLSamplerDescriptor alloc] init];
            sd.minFilter = (s == 0u) ? MTLSamplerMinMagFilterLinear : MTLSamplerMinMagFilterNearest;
            sd.magFilter = (s == 0u) ? MTLSamplerMinMagFilterLinear : MTLSamplerMinMagFilterNearest;
            sd.sAddressMode = MTLSamplerAddressModeClampToEdge;
            sd.tAddressMode = MTLSamplerAddressModeClampToEdge;
            sd.supportArgumentBuffers = YES;
            ctx->samplers[s] = [dev newSamplerStateWithDescriptor:sd];
            ctx->bindless_map->samplers[s] = ctx->samplers[s].gpuResourceID._impl;
            [sd release];
        }

        /* MTLBinaryArchive for zero-stutter PSO caching */
        MTLBinaryArchiveDescriptor *bad = [[MTLBinaryArchiveDescriptor alloc] init];
        NSError *err = nil;
        ctx->binary_archive = [dev newBinaryArchiveWithDescriptor:bad error:&err];
        [bad release];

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
                hgfx_destroy(ctx);
                return NULL;
            }
            ctx->layer = (CAMetalLayer *)hgfx_win_macos_metal_layer(ctx->window);
            ctx->layer.device = dev;
            ctx->layer.pixelFormat = (flags & HGFX_FLAG_HDR)
                ? MTLPixelFormatRGBA16Float : MTLPixelFormatBGRA8Unorm_sRGB;
            ctx->drawable_queue = dispatch_queue_create("ai.hirsel.gfx.drawable", DISPATCH_QUEUE_SERIAL);
            ctx->drawable_ready = dispatch_semaphore_create(0);
            if (!ctx->drawable_queue || !ctx->drawable_ready) {
                hgfx_destroy(ctx);
                return NULL;
            }
            ctx->layer.allowsNextDrawableTimeout = YES;
            ctx->layer.framebufferOnly = YES;
            ctx->layer.displaySyncEnabled = YES;
        }
        return ctx;
    }
}

static void hgfx_ctx_finalize(HgfxContext *ctx) {
    @autoreleasepool {
        if (ctx->queue) hgfx_wait_idle(ctx);
        end_active_encoders(ctx);
        if (ctx->drawable_queue) {
            dispatch_sync(ctx->drawable_queue, ^{});
            if (ctx->staged_drawable) [ctx->staged_drawable release];
            dispatch_release(ctx->drawable_queue);
        }
        if (ctx->drawable_ready) dispatch_release(ctx->drawable_ready);
        [ctx->presentation_stamp release];
        if (ctx->current_drawable) [ctx->current_drawable release];
        if (ctx->current_cmd)      [ctx->current_cmd release];
        for (uint32_t s = 0; s < 2u; ++s) {
            if (ctx->samplers[s]) [ctx->samplers[s] release];
        }
        if (ctx->bindless_buf)   [ctx->bindless_buf release];
        if (ctx->binary_archive) [ctx->binary_archive release];
        if (ctx->shader_lib)     [ctx->shader_lib release];
        if (ctx->queue)          [ctx->queue release];
        if (ctx->device)         [ctx->device release];
        if (ctx->frame_active) dispatch_semaphore_signal(ctx->in_flight_sem[ctx->frame_slot]);
        for (uint32_t slot = 0; slot < HGFX_FRAMES_IN_FLIGHT; ++slot) {
            if (ctx->in_flight_sem[slot]) dispatch_release(ctx->in_flight_sem[slot]);
        }
        if (ctx->window)         hgfx_win_destroy(ctx->window);
    }
    free(ctx);
}

int32_t hgfx_destroy(void *ctx_handle) {
    HgfxContext *ctx = ctx_handle;
    if (!ctx) return HGFX_OK;
    /* Restore a display mode exclusive placement changed now, not when the last child handle
     * releases the context. */
    if (ctx->window) hgfx_win_macos_restore_display(ctx->window);
    if (ctx->queue) hgfx_wait_idle(ctx);
    hgfx_ctx_release(ctx);
    return HGFX_OK;
}

int32_t hgfx_set_present_mode(void *ctx_handle, uint32_t mode) {
    HgfxContext *ctx = ctx_handle;
    if (!ctx || mode > HGFX_PRESENT_FIFO_VSYNC) return HGFX_ERR_INVALID_ARG;
    ctx->present_mode = mode;
    if (ctx->layer) {
        /* No CAMetalDisplayLink; control sync directly on CAMetalLayer */
        ctx->layer.displaySyncEnabled = (mode == HGFX_PRESENT_IMMEDIATE_TEAR) ? NO : YES;
        ctx->layer.maximumDrawableCount = (mode == HGFX_PRESENT_FIFO_VSYNC) ? 3 : 2;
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
                              refresh_mhz, &ctx->width, &ctx->height, &ctx->headless_scale_x120);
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
    return ctx->window ? hgfx_win_set_cursor_locked(ctx->window, locked) : HGFX_OK;
}

int32_t hgfx_get_surface_info(void *ctx_handle, uint32_t *out_u32, uint64_t out_len) {
    HgfxContext *ctx = ctx_handle;
    if (!ctx || !out_u32 || out_len < 6u) return HGFX_ERR_INVALID_ARG;
    uint32_t pw = ctx->width, ph = ctx->height, sc = ctx->headless_scale_x120, hz = 60000u;
    if (ctx->window) hgfx_win_get_info(ctx->window, &pw, &ph, &sc, &hz, NULL, NULL);
    out_u32[0] = pw;
    out_u32[1] = ph;
    out_u32[2] = sc;
    out_u32[3] = hz;
    out_u32[4] = HGFX_BACKEND_METAL;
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
    if (ctx->window) hgfx_win_poll(ctx->window);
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
    if (!ctx || !blob_ptr || blob_len == 0) return HGFX_ERR_INVALID_ARG;
    @autoreleasepool {
        /* Precompiled .metallib via dispatch_data_create — no runtime MSL compiler. */
        dispatch_data_t data = dispatch_data_create(blob_ptr, (size_t)blob_len, NULL, DISPATCH_DATA_DESTRUCTOR_DEFAULT);
        NSError *err = nil;
        id<MTLLibrary> lib = [ctx->device newLibraryWithData:data error:&err];
        dispatch_release(data);
        if (!lib) return HGFX_ERR_INVALID_ARG;
        if (ctx->shader_lib) [ctx->shader_lib release];
        ctx->shader_lib = lib;
        return HGFX_OK;
    }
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
    if (!ctx || !ctx->shader_lib || !shader_or_entry || shader_len == 0) return NULL;
    uint32_t req_slot = (spec_u32 && spec_len >= 1u) ? spec_u32[0] : 0u;
    uint32_t slot = alloc_pso_slot(ctx, req_slot);
    if (slot == 0) return NULL;

    @autoreleasepool {
        NSString *name = [[NSString alloc] initWithBytes:shader_or_entry
                                                  length:(NSUInteger)shader_len
                                                encoding:NSUTF8StringEncoding];
        id<MTLFunction> fn = [ctx->shader_lib newFunctionWithName:name];
        [name release];
        if (!fn) return NULL;

        MTLComputePipelineDescriptor *desc = [[MTLComputePipelineDescriptor alloc] init];
        desc.computeFunction = fn;
        if (ctx->binary_archive) {
            desc.binaryArchives = @[ctx->binary_archive];
        }
        MTLPipelineOption opts = (ctx->create_flags & HGFX_FLAG_FAIL_ON_PSO_MISS)
            ? MTLPipelineOptionFailOnBinaryArchiveMiss : MTLPipelineOptionNone;
        NSError *err = nil;
        id<MTLComputePipelineState> cps = [ctx->device newComputePipelineStateWithDescriptor:desc
                                                                                     options:opts
                                                                                  reflection:nil
                                                                                       error:&err];
        if (cps && ctx->binary_archive && !(ctx->create_flags & HGFX_FLAG_FAIL_ON_PSO_MISS)) {
            [ctx->binary_archive addComputePipelineFunctionsWithDescriptor:desc error:nil];
        }
        [desc release];
        [fn release];
        if (!cps) return NULL;

        HgfxPipeline *pso = (HgfxPipeline *)calloc(1, sizeof(HgfxPipeline));
        if (!pso) {
            [cps release];
            return NULL;
        }
        pso->ctx         = ctx;
        pso->compute_pso = cps;
        pso->is_compute  = 1;
        pso->slot_id     = slot;
        ctx->pipelines[slot] = pso;
        hgfx_ctx_retain(ctx);
        return pso;
    }
}

void *hgfx_create_graphics_pipeline(
    void *ctx_handle,
    const uint8_t *vs_ptr, uint64_t vs_len,
    const uint8_t *fs_ptr, uint64_t fs_len,
    const uint32_t *desc_u32, uint64_t desc_len)
{
    HgfxContext *ctx = ctx_handle;
    if (!ctx || !ctx->shader_lib || !vs_ptr || vs_len == 0 || !fs_ptr || fs_len == 0 ||
        !desc_u32 || desc_len < 6u)
    {
        return NULL;
    }
    uint32_t slot = alloc_pso_slot(ctx, desc_u32[0]);
    if (slot == 0) return NULL;

    @autoreleasepool {
        NSString *vname = [[NSString alloc] initWithBytes:vs_ptr length:(NSUInteger)vs_len encoding:NSUTF8StringEncoding];
        NSString *fname = [[NSString alloc] initWithBytes:fs_ptr length:(NSUInteger)fs_len encoding:NSUTF8StringEncoding];
        id<MTLFunction> vfn = [ctx->shader_lib newFunctionWithName:vname];
        id<MTLFunction> ffn = [ctx->shader_lib newFunctionWithName:fname];
        [vname release];
        [fname release];
        if (!vfn || !ffn) {
            if (vfn) [vfn release];
            if (ffn) [ffn release];
            return NULL;
        }

        MTLPixelFormat color_fmt = to_mtl_format(desc_u32[1]);
        MTLPixelFormat depth_fmt = to_mtl_format(desc_u32[2]);
        uint32_t samples = (desc_u32[3] == 4u) ? 4u : 1u;
        uint32_t flags   = desc_u32[4];

        MTLRenderPipelineDescriptor *rpd = [[MTLRenderPipelineDescriptor alloc] init];
        rpd.vertexFunction         = vfn;
        rpd.fragmentFunction       = ffn;
        rpd.rasterSampleCount      = samples;
        rpd.alphaToCoverageEnabled = (flags & HGFX_PSO_ALPHA_TO_COVERAGE) ? YES : NO;
        if (color_fmt != MTLPixelFormatInvalid) {
            rpd.colorAttachments[0].pixelFormat = color_fmt;
            if (flags & HGFX_PSO_BLEND_ENABLE) {
                rpd.colorAttachments[0].blendingEnabled             = YES;
                rpd.colorAttachments[0].sourceRGBBlendFactor        = (flags & HGFX_PSO_PREMULTIPLIED_ALPHA)
                    ? MTLBlendFactorOne : MTLBlendFactorSourceAlpha;
                rpd.colorAttachments[0].destinationRGBBlendFactor   = MTLBlendFactorOneMinusSourceAlpha;
                rpd.colorAttachments[0].rgbBlendOperation           = MTLBlendOperationAdd;
                rpd.colorAttachments[0].sourceAlphaBlendFactor      = MTLBlendFactorOne;
                rpd.colorAttachments[0].destinationAlphaBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
                rpd.colorAttachments[0].alphaBlendOperation         = MTLBlendOperationAdd;
            }
        }
        if (depth_fmt != MTLPixelFormatInvalid) {
            rpd.depthAttachmentPixelFormat = depth_fmt;
        }
        if (ctx->binary_archive) {
            rpd.binaryArchives = @[ctx->binary_archive];
        }

        MTLPipelineOption opts = (ctx->create_flags & HGFX_FLAG_FAIL_ON_PSO_MISS)
            ? MTLPipelineOptionFailOnBinaryArchiveMiss : MTLPipelineOptionNone;
        NSError *err = nil;
        id<MTLRenderPipelineState> rps = [ctx->device newRenderPipelineStateWithDescriptor:rpd
                                                                                   options:opts
                                                                                reflection:nil
                                                                                     error:&err];
        if (rps && ctx->binary_archive && !(ctx->create_flags & HGFX_FLAG_FAIL_ON_PSO_MISS)) {
            [ctx->binary_archive addRenderPipelineFunctionsWithDescriptor:rpd error:nil];
        }
        [rpd release];
        [vfn release];
        [ffn release];
        if (!rps) return NULL;

        MTLDepthStencilDescriptor *dsd = [[MTLDepthStencilDescriptor alloc] init];
        dsd.depthCompareFunction = (flags & HGFX_PSO_DEPTH_TEST)
            ? ((flags & HGFX_PSO_REVERSE_Z) ? MTLCompareFunctionGreaterEqual : MTLCompareFunctionLessEqual)
            : MTLCompareFunctionAlways;
        dsd.depthWriteEnabled = (flags & HGFX_PSO_DEPTH_WRITE) ? YES : NO;
        id<MTLDepthStencilState> dss = [ctx->device newDepthStencilStateWithDescriptor:dsd];
        [dsd release];

        HgfxPipeline *pso = (HgfxPipeline *)calloc(1, sizeof(HgfxPipeline));
        if (!pso) {
            [rps release];
            [dss release];
            return NULL;
        }
        pso->ctx         = ctx;
        pso->render_pso  = rps;
        pso->cull_mode   = (flags & HGFX_PSO_CULL_BACK) ? MTLCullModeBack
            : (flags & HGFX_PSO_CULL_FRONT) ? MTLCullModeFront : MTLCullModeNone;
        pso->depth_state = dss;
        pso->is_compute  = 0;
        pso->slot_id     = slot;
        ctx->pipelines[slot] = pso;
        hgfx_ctx_retain(ctx);
        return pso;
    }
}

int32_t hgfx_destroy_pipeline(void *pso_handle) {
    HgfxPipeline *pso = pso_handle;
    if (!pso) return HGFX_OK;
    HgfxContext *ctx = pso->ctx;
    @autoreleasepool {
        if (ctx && pso->slot_id < HGFX_MAX_PIPELINES) {
            ctx->pipelines[pso->slot_id] = NULL;
        }
        if (pso->compute_pso) [pso->compute_pso release];
        if (pso->render_pso)  [pso->render_pso release];
        if (pso->depth_state) [pso->depth_state release];
    }
    free(pso);
    if (ctx) hgfx_ctx_release(ctx);
    return HGFX_OK;
}

int64_t hgfx_save_pso_cache(void *ctx_handle, uint8_t *out_ptr, uint64_t out_cap) {
    HgfxContext *ctx = ctx_handle;
    (void)out_ptr; (void)out_cap;
    if (!ctx) return HGFX_ERR_INVALID_ARG;
    /* MTLBinaryArchive serializes via URL; return 0 bytes when no filesystem I/O is allowed in C */
    return 0;
}

void *hgfx_create_buffer(void *ctx_handle, uint64_t size_bytes, uint32_t usage_flags) {
    HgfxContext *ctx = ctx_handle;
    if (!ctx || size_bytes == 0) return NULL;
    uint32_t slot = 0;
    for (uint32_t i = 0; i < HGFX_MAX_BUFFERS - 1u; ++i) {
        uint32_t s = 1u + ((ctx->next_buf_slot - 1u + i) % (HGFX_MAX_BUFFERS - 1u));
        if (ctx->buffers[s] == NULL) {
            slot = s;
            ctx->next_buf_slot = s + 1u;
            break;
        }
    }
    if (slot == 0) return NULL;

    @autoreleasepool {
        MTLResourceOptions opts = MTLResourceStorageModeShared;
        if ((usage_flags & HGFX_USAGE_HOST_RING) && !(usage_flags & HGFX_USAGE_READBACK)) {
            opts |= MTLResourceCPUCacheModeWriteCombined;
        } else if (usage_flags & HGFX_USAGE_DEVICE_ONLY) {
            opts = MTLResourceStorageModePrivate;
        }
        id<MTLBuffer> buf = [ctx->device newBufferWithLength:(NSUInteger)size_bytes options:opts];
        if (!buf) return NULL;

        HgfxBuffer *hb = (HgfxBuffer *)calloc(1, sizeof(HgfxBuffer));
        if (!hb) {
            [buf release];
            return NULL;
        }
        hb->ctx         = ctx;
        hb->buffer      = buf;
        hb->mapped      = buf.storageMode == MTLStorageModeShared ? [buf contents] : NULL;
        hb->size        = size_bytes;
        hb->usage_flags = usage_flags;
        hb->slot_id     = slot;
        ctx->buffers[slot] = hb;
        ctx->bindless_map->buffers[slot] = [buf gpuAddress];
        hgfx_ctx_retain(ctx);
        return hb;
    }
}

int32_t hgfx_destroy_buffer(void *buf_handle) {
    HgfxBuffer *buf = buf_handle;
    if (!buf) return HGFX_OK;
    HgfxContext *ctx = buf->ctx;
    @autoreleasepool {
        if (ctx && buf->slot_id < HGFX_MAX_BUFFERS) {
            ctx->buffers[buf->slot_id] = NULL;
            ctx->bindless_map->buffers[buf->slot_id] = 0;
        }
        if (buf->buffer) [buf->buffer release];
    }
    free(buf);
    if (ctx) hgfx_ctx_release(ctx);
    return HGFX_OK;
}

uint32_t hgfx_buffer_bindless_id(void *ctx_handle, void *buf_handle) {
    HgfxContext *ctx = ctx_handle;
    HgfxBuffer *buf = buf_handle;
    (void)ctx;
    return buf ? buf->slot_id : 0u;
}

static int32_t mtl_upload(HgfxContext *ctx, HgfxBuffer *dst, uint64_t dst_off, const void *src, uint64_t len) {
    if (!ctx || !dst || dst->ctx != ctx || (!src && len) ||
        dst_off > dst->size || len > dst->size - dst_off) return HGFX_ERR_INVALID_ARG;
    if (len == 0) return HGFX_OK;
    void *ptr = dst->mapped;
    if (!ptr) return HGFX_ERR_INVALID_ARG;
    memcpy((uint8_t *)ptr + dst_off, src, (size_t)len);
    return HGFX_OK;
}

int32_t hgfx_upload_u8 (void *ctx_handle, void *dst_handle, uint64_t dst_off, const uint8_t  *src, uint64_t len) {
    HgfxContext *ctx = ctx_handle;
    HgfxBuffer *dst = dst_handle;
    return mtl_upload(ctx, dst, dst_off, src, len);
}
int32_t hgfx_upload_u32(void *ctx_handle, void *dst_handle, uint64_t dst_off, const uint32_t *src, uint64_t count) {
    HgfxContext *ctx = ctx_handle;
    HgfxBuffer *dst = dst_handle;
    if (count > UINT64_MAX / sizeof(uint32_t)) return HGFX_ERR_INVALID_ARG;
    return mtl_upload(ctx, dst, dst_off, src, count * sizeof(uint32_t));
}
int32_t hgfx_upload_f32(void *ctx_handle, void *dst_handle, uint64_t dst_off, const float *src, uint64_t count) {
    HgfxContext *ctx = ctx_handle;
    HgfxBuffer *dst = dst_handle;
    if (count > UINT64_MAX / sizeof(float)) return HGFX_ERR_INVALID_ARG;
    return mtl_upload(ctx, dst, dst_off, src, count * sizeof(float));
}

void *hgfx_create_texture(void *ctx_handle, const uint32_t *desc_u32, uint64_t desc_len) {
    HgfxContext *ctx = ctx_handle;
    if (!ctx || !desc_u32 || desc_len < 6u) return NULL;
    uint32_t w = desc_u32[0], h = desc_u32[1];
    uint32_t mips = desc_u32[2] ? desc_u32[2] : 1u;
    uint32_t layers = desc_u32[3] ? desc_u32[3] : 1u;
    MTLPixelFormat fmt = to_mtl_format(desc_u32[4]);
    uint32_t uflags = desc_u32[5];
    if (w == 0 || h == 0 || fmt == MTLPixelFormatInvalid) return NULL;

    uint32_t slot = 0;
    for (uint32_t i = 0; i < HGFX_MAX_TEXTURES - 1u; ++i) {
        uint32_t s = 1u + ((ctx->next_tex_slot - 1u + i) % (HGFX_MAX_TEXTURES - 1u));
        if (ctx->textures[s] == NULL) {
            slot = s;
            ctx->next_tex_slot = s + 1u;
            break;
        }
    }
    if (slot == 0) return NULL;

    @autoreleasepool {
        uint32_t samples = (desc_len >= 7u && desc_u32[6] > 0u)
            ? desc_u32[6] : ((uflags & HGFX_TEX_MSAA_4X) ? 4u : 1u);
        MTLTextureDescriptor *td = [[MTLTextureDescriptor alloc] init];
        td.textureType = (samples > 1u) ? MTLTextureType2DMultisample : MTLTextureType2D;
        td.pixelFormat = fmt;
        td.width       = w;
        td.height      = h;
        td.mipmapLevelCount = (samples > 1u) ? 1u : mips;
        td.arrayLength = layers;
        td.sampleCount = samples;

        /* Memoryless TBDR attachments on Metal for 4x MSAA color and depth */
        if (uflags & HGFX_TEX_MEMORYLESS) {
            td.storageMode = MTLStorageModeMemoryless;
        } else {
            td.storageMode = MTLStorageModePrivate;
        }

        MTLTextureUsage mu = 0;
        if (uflags & HGFX_TEX_SAMPLED) mu |= MTLTextureUsageShaderRead;
        if (uflags & HGFX_TEX_STORAGE) mu |= MTLTextureUsageShaderWrite;
        if (uflags & (HGFX_TEX_RT | HGFX_TEX_DEPTH)) mu |= MTLTextureUsageRenderTarget;
        td.usage = mu;
        if ((uflags & HGFX_TEX_RT) && hgfx_color_can_publish(uflags)) {
            td.hazardTrackingMode = MTLHazardTrackingModeTracked;
        }

        id<MTLTexture> tex = [ctx->device newTextureWithDescriptor:td];
        [td release];
        if (!tex) return NULL;

        HgfxTexture *ht = (HgfxTexture *)calloc(1, sizeof(HgfxTexture));
        if (!ht) {
            [tex release];
            return NULL;
        }
        ht->ctx          = ctx;
        ht->texture      = tex;
        ht->pixel_format = fmt;
        ht->width        = w;
        ht->height       = h;
        ht->mips         = mips;
        ht->layers       = layers;
        ht->samples      = samples;
        ht->usage_flags  = uflags;
        ht->slot_id      = slot;
        ht->texel_bytes  = hgfx_color_texel_bytes(desc_u32[4]);
        ctx->textures[slot] = ht;
        if (uflags & HGFX_TEX_SAMPLED) {
            ctx->bindless_map->textures[slot] = tex.gpuResourceID._impl;
        }
        hgfx_ctx_retain(ctx);
        return ht;
    }
}

int32_t hgfx_destroy_texture(void *tex_handle) {
    HgfxTexture *tex = tex_handle;
    if (!tex) return HGFX_OK;
    HgfxContext *ctx = tex->ctx;
    @autoreleasepool {
        if (ctx && tex->slot_id < HGFX_MAX_TEXTURES) {
            ctx->textures[tex->slot_id] = NULL;
            ctx->bindless_map->textures[tex->slot_id] = 0;
        }
        if (tex->texture) [tex->texture release];
    }
    free(tex);
    if (ctx) hgfx_ctx_release(ctx);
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
        dst->samples != 1u || dst->texel_bytes == 0u || (dst->usage_flags & HGFX_TEX_MEMORYLESS) ||
        ctx->frame_active) return HGFX_ERR_INVALID_ARG;
    uint32_t width = hgfx_mip_extent(dst->width, mip);
    uint32_t height = hgfx_mip_extent(dst->height, mip);
    uint64_t row_bytes = (uint64_t)width * dst->texel_bytes;
    if (len / height != row_bytes || len % height != 0u) return HGFX_ERR_INVALID_ARG;
    @autoreleasepool {
        id<MTLBuffer> stage = [ctx->device newBufferWithBytes:src
                                                       length:(NSUInteger)len
                                                      options:MTLResourceStorageModeShared];
        if (!stage) return HGFX_ERR_OOM;
        id<MTLCommandBuffer> cb = [ctx->queue commandBuffer];
        id<MTLBlitCommandEncoder> blit = [cb blitCommandEncoder];
        [blit copyFromBuffer:stage
                sourceOffset:0
           sourceBytesPerRow:(NSUInteger)row_bytes
         sourceBytesPerImage:(NSUInteger)len
                  sourceSize:MTLSizeMake(width, height, 1)
                   toTexture:dst->texture
            destinationSlice:layer
            destinationLevel:mip
           destinationOrigin:MTLOriginMake(0, 0, 0)];
        [blit endEncoding];
        [cb commit];
        [cb waitUntilCompleted];
        [stage release];
        return HGFX_OK;
    }
}

static int32_t frame_begin(HgfxContext *ctx, uint64_t *timing_out, uint64_t timing_len,
                           int try_only) {
    if (!ctx || ctx->frame_active) return HGFX_ERR_INVALID_ARG;
    @autoreleasepool {
        if (!ctx->headless && ctx->window) {
            /* As on Vulkan: after the drawable size changes, one HGFX_STATUS_RESIZED (no frame
             * begins) so the program rebuilds its size-dependent targets; a try-begin answers
             * HGFX_STATUS_RECREATE and leaves the report to frame_begin. */
            int resized = 0;
            hgfx_win_get_info(ctx->window, NULL, NULL, NULL, NULL, NULL, &resized);
            if (resized) ctx->pending_resize = 1;
            if (hgfx_win_macos_is_occluded(ctx->window)) return HGFX_STATUS_OCCLUDED;
            if (ctx->pending_resize) {
                if (try_only) return HGFX_STATUS_RECREATE;
                ctx->pending_resize = 0;
                return HGFX_STATUS_RESIZED;
            }
        }

        /* Sync completion telemetry from completed handler into the empty-queue pacer */
        uint64_t done_ns = atomic_load_explicit(&ctx->last_gpu_complete_ns, memory_order_acquire);
        uint64_t sub_ns  = atomic_load_explicit(&ctx->last_gpu_submit_ns, memory_order_acquire);
        if (done_ns > ctx->pacer.last_complete_ns && sub_ns > 0) {
            hgfx_pacer_record_completion(&ctx->pacer, sub_ns, done_ns);
        }
        _Atomic uint64_t *stamp = [ctx->presentation_stamp mutableBytes];
        ctx->pacer.last_on_glass_ns = atomic_load_explicit(stamp, memory_order_acquire);

        uint64_t now = hgfx_mono_ns();
        uint64_t delay_ns = hgfx_pacer_compute_delay_ns(&ctx->pacer, now, ctx->present_mode, ctx->headless);
        if (!try_only && delay_ns > 0) {
            hgfx_sleep_ns(delay_ns);
            now = hgfx_mono_ns();
        }

        dispatch_time_t deadline = try_only ? DISPATCH_TIME_NOW : DISPATCH_TIME_FOREVER;
        uint32_t slot = (uint32_t)(ctx->pacer.frame_id % HGFX_FRAMES_IN_FLIGHT);
        dispatch_semaphore_t sem = ctx->in_flight_sem[slot];
        if (dispatch_semaphore_wait(sem, deadline) != 0)
            return HGFX_STATUS_BUSY;

        if (ctx->current_drawable) {
            [ctx->current_drawable release];
            ctx->current_drawable = nil;
        }
        if (!ctx->headless && ctx->layer) {
            if (try_only && !ctx->drawable_pending) {
                ctx->drawable_pending = 1;
                dispatch_async(ctx->drawable_queue, ^{
                    @autoreleasepool {
                        ctx->staged_drawable = [[ctx->layer nextDrawable] retain];
                        dispatch_semaphore_signal(ctx->drawable_ready);
                    }
                });
            }
            if (ctx->drawable_pending) {
                if (dispatch_semaphore_wait(ctx->drawable_ready, deadline) != 0) {
                    dispatch_semaphore_signal(sem);
                    return HGFX_STATUS_BUSY;
                }
                ctx->drawable_pending = 0;
                ctx->current_drawable = ctx->staged_drawable;
                ctx->staged_drawable = nil;
                CGSize size = ctx->layer.drawableSize;
                id<MTLTexture> tex = ctx->current_drawable.texture;
                if (tex && (tex.width != (NSUInteger)size.width || tex.height != (NSUInteger)size.height)) {
                    [ctx->current_drawable release];
                    ctx->current_drawable = nil;
                }
            }
            if (!ctx->current_drawable && !try_only)
                ctx->current_drawable = [[ctx->layer nextDrawable] retain];
            if (!ctx->current_drawable) {
                dispatch_semaphore_signal(sem);
                return try_only ? HGFX_STATUS_BUSY : HGFX_STATUS_OCCLUDED;
            }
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
}

int32_t hgfx_frame_begin(void *ctx, uint64_t *timing_out, uint64_t timing_len) {
    return frame_begin(ctx, timing_out, timing_len, 0);
}

int32_t hgfx_try_frame_begin(void *ctx, uint64_t *timing_out, uint64_t timing_len) {
    return frame_begin(ctx, timing_out, timing_len, 1);
}

static MTLLoadAction to_mtl_load(uint32_t op) {
    if (op == HGFX_LOAD_CLEAR) return MTLLoadActionClear;
    if (op == HGFX_LOAD_LOAD)  return MTLLoadActionLoad;
    return MTLLoadActionDontCare;
}

static MTLStoreAction to_mtl_store(uint32_t op) {
    if (op == HGFX_STORE_RESOLVE)   return MTLStoreActionMultisampleResolve;
    if (op == HGFX_STORE_DONT_CARE) return MTLStoreActionDontCare;
    return MTLStoreActionStore;
}

static int32_t mtl_exec_cmd(void *user, const HgfxCmdDecoded *c) {
    HgfxContext *ctx = (HgfxContext *)user;

    switch (c->opcode) {
    case HGFX_OP_BARRIER:
        if (c->u.barrier.flags & HGFX_BARRIER_RENDER_TO_SAMPLED) {
            if (ctx->render_enc) return HGFX_ERR_INVALID_CMD;
            uint32_t id = ctx->last_stored_color;
            ctx->last_stored_color = HGFX_TEX_ID_NONE;
            /* The producer ended at END_RENDER. Declaring the texture with useResource
             * in later encoders lets Metal track the attachment write-to-sample hazard. */
            if (id < HGFX_MAX_TEXTURES) ctx->unpublished_color[id] = 0;
            if (c->u.barrier.flags == HGFX_BARRIER_RENDER_TO_SAMPLED) return HGFX_OK;
        }
        if (ctx->compute_enc) {
            [ctx->compute_enc memoryBarrierWithScope:MTLBarrierScopeBuffers | MTLBarrierScopeTextures];
        }
        return HGFX_OK;

    case HGFX_OP_COPY_BUFFER: {
        end_active_encoders(ctx);
        if (c->u.copy_buffer.src_buf_id >= HGFX_MAX_BUFFERS ||
            c->u.copy_buffer.dst_buf_id >= HGFX_MAX_BUFFERS) return HGFX_ERR_INVALID_CMD;
        HgfxBuffer *sb = ctx->buffers[c->u.copy_buffer.src_buf_id];
        HgfxBuffer *db = ctx->buffers[c->u.copy_buffer.dst_buf_id];
        if (!sb || !db) return HGFX_ERR_INVALID_CMD;
        id<MTLBlitCommandEncoder> blit = [ctx->current_cmd blitCommandEncoder];
        [blit copyFromBuffer:sb->buffer sourceOffset:(NSUInteger)c->u.copy_buffer.src_off
                    toBuffer:db->buffer destinationOffset:(NSUInteger)c->u.copy_buffer.dst_off
                        size:(NSUInteger)c->u.copy_buffer.size];
        [blit endEncoding];
        return HGFX_OK;
    }

    case HGFX_OP_FILL_ZERO: {
        end_active_encoders(ctx);
        if (c->u.fill_zero.dst_buf_id >= HGFX_MAX_BUFFERS) return HGFX_ERR_INVALID_CMD;
        HgfxBuffer *db = ctx->buffers[c->u.fill_zero.dst_buf_id];
        if (!db) return HGFX_ERR_INVALID_CMD;
        id<MTLBlitCommandEncoder> blit = [ctx->current_cmd blitCommandEncoder];
        [blit fillBuffer:db->buffer
                   range:NSMakeRange((NSUInteger)c->u.fill_zero.dst_off, (NSUInteger)c->u.fill_zero.size)
                   value:0];
        [blit endEncoding];
        return HGFX_OK;
    }

    case HGFX_OP_BIND_COMPUTE: {
        if (ctx->render_enc || ctx->blit_enc) end_active_encoders(ctx);
        if (c->u.bind_pipeline.pso_id >= HGFX_MAX_PIPELINES) return HGFX_ERR_INVALID_CMD;
        HgfxPipeline *pso = ctx->pipelines[c->u.bind_pipeline.pso_id];
        if (!pso || !pso->is_compute) return HGFX_ERR_INVALID_CMD;
        if (!ctx->compute_enc) {
            ctx->compute_enc = [[ctx->current_cmd computeCommandEncoder] retain];
            mark_residency_compute(ctx, ctx->compute_enc);
        }
        [ctx->compute_enc setComputePipelineState:pso->compute_pso];
        [ctx->compute_enc setBuffer:ctx->bindless_buf offset:0 atIndex:1];
        return HGFX_OK;
    }

    case HGFX_OP_PUSH_CONST: {
        uint8_t len = c->u.push_const.data_len;
        if (len > 0) {
            memcpy(ctx->push_const_cache + c->u.push_const.offset, c->u.push_const.data, len);
            uint8_t end = (uint8_t)(c->u.push_const.offset + len);
            if (end > ctx->push_const_len) ctx->push_const_len = end;
        }
        if (ctx->compute_enc && ctx->push_const_len > 0) {
            [ctx->compute_enc setBytes:ctx->push_const_cache length:ctx->push_const_len atIndex:0];
        }
        if (ctx->render_enc && ctx->push_const_len > 0) {
            [ctx->render_enc setVertexBytes:ctx->push_const_cache length:ctx->push_const_len atIndex:0];
            [ctx->render_enc setFragmentBytes:ctx->push_const_cache length:ctx->push_const_len atIndex:0];
        }
        return HGFX_OK;
    }

    case HGFX_OP_DISPATCH:
        if (!ctx->compute_enc) return HGFX_ERR_INVALID_CMD;
        if (!c->u.dispatch.group_x || !c->u.dispatch.group_y || !c->u.dispatch.group_z) return HGFX_OK;
        [ctx->compute_enc dispatchThreadgroups:MTLSizeMake(c->u.dispatch.group_x, c->u.dispatch.group_y, c->u.dispatch.group_z)
                         threadsPerThreadgroup:MTLSizeMake(64, 1, 1)];
        return HGFX_OK;

    case HGFX_OP_DISPATCH_INDIRECT: {
        if (!ctx->compute_enc || c->u.dispatch_indirect.buf_id >= HGFX_MAX_BUFFERS) return HGFX_ERR_INVALID_CMD;
        HgfxBuffer *b = ctx->buffers[c->u.dispatch_indirect.buf_id];
        if (!b) return HGFX_ERR_INVALID_CMD;
        [ctx->compute_enc dispatchThreadgroupsWithIndirectBuffer:b->buffer
                                            indirectBufferOffset:(NSUInteger)c->u.dispatch_indirect.offset
                                           threadsPerThreadgroup:MTLSizeMake(64, 1, 1)];
        return HGFX_OK;
    }

    case HGFX_OP_BEGIN_RENDER: {
        end_active_encoders(ctx);
        const HgfxCmdBeginRender *br = &c->u.begin_render;
        uint32_t cl = br->load_store_flags & 3u;
        uint32_t cs = (br->load_store_flags >> 2) & 3u;
        uint32_t dl = (br->load_store_flags >> 4) & 3u;
        uint32_t ds = (br->load_store_flags >> 6) & 3u;

        MTLRenderPassDescriptor *rpd = [MTLRenderPassDescriptor renderPassDescriptor];
        if (br->color_tex_id == HGFX_TEX_ID_SWAPCHAIN) {
            if (!ctx->current_drawable) return HGFX_ERR_INVALID_CMD;
            rpd.colorAttachments[0].texture = [ctx->current_drawable texture];
        } else if (br->color_tex_id != HGFX_TEX_ID_NONE && br->color_tex_id < HGFX_MAX_TEXTURES && ctx->textures[br->color_tex_id]) {
            rpd.colorAttachments[0].texture = ctx->textures[br->color_tex_id]->texture;
        }
        if (rpd.colorAttachments[0].texture) {
            rpd.colorAttachments[0].loadAction  = to_mtl_load(cl);
            rpd.colorAttachments[0].storeAction = to_mtl_store(cs);
            rpd.colorAttachments[0].clearColor  = MTLClearColorMake(
                br->clear_rgba[0], br->clear_rgba[1], br->clear_rgba[2], br->clear_rgba[3]);
            if (cs == HGFX_STORE_RESOLVE) {
                if (br->resolve_tex_id == HGFX_TEX_ID_SWAPCHAIN && ctx->current_drawable) {
                    rpd.colorAttachments[0].resolveTexture = [ctx->current_drawable texture];
                } else if (br->resolve_tex_id < HGFX_MAX_TEXTURES && ctx->textures[br->resolve_tex_id]) {
                    rpd.colorAttachments[0].resolveTexture = ctx->textures[br->resolve_tex_id]->texture;
                }
            }
        }

        if (br->depth_tex_id != HGFX_TEX_ID_NONE && br->depth_tex_id < HGFX_MAX_TEXTURES && ctx->textures[br->depth_tex_id]) {
            rpd.depthAttachment.texture     = ctx->textures[br->depth_tex_id]->texture;
            rpd.depthAttachment.loadAction  = to_mtl_load(dl);
            rpd.depthAttachment.storeAction = to_mtl_store(ds);
            rpd.depthAttachment.clearDepth  = (double)br->clear_depth;
        }

        ctx->render_enc = [[ctx->current_cmd renderCommandEncoderWithDescriptor:rpd] retain];
        ctx->dynamic_cull = 0;
        if (!ctx->render_enc) return HGFX_ERR_DEVICE_LOST;
        MTLRenderPassColorAttachmentDescriptor *color = rpd.colorAttachments[0];
        if (color.texture && br->color_tex_id < HGFX_MAX_TEXTURES) {
            ctx->unpublished_color[br->color_tex_id] = 1;
        }
        if (color.resolveTexture && br->resolve_tex_id < HGFX_MAX_TEXTURES) {
            ctx->unpublished_color[br->resolve_tex_id] = 1;
        }
        uint32_t id = color.texture ? hgfx_stored_color_id(br) : HGFX_TEX_ID_NONE;
        HgfxTexture *stored = id < HGFX_MAX_TEXTURES ? ctx->textures[id] : NULL;
        ctx->active_stored_color = stored && hgfx_color_can_publish(stored->usage_flags)
            ? id : HGFX_TEX_ID_NONE;
        mark_residency_render(ctx, ctx->render_enc);
        [ctx->render_enc setFrontFacingWinding:MTLWindingCounterClockwise];
        [ctx->render_enc setVertexBuffer:ctx->bindless_buf offset:0 atIndex:1];
        [ctx->render_enc setFragmentBuffer:ctx->bindless_buf offset:0 atIndex:1];
        return HGFX_OK;
    }

    case HGFX_OP_SET_DYNAMIC_STATE: {
        if (!ctx->render_enc) return HGFX_ERR_INVALID_CMD;
        const HgfxCmdDynamicState *ds = &c->u.dynamic_state;
        if (ds->state_mask & HGFX_DYN_VIEWPORT) {
            MTLViewport vp = { ds->vp_x, ds->vp_y, ds->vp_w, ds->vp_h, ds->min_depth, ds->max_depth };
            [ctx->render_enc setViewport:vp];
        }
        if (ds->state_mask & HGFX_DYN_SCISSOR) {
            MTLScissorRect sc = {
                (NSUInteger)(ds->sc_x > 0 ? ds->sc_x : 0),
                (NSUInteger)(ds->sc_y > 0 ? ds->sc_y : 0),
                (NSUInteger)ds->sc_w,
                (NSUInteger)ds->sc_h
            };
            [ctx->render_enc setScissorRect:sc];
        }
        if (ds->state_mask & HGFX_DYN_CULL_MODE) {
            uint32_t cm = ds->cull_front_flags & 3u;
            MTLCullMode mcm = (cm == 1u) ? MTLCullModeFront : (cm == 2u) ? MTLCullModeBack : MTLCullModeNone;
            MTLWinding mw = (ds->cull_front_flags & 4u) ? MTLWindingClockwise : MTLWindingCounterClockwise;
            ctx->dynamic_cull = 1;
            [ctx->render_enc setCullMode:mcm];
            [ctx->render_enc setFrontFacingWinding:mw];
        }
        if (ds->state_mask & HGFX_DYN_DEPTH_BIAS) {
            [ctx->render_enc setDepthBias:ds->depth_bias_const slopeScale:0.0f clamp:0.0f];
        }
        return HGFX_OK;
    }

    case HGFX_OP_BIND_GRAPHICS: {
        if (!ctx->render_enc || c->u.bind_pipeline.pso_id >= HGFX_MAX_PIPELINES) return HGFX_ERR_INVALID_CMD;
        HgfxPipeline *pso = ctx->pipelines[c->u.bind_pipeline.pso_id];
        if (!pso || pso->is_compute) return HGFX_ERR_INVALID_CMD;
        [ctx->render_enc setRenderPipelineState:pso->render_pso];
        if (!ctx->dynamic_cull) [ctx->render_enc setCullMode:pso->cull_mode];
        if (pso->depth_state) [ctx->render_enc setDepthStencilState:pso->depth_state];
        return HGFX_OK;
    }

    case HGFX_OP_BIND_INDEX: {
        if (c->u.bind_index.buf_id >= HGFX_MAX_BUFFERS) return HGFX_ERR_INVALID_CMD;
        HgfxBuffer *b = ctx->buffers[c->u.bind_index.buf_id];
        if (!b) return HGFX_ERR_INVALID_CMD;
        ctx->bound_index_buf  = b->buffer;
        ctx->bound_index_off  = c->u.bind_index.offset;
        ctx->bound_index_type = (c->u.bind_index.index_type == HGFX_INDEX_U32)
            ? MTLIndexTypeUInt32 : MTLIndexTypeUInt16;
        return HGFX_OK;
    }

    case HGFX_OP_DRAW_INDEXED: {
        if (!ctx->render_enc || !ctx->bound_index_buf) return HGFX_ERR_INVALID_CMD;
        NSUInteger elem_sz = (ctx->bound_index_type == MTLIndexTypeUInt32) ? 4u : 2u;
        [ctx->render_enc drawIndexedPrimitives:MTLPrimitiveTypeTriangle
                                    indexCount:c->u.draw_indexed.index_count
                                     indexType:ctx->bound_index_type
                                   indexBuffer:ctx->bound_index_buf
                             indexBufferOffset:(NSUInteger)(ctx->bound_index_off + c->u.draw_indexed.first_index * elem_sz)
                                 instanceCount:c->u.draw_indexed.instance_count
                                    baseVertex:c->u.draw_indexed.vertex_offset
                                  baseInstance:c->u.draw_indexed.first_instance];
        return HGFX_OK;
    }

    case HGFX_OP_DRAW_INDEXED_INDIRECT: {
        if (!ctx->render_enc || !ctx->bound_index_buf ||
            c->u.draw_indexed_indirect.buf_id >= HGFX_MAX_BUFFERS) return HGFX_ERR_INVALID_CMD;
        HgfxBuffer *ib = ctx->buffers[c->u.draw_indexed_indirect.buf_id];
        if (!ib) return HGFX_ERR_INVALID_CMD;
        uint32_t stride = c->u.draw_indexed_indirect.stride ? c->u.draw_indexed_indirect.stride : 20u;
        for (uint32_t i = 0; i < c->u.draw_indexed_indirect.draw_count; ++i) {
            [ctx->render_enc drawIndexedPrimitives:MTLPrimitiveTypeTriangle
                                         indexType:ctx->bound_index_type
                                       indexBuffer:ctx->bound_index_buf
                                 indexBufferOffset:(NSUInteger)ctx->bound_index_off
                                    indirectBuffer:ib->buffer
                              indirectBufferOffset:(NSUInteger)(c->u.draw_indexed_indirect.offset + (uint64_t)i * stride)];
        }
        return HGFX_OK;
    }

    case HGFX_OP_DRAW_INDEXED_INDIRECT_COUNT:
        /* Metal has no native drawIndexedIndirectCount */
        return HGFX_ERR_UNSUPPORTED;

    case HGFX_OP_END_RENDER:
        if (ctx->render_enc) ctx->last_stored_color = ctx->active_stored_color;
        end_active_encoders(ctx);
        return HGFX_OK;

    case HGFX_OP_TIMESTAMP:
        return HGFX_OK;

    case HGFX_OP_COPY_TEXTURE_TO_BUFFER: {
        end_active_encoders(ctx);
        if (c->u.copy_texture_to_buffer.src_tex_id >= HGFX_MAX_TEXTURES ||
            c->u.copy_texture_to_buffer.dst_buf_id >= HGFX_MAX_BUFFERS) return HGFX_ERR_INVALID_CMD;
        HgfxTexture *st = ctx->textures[c->u.copy_texture_to_buffer.src_tex_id];
        HgfxBuffer  *db = ctx->buffers[c->u.copy_texture_to_buffer.dst_buf_id];
        if (!st || !db) return HGFX_ERR_INVALID_CMD;
        id<MTLBlitCommandEncoder> blit = [ctx->current_cmd blitCommandEncoder];
        uint32_t bpr = c->u.copy_texture_to_buffer.width * 4u;
        [blit copyFromTexture:st->texture
                  sourceSlice:(c->u.copy_texture_to_buffer.mip_layer >> 16)
                  sourceLevel:(c->u.copy_texture_to_buffer.mip_layer & 0xFFFFu)
                 sourceOrigin:MTLOriginMake(0, 0, 0)
                   sourceSize:MTLSizeMake(c->u.copy_texture_to_buffer.width, c->u.copy_texture_to_buffer.height, 1)
                     toBuffer:db->buffer
            destinationOffset:(NSUInteger)c->u.copy_texture_to_buffer.dst_off
       destinationBytesPerRow:bpr
     destinationBytesPerImage:(NSUInteger)bpr * c->u.copy_texture_to_buffer.height];
        [blit endEncoding];
        return HGFX_OK;
    }

    case HGFX_OP_DRAW_SDF_DECALS: {
        const HgfxCmdDrawSdfDecals *d = &c->u.draw_sdf_decals;
        if (!ctx->render_enc || d->pso_id >= HGFX_MAX_PIPELINES ||
            d->index_buf_id >= HGFX_MAX_BUFFERS || d->decal_buf_id >= HGFX_MAX_BUFFERS ||
            d->camera_ubo_id >= HGFX_MAX_BUFFERS || d->atlas_tex_id >= HGFX_MAX_TEXTURES) {
            return HGFX_ERR_INVALID_CMD;
        }
        HgfxPipeline *pso = ctx->pipelines[d->pso_id];
        HgfxBuffer   *ib  = ctx->buffers[d->index_buf_id];
        if (!pso || pso->is_compute || !ib) return HGFX_ERR_INVALID_CMD;
        if (d->decal_count == 0u) return HGFX_OK;

        [ctx->render_enc setRenderPipelineState:pso->render_pso];
        if (!ctx->dynamic_cull) [ctx->render_enc setCullMode:pso->cull_mode];
        if (pso->depth_state) [ctx->render_enc setDepthStencilState:pso->depth_state];
        [ctx->render_enc setDepthBias:d->depth_bias_const slopeScale:d->depth_bias_slope clamp:0.0f];

        uint32_t pc[8] = {
            d->decal_buf_id, d->atlas_tex_id, d->sampler_id, d->camera_ubo_id,
            d->camera_ubo_off, d->first_decal, 0u, 0u
        };
        [ctx->render_enc setVertexBytes:pc length:sizeof(pc) atIndex:0];
        [ctx->render_enc setFragmentBytes:pc length:sizeof(pc) atIndex:0];
        [ctx->render_enc drawIndexedPrimitives:MTLPrimitiveTypeTriangle
                                    indexCount:6u
                                     indexType:MTLIndexTypeUInt16
                                   indexBuffer:ib->buffer
                             indexBufferOffset:0u
                                 instanceCount:d->decal_count
                                    baseVertex:0
                                  baseInstance:d->first_decal];
        [ctx->render_enc setDepthBias:0.0f slopeScale:0.0f clamp:0.0f];
        return HGFX_OK;
    }

    default:
        return HGFX_ERR_INVALID_CMD;
    }
}

int32_t hgfx_frame_encode(void *ctx_handle, const uint8_t *cmd_bytes, uint64_t cmd_len) {
    HgfxContext *ctx = ctx_handle;
    if (!ctx || !ctx->frame_active) return HGFX_ERR_INVALID_ARG;
    @autoreleasepool {
        if (ctx->current_cmd) {
            [ctx->current_cmd release];
            ctx->current_cmd = nil;
        }
        ctx->current_cmd = [[ctx->queue commandBuffer] retain];
        if (!ctx->current_cmd) return HGFX_ERR_DEVICE_LOST;
        ctx->push_const_len = 0;
        ctx->last_stored_color = HGFX_TEX_ID_NONE;
        memset(ctx->unpublished_color, 0, sizeof(ctx->unpublished_color));

        int32_t rc = hgfx_cmd_decode(cmd_bytes, cmd_len, mtl_exec_cmd, ctx);
        end_active_encoders(ctx);
        ctx->frame_encoded = (rc == HGFX_OK) ? 1 : 0;
        return rc;
    }
}

int32_t hgfx_frame_latch_and_submit(
    void *ctx_handle,
    void *camera_ubo_handle, uint64_t camera_off,
    const float *camera_f32, uint64_t camera_len)
{
    HgfxContext *ctx = ctx_handle;
    HgfxBuffer *camera_ubo = camera_ubo_handle;
    if (!ctx || !ctx->frame_active || !ctx->frame_encoded || !ctx->current_cmd) {
        return HGFX_ERR_INVALID_ARG;
    }
    @autoreleasepool {
        /* Late latch: overwrite the 64-byte StorageModeShared view uniform after encode and before commit. */
        if (camera_ubo && camera_f32 && camera_len > 0) {
            if (camera_len > UINT64_MAX / sizeof(float)) return HGFX_ERR_INVALID_ARG;
            uint64_t bytes = camera_len * sizeof(float);
            void *ptr = [camera_ubo->buffer contents];
            if (camera_ubo->ctx != ctx || !ptr || camera_off > camera_ubo->size ||
                bytes > camera_ubo->size - camera_off) return HGFX_ERR_INVALID_ARG;
            memcpy((uint8_t *)ptr + camera_off, camera_f32, (size_t)bytes);
        }

        uint64_t submit_ns = hgfx_mono_ns();
        hgfx_pacer_record_cpu_encode(&ctx->pacer, submit_ns - ctx->frame_begin_ns);
        ctx->pacer.last_submit_ns = submit_ns;
        atomic_store_explicit(&ctx->last_gpu_submit_ns, submit_ns, memory_order_release);

        dispatch_semaphore_t sem = ctx->in_flight_sem[ctx->frame_slot];
        _Atomic uint64_t *done_ptr = &ctx->last_gpu_complete_ns;
        [ctx->current_cmd addCompletedHandler:^(id<MTLCommandBuffer> cb) {
            (void)cb;
            atomic_store_explicit(done_ptr, hgfx_mono_ns(), memory_order_release);
            dispatch_semaphore_signal(sem);
        }];

        if (ctx->current_drawable) {
            /* The drawable can finish presenting after the context's GPU
             * queue drains. Its copied block owns the timestamp storage. */
            NSMutableData *presentation_stamp = ctx->presentation_stamp;
            [ctx->current_drawable addPresentedHandler:^(id<MTLDrawable> d) {
                (void)d;
                _Atomic uint64_t *stamp = [presentation_stamp mutableBytes];
                atomic_store_explicit(stamp, hgfx_mono_ns(), memory_order_release);
            }];
            int live_resize = ctx->window ? hgfx_win_macos_in_live_resize(ctx->window) : 0;
            if (ctx->layer) ctx->layer.presentsWithTransaction = live_resize ? YES : NO;
            if (live_resize) {
                [ctx->current_cmd commit];
                [ctx->current_cmd waitUntilScheduled];
                [ctx->current_drawable present];
            } else {
                [ctx->current_cmd presentDrawable:ctx->current_drawable];
                [ctx->current_cmd commit];
            }
            ctx->presents_queued++;
            [ctx->current_drawable release];
            ctx->current_drawable = nil;
        } else {
            [ctx->current_cmd commit];
        }

        [ctx->current_cmd release];
        ctx->current_cmd   = nil;
        ctx->frame_active  = 0;
        ctx->frame_encoded = 0;
        return HGFX_OK;
    }
}

int32_t hgfx_present_counts(void *ctx_handle, uint64_t *out, uint64_t out_len) {
    HgfxContext *ctx = ctx_handle;
    if (!ctx || !out || out_len < 2u) return HGFX_ERR_INVALID_ARG;
    out[0] = ctx->presents_queued;
    out[1] = 0;
    return HGFX_OK;
}

int32_t hgfx_wait_idle(void *ctx_handle) {
    HgfxContext *ctx = ctx_handle;
    if (!ctx || !ctx->queue) return HGFX_ERR_INVALID_ARG;
    @autoreleasepool {
        id<MTLCommandBuffer> cb = [ctx->queue commandBuffer];
        [cb commit];
        [cb waitUntilCompleted];
    }
    return HGFX_OK;
}

int32_t hgfx_download_u8(void *ctx_handle, void *src_handle, uint64_t src_off, uint8_t *dst, uint64_t len) {
    HgfxBuffer *src = src_handle;
    if (!src || !(src->usage_flags & HGFX_USAGE_READBACK)) return HGFX_ERR_INVALID_ARG;
    return hgfx_internal_readback_buffer(ctx_handle, src, src_off, dst, len);
}

int32_t hgfx_internal_readback_buffer(
    HgfxContext *ctx, HgfxBuffer *buf, uint64_t offset, void *dst, uint64_t size)
{
    if (!ctx || !buf || buf->ctx != ctx || (!dst && size) ||
        offset > buf->size || size > buf->size - offset) return HGFX_ERR_INVALID_ARG;
    void *ptr = [buf->buffer contents];
    if (!ptr) return HGFX_ERR_INVALID_ARG;
    if (size == 0) return HGFX_OK;
    int32_t rc = hgfx_wait_idle(ctx);
    if (rc != HGFX_OK) return rc;
    memcpy(dst, (const uint8_t *)ptr + offset, (size_t)size);
    return HGFX_OK;
}

uint32_t hgfx_internal_validation_error_count(HgfxContext *ctx) {
    (void)ctx;
    return 0u;
}

uint32_t hgfx_pipeline_id(void *pso_handle) {
    HgfxPipeline *pso = pso_handle;
    return pso ? pso->slot_id : 0u;
}
