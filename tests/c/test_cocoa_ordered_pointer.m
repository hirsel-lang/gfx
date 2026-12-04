/* Drive the Cocoa shim's GCMouse handlers without a physical mouse. */
#include "../../c/hgfx_win_macos.m"
#include <assert.h>

@interface TestButton : NSObject
@property(nonatomic, copy) void (^pressedChangedHandler)(GCControllerButtonInput *, float, BOOL);
@end
@implementation TestButton
- (void)dealloc {
    self.pressedChangedHandler = nil;
    [super dealloc];
}
@end

@interface TestMouseInput : NSObject
@property(nonatomic, copy) void (^mouseMovedHandler)(GCMouseInput *, float, float);
@property(nonatomic, retain) TestButton *leftButton;
- (NSArray *)auxiliaryButtons;
- (TestButton *)rightButton;
- (TestButton *)middleButton;
@end
@implementation TestMouseInput
- (NSArray *)auxiliaryButtons { return @[]; }
- (TestButton *)rightButton { return nil; }
- (TestButton *)middleButton { return nil; }
- (void)dealloc {
    self.mouseMovedHandler = nil;
    self.leftButton = nil;
    [super dealloc];
}
@end

@interface TestMouse : NSObject
@property(nonatomic, assign) dispatch_queue_t handlerQueue;
@property(nonatomic, retain) TestMouseInput *mouseInput;
@end
@implementation TestMouse
- (void)dealloc {
    self.mouseInput = nil;
    [super dealloc];
}
@end

int main(void) {
    @autoreleasepool {
        HgfxInputState input = {0};
        HgfxWindow w = { .input = &input, .pointer_focused = 1, .cursor_locked = 1,
            .mouse_queue = dispatch_queue_create("ai.hirsel.test.mouse", DISPATCH_QUEUE_SERIAL) };
        TestMouse *mouse = [[TestMouse alloc] init];
        mouse.mouseInput = [[[TestMouseInput alloc] init] autorelease];
        mouse.mouseInput.leftButton = [[[TestButton alloc] init] autorelease];
        attach_gcmouse(&w, (GCMouse *)mouse);
        assert(mouse.handlerQueue == w.mouse_queue);
        dispatch_sync(w.mouse_queue, ^{
            mouse.mouseInput.mouseMovedHandler((GCMouseInput *)mouse.mouseInput, -3, 5);
            mouse.mouseInput.leftButton.pressedChangedHandler(
                (GCControllerButtonInput *)mouse.mouseInput.leftButton, 1, YES);
            mouse.mouseInput.mouseMovedHandler((GCMouseInput *)mouse.mouseInput, 7, -2);
        });
        HgfxPointerSample samples[HGFX_MAX_EVENTS];
        uint64_t meta[3];
        assert(hgfx_pointer_drain(&input, (uint8_t *)samples, sizeof(samples), meta, 3) == 4);
        assert(samples[0].kind == HGFX_POINTER_EPOCH && meta[1] == 1 && meta[0] == 0);
        assert(samples[1].kind == HGFX_POINTER_MOTION && samples[1].dx_fp16 == -3 * 65536 &&
            samples[1].dy_fp16 == -5 * 65536);
        assert(samples[2].kind == HGFX_POINTER_BUTTON && samples[2].code == 0 && samples[2].value == 1);
        assert(samples[3].kind == HGFX_POINTER_MOTION && samples[3].dx_fp16 == 7 * 65536 &&
            samples[3].dy_fp16 == 2 * 65536);
        for (unsigned i = 1; i < 4; ++i) {
            assert(samples[i].epoch == 1 && samples[i].time_ns >= samples[i-1].time_ns);
            assert(samples[i].flags == (HGFX_POINTER_FOCUSED | HGFX_POINTER_CAPTURED | HGFX_POINTER_RAW));
        }
        w.cursor_locked = 0;
        cocoa_pointer_boundary(&w);
        dispatch_sync(w.mouse_queue, ^{
            mouse.mouseInput.mouseMovedHandler((GCMouseInput *)mouse.mouseInput, 99, 99);
        });
        assert(hgfx_pointer_drain(&input, (uint8_t *)samples, sizeof(samples), meta, 3) == 1);
        assert(samples[0].kind == HGFX_POINTER_EPOCH && samples[0].epoch == 2);
        assert(samples[0].flags == HGFX_POINTER_FOCUSED);

        w.cursor_locked = 1;
        cocoa_pointer_boundary(&w);
        dispatch_sync(w.mouse_queue, ^{
            for (unsigned i = 0; i < HGFX_MAX_EVENTS + 2; ++i)
                mouse.mouseInput.mouseMovedHandler((GCMouseInput *)mouse.mouseInput, (float)i, 0);
        });
        assert(hgfx_pointer_drain(&input, (uint8_t *)samples, sizeof(samples), meta, 3) == HGFX_MAX_EVENTS);
        assert(meta[0] == 3 && meta[1] == 3 && samples[0].epoch == 3);
        assert(samples[0].dx_fp16 == 2 * 65536);
        detach_gcmouse(&w);
        assert(!mouse.mouseInput.mouseMovedHandler && !mouse.mouseInput.leftButton.pressedChangedHandler);
        dispatch_release(w.mouse_queue);
        [mouse release];
        puts("Cocoa GCMouse shim motion/button order, capture epochs and overflow passed");
    }
    return 0;
}
