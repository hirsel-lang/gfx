/* Use real Metal command-completion and Core Animation drawable pressure. */
#import <AppKit/AppKit.h>
#include "../../c/hgfx_metal.m"
#include <assert.h>

static void metal_submit(HgfxContext *ctx) {
    assert(hgfx_frame_encode(ctx, NULL, 0) == HGFX_OK);
    assert(hgfx_frame_latch_and_submit(ctx, NULL, 0, NULL, 0) == HGFX_OK);
    assert(!ctx->frame_active && !ctx->current_drawable);
}

static void expect_presents(HgfxContext *ctx, uint64_t queued) {
    uint64_t counts[2] = {UINT64_MAX, UINT64_MAX};
    assert(hgfx_present_counts(ctx, counts, 2) == HGFX_OK);
    assert(counts[0] == queued && counts[1] == 0);
}

static void expect_busy(HgfxContext *ctx) {
    uint64_t timing[7] = {UINT64_MAX};
    uint64_t frame_id = ctx->pacer.frame_id;
    int32_t rc = hgfx_try_frame_begin(ctx, timing, 7);
    if (rc != HGFX_STATUS_BUSY) fprintf(stderr, "expected Busy, got %d\n", rc);
    assert(rc == HGFX_STATUS_BUSY);
    assert(timing[0] == UINT64_MAX && ctx->pacer.frame_id == frame_id);
    assert(!ctx->frame_active && !ctx->current_drawable);
}

static int32_t recover(HgfxContext *ctx) {
    for (unsigned i = 0; i < 3000; ++i) {
        assert(hgfx_poll_input(ctx, NULL, 0, NULL, 0) >= 0);
        int32_t rc = hgfx_try_frame_begin(ctx, NULL, 0);
        if (rc != HGFX_STATUS_BUSY && rc != HGFX_STATUS_OCCLUDED) return rc;
        hgfx_sleep_ns(1000000);
    }
    return HGFX_STATUS_BUSY;
}

static void pump_key(HgfxContext *ctx) {
    NSEvent *event = [NSEvent keyEventWithType:NSEventTypeKeyDown location:NSZeroPoint
        modifierFlags:0 timestamp:[NSProcessInfo processInfo].systemUptime windowNumber:0
        context:nil characters:@"a" charactersIgnoringModifiers:@"a" isARepeat:NO keyCode:0];
    assert(event);
    [NSApp postEvent:event atStart:YES];
    HgfxInputEvent inputs[32] = {0};
    int32_t n = hgfx_poll_input(ctx, (uint8_t *)inputs, sizeof(inputs), NULL, 0);
    int seen = 0;
    for (int32_t i = 0; i < n; ++i) {
        if (inputs[i].kind == HGFX_EVENT_KEY_DOWN && inputs[i].code == 0) seen = 1;
    }
    assert(seen);
}

int main(void) {
    @autoreleasepool {
        id<MTLDevice> probe = MTLCreateSystemDefaultDevice();
        if (!probe) {
            fputs("Metal pressure gate requires a Metal device\n", stderr);
            return 77;
        }
        [probe release];
        HgfxContext *headless = hgfx_create(64, 64, HGFX_FLAG_HEADLESS, NULL, 0, NULL, 0);
        assert(headless);
        id<MTLSharedEvent> gate = [headless->device newSharedEvent];
        assert(gate);
        id<MTLCommandBuffer> waiting = [headless->queue commandBuffer];
        [waiting encodeWaitForEvent:gate value:1];
        [waiting commit];
        for (unsigned i = 0; i < HGFX_FRAMES_IN_FLIGHT; ++i) {
            assert(hgfx_try_frame_begin(headless, NULL, 0) == HGFX_OK);
            metal_submit(headless);
        }
        expect_busy(headless);
        [gate setSignaledValue:1];
        assert(recover(headless) == HGFX_OK);
        metal_submit(headless);
        expect_presents(headless, 0);
        hgfx_destroy(headless);
        [gate release];
        puts("Metal command completion withheld and slot recovered");

        HgfxContext *windowed = hgfx_create(96, 96, 0, NULL, 0, NULL, 0);
        assert(windowed && windowed->layer);
        assert(recover(windowed) == HGFX_OK);
        metal_submit(windowed);
        assert(hgfx_wait_idle(windowed) == HGFX_OK);

        /* The hosted Metal device can vend more drawables than
         * maximumDrawableCount. Hold the acquisition queue at its entry
         * instead, then recover through the real CAMetalLayer. */
        dispatch_semaphore_t acquire_gate = dispatch_semaphore_create(0);
        dispatch_async(windowed->drawable_queue, ^{
            dispatch_semaphore_wait(acquire_gate, DISPATCH_TIME_FOREVER);
        });
        expect_busy(windowed);
        pump_key(windowed);
        expect_busy(windowed);
        expect_presents(windowed, 1);
        dispatch_semaphore_signal(acquire_gate);
        assert(recover(windowed) == HGFX_OK);
        metal_submit(windowed);
        expect_presents(windowed, 2);
        hgfx_destroy(windowed);
        dispatch_release(acquire_gate);
        puts("Metal acquisition queue withheld, Cocoa input pumped, and real drawable recovered");
    }
    return 0;
}
