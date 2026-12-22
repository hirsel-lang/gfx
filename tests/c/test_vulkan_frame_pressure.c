/* Use the real Vulkan context to hold a slot on a GPU timeline. */
#include "../../c/hgfx_vulkan.c"
#include <pthread.h>
#include <sys/socket.h>
#include "test_wayland_wsi_fixture.h"

static void command(struct WlFixture *f, int control, char byte) {
    unsigned target = atomic_load(&f->commands_processed) + 1;
    assert(write(control, &byte, 1) == 1);
    while (atomic_load(&f->commands_processed) < target) hgfx_sleep_ns(100000);
}

static void pump_ping(HgfxContext *ctx, struct WlFixture *f, int control) {
    unsigned target = atomic_load(&f->pongs) + 1;
    command(f, control, 'p');
    while (atomic_load(&f->pongs) < target) {
        assert(hgfx_poll_input(ctx, NULL, 0, NULL, 0) >= 0);
        hgfx_sleep_ns(100000);
    }
}

static void submit(HgfxContext *ctx) {
    assert(hgfx_frame_encode(ctx, NULL, 0) == HGFX_OK);
    assert(hgfx_frame_latch_and_submit(ctx, NULL, 0, NULL, 0) == HGFX_OK);
    assert(!ctx->frame_active && !ctx->has_acquired_image);
    assert(hgfx_wait_idle(ctx) == HGFX_OK);
}

static void expect_presents(HgfxContext *ctx, uint64_t queued, uint64_t rejected) {
    uint64_t counts[2] = {UINT64_MAX, UINT64_MAX};
    assert(hgfx_present_counts(ctx, counts, 2) == HGFX_OK);
    assert(counts[0] == queued && counts[1] == rejected);
}

static VKAPI_ATTR VkResult VKAPI_CALL stale_acquire(
    VkDevice device, VkSwapchainKHR swapchain, uint64_t timeout, VkSemaphore semaphore,
    VkFence fence, uint32_t *index) {
    return VK_ERROR_OUT_OF_DATE_KHR;
}

static VKAPI_ATTR VkResult VKAPI_CALL stale_present(VkQueue queue, const VkPresentInfoKHR *info) {
    return VK_ERROR_OUT_OF_DATE_KHR;
}

static PFN_vkQueuePresentKHR present;

static VKAPI_ATTR VkResult VKAPI_CALL suboptimal_present(VkQueue queue, const VkPresentInfoKHR *info) {
    assert(present(queue, info) == VK_SUCCESS);
    return VK_SUBOPTIMAL_KHR;
}

static void check_presents(HgfxContext *ctx) {
    uint64_t short_out = UINT64_MAX;
    assert(hgfx_present_counts(ctx, &short_out, 1) == HGFX_ERR_INVALID_ARG);
    assert(short_out == UINT64_MAX);
    assert(hgfx_present_counts(ctx, NULL, 2) == HGFX_ERR_INVALID_ARG);
    assert(hgfx_present_counts(NULL, &short_out, 2) == HGFX_ERR_INVALID_ARG);

    PFN_vkAcquireNextImageKHR acquire = ctx->fn.vkAcquireNextImageKHR;
    ctx->fn.vkAcquireNextImageKHR = stale_acquire;
    assert(hgfx_frame_begin(ctx, NULL, 0) == HGFX_STATUS_RESIZED);
    assert(!ctx->frame_active && !ctx->has_acquired_image);
    ctx->fn.vkAcquireNextImageKHR = acquire;
    expect_presents(ctx, 0, 0);

    present = ctx->fn.vkQueuePresentKHR;
    assert(hgfx_frame_begin(ctx, NULL, 0) == HGFX_OK);
    expect_presents(ctx, 0, 0);
    ctx->fn.vkQueuePresentKHR = stale_present;
    submit(ctx);
    expect_presents(ctx, 0, 1);
    assert(ctx->swapchain_needs_recreate);
    assert(hgfx_try_frame_begin(ctx, NULL, 0) == HGFX_STATUS_RECREATE);

    ctx->fn.vkQueuePresentKHR = present;
    assert(hgfx_frame_begin(ctx, NULL, 0) == HGFX_OK);
    assert(!ctx->swapchain_needs_recreate);
    expect_presents(ctx, 0, 1);
    submit(ctx);
    expect_presents(ctx, 1, 1);

    assert(hgfx_frame_begin(ctx, NULL, 0) == HGFX_OK);
    ctx->fn.vkQueuePresentKHR = suboptimal_present;
    submit(ctx);
    ctx->fn.vkQueuePresentKHR = present;
    expect_presents(ctx, 2, 1);
    assert(hgfx_try_frame_begin(ctx, NULL, 0) == HGFX_STATUS_RECREATE);

    HgfxContext *headless = hgfx_create(32, 32, HGFX_FLAG_HEADLESS, NULL, 0, NULL, 0);
    assert(headless && hgfx_frame_begin(headless, NULL, 0) == HGFX_OK);
    assert(!headless->has_acquired_image);
    submit(headless);
    expect_presents(headless, 0, 0);
    assert(hgfx_destroy(headless) == HGFX_OK);
    expect_presents(ctx, 2, 1);
}

static VkResult injected;

static VKAPI_ATTR VkResult VKAPI_CALL fail_submit(
    VkQueue queue, uint32_t count, const VkSubmitInfo2 *info, VkFence fence) {
    return injected;
}

static VKAPI_ATTR VkResult VKAPI_CALL fail_swapchain(
    VkDevice device, const VkSwapchainCreateInfoKHR *info, const VkAllocationCallbacks *alloc,
    VkSwapchainKHR *out) {
    return injected;
}

static VKAPI_ATTR VkResult VKAPI_CALL fail_acquire(
    VkDevice device, VkSwapchainKHR swapchain, uint64_t timeout, VkSemaphore semaphore,
    VkFence fence, uint32_t *index) {
    return injected;
}

static VKAPI_ATTR VkResult VKAPI_CALL fail_wait_idle(VkDevice device) {
    return injected;
}

static void encode_copy(HgfxContext *ctx, void *src, void *dst) {
    uint32_t packet[10] = {
        HGFX_OP_COPY_BUFFER | 40u << 16, hgfx_buffer_bindless_id(ctx, src), hgfx_buffer_bindless_id(ctx, dst),
        [8] = 4,
    };
    assert(hgfx_frame_encode(ctx, (const uint8_t *)packet, sizeof(packet)) == HGFX_OK);
}

/* A frame refused for lack of memory keeps its uploads, and the window presents again. */
static void check_failed_submit(HgfxContext *ctx) {
    void *src = hgfx_create_buffer(ctx, 4, HGFX_USAGE_DEVICE_ONLY | HGFX_USAGE_STORAGE);
    void *dst = hgfx_create_buffer(ctx, 4, HGFX_USAGE_READBACK);
    const uint32_t word = 0x89abcdefu;
    assert(src && dst && hgfx_upload_u32(ctx, src, 0, &word, 1) == HGFX_OK);
    PFN_vkQueueSubmit2 real = ctx->fn.vkQueueSubmit2;
    injected = VK_ERROR_OUT_OF_DEVICE_MEMORY;
    for (uint32_t i = 0; i < HGFX_FRAMES_IN_FLIGHT; ++i) {
        assert(hgfx_frame_begin(ctx, NULL, 0) == HGFX_OK);
        encode_copy(ctx, src, dst);
        ctx->fn.vkQueueSubmit2 = fail_submit;
        assert(hgfx_frame_latch_and_submit(ctx, NULL, 0, NULL, 0) == HGFX_ERR_OOM);
        ctx->fn.vkQueueSubmit2 = real;
    }
    assert(hgfx_frame_begin(ctx, NULL, 0) == HGFX_OK);
    encode_copy(ctx, src, dst);
    assert(hgfx_frame_latch_and_submit(ctx, NULL, 0, NULL, 0) == HGFX_OK);
    uint32_t got = 0;
    assert(hgfx_download_u8(ctx, dst, 0, (uint8_t *)&got, 4) == HGFX_OK && got == word);
    assert(hgfx_destroy_buffer(src) == HGFX_OK && hgfx_destroy_buffer(dst) == HGFX_OK);
}

/* A failed recreation leaves no retired swapchain behind, and the next frame retries it. */
static void check_failed_swapchain(HgfxContext *ctx) {
    PFN_vkCreateSwapchainKHR real = ctx->fn.vkCreateSwapchainKHR;
    PFN_vkAcquireNextImageKHR acquire = ctx->fn.vkAcquireNextImageKHR;
    ctx->fn.vkCreateSwapchainKHR = fail_swapchain;
    ctx->fn.vkAcquireNextImageKHR = stale_acquire;
    injected = VK_ERROR_OUT_OF_HOST_MEMORY;
    assert(hgfx_frame_begin(ctx, NULL, 0) == HGFX_ERR_OOM);
    ctx->fn.vkAcquireNextImageKHR = acquire;
    assert(hgfx_try_frame_begin(ctx, NULL, 0) == HGFX_STATUS_RECREATE);
    assert(hgfx_frame_begin(ctx, NULL, 0) == HGFX_ERR_OOM);
    ctx->fn.vkCreateSwapchainKHR = real;
    assert(hgfx_frame_begin(ctx, NULL, 0) == HGFX_OK);
    submit(ctx);
}

/* Every call that reaches a lost device says so, and the context can still be destroyed. */
static void check_lost_device(void) {
    HgfxContext *ctx = hgfx_create(32, 32, HGFX_FLAG_HEADLESS | HGFX_FLAG_VALIDATION, NULL, 0, NULL, 0);
    assert(ctx);
    void *src = hgfx_create_buffer(ctx, 4, HGFX_USAGE_DEVICE_ONLY | HGFX_USAGE_STORAGE);
    void *dst = hgfx_create_buffer(ctx, 4, HGFX_USAGE_READBACK);
    const uint32_t word = 1u;
    uint8_t got[4];
    assert(src && dst && hgfx_upload_u32(ctx, src, 0, &word, 1) == HGFX_OK);
    injected = VK_ERROR_DEVICE_LOST;
    ctx->fn.vkQueueSubmit2 = fail_submit;
    ctx->fn.vkDeviceWaitIdle = fail_wait_idle;
    assert(hgfx_frame_begin(ctx, NULL, 0) == HGFX_OK);
    encode_copy(ctx, src, dst);
    assert(hgfx_destroy_buffer(src) == HGFX_OK);
    assert(hgfx_frame_latch_and_submit(ctx, NULL, 0, NULL, 0) == HGFX_ERR_DEVICE_LOST);
    assert(hgfx_wait_idle(ctx) == HGFX_ERR_DEVICE_LOST);
    assert(hgfx_download_u8(ctx, dst, 0, got, 4) == HGFX_ERR_DEVICE_LOST);
    assert(hgfx_destroy_buffer(dst) == HGFX_OK);
    assert(hgfx_internal_validation_error_count(ctx) == 0);
    assert(hgfx_destroy(ctx) == HGFX_OK);
}

static void check_lost_surface_device(HgfxContext *ctx) {
    PFN_vkAcquireNextImageKHR acquire = ctx->fn.vkAcquireNextImageKHR;
    ctx->fn.vkAcquireNextImageKHR = fail_acquire;
    injected = VK_ERROR_DEVICE_LOST;
    assert(hgfx_frame_begin(ctx, NULL, 0) == HGFX_ERR_DEVICE_LOST);
    assert(!ctx->frame_active && !ctx->has_acquired_image);
    ctx->fn.vkAcquireNextImageKHR = acquire;
}

static void expect_busy(HgfxContext *ctx) {
    uint64_t timing[7] = {UINT64_MAX};
    uint64_t frame_id = ctx->pacer.frame_id;
    assert(hgfx_try_frame_begin(ctx, timing, 7) == HGFX_STATUS_BUSY);
    assert(timing[0] == UINT64_MAX && ctx->pacer.frame_id == frame_id);
    assert(!ctx->frame_active && !ctx->has_acquired_image);
}

int main(void) {
    int wire[2], ctl[2];
    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, wire) == 0 && pipe(ctl) == 0);
    struct WlFixture f = {0};
    f.display = wl_display_create();
    assert(f.display && wl_display_init_shm(f.display) == 0);
    struct WlGlobalDesc globals[] = {
        { &f, &wl_compositor_interface, 4 },
        { &f, &xdg_wm_base_interface, 2 },
        { &f, &wl_seat_interface, 7 },
        { &f, &zwp_relative_pointer_manager_v1_interface, 1 },
    };
    for (unsigned i = 0; i < sizeof(globals) / sizeof(globals[0]); ++i) {
        assert(wl_global_create(f.display, globals[i].iface, (int)globals[i].version,
            &globals[i], wl_bind_global));
    }
    assert(wl_event_loop_add_fd(wl_display_get_event_loop(f.display), ctl[0],
        WL_EVENT_READABLE, wl_stop_ready, &f));
    assert(wl_client_create(f.display, wire[1]));
    pthread_t thread;
    assert(pthread_create(&thread, NULL, wl_compositor_thread, f.display) == 0);
    char socket_env[24];
    snprintf(socket_env, sizeof(socket_env), "%d", wire[0]);
    assert(setenv("WAYLAND_SOCKET", socket_env, 1) == 0);

    HgfxContext *ctx = hgfx_create(64, 64, HGFX_FLAG_VALIDATION, NULL, 0, NULL, 0);
    assert(ctx && ctx->window && ctx->swapchain);
    check_presents(ctx);
    assert(hgfx_frame_begin(ctx, NULL, 0) == HGFX_OK);
    submit(ctx);

    expect_presents(ctx, 3, 1);

    /* Withhold completion of the next slot with a real queued GPU wait. */
    VkSemaphore gate;
    VkSemaphoreTypeCreateInfo type = {
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO,
        .semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE,
    };
    VkSemaphoreCreateInfo create = {
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, .pNext = &type,
    };
    assert(ctx->fn.vkCreateSemaphore(ctx->device, &create, NULL, &gate) == VK_SUCCESS);
    uint64_t value = ctx->timeline_value + 1;
    uint32_t slot = (uint32_t)(ctx->pacer.frame_id % HGFX_FRAMES_IN_FLIGHT);
    VkSemaphoreSubmitInfo wait = {
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO, .semaphore = gate, .value = 1,
        .stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
    };
    VkSemaphoreSubmitInfo signal = {
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
        .semaphore = ctx->timeline_sem, .value = value,
        .stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
    };
    VkSubmitInfo2 submit_gate = {
        .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2,
        .waitSemaphoreInfoCount = 1, .pWaitSemaphoreInfos = &wait,
        .signalSemaphoreInfoCount = 1, .pSignalSemaphoreInfos = &signal,
    };
    assert(ctx->fn.vkQueueSubmit2(ctx->queue, 1, &submit_gate, VK_NULL_HANDLE) == VK_SUCCESS);
    ctx->timeline_value = value;
    ctx->frame_slot_values[slot] = value;
    ctx->frame_submit_ns[slot] = hgfx_mono_ns();
    expect_busy(ctx);
    pump_ping(ctx, &f, ctl[1]);
    expect_busy(ctx);
    expect_presents(ctx, 3, 1);
    PFN_vkSignalSemaphore release = (PFN_vkSignalSemaphore)vkGetDeviceProcAddr(ctx->device,
        "vkSignalSemaphore");
    VkSemaphoreSignalInfo release_gate = {
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_SIGNAL_INFO, .semaphore = gate, .value = 1,
    };
    assert(release(ctx->device, &release_gate) == VK_SUCCESS);
    assert(hgfx_wait_idle(ctx) == HGFX_OK);
    assert(hgfx_try_frame_begin(ctx, NULL, 0) == HGFX_OK && ctx->frame_slot == slot);
    submit(ctx);
    ctx->fn.vkDestroySemaphore(ctx->device, gate, NULL);

    /* Exhaust actual swapchain images by withholding the compositor's releases. */
    command(&f, ctl[1], 'h');
    uint32_t presented = 0;
    for (; presented < ctx->swapchain_image_count; ++presented) {
        int32_t rc = hgfx_try_frame_begin(ctx, NULL, 0);
        if (rc == HGFX_STATUS_BUSY) break;
        assert(rc == HGFX_OK);
        submit(ctx);
    }
    assert(presented > 0);
    expect_busy(ctx);
    pump_ping(ctx, &f, ctl[1]);
    expect_busy(ctx);
    command(&f, ctl[1], 'm');
    HgfxPointerSample samples[4];
    uint64_t meta[3];
    assert(hgfx_poll_pointer_samples(ctx, (uint8_t *)samples, sizeof(samples), meta, 3) == 4);
    assert(samples[0].kind == HGFX_POINTER_EPOCH && meta[0] == 0);
    assert(samples[1].kind == HGFX_POINTER_MOTION && samples[1].dx_fp16 == 65536 &&
        samples[1].dy_fp16 == -2 * 65536 && samples[1].time_ns == 1000000);
    assert(samples[2].kind == HGFX_POINTER_BUTTON && samples[2].code == 0x110 &&
        samples[2].value == 1 && samples[2].time_ns == 2000000);
    assert(samples[3].kind == HGFX_POINTER_MOTION && samples[3].dx_fp16 == -3 * 65536 &&
        samples[3].dy_fp16 == 4 * 65536 && samples[3].time_ns == 3000000);
    assert((samples[1].flags & HGFX_POINTER_CLOCK_MASK) == HGFX_POINTER_CLOCK_WAYLAND_RELATIVE);
    assert((samples[2].flags & HGFX_POINTER_CLOCK_MASK) == HGFX_POINTER_CLOCK_WAYLAND_BUTTON);
    assert((samples[3].flags & HGFX_POINTER_CLOCK_MASK) == HGFX_POINTER_CLOCK_WAYLAND_RELATIVE);
    expect_busy(ctx);
    command(&f, ctl[1], 'r');
    assert(hgfx_poll_input(ctx, NULL, 0, NULL, 0) >= 0);
    assert(hgfx_try_frame_begin(ctx, NULL, 0) == HGFX_OK);
    submit(ctx);
    check_failed_submit(ctx);
    check_failed_swapchain(ctx);
    check_lost_surface_device(ctx);
    check_lost_device();
    assert(hgfx_internal_validation_error_count(ctx) == 0);
    assert(hgfx_destroy(ctx) == HGFX_OK);
    assert(write(ctl[1], "q", 1) == 1 && pthread_join(thread, NULL) == 0);
    close(ctl[0]);
    close(ctl[1]);
    wl_display_destroy_clients(f.display);
    wl_display_destroy(f.display);
    puts("Vulkan completion withheld, WSI buffer releases withheld, ordered input pumped, frames recovered");
    return 0;
}
