/* Use the real context instance to submit messages through Vulkan's messenger. */
#include "../../c/hgfx_vulkan.c"
#include "test_cpu_oracle.h"
#include <assert.h>

static void check_messages(HgfxContext *ctx, int expect_info) {
    uint64_t before[4], after[4];
    assert(hgfx_validation_counts(ctx, before, 4) == HGFX_OK);
    assert(before[3] == (uint64_t)expect_info);
    if (!expect_info) assert(before[2] == 0);

    PFN_vkSubmitDebugUtilsMessageEXT submit = (PFN_vkSubmitDebugUtilsMessageEXT)
        vkGetInstanceProcAddr(ctx->instance, "vkSubmitDebugUtilsMessageEXT");
    assert(submit);
    const VkDebugUtilsMessengerCallbackDataEXT message = {
        .sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CALLBACK_DATA_EXT,
        .pMessage = "validation count law diagnostic",
    };
    const VkDebugUtilsMessageSeverityFlagBitsEXT severities[] = {
        VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT,
        VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT,
        VK_DEBUG_UTILS_MESSAGE_SEVERITY_INFO_BIT_EXT,
        VK_DEBUG_UTILS_MESSAGE_SEVERITY_VERBOSE_BIT_EXT,
    };
    const VkDebugUtilsMessageTypeFlagBitsEXT types[] = {
        VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT,
        VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT,
        VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT,
    };
    for (unsigned severity = 0; severity < 4; ++severity) {
        for (unsigned type = 0; type < 3; ++type) {
            submit(ctx->instance, severities[severity], types[type], &message);
            assert(hgfx_validation_counts(ctx, after, 4) == HGFX_OK);
            for (unsigned i = 0; i < 4; ++i) {
                uint64_t increment = i == severity && (i < 2 || (i == 2 && expect_info));
                assert(after[i] == before[i] + increment);
                before[i] = after[i];
            }
        }
    }
}

static void check_no_validation_errors(HgfxContext *ctx) {
    uint64_t counts[4];
    assert(hgfx_validation_counts(ctx, counts, 4) == HGFX_OK);
    assert(counts[0] == 0);
}

/* Delay real frame submissions on the Vulkan queue without changing the Gfx API path. */
static void gate_next_frame(HgfxContext *ctx, VkSemaphore gate, uint64_t value) {
    VkSemaphoreSubmitInfo wait = {
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
        .semaphore = gate, .value = value,
        .stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
    };
    VkSemaphoreSubmitInfo signal = {
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
        .semaphore = ctx->timeline_sem, .value = ctx->timeline_value + 1,
        .stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
    };
    VkSubmitInfo2 submit = {
        .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2,
        .waitSemaphoreInfoCount = 1, .pWaitSemaphoreInfos = &wait,
        .signalSemaphoreInfoCount = 1, .pSignalSemaphoreInfos = &signal,
    };
    assert(ctx->fn.vkQueueSubmit2(ctx->queue, 1, &submit, VK_NULL_HANDLE) == VK_SUCCESS);
    ctx->timeline_value = signal.value;
}

static void release_frame_gate(HgfxContext *ctx, VkSemaphore gate, uint64_t value) {
    PFN_vkSignalSemaphore release = (PFN_vkSignalSemaphore)
        vkGetDeviceProcAddr(ctx->device, "vkSignalSemaphore");
    VkSemaphoreSignalInfo signal = {
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_SIGNAL_INFO, .semaphore = gate, .value = value,
    };
    assert(release && release(ctx->device, &signal) == VK_SUCCESS);
}

static void check_pipeline_retirement(const char *shader_path) {
    HgfxContext *ctx = hgfx_create(32, 32, HGFX_FLAG_HEADLESS | HGFX_FLAG_VALIDATION,
                                   NULL, 0, NULL, 0);
    assert(ctx);
    check_no_validation_errors(ctx);
    size_t shader_len;
    uint8_t *shader = oracle_read_file(shader_path, &shader_len);
    const uint32_t slot = 17;
    assert(shader);
    HgfxPipeline *old = hgfx_create_compute_pipeline(ctx, shader, shader_len, &slot, 1, 32);
    assert(old && hgfx_pipeline_id(old) == slot);

    OracleBlockDesc block = {.aabb_max = {1, 1, 1}, .quad_count_and_dir = 1u | (6u << 8)};
    OracleCullUniforms cull = {.block_count = 1};
    uint32_t args[5] = {0};
    HgfxBuffer *blocks = hgfx_create_buffer(ctx, 64, HGFX_USAGE_STORAGE | HGFX_USAGE_HOST_RING);
    HgfxBuffer *uniform = hgfx_create_buffer(ctx, 128, HGFX_USAGE_STORAGE | HGFX_USAGE_HOST_RING);
    HgfxBuffer *visible = hgfx_create_buffer(ctx, 128, HGFX_USAGE_STORAGE | HGFX_USAGE_HOST_RING);
    HgfxBuffer *indirect = hgfx_create_buffer(ctx, 32, HGFX_USAGE_STORAGE | HGFX_USAGE_READBACK);
    assert(blocks && uniform && visible && indirect);
    assert(hgfx_upload_u8(ctx, blocks, 0, (const uint8_t *)&block, sizeof(block)) == HGFX_OK);
    assert(hgfx_upload_u8(ctx, uniform, 0, (const uint8_t *)&cull, sizeof(cull)) == HGFX_OK);
    assert(hgfx_upload_u32(ctx, indirect, 0, args, 5) == HGFX_OK);

    OracleCullPush push = {
        hgfx_buffer_bindless_id(ctx, blocks), hgfx_buffer_bindless_id(ctx, uniform),
        hgfx_buffer_bindless_id(ctx, visible), hgfx_buffer_bindless_id(ctx, indirect),
        1, {0, 0, 0},
    };
    OracleCmdBuf commands;
    cmd_init(&commands, 128);
    cmd_bind_compute(&commands, slot);
    cmd_push_const(&commands, HGFX_STAGE_COMPUTE, 0, &push, sizeof(push));
    cmd_dispatch(&commands, 1, 1, 1);

    VkSemaphore gate;
    VkSemaphoreTypeCreateInfo type = {
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO,
        .semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE,
    };
    VkSemaphoreCreateInfo create = {
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, .pNext = &type,
    };
    assert(ctx->fn.vkCreateSemaphore(ctx->device, &create, NULL, &gate) == VK_SUCCESS);

    gate_next_frame(ctx, gate, 1);
    assert(hgfx_frame_begin(ctx, NULL, 0) == HGFX_OK);
    assert(hgfx_frame_encode(ctx, commands.buf, commands.len) == HGFX_OK);
    assert(hgfx_frame_latch_and_submit(ctx, NULL, 0, NULL, 0) == HGFX_OK);

    gate_next_frame(ctx, gate, 2);
    assert(hgfx_frame_begin(ctx, NULL, 0) == HGFX_OK);
    assert(hgfx_frame_encode(ctx, commands.buf, commands.len) == HGFX_OK);
    assert(hgfx_destroy_pipeline(old) == HGFX_OK);
    check_no_validation_errors(ctx);
    HgfxPipeline *replacement = hgfx_create_compute_pipeline(ctx, shader, shader_len, &slot, 1, 32);
    assert(replacement && hgfx_pipeline_id(replacement) == slot);
    assert(hgfx_frame_latch_and_submit(ctx, NULL, 0, NULL, 0) == HGFX_OK);
    assert(hgfx_try_frame_begin(ctx, NULL, 0) == HGFX_STATUS_BUSY);

    release_frame_gate(ctx, gate, 1);
    assert(hgfx_frame_begin(ctx, NULL, 0) == HGFX_OK);
    assert(hgfx_frame_encode(ctx, commands.buf, commands.len) == HGFX_OK);
    assert(hgfx_frame_latch_and_submit(ctx, NULL, 0, NULL, 0) == HGFX_OK);
    assert(hgfx_destroy_pipeline(replacement) == HGFX_OK);
    assert(hgfx_try_frame_begin(ctx, NULL, 0) == HGFX_STATUS_BUSY);
    check_no_validation_errors(ctx);

    release_frame_gate(ctx, gate, 2);
    assert(hgfx_download_u8(ctx, indirect, 0, (uint8_t *)args, sizeof(args)) == HGFX_OK);
    assert(args[0] == 6 && args[1] == 192 && args[2] == 0 && args[3] == 0 && args[4] == 0);
    ctx->fn.vkDestroySemaphore(ctx->device, gate, NULL);

    assert(hgfx_frame_begin(ctx, NULL, 0) == HGFX_OK);
    assert(hgfx_frame_encode(ctx, commands.buf, commands.len) == HGFX_ERR_INVALID_CMD);
    HgfxPipeline *abandoned = hgfx_create_compute_pipeline(ctx, shader, shader_len, &slot, 1, 32);
    assert(abandoned && hgfx_pipeline_id(abandoned) == slot);
    assert(hgfx_frame_encode(ctx, commands.buf, commands.len) == HGFX_OK);
    assert(hgfx_destroy_pipeline(abandoned) == HGFX_OK);
    check_no_validation_errors(ctx);
    assert(hgfx_destroy(ctx) == HGFX_OK);
    assert(hgfx_destroy_buffer(indirect) == HGFX_OK);
    assert(hgfx_destroy_buffer(visible) == HGFX_OK);
    assert(hgfx_destroy_buffer(uniform) == HGFX_OK);
    assert(hgfx_destroy_buffer(blocks) == HGFX_OK);
    free(shader);
    cmd_free(&commands);
    puts("Vulkan pipeline retirement law passed: two gated slots, same-ID reuse, 192 instances");
}

static void check_pacer(void) {
    const uint64_t times[] = {0, 1, 7, 8, 9, UINT64_MAX / 2, UINT64_MAX - 1, UINT64_MAX};
    for (size_t i = 0; i < sizeof(times) / sizeof(*times); ++i) {
        for (size_t j = 0; j < sizeof(times) / sizeof(*times); ++j) {
            uint64_t old = times[i], sample = times[j];
            __uint128_t weighted = (__uint128_t)old * 7 + sample;
            assert(hgfx_pacer_smooth(old, sample) == (old ? weighted / 8 : sample));
        }
    }
    HgfxPacer p = {.refresh_period_ns = 100, .last_submit_ns = UINT64_MAX - 8,
                   .ema_gpu_ns = 1000, .safety_margin_ns = 2};
    assert(hgfx_pacer_compute_delay_ns(&p, UINT64_MAX - 10, HGFX_PRESENT_LOW_LATENCY_PACED, 0) == 8);
    hgfx_pacer_record_cpu_encode(&p, UINT64_MAX);
    assert(hgfx_pacer_compute_delay_ns(&p, 0, HGFX_PRESENT_LOW_LATENCY_PACED, 0) == 0);
}

static void check_command_ranges(HgfxContext *ctx) {
    HgfxBuffer buf = {.ctx = ctx, .size = 64};
    HgfxTexture tex = {.width = UINT32_MAX, .height = UINT32_MAX, .texel_bytes = 8,
                       .mips = 1, .layers = 1, .samples = 1};
    ctx->buffers[1] = &buf;
    ctx->textures[1] = &tex;
    ctx->has_draw_indirect_count = 1;
    const HgfxCmdDecoded invalid[] = {
        {.opcode = HGFX_OP_COPY_BUFFER, .u.copy_buffer = {1, 1, 64, 0, 1}},
        {.opcode = HGFX_OP_COPY_BUFFER, .u.copy_buffer = {1, 1, 0, UINT64_MAX, 8}},
        {.opcode = HGFX_OP_FILL_ZERO, .u.fill_zero = {1, 4, UINT64_MAX - 3}},
        {.opcode = HGFX_OP_DISPATCH_INDIRECT, .u.dispatch_indirect = {1, 56}},
        {.opcode = HGFX_OP_BIND_INDEX, .u.bind_index = {1, 64, HGFX_INDEX_U16}},
        {.opcode = HGFX_OP_BIND_INDEX, .u.bind_index = {1, 62, HGFX_INDEX_U32}},
        {.opcode = HGFX_OP_DRAW_INDEXED_INDIRECT, .u.draw_indexed_indirect = {1, 16, 2, 32}},
        {.opcode = HGFX_OP_DRAW_INDEXED_INDIRECT, .u.draw_indexed_indirect = {1, 0, UINT32_MAX, 0xfffffffc}},
        {.opcode = HGFX_OP_DRAW_INDEXED_INDIRECT_COUNT, .u.draw_indexed_indirect_count = {1, 0, 1, 2, 64, 32}},
        {.opcode = HGFX_OP_DRAW_INDEXED_INDIRECT_COUNT, .u.draw_indexed_indirect_count = {1, 0, 1, 4, 0, 20}},
        {.opcode = HGFX_OP_COPY_TEXTURE_TO_BUFFER, .u.copy_texture_to_buffer = {1, 1, 0, 8, 4, 2}},
        {.opcode = HGFX_OP_COPY_TEXTURE_TO_BUFFER, .u.copy_texture_to_buffer = {1, 1, 0, 0, 1u << 31, 1u << 30}},
    };
    for (size_t i = 0; i < sizeof(invalid) / sizeof(*invalid); ++i) {
        assert(vk_exec_cmd(ctx, &invalid[i]) == HGFX_ERR_INVALID_CMD);
    }
    assert(indirect_range(&buf, 12, 2, 32, 1));
    assert(indirect_range(&buf, 64, 0, 20, 0));
    assert(!indirect_range(&buf, 0, 2, 16, 0));
    ctx->pending_copy_count = ctx->pending_copy_cap = 1u << 31;
    assert(upload_bytes(ctx, &buf, 0, "abcd", 4) == HGFX_ERR_OOM);
    ctx->pending_copy_count = ctx->pending_copy_cap = 0;
    ctx->buffers[1] = NULL;
    ctx->textures[1] = NULL;
}

static unsigned pipelines[2], sets[2], copies, barriers;

static void observe_pipeline(VkCommandBuffer cmd, VkPipelineBindPoint point, VkPipeline pipeline) {
    pipelines[point]++;
}

static void observe_set(VkCommandBuffer cmd, VkPipelineBindPoint point, VkPipelineLayout layout,
                        uint32_t first, uint32_t count, const VkDescriptorSet *set,
                        uint32_t offsets, const uint32_t *values) {
    assert(first == 0 && count == 1);
    sets[point]++;
}

static void observe_copy(VkCommandBuffer cmd, VkBuffer src, VkBuffer dst,
                         uint32_t count, const VkBufferCopy *regions) {
    const uint32_t sizes[] = {65, 1, 2};
    assert(copies < 3 && count == sizes[copies]);
    assert((uintptr_t)dst == (copies == 1 ? 2u : 1u));
    assert(barriers == (copies == 2));
    for (uint32_t i = 0; i < count; ++i) {
        assert(regions[i].dstOffset == i * 4 && regions[i].size == 4);
        assert(regions[i].srcOffset == (i + (copies ? 64 + copies : 0)) * 16);
    }
    copies++;
}

static void observe_barrier(VkCommandBuffer cmd, const VkDependencyInfo *dep) {
    assert(copies == 2 + barriers);
    assert(dep->pMemoryBarriers->dstStageMask == (barriers ? VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT
                                                          : VK_PIPELINE_STAGE_2_COPY_BIT));
    barriers++;
}

static void check_recording(void) {
    HgfxContext *ctx = calloc(1, sizeof(*ctx));
    assert(ctx);
    check_command_ranges(ctx);
    ctx->fn.vkCmdBindPipeline = observe_pipeline;
    ctx->fn.vkCmdBindDescriptorSets = observe_set;
    ctx->dynamic_state_set = HGFX_DYN_CULL_MODE;
    HgfxPipeline graphics = {0}, compute = {.is_compute = 1}, other = {0};
    for (int i = 0; i < 2; ++i) {
        bind_pipeline(ctx, NULL, &graphics, VK_PIPELINE_BIND_POINT_GRAPHICS);
        bind_pipeline(ctx, NULL, &compute, VK_PIPELINE_BIND_POINT_COMPUTE);
    }
    bind_pipeline(ctx, NULL, &other, VK_PIPELINE_BIND_POINT_GRAPHICS);
    bind_pipeline(ctx, NULL, &graphics, VK_PIPELINE_BIND_POINT_GRAPHICS);
    assert(pipelines[VK_PIPELINE_BIND_POINT_GRAPHICS] == 3 && pipelines[VK_PIPELINE_BIND_POINT_COMPUTE] == 1);
    assert(sets[0] == 1 && sets[1] == 1 && ctx->frame_pipeline_counts[0] == 3);

    ctx->fn.vkCmdCopyBuffer = observe_copy;
    ctx->fn.vkCmdPipelineBarrier2 = observe_barrier;
    uint8_t staging[68 * 16];
    ctx->staging_mapped = staging;
    HgfxBuffer a = {.ctx = ctx, .buffer = (VkBuffer)1, .size = 260};
    HgfxBuffer b = {.ctx = ctx, .buffer = (VkBuffer)2, .size = 4};
    for (unsigned i = 0; i < 65; ++i) {
        assert(upload_bytes(ctx, &a, i * 4, &i, 4) == HGFX_OK);
    }
    assert(upload_bytes(ctx, &b, 0, "abcd", 4) == HGFX_OK);
    assert(upload_bytes(ctx, &a, 0, "efgh", 4) == HGFX_OK);
    assert(upload_bytes(ctx, &a, 4, "ijkl", 4) == HGFX_OK);
    record_pending_copies(ctx, NULL);
    assert(copies == 3 && barriers == 2);
    free(ctx->pending_copies);
    free(ctx->copy_targets);
    free(ctx);
    puts("Vulkan command ranges, bind deduplication and ordered upload batches passed");
}

int main(int argc, char **argv) {
    if (argc == 2) {
        check_pipeline_retirement(argv[1]);
        return 0;
    }
    assert(argc == 1);
    check_pacer();
    check_recording();
    HgfxContext *off = hgfx_create(32, 32, HGFX_FLAG_HEADLESS, NULL, 0, NULL, 0);
    assert(off);
    uint64_t unavailable[4] = {13, 17, 19, 23};
    assert(hgfx_validation_counts(off, unavailable, 4) == HGFX_ERR_UNSUPPORTED);
    assert(unavailable[0] == 13 && unavailable[1] == 17 &&
           unavailable[2] == 19 && unavailable[3] == 23);
    assert(hgfx_destroy(off) == HGFX_OK);

    HgfxContext *normal = hgfx_create(32, 32, HGFX_FLAG_HEADLESS | HGFX_FLAG_VALIDATION,
                                     NULL, 0, NULL, 0);
    HgfxContext *info = hgfx_create(32, 32, HGFX_FLAG_HEADLESS | HGFX_FLAG_VALIDATION_INFO,
                                   NULL, 0, NULL, 0);
    assert(normal && info);
    uint64_t before[4], after[4];
    assert(hgfx_validation_counts(normal, before, 4) == HGFX_OK);
    check_messages(info, 1);
    assert(hgfx_validation_counts(normal, after, 4) == HGFX_OK);
    assert(memcmp(before, after, sizeof(before)) == 0);
    assert(hgfx_destroy(info) == HGFX_OK);
    check_messages(normal, 0);
    assert(hgfx_destroy(normal) == HGFX_OK);
    puts("Vulkan validation count law passed");
    return 0;
}
