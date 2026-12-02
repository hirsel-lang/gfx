#ifndef HGFX_PACER_H
#define HGFX_PACER_H

#include <stdint.h>
#include <time.h>

/*
 * A6 In-Engine Empty-Queue Pacer (shared identically between Vulkan 1.3 and Metal 3).
 *
 * Delays input sampling / frame begin until the GPU queue is expected to be
 * empty based on smoothed frame-completion times, minimizing click-to-photon
 * latency without CAMetalDisplayLink.
 */

typedef struct HgfxPacer {
    uint64_t frame_id;
    uint64_t refresh_period_ns;
    uint64_t ema_gpu_ns;
    uint64_t ema_cpu_ns;
    uint64_t last_submit_ns;
    uint64_t last_complete_ns;
    uint64_t last_gpu_ns;
    uint64_t last_on_glass_ns;
    uint64_t safety_margin_ns;
} HgfxPacer;

static inline uint64_t hgfx_mono_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static inline void hgfx_pacer_init(HgfxPacer *p, uint64_t refresh_period_ns) {
    p->frame_id          = 0;
    p->refresh_period_ns = refresh_period_ns ? refresh_period_ns : 16666667ull; /* 60 Hz fallback when display rate is unknown */
    p->ema_gpu_ns        = 0;
    p->ema_cpu_ns        = 0;
    p->last_submit_ns    = 0;
    p->last_complete_ns  = 0;
    p->last_gpu_ns       = 0;
    p->last_on_glass_ns  = 0;
    p->safety_margin_ns  = 350000ull; /* 0.35 ms margin */
}

static inline void hgfx_pacer_record_completion(
    HgfxPacer *p, uint64_t submit_ns, uint64_t complete_ns)
{
    uint64_t gpu_ns = (complete_ns > submit_ns) ? (complete_ns - submit_ns) : 0;
    p->last_complete_ns = complete_ns;
    p->last_gpu_ns      = gpu_ns;
    if (p->ema_gpu_ns == 0) {
        p->ema_gpu_ns = gpu_ns;
    } else {
        /* 7/8 old + 1/8 new EWMA */
        p->ema_gpu_ns = (p->ema_gpu_ns * 7ull + gpu_ns) / 8ull;
    }
}

static inline void hgfx_pacer_record_cpu_encode(HgfxPacer *p, uint64_t cpu_ns) {
    if (p->ema_cpu_ns == 0) {
        p->ema_cpu_ns = cpu_ns;
    } else {
        p->ema_cpu_ns = (p->ema_cpu_ns * 7ull + cpu_ns) / 8ull;
    }
}

/*
 * Computes how many nanoseconds to delay frame_begin so input sampling starts
 * just before the GPU queue drains. Returns 0 in immediate/headless modes or
 * when GPU is already idle.
 */
static inline uint64_t hgfx_pacer_compute_delay_ns(
    const HgfxPacer *p, uint64_t now_ns, uint32_t present_mode, int headless)
{
    if (headless || present_mode == HGFX_PRESENT_IMMEDIATE_TEAR) {
        return 0;
    }
    if (p->last_submit_ns == 0 || p->ema_gpu_ns == 0) {
        return 0;
    }
    uint64_t est_gpu_done = p->last_submit_ns + p->ema_gpu_ns;
    uint64_t lead = p->ema_cpu_ns + p->safety_margin_ns;
    if (est_gpu_done <= lead) {
        return 0;
    }
    uint64_t target_wake = est_gpu_done - lead;
    if (target_wake <= now_ns) {
        return 0;
    }
    uint64_t delay = target_wake - now_ns;
    /* Cap delay to one refresh period so stalls never spiral */
    if (delay > p->refresh_period_ns) {
        delay = p->refresh_period_ns;
    }
    return delay;
}

static inline void hgfx_sleep_ns(uint64_t ns) {
    if (ns == 0) return;
    struct timespec req;
    req.tv_sec  = (time_t)(ns / 1000000000ull);
    req.tv_nsec = (long)(ns % 1000000000ull);
    nanosleep(&req, NULL);
}

#endif /* HGFX_PACER_H */
