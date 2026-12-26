#ifndef HGFX_PACER_H
#define HGFX_PACER_H

#include <stdint.h>
#include <time.h>

/*
 * Empty-queue pacer, shared by the Vulkan and Metal backends.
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

static inline uint64_t hgfx_pacer_smooth(uint64_t previous, uint64_t sample) {
    if (!previous) return sample;
    return (previous / 8) * 7 + sample / 8 + ((previous % 8) * 7 + sample % 8) / 8;
}

static inline uint64_t hgfx_pacer_add(uint64_t a, uint64_t b) {
    return b > UINT64_MAX - a ? UINT64_MAX : a + b;
}

static inline void hgfx_pacer_record_completion(
    HgfxPacer *p, uint64_t submit_ns, uint64_t complete_ns)
{
    uint64_t gpu_ns = (complete_ns > submit_ns) ? (complete_ns - submit_ns) : 0;
    p->last_complete_ns = complete_ns;
    p->last_gpu_ns      = gpu_ns;
    p->ema_gpu_ns       = hgfx_pacer_smooth(p->ema_gpu_ns, gpu_ns);
}

static inline void hgfx_pacer_record_cpu_encode(HgfxPacer *p, uint64_t cpu_ns) {
    p->ema_cpu_ns = hgfx_pacer_smooth(p->ema_cpu_ns, cpu_ns);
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
    uint64_t est_gpu_done = hgfx_pacer_add(p->last_submit_ns, p->ema_gpu_ns);
    uint64_t lead = hgfx_pacer_add(p->ema_cpu_ns, p->safety_margin_ns);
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
