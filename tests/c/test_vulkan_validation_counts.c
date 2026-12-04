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

int main(int argc, char **argv) {
    if (argc == 2) {
        check_pipeline_retirement(argv[1]);
        return 0;
    }
    assert(argc == 1);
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
