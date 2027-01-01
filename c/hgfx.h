#ifndef HGFX_H
#define HGFX_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * hirsel.ai/gfx — Direct Metal 3 and Vulkan 1.3 GPU, windowing, and input bridge.
 *
 * Exactly 41 exported symbols, all carrying the `hgfx_` prefix.
 * Zero callbacks into Hirsel. Zero SDL3 / SDL_gpu. Zero runtime
 * shader compiler.
 *
 * Architecture highlights:
 *   - Forward rendering with caller-configurable MSAA (and memoryless
 *     color/depth tile attachments on Metal), no TAA/G-buffer/depth prepass
 *     required, no `discard` in opaque fragment path (alpha-to-coverage for cutouts).
 *   - Late-latched 64-byte view uniform overwritten after encode and before
 *     submit; widened frustum culling helper; in-engine empty-queue pacer
 *     from frame-completion times on both backends; no CAMetalDisplayLink.
 *   - Paged single instanced indirect draw support (`block = visible[inst >> 6]`).
 *   - No mesh shaders.
 */

/* Opaque handles (Hirsel foreign.Ptr[K], validated by the handle table) */
typedef struct HgfxContext   HgfxContext;   /* window + device + queue + swapchain + input */
typedef struct HgfxBuffer    HgfxBuffer;    /* GPU buffer (or ring slice owner) */
typedef struct HgfxTexture   HgfxTexture;   /* GPU texture + bindless index */
typedef struct HgfxPipeline  HgfxPipeline;  /* graphics or compute PSO */

/* Status codes: 0 = OK, >0 = recoverable state, <0 = fatal error */
enum {
    HGFX_OK                 =  0,
    HGFX_STATUS_OCCLUDED    =  1,  /* macOS window occluded or Wayland 0x0; skip frame */
    HGFX_STATUS_RESIZED     =  2,  /* swapchain resized; Hirsel rebuilds offscreen attachments */
    HGFX_STATUS_BUSY        =  3,  /* try-begin: slot or image unavailable */
    HGFX_STATUS_RECREATE    =  4,  /* try-begin: use frame_begin to recreate */
    HGFX_STATUS_NO_TEXT     =  5,  /* get_clipboard_text: the clipboard holds no text */
    HGFX_ERR_DEVICE_LOST    = -1,
    HGFX_ERR_PSO_CACHE_MISS = -2,  /* strict CI FailOnBinaryArchiveMiss */
    HGFX_ERR_INVALID_CMD    = -3,
    HGFX_ERR_OOM            = -4,
    HGFX_ERR_INVALID_ARG    = -5,
    HGFX_ERR_UNSUPPORTED    = -6,
    HGFX_ERR_NO_FOCUS       = -7,  /* Wayland clipboard: no keyboard focus or input serial */
    HGFX_ERR_TIMEOUT        = -8,  /* Wayland clipboard: the owner did not send its text */
    HGFX_ERR_EVENT_OVERFLOW = -9,  /* Wayland event queue lost events */
};

/* hgfx_create flags */
enum {
    HGFX_FLAG_HDR             = 1u << 1,
    HGFX_FLAG_VALIDATION      = 1u << 2,
    HGFX_FLAG_FAIL_ON_PSO_MISS = 1u << 3,
    HGFX_FLAG_HEADLESS        = 1u << 4, /* offscreen device without WSI / window */
    HGFX_FLAG_SHADER_F16      = 1u << 6, /* pipeline set uses Float16 and StorageBuffer16BitAccess */
    HGFX_FLAG_VALIDATION_INFO = 1u << 5, /* Vulkan validation, including INFO */
};

/* Present modes (mapped cleanly to Metal + Vulkan; no CAMetalDisplayLink) */
enum {
    HGFX_PRESENT_LOW_LATENCY_PACED = 0, /* Metal: nextDrawable + empty-queue pacer | Vk: MAILBOX / present_timing */
    HGFX_PRESENT_IMMEDIATE_TEAR    = 1, /* Metal: displaySyncEnabled=NO            | Vk: IMMEDIATE */
    HGFX_PRESENT_FIFO_VSYNC        = 2, /* Metal: displaySyncEnabled=YES           | Vk: FIFO */
};

/* Backend IDs reported in hgfx_get_surface_info out_u32[4] */
enum {
    HGFX_BACKEND_METAL  = 1u,
    HGFX_BACKEND_VULKAN = 2u,
    HGFX_BACKEND_WEBGPU = 3u, /* web/hgfx_webgpu.js */
};

/* Surface capability bits reported in hgfx_get_surface_info out_u32[5] */
enum {
    HGFX_CAP_PRESENT_TIMING       = 1u << 0,
    HGFX_CAP_PIPELINE_LIBRARY     = 1u << 1,
    HGFX_CAP_DRAW_INDIRECT_COUNT  = 1u << 2,
    HGFX_CAP_UNIFIED_MEMORY       = 1u << 3,
    HGFX_CAP_ALPHA_TO_COVERAGE    = 1u << 4,
    HGFX_CAP_MSAA_4X              = 1u << 5,
    HGFX_CAP_HEADLESS             = 1u << 6,
};

/* Buffer usage flags (hgfx_create_buffer) */
enum {
    HGFX_USAGE_STORAGE     = 1u << 0,
    HGFX_USAGE_INDEX       = 1u << 1,
    HGFX_USAGE_INDIRECT    = 1u << 2,
    HGFX_USAGE_HOST_RING   = 1u << 3, /* UMA Shared / ReBAR persistent mapped */
    HGFX_USAGE_DEVICE_ONLY = 1u << 4,
    HGFX_USAGE_UNIFORM     = 1u << 5,
    HGFX_USAGE_READBACK    = 1u << 6, /* host-cached GPU->CPU readback */
};

/* Texture formats (desc_u32[4]) */
enum {
    HGFX_FORMAT_RGBA8_UNORM     = 1u,
    HGFX_FORMAT_RGBA8_SRGB      = 2u,
    HGFX_FORMAT_BGRA8_UNORM     = 3u,
    HGFX_FORMAT_BGRA8_SRGB      = 4u,
    HGFX_FORMAT_R32_FLOAT       = 5u,
    HGFX_FORMAT_D32_FLOAT       = 6u,
    HGFX_FORMAT_R8_UNORM        = 7u, /* SDF glyph atlas / single-channel mask */
    HGFX_FORMAT_RGBA16_FLOAT    = 8u,
};

/* Texture usage flags (desc_u32[5]) */
enum {
    HGFX_TEX_SAMPLED    = 1u << 0,
    HGFX_TEX_STORAGE    = 1u << 1,
    HGFX_TEX_RT         = 1u << 2,
    HGFX_TEX_DEPTH      = 1u << 3,
    HGFX_TEX_MEMORYLESS = 1u << 4, /* A5: TBDR tile-only attachment on Metal */
    HGFX_TEX_TRANSFER_SRC = 1u << 5,
    HGFX_TEX_MSAA_4X    = 1u << 6, /* 4x MSAA forward color / depth */
};

/* Graphics pipeline descriptor layout (desc_u32[0..11])
 *   [0] slot_id (1..MAX_PIPELINES, or 0 for auto-assign)
 *   [1] color_format (HgfxFormat, 0 = none)
 *   [2] depth_format (HgfxFormat, 0 = none)
 *   [3] sample_count (1 or 4)
 *   [4] flags: bit0=blend_enable, bit1=depth_test, bit2=depth_write,
 *              bit3=alpha_to_coverage (cutouts), bit4=reverse_z (GEQ else LEQ),
 *              bit5=cull_back, bit6=cull_front, bit8=depth_bias (bit7 unused)
 *   [5] push_const_bytes (<= 128)
 *   [6] vs_entry_len (Metal: length in bytes of VS entry name; Vulkan: 0 -> "main")
 *   [7] fs_entry_len (Metal: length in bytes of FS entry name; Vulkan: 0 -> "main")
 *   [8..] optional specialization / function constant pairs (id, value_u32)
 */
enum {
    HGFX_PSO_BLEND_ENABLE      = 1u << 0,
    HGFX_PSO_DEPTH_TEST        = 1u << 1,
    HGFX_PSO_DEPTH_WRITE       = 1u << 2,
    HGFX_PSO_ALPHA_TO_COVERAGE = 1u << 3,
    HGFX_PSO_REVERSE_Z         = 1u << 4,
    HGFX_PSO_CULL_BACK         = 1u << 5,
    HGFX_PSO_CULL_FRONT        = 1u << 6,
    HGFX_PSO_DEPTH_BIAS        = 1u << 8,
    HGFX_PSO_PREMULTIPLIED_ALPHA = 1u << 9,
};

/* Special texture IDs for HGFX_OP_BEGIN_RENDER */
enum {
    HGFX_TEX_ID_SWAPCHAIN = 0xFFFFFFFFu,
    HGFX_TEX_ID_NONE      = 0xFFFFFFFEu,
};

/* Packed 16-byte input event record written by hgfx_poll_input */
enum {
    HGFX_EVENT_NONE         = 0u,
    HGFX_EVENT_CLOSE        = 1u,
    HGFX_EVENT_RESIZE       = 2u,
    HGFX_EVENT_KEY_DOWN     = 3u,
    HGFX_EVENT_KEY_UP       = 4u,
    HGFX_EVENT_TEXT_CHAR    = 5u,
    HGFX_EVENT_MOUSE_BUTTON = 6u,
    HGFX_EVENT_MOUSE_POS    = 7u,
    HGFX_EVENT_FOCUS        = 8u,
};

typedef struct HgfxInputEvent {
    uint16_t kind;
    uint16_t flags;
    uint32_t code;    /* platform key code, mouse button, or width */
    uint32_t value;   /* key state, unicode scalar, or height */
    uint32_t time_ms; /* monotonic ms */
} HgfxInputEvent;

enum {
    HGFX_POINTER_MOTION = 1u,
    HGFX_POINTER_BUTTON = 2u,
    HGFX_POINTER_EPOCH = 3u,
    HGFX_POINTER_FOCUSED = 1u,
    HGFX_POINTER_CAPTURED = 2u,
    HGFX_POINTER_RAW = 4u,
    /* Time origins for ordered samples. These bits are absent from poll metadata. */
    HGFX_POINTER_CLOCK_WAYLAND_RELATIVE = 8u,
    HGFX_POINTER_CLOCK_WAYLAND_BUTTON = 16u,
    HGFX_POINTER_CLOCK_BROWSER = 24u, /* DOM event time since performance.timeOrigin */
    HGFX_POINTER_CLOCK_MASK = 24u,
};

typedef struct HgfxPointerSample {
    uint32_t kind, flags, code, value;
    uint64_t epoch, time_ns;
    int64_t dx_fp16, dy_fp16;
} HgfxPointerSample;

/* Packed command-stream opcodes (8-byte aligned, 4-byte header: u16 opcode, u16 byte_size) */
enum {
    HGFX_OP_BARRIER                     = 1u,
    HGFX_OP_COPY_BUFFER                 = 2u,
    HGFX_OP_FILL_ZERO                   = 3u,
    HGFX_OP_BIND_COMPUTE                = 4u,
    HGFX_OP_PUSH_CONST                  = 5u,
    HGFX_OP_DISPATCH                    = 6u,
    HGFX_OP_DISPATCH_INDIRECT           = 7u,
    HGFX_OP_BEGIN_RENDER                = 8u,
    HGFX_OP_SET_DYNAMIC_STATE           = 9u,
    HGFX_OP_BIND_GRAPHICS               = 10u,
    HGFX_OP_BIND_INDEX                  = 11u,
    HGFX_OP_DRAW_INDEXED                = 12u,
    HGFX_OP_DRAW_INDEXED_INDIRECT       = 13u,
    HGFX_OP_DRAW_INDEXED_INDIRECT_COUNT = 14u,
    HGFX_OP_END_RENDER                  = 15u,
    HGFX_OP_TIMESTAMP                   = 16u,
    HGFX_OP_COPY_TEXTURE_TO_BUFFER      = 17u,
    HGFX_OP_DRAW_SDF_DECALS             = 18u,
};

/* Lifecycle and windowing run on the process's initial OS thread. */
uint32_t hgfx_is_initial_thread(void);
int32_t  hgfx_last_create_error(uint8_t *out, uint64_t out_len);
void *hgfx_create(
    uint32_t width, uint32_t height, uint32_t flags,
    const uint8_t *title_utf8, uint64_t title_len,
    const uint8_t *pso_cache_ptr, uint64_t pso_cache_len);
int32_t  hgfx_destroy(void *ctx);

int32_t  hgfx_set_present_mode(void *ctx, uint32_t mode);
/* Displays and window placement. Record layouts: c/hgfx_display_layout.h (from gfx.hirsel).
 * hgfx_get_displays writes HGFX_DISPLAY_WORDS words per display and hgfx_get_display_modes
 * HGFX_MODE_WORDS per mode (native first, then largest first, no repeats), as many records as
 * fit, and both return the full count or a negative error.
 * hgfx_set_window_placement kind: HGFX_PLACE_WINDOWED (width x height logical units),
 * HGFX_PLACE_BORDERLESS (the display's desktop mode), HGFX_PLACE_EXCLUSIVE (a listed mode of
 * width x height pixels at refresh_mhz). The new size arrives as HGFX_EVENT_RESIZE; on error
 * the window is unchanged. */
int32_t  hgfx_get_displays(void *ctx, uint32_t *out_u32, uint64_t out_len);
int32_t  hgfx_get_display_modes(void *ctx, uint32_t display_id, uint32_t *out_u32, uint64_t out_len);
int32_t  hgfx_set_window_placement(void *ctx, uint32_t kind, uint32_t display_id,
                                   uint32_t width, uint32_t height, uint32_t refresh_mhz);
/* Clipboard text. set puts text_len UTF-8 bytes on the clipboard. get writes as many bytes of
 * the clipboard's text as fit in out, its full length to len_out[0], and returns HGFX_OK, or
 * HGFX_STATUS_NO_TEXT when the clipboard holds no text. A headless context uses one in-memory
 * clipboard per process. */
int32_t  hgfx_set_clipboard_text(void *ctx, const uint8_t *text, uint64_t text_len);
int32_t  hgfx_get_clipboard_text(void *ctx, uint8_t *out, uint64_t out_len,
                                 uint64_t *len_out, uint64_t len_words);
int32_t  hgfx_set_cursor_locked(void *ctx, uint32_t locked);
int32_t  hgfx_get_surface_info(void *ctx, uint32_t *out_u32, uint64_t out_len);
/* out_u32: [pixel_w, pixel_h, scale_x120, refresh_mhz, backend_id(1=Metal,2=Vk,3=WebGPU), caps_bits] */

/* Cumulative [queued, rejected] presents for this context. No writes on failure. */
int32_t hgfx_present_counts(void *ctx, uint64_t *out, uint64_t out_len);

/* Read four u64s: errors, warnings, info, info_enabled (0 or 1).
 * Counters are independent cumulative reads modulo 2^64 from messenger creation
 * until context release. Returns HGFX_ERR_UNSUPPORTED if no messenger is active.
 * On failure no output is written. See README.md for capture and lifetime details. */
int32_t hgfx_validation_counts(void *ctx, uint64_t *out, uint64_t out_len);

int32_t  hgfx_poll_input(
    void *ctx,
    uint8_t *events_out, uint64_t events_cap,
    int64_t *raw_mouse_out, uint64_t raw_mouse_len);
/* raw_mouse_out: [dx_fp16, dy_fp16, wheel_x_fp16, wheel_y_fp16, buttons_mask, last_event_ns] */
int32_t  hgfx_poll_pointer_samples(void *ctx, uint8_t *samples, uint64_t sample_bytes,
                                   uint64_t *meta, uint64_t meta_words);
int32_t  hgfx_drain_raw_mouse(void *ctx, int64_t *raw_mouse_out, uint64_t raw_mouse_len);

int32_t  hgfx_load_shader_library(void *ctx, const uint8_t *blob_ptr, uint64_t blob_len);

void *hgfx_create_compute_pipeline(
    void *ctx,
    const uint8_t *shader_or_entry, uint64_t shader_len,
    const uint32_t *spec_u32, uint64_t spec_len,
    uint32_t push_const_bytes);

void *hgfx_create_graphics_pipeline(
    void *ctx,
    const uint8_t *vs_ptr, uint64_t vs_len,
    const uint8_t *fs_ptr, uint64_t fs_len,
    const uint32_t *desc_u32, uint64_t desc_len);

int32_t  hgfx_destroy_pipeline(void *pso);
uint32_t hgfx_pipeline_id(void *pso);
int64_t  hgfx_save_pso_cache(void *ctx, uint8_t *out_ptr, uint64_t out_cap);

void *hgfx_create_buffer(void *ctx, uint64_t size_bytes, uint32_t usage_flags);
/* identity receives [bindless id, lifetime token]. frame_slot is zero based. */
void *hgfx_create_scatter_buffer(void *ctx, uint64_t size_bytes, uint32_t usage_flags,
    uint64_t frame_slot, uint64_t *identity, uint64_t identity_len);
/* spans is a sequence of [id, token, dst byte offset, source (a/b/c/words), first, count].
 * first and count are in source elements. The sources are borrowed only during this call. */
#define HGFX_SCATTER_MAX_SPANS 64u
int32_t hgfx_upload_scatter(void *ctx, uint64_t frame_id, const uint64_t *spans, uint64_t spans_len,
    const uint8_t *a, uint64_t a_len, const uint8_t *b, uint64_t b_len,
    const uint8_t *c, uint64_t c_len, const uint32_t *words, uint64_t words_len);
int32_t     hgfx_destroy_buffer(void *buf);
uint32_t    hgfx_buffer_bindless_id(void *ctx, void *buf);

int32_t  hgfx_upload_u8 (void *ctx, void *dst, uint64_t dst_off, const uint8_t  *src, uint64_t len);
int32_t  hgfx_upload_u32(void *ctx, void *dst, uint64_t dst_off, const uint32_t *src, uint64_t count);
int32_t  hgfx_upload_f32(void *ctx, void *dst, uint64_t dst_off, const float    *src, uint64_t count);

/* Waits for queued GPU work and copies len bytes from a CPU-visible READBACK buffer. */
int32_t  hgfx_download_u8(void *ctx, void *src, uint64_t src_off, uint8_t *dst, uint64_t len);

void *hgfx_create_texture(void *ctx, const uint32_t *desc_u32, uint64_t desc_len);
int32_t      hgfx_destroy_texture(void *tex);
uint32_t     hgfx_texture_bindless_id(void *ctx, void *tex, uint32_t mip_or_all);
int32_t      hgfx_upload_texture_u8(void *ctx, void *dst, uint32_t mip, uint32_t layer,
                                    const uint8_t *src, uint64_t len);

int32_t  hgfx_frame_begin(void *ctx, uint64_t *timing_out, uint64_t timing_len);
int32_t  hgfx_try_frame_begin(void *ctx, uint64_t *timing_out, uint64_t timing_len);
/* timing_out: [frame_id, now_ns, target_present_ns, last_on_glass_ns, last_gpu_ns, refresh_period_ns, flags] */

int32_t  hgfx_frame_encode(void *ctx, const uint8_t *cmd_bytes, uint64_t cmd_len);

int32_t  hgfx_frame_latch_and_submit(
    void *ctx,
    void *camera_ubo, uint64_t camera_off,
    const float *camera_f32, uint64_t camera_len);

int32_t  hgfx_wait_idle(void *ctx);

#ifdef __cplusplus
}
#endif

#endif /* HGFX_H */
