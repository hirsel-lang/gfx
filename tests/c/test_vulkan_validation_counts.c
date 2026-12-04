/* Use the real context instance to submit messages through Vulkan's messenger. */
#include "../../c/hgfx_vulkan.c"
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

int main(void) {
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
