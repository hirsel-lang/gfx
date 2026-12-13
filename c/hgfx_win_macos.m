/*
 * Direct Cocoa + GCMouse windowing & raw input shim for hirsel.ai/gfx (macOS ARM64).
 *
 * Compiled with `-fno-objc-arc -fno-objc-msgsend-selector-stubs`.
 *
 * 6379 FFI-3 compliance:
 *   - ZERO `@interface` / `@implementation` Objective-C class definitions
 *     (no `__objc_classlist`, no `+load` at image load).
 *   - Window delegate class is allocated dynamically via `objc_allocateClassPair`
 *     inside `hgfx_win_create` (only after a granted call enters native code).
 *   - ZERO `CAMetalDisplayLink` and ZERO runloop thread (MOONSHOT-ALGOS §A6).
 *   - `GCMouse` raw unaccelerated deltas on a high-priority serial GCD queue ->
 *     `_Atomic int64_t` fixed-point accumulators (scroll read via NSEvent, avoiding
 *     macOS 26.3.1 GCMouse scroll bug).
 *     Motion and buttons GCMouse does not see (no GCMouse, or synthesized input) come
 *     from NSEvent instead (`gcmouse_sees`).
 *   - `CGWarpMouseCursorPosition` paired immediately with
 *     `CGAssociateMouseAndMouseCursorPosition` + drop first event after lock.
 */

#import <AppKit/AppKit.h>
#import <Carbon/Carbon.h>
#import <CoreGraphics/CoreGraphics.h>
#import <Foundation/Foundation.h>
#import <GameController/GameController.h>
#import <IOKit/graphics/IOGraphicsTypes.h>
#import <IOKit/hidsystem/IOLLEvent.h>
#import <QuartzCore/CAMetalLayer.h>
#import <objc/message.h>
#import <objc/runtime.h>
#include <dispatch/dispatch.h>
#include <os/lock.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#include "hgfx_display_layout.h"
#include "hgfx_internal.h"

struct HgfxWindow {
    NSWindow       *window;
    NSView         *view;
    CAMetalLayer   *layer;
    id              delegate;
    id              mouse_connect_obs;
    id              mouse_disconnect_obs;
    dispatch_queue_t mouse_queue;
    GCMouse        *active_mouse;
    _Atomic uint64_t gcmouse_last_ns;
    HgfxInputState *input;

    uint32_t pixel_w;
    uint32_t pixel_h;
    uint32_t scale_x120;
    uint32_t refresh_mhz;
    int      occluded;
    int      resized;
    int      captured;          /* exclusive placement holds captured_display */
    CGDirectDisplayID captured_display;
    CGDisplayModeRef  saved_mode; /* captured_display's mode before the switch */
    int      cursor_locked;
    int      just_enabled_relative;
    int      in_live_resize;
    int      closed;
    int      pointer_focused;
    int      have_pos;          /* last_x/last_y hold the last EVENT_MOUSE_POS pushed */
    int32_t  last_x;
    int32_t  last_y;
    int      marked;            /* the input method holds uncommitted (marked) text */
    uint32_t text_key_code;     /* keyCode of the key event interpretKeyEvents: is handling */
    int      os_locked;         /* the OS pointer lock (disassociated, hidden) is applied */
    int      fs_state;          /* macOS full screen (green button, menu, ctrl-cmd-f): FS_* */
    int      place_pending;
    uint32_t pend_kind, pend_display, pend_w, pend_h, pend_refresh;
    NSRect   windowed_frame;    /* the frame before entering full screen, restored on exit */
    int      restore_frame;     /* restore windowed_frame on the run loop's next turn */
    int      menu_key_held;     /* menu_key's press went to the menu; drop its release too */
    uint32_t menu_key;
    struct HgfxWindow *next_reg;
};

static Class g_delegate_cls = Nil;
static Class g_window_cls = Nil; /* NSWindow that can become key without a title bar */
static Class g_view_cls = Nil;   /* content view: first responder and NSTextInputClient */
static os_unfair_lock g_cls_lock = OS_UNFAIR_LOCK_INIT;
static HgfxWindow *g_win_list = NULL;

/* The window whose delegate or content view is self. */
static HgfxWindow *delegate_get_win(id self) {
    HgfxWindow *found = NULL;
    os_unfair_lock_lock(&g_cls_lock);
    for (HgfxWindow *cur = g_win_list; cur != NULL; cur = cur->next_reg) {
        if (cur->delegate == self || cur->view == self) {
            found = cur;
            break;
        }
    }
    os_unfair_lock_unlock(&g_cls_lock);
    return found;
}

static void win_sync_backing_size(HgfxWindow *w) {
    if (!w || !w->view || !w->layer) return;
    NSRect bounds = [w->view bounds];
    NSSize backing = [w->view convertSizeToBacking:bounds.size];
    CGFloat scale = (bounds.size.height > 0.0) ? (backing.height / bounds.size.height) : 1.0;
    w->layer.contentsScale = scale;
    w->layer.drawableSize  = backing;

    uint32_t pw = (uint32_t)(backing.width + 0.5);
    uint32_t ph = (uint32_t)(backing.height + 0.5);
    if (pw != w->pixel_w || ph != w->pixel_h) {
        int first = w->pixel_w == 0u && w->pixel_h == 0u; /* hgfx_win_create's own sizing */
        w->pixel_w = pw;
        w->pixel_h = ph;
        if (!first) w->resized = 1; /* frame_begin returns HGFX_STATUS_RESIZED once */
        if (w->input && !first) {
            HgfxInputEvent ev = {0};
            ev.kind = HGFX_EVENT_RESIZE;
            ev.code = pw;
            ev.value = ph;
            ev.time_ms = (uint32_t)(hgfx_mono_ns() / 1000000ull);
            hgfx_input_push_event(w->input, &ev);
        }
    }
    w->scale_x120 = (uint32_t)(scale * 120.0 + 0.5);
    if (w->window && w->window.screen) {
        NSInteger fps = w->window.screen.maximumFramesPerSecond;
        if (fps > 0) w->refresh_mhz = (uint32_t)(fps * 1000);
    }
}

static void cocoa_pointer_boundary(HgfxWindow *w) {
    if (!w || !w->input) return;
    uint32_t flags = w->pointer_focused ? HGFX_POINTER_FOCUSED : 0u;
    if (w->pointer_focused && w->cursor_locked) {
        flags |= HGFX_POINTER_CAPTURED;
        if (w->active_mouse) flags |= HGFX_POINTER_RAW;
    }
    HgfxInputState *input = w->input;
    // Serialize the transition with callbacks already delivered to GCMouse.
    if (w->mouse_queue) {
        dispatch_sync(w->mouse_queue, ^{ hgfx_pointer_boundary(input, flags, hgfx_mono_ns()); });
    } else {
        hgfx_pointer_boundary(input, flags, hgfx_mono_ns());
    }
}

/* The OS side of a cursor lock: warp to the window's centre, disassociate the pointer from the
 * mouse and hide the cursor, or undo all three. Applied only while the window is key, so another
 * window or app never gets a hidden, frozen pointer. */
static void os_cursor_lock(HgfxWindow *w, int on) {
    if (w->os_locked == on) return;
    w->os_locked = on;
    w->have_pos = 0;
    if (on) {
        NSRect f = [w->window frame];
        CGRect main_b = CGDisplayBounds(CGMainDisplayID());
        CGPoint center = CGPointMake(
            f.origin.x + f.size.width * 0.5,
            main_b.size.height - (f.origin.y + f.size.height * 0.5));
        /* PROSPECT §6 quirk #3: warp immediately paired with disassociate to avoid 250ms stall */
        CGWarpMouseCursorPosition(center);
        CGAssociateMouseAndMouseCursorPosition(false);
        [NSCursor hide];
        w->just_enabled_relative = 1;
    } else {
        CGAssociateMouseAndMouseCursorPosition(true);
        [NSCursor unhide];
    }
}

/* Key status is keyboard focus: HGFX_EVENT_FOCUS value 1 on becoming key and 0 on resigning, as
 * Wayland's wl_keyboard enter and leave (no key releases are sent for keys held across a leave).
 * Resigning drops the OS pointer lock; becoming key again restores it if it is still requested. */
static void hgfx_del_focus(id self, SEL selector, NSNotification *note) {
    (void)note;
    HgfxWindow *w = delegate_get_win(self);
    if (!w) return;
    int key = selector == sel_registerName("windowDidBecomeKey:");
    w->pointer_focused = key;
    w->have_pos = 0;
    if (w->input) {
        HgfxInputEvent ev = {0};
        ev.kind = HGFX_EVENT_FOCUS;
        ev.value = key ? 1u : 0u;
        ev.time_ms = (uint32_t)(hgfx_mono_ns() / 1000000ull);
        hgfx_input_push_event(w->input, &ev);
    }
    os_cursor_lock(w, key && w->cursor_locked);
    cocoa_pointer_boundary(w);
}

/* macOS full screen and its transitions. The window's style and frame belong to the system from
 * the start of entering until the end of exiting, so a placement asked for in that span waits:
 * it leaves full screen once entering has finished, and applies when exiting has. */
enum { FS_NONE, FS_ENTERING, FS_FULL, FS_EXITING };

static int32_t place_now(HgfxWindow *w, uint32_t kind, uint32_t display_id,
                         uint32_t width, uint32_t height, uint32_t refresh_mhz);

static void apply_pending_placement(HgfxWindow *w) {
    if (!w->place_pending) return;
    w->place_pending = 0;
    place_now(w, w->pend_kind, w->pend_display, w->pend_w, w->pend_h, w->pend_refresh);
}

static void hgfx_del_will_enter_fullscreen(id self, SEL _cmd, NSNotification *n) {
    (void)_cmd; (void)n;
    HgfxWindow *w = delegate_get_win(self);
    if (!w) return;
    w->fs_state = FS_ENTERING;
    w->windowed_frame = [w->window frame];
}

static void hgfx_del_did_enter_fullscreen(id self, SEL _cmd, NSNotification *n) {
    (void)_cmd; (void)n;
    HgfxWindow *w = delegate_get_win(self);
    if (!w) return;
    w->fs_state = FS_FULL;
    win_sync_backing_size(w);
    if (w->place_pending) {
        /* A toggle inside this notification is ignored: AppKit is still ending the transition.
         * The next turn of the run loop (hgfx_win_poll) starts the exit. */
        w->fs_state = FS_EXITING;
        [w->window performSelector:sel_registerName("toggleFullScreen:") withObject:nil
                        afterDelay:0.0];
    }
}

static void hgfx_del_will_exit_fullscreen(id self, SEL _cmd, NSNotification *n) {
    (void)_cmd; (void)n;
    HgfxWindow *w = delegate_get_win(self);
    if (w) w->fs_state = FS_EXITING;
}

static void hgfx_del_did_exit_fullscreen(id self, SEL _cmd, NSNotification *n) {
    (void)_cmd; (void)n;
    HgfxWindow *w = delegate_get_win(self);
    if (!w) return;
    w->fs_state = FS_NONE;
    /* AppKit can return the window to an older frame than the one it entered with (the frame it
     * last saved, not one set later by accessibility or setFrame:), and can apply that frame
     * after this notification; the window comes back as it went, now and on the run loop's next
     * turn. A placement waiting for the exit, or asked for before that turn, sets its own frame
     * instead. */
    if (!w->place_pending && !NSIsEmptyRect(w->windowed_frame)) {
        [w->window setFrame:w->windowed_frame display:YES];
        w->restore_frame = 1;
        [self performSelector:sel_registerName("hgfxRestoreWindowedFrame") withObject:nil
                   afterDelay:0.0];
    }
    win_sync_backing_size(w);
    apply_pending_placement(w);
}

static void hgfx_del_restore_windowed_frame(id self, SEL _cmd) {
    (void)_cmd;
    HgfxWindow *w = delegate_get_win(self);
    if (!w || !w->restore_frame) return;
    w->restore_frame = 0;
    if (w->fs_state != FS_NONE || NSEqualRects([w->window frame], w->windowed_frame)) return;
    [w->window setFrame:w->windowed_frame display:YES];
    win_sync_backing_size(w);
}

static void hgfx_del_fail_enter_fullscreen(id self, SEL _cmd, NSWindow *win) {
    (void)_cmd; (void)win;
    HgfxWindow *w = delegate_get_win(self);
    if (!w) return;
    w->fs_state = FS_NONE;
    apply_pending_placement(w);
}

/* The window stays in full screen; a placement waiting for the exit is dropped. */
static void hgfx_del_fail_exit_fullscreen(id self, SEL _cmd, NSWindow *win) {
    (void)_cmd; (void)win;
    HgfxWindow *w = delegate_get_win(self);
    if (!w) return;
    w->fs_state = FS_FULL;
    w->place_pending = 0;
}

static void hgfx_del_will_close(id self, SEL _cmd, NSNotification *n) {
    (void)_cmd; (void)n;
    HgfxWindow *w = delegate_get_win(self);
    if (!w) return;
    w->closed = 1;
    w->pointer_focused = 0;
    cocoa_pointer_boundary(w);
    if (w->input) {
        HgfxInputEvent ev = {0};
        ev.kind = HGFX_EVENT_CLOSE;
        ev.time_ms = (uint32_t)(hgfx_mono_ns() / 1000000ull);
        hgfx_input_push_event(w->input, &ev);
    }
}

static void hgfx_del_did_resize(id self, SEL _cmd, NSNotification *n) {
    (void)_cmd; (void)n;
    HgfxWindow *w = delegate_get_win(self);
    win_sync_backing_size(w);
}

static void hgfx_del_will_live_resize(id self, SEL _cmd, NSNotification *n) {
    (void)_cmd; (void)n;
    HgfxWindow *w = delegate_get_win(self);
    if (w) w->in_live_resize = 1;
}

static void hgfx_del_did_end_live_resize(id self, SEL _cmd, NSNotification *n) {
    (void)_cmd; (void)n;
    HgfxWindow *w = delegate_get_win(self);
    if (w) {
        w->in_live_resize = 0;
        win_sync_backing_size(w);
    }
}

static void hgfx_del_occlusion(id self, SEL _cmd, NSNotification *n) {
    (void)_cmd; (void)n;
    HgfxWindow *w = delegate_get_win(self);
    if (w && w->window) {
        w->occluded = (([w->window occlusionState] & NSWindowOcclusionStateVisible) == 0) ? 1 : 0;
    }
}

static BOOL hgfx_window_can_become_key(id self, SEL _cmd) {
    (void)self; (void)_cmd;
    return YES;
}


/* --- Content view: keyboard text through the text input system (NSTextInputClient) ---
 * KeyDown reaches the view through [NSApp sendEvent:] after hgfx_win_poll has pushed its
 * HGFX_EVENT_KEY_DOWN, and interpretKeyEvents: turns it into committed text (insertText:), marked
 * text (dead keys, IME composition) or a command. Committed text arrives as one
 * HGFX_EVENT_TEXT_CHAR per Unicode scalar, as on Wayland: code is the key's code (0 when the
 * input method commits without a key) and value the scalar; control characters (below U+0020 and
 * U+007F) are dropped. Command chords and key repeats give no text, as on Wayland and the web. */
static const NSRange k_no_range = { NSNotFound, 0 };

static BOOL hgfx_view_yes(id self, SEL _cmd) {
    (void)self; (void)_cmd;
    return YES;
}

static BOOL hgfx_view_accepts_first_mouse(id self, SEL _cmd, NSEvent *ev) {
    (void)self; (void)_cmd; (void)ev;
    return YES;
}

static void push_text(HgfxWindow *w, NSString *str) {
    if (!w->input || !str) return;
    NSUInteger n = [str length];
    uint32_t tms = (uint32_t)(hgfx_mono_ns() / 1000000ull);
    for (NSUInteger i = 0; i < n; ++i) {
        uint32_t cp = [str characterAtIndex:i];
        if (cp >= 0xD800u && cp < 0xDC00u && i + 1u < n) {
            uint32_t lo = [str characterAtIndex:i + 1u];
            if (lo >= 0xDC00u && lo < 0xE000u) {
                cp = 0x10000u + ((cp - 0xD800u) << 10) + (lo - 0xDC00u);
                ++i;
            }
        }
        if (cp < 0x20u || cp == 0x7Fu || (cp >= 0xD800u && cp < 0xE000u)) continue;
        HgfxInputEvent ev = {0};
        ev.kind = HGFX_EVENT_TEXT_CHAR;
        ev.code = w->text_key_code;
        ev.value = cp;
        ev.time_ms = tms;
        hgfx_input_push_event(w->input, &ev);
    }
}

/* insertText: takes an NSString or an NSAttributedString. */
static NSString *plain_string(id string) {
    if ([string respondsToSelector:sel_registerName("string")])
        return (NSString *)((id (*)(id, SEL))objc_msgSend)(string, sel_registerName("string"));
    return (NSString *)string;
}

static void hgfx_view_key_down(id self, SEL _cmd, NSEvent *ev) {
    (void)_cmd;
    HgfxWindow *w = delegate_get_win(self);
    if (!w) return;
    /* An input method mid-composition still takes repeats (arrows through its candidates). */
    if ([ev isARepeat] && !w->marked) return;
    if (([ev modifierFlags] & NSEventModifierFlagCommand) && !w->marked) return;
    w->text_key_code = [ev keyCode];
    [(NSView *)self interpretKeyEvents:[NSArray arrayWithObject:ev]];
    w->text_key_code = 0u;
}

static void hgfx_view_insert_text_range(id self, SEL _cmd, id string, NSRange replacement) {
    (void)_cmd; (void)replacement;
    HgfxWindow *w = delegate_get_win(self);
    if (!w) return;
    w->marked = 0;
    push_text(w, plain_string(string));
}

static void hgfx_view_insert_text(id self, SEL _cmd, id string) {
    hgfx_view_insert_text_range(self, _cmd, string, k_no_range);
}

static void hgfx_view_do_command(id self, SEL _cmd, SEL command) {
    (void)self; (void)_cmd; (void)command; /* keys already arrive as HGFX_EVENT_KEY_DOWN */
}

static void hgfx_view_set_marked(id self, SEL _cmd, id string, NSRange selected, NSRange replacement) {
    (void)_cmd; (void)selected; (void)replacement;
    HgfxWindow *w = delegate_get_win(self);
    if (w) w->marked = [plain_string(string) length] > 0u;
}

static void hgfx_view_unmark(id self, SEL _cmd) {
    (void)_cmd;
    HgfxWindow *w = delegate_get_win(self);
    if (w) w->marked = 0;
}

static BOOL hgfx_view_has_marked(id self, SEL _cmd) {
    (void)_cmd;
    HgfxWindow *w = delegate_get_win(self);
    return (w && w->marked) ? YES : NO;
}

static NSRange hgfx_view_marked_range(id self, SEL _cmd) {
    (void)_cmd;
    HgfxWindow *w = delegate_get_win(self);
    return (w && w->marked) ? NSMakeRange(0, 1) : k_no_range;
}

static NSRange hgfx_view_selected_range(id self, SEL _cmd) {
    (void)self; (void)_cmd;
    return k_no_range;
}

static id hgfx_view_attributed_substring(id self, SEL _cmd, NSRange range, NSRangePointer actual) {
    (void)self; (void)_cmd; (void)range;
    if (actual) *actual = k_no_range;
    return nil;
}

static id hgfx_view_valid_attributes(id self, SEL _cmd) {
    (void)self; (void)_cmd;
    return [NSArray array];
}

/* The candidate window opens at the view's top-left corner, in screen coordinates. */
static NSRect hgfx_view_first_rect(id self, SEL _cmd, NSRange range, NSRangePointer actual) {
    (void)_cmd; (void)range;
    if (actual) *actual = k_no_range;
    NSView *view = (NSView *)self;
    NSWindow *window = [view window];
    if (!window) return NSMakeRect(0.0, 0.0, 0.0, 0.0);
    NSRect bounds = [view bounds];
    NSRect top_left = NSMakeRect(bounds.origin.x, bounds.origin.y + bounds.size.height, 0.0, 0.0);
    return [window convertRectToScreen:[view convertRect:top_left toView:nil]];
}

static NSUInteger hgfx_view_character_index(id self, SEL _cmd, NSPoint point) {
    (void)self; (void)_cmd; (void)point;
    return NSNotFound;
}

#define HGFX_RANGE "{_NSRange=QQ}"
#define HGFX_RECT "{CGRect={CGPoint=dd}{CGSize=dd}}"

static void ensure_view_class(void) {
    if (g_view_cls != Nil) return;
    Class cls = objc_allocateClassPair([NSView class], "HgfxContentView", 0);
    if (!cls) return;
    class_addMethod(cls, sel_registerName("acceptsFirstResponder"), (IMP)hgfx_view_yes, "B@:");
    class_addMethod(cls, sel_registerName("acceptsFirstMouse:"),
                    (IMP)hgfx_view_accepts_first_mouse, "B@:@");
    class_addMethod(cls, sel_registerName("keyDown:"), (IMP)hgfx_view_key_down, "v@:@");
    class_addMethod(cls, sel_registerName("insertText:"), (IMP)hgfx_view_insert_text, "v@:@");
    class_addMethod(cls, sel_registerName("insertText:replacementRange:"),
                    (IMP)hgfx_view_insert_text_range, "v@:@" HGFX_RANGE);
    class_addMethod(cls, sel_registerName("doCommandBySelector:"), (IMP)hgfx_view_do_command, "v@::");
    class_addMethod(cls, sel_registerName("setMarkedText:selectedRange:replacementRange:"),
                    (IMP)hgfx_view_set_marked, "v@:@" HGFX_RANGE HGFX_RANGE);
    class_addMethod(cls, sel_registerName("unmarkText"), (IMP)hgfx_view_unmark, "v@:");
    class_addMethod(cls, sel_registerName("hasMarkedText"), (IMP)hgfx_view_has_marked, "B@:");
    class_addMethod(cls, sel_registerName("markedRange"), (IMP)hgfx_view_marked_range,
                    HGFX_RANGE "@:");
    class_addMethod(cls, sel_registerName("selectedRange"), (IMP)hgfx_view_selected_range,
                    HGFX_RANGE "@:");
    class_addMethod(cls, sel_registerName("attributedSubstringForProposedRange:actualRange:"),
                    (IMP)hgfx_view_attributed_substring, "@@:" HGFX_RANGE "^" HGFX_RANGE);
    class_addMethod(cls, sel_registerName("validAttributesForMarkedText"),
                    (IMP)hgfx_view_valid_attributes, "@@:");
    class_addMethod(cls, sel_registerName("firstRectForCharacterRange:actualRange:"),
                    (IMP)hgfx_view_first_rect, HGFX_RECT "@:" HGFX_RANGE "^" HGFX_RANGE);
    class_addMethod(cls, sel_registerName("characterIndexForPoint:"),
                    (IMP)hgfx_view_character_index, "Q@:{CGPoint=dd}");
    Protocol *client = objc_getProtocol("NSTextInputClient");
    if (client) class_addProtocol(cls, client);
    objc_registerClassPair(cls);
    g_view_cls = cls;
}

static void ensure_delegate_class(void) {
    os_unfair_lock_lock(&g_cls_lock);
    ensure_view_class();
    if (g_window_cls == Nil) {
        /* A borderless NSWindow refuses key and main status, which would drop keyboard input
         * in the borderless and exclusive placements. */
        Class cls = objc_allocateClassPair([NSWindow class], "HgfxNSWindow", 0);
        if (cls) {
            class_addMethod(cls, sel_registerName("canBecomeKeyWindow"),
                            (IMP)hgfx_window_can_become_key, "B@:");
            class_addMethod(cls, sel_registerName("canBecomeMainWindow"),
                            (IMP)hgfx_window_can_become_key, "B@:");
            objc_registerClassPair(cls);
            g_window_cls = cls;
        }
    }
    if (g_delegate_cls == Nil) {
        Class cls = objc_allocateClassPair([NSObject class], "HgfxWindowDelegate", 0);
        if (cls) {
            class_addMethod(cls, sel_registerName("windowWillClose:"),
                            (IMP)hgfx_del_will_close, "v@:@");
            class_addMethod(cls, sel_registerName("windowDidResize:"),
                            (IMP)hgfx_del_did_resize, "v@:@");
            class_addMethod(cls, sel_registerName("windowDidChangeBackingProperties:"),
                            (IMP)hgfx_del_did_resize, "v@:@");
            class_addMethod(cls, sel_registerName("windowDidChangeScreen:"),
                            (IMP)hgfx_del_did_resize, "v@:@");
            class_addMethod(cls, sel_registerName("windowWillStartLiveResize:"),
                            (IMP)hgfx_del_will_live_resize, "v@:@");
            class_addMethod(cls, sel_registerName("windowDidEndLiveResize:"),
                            (IMP)hgfx_del_did_end_live_resize, "v@:@");
            class_addMethod(cls, sel_registerName("windowDidChangeOcclusionState:"),
                            (IMP)hgfx_del_occlusion, "v@:@");
            class_addMethod(cls, sel_registerName("windowDidBecomeKey:"),
                            (IMP)hgfx_del_focus, "v@:@");
            class_addMethod(cls, sel_registerName("windowDidResignKey:"),
                            (IMP)hgfx_del_focus, "v@:@");
            class_addMethod(cls, sel_registerName("windowWillEnterFullScreen:"),
                            (IMP)hgfx_del_will_enter_fullscreen, "v@:@");
            class_addMethod(cls, sel_registerName("windowDidEnterFullScreen:"),
                            (IMP)hgfx_del_did_enter_fullscreen, "v@:@");
            class_addMethod(cls, sel_registerName("windowWillExitFullScreen:"),
                            (IMP)hgfx_del_will_exit_fullscreen, "v@:@");
            class_addMethod(cls, sel_registerName("windowDidExitFullScreen:"),
                            (IMP)hgfx_del_did_exit_fullscreen, "v@:@");
            class_addMethod(cls, sel_registerName("hgfxRestoreWindowedFrame"),
                            (IMP)hgfx_del_restore_windowed_frame, "v@:");
            class_addMethod(cls, sel_registerName("windowDidFailToEnterFullScreen:"),
                            (IMP)hgfx_del_fail_enter_fullscreen, "v@:@");
            class_addMethod(cls, sel_registerName("windowDidFailToExitFullScreen:"),
                            (IMP)hgfx_del_fail_exit_fullscreen, "v@:@");
            objc_registerClassPair(cls);
            g_delegate_cls = cls;
        }
    }
    os_unfair_lock_unlock(&g_cls_lock);
}

static void set_gcmouse_button(GCControllerButtonInput *button, HgfxInputState *input,
                               _Atomic uint64_t *last_ns, uint32_t code) {
    if (!input) {
        button.pressedChangedHandler = nil;
        return;
    }
    button.pressedChangedHandler = ^(GCControllerButtonInput *sender, float value, BOOL pressed) {
        (void)sender; (void)value;
        uint64_t ns = hgfx_mono_ns();
        if (last_ns) atomic_store_explicit(last_ns, ns, memory_order_release);
        hgfx_pointer_push(input, (HgfxPointerSample){ .kind = HGFX_POINTER_BUTTON,
            .code = code, .value = pressed ? 1u : 0u, .time_ns = ns },
            HGFX_POINTER_FOCUSED | HGFX_POINTER_CAPTURED | HGFX_POINTER_RAW);
    };
}

static void gcmouse_buttons(GCMouseInput *mouse, HgfxInputState *input,
                            _Atomic uint64_t *last_ns) {
    set_gcmouse_button(mouse.leftButton, input, last_ns, 0u);
    set_gcmouse_button(mouse.rightButton, input, last_ns, 1u);
    set_gcmouse_button(mouse.middleButton, input, last_ns, 2u);
    uint32_t code = 3u;
    for (GCControllerButtonInput *button in mouse.auxiliaryButtons)
        set_gcmouse_button(button, input, last_ns, code++);
}

static void detach_gcmouse(HgfxWindow *w) {
    if (!w->active_mouse) return;
    GCMouseInput *mouse = w->active_mouse.mouseInput;
    mouse.mouseMovedHandler = nil;
    gcmouse_buttons(mouse, NULL, NULL);
    if (w->mouse_queue) dispatch_sync(w->mouse_queue, ^{});
    atomic_store_explicit(&w->gcmouse_last_ns, 0u, memory_order_release);
    [w->active_mouse release];
    w->active_mouse = nil;
    cocoa_pointer_boundary(w);
}

static void attach_gcmouse(HgfxWindow *w, GCMouse *mouse) {
    if (!w || !mouse) return;
    if (w->active_mouse == mouse) return;
    detach_gcmouse(w);
    w->active_mouse = [mouse retain];
    mouse.handlerQueue = w->mouse_queue;
    HgfxInputState *inp = w->input;
    _Atomic uint64_t *last_ns = &w->gcmouse_last_ns;
    /* Raw unaccelerated deltas only (never GCMouseInput.scroll per PROSPECT §6 quirk #2) */
    mouse.mouseInput.mouseMovedHandler = ^(GCMouseInput *mi, float dx, float dy) {
        (void)mi;
        if (!inp) return;
        int64_t adx = (int64_t)(dx * 65536.0f);
        int64_t ady = (int64_t)(-dy * 65536.0f);
        atomic_fetch_add_explicit(&inp->dx_fp16, adx, memory_order_acq_rel);
        atomic_fetch_add_explicit(&inp->dy_fp16, ady, memory_order_acq_rel);
        uint64_t ns = hgfx_mono_ns();
        atomic_store_explicit(last_ns, ns, memory_order_release);
        atomic_store_explicit(&inp->last_event_ns, ns, memory_order_release);
        hgfx_pointer_push(inp, (HgfxPointerSample){ .kind = HGFX_POINTER_MOTION,
            .time_ns = ns, .dx_fp16 = adx, .dy_fp16 = ady },
            HGFX_POINTER_FOCUSED | HGFX_POINTER_CAPTURED | HGFX_POINTER_RAW);
    };
    gcmouse_buttons(mouse.mouseInput, inp, last_ns);
    cocoa_pointer_boundary(w);
}

/* --- The application: Quit as a close request, and the standard menus --- */

/* Quit (cmd-q, the app menu, the Dock) asks every window to close with HGFX_EVENT_CLOSE, as the
 * close button does, and leaves the exit to the program. */
static NSUInteger hgfx_app_should_terminate(id self, SEL _cmd, id sender) {
    (void)self; (void)_cmd; (void)sender;
    uint32_t tms = (uint32_t)(hgfx_mono_ns() / 1000000ull);
    os_unfair_lock_lock(&g_cls_lock);
    for (HgfxWindow *cur = g_win_list; cur != NULL; cur = cur->next_reg) {
        if (!cur->input) continue;
        HgfxInputEvent ev = {0};
        ev.kind = HGFX_EVENT_CLOSE;
        ev.time_ms = tms;
        hgfx_input_push_event(cur->input, &ev);
    }
    os_unfair_lock_unlock(&g_cls_lock);
    return 0; /* NSTerminateCancel */
}

static NSMenuItem *add_item(NSMenu *menu, NSString *title, const char *action, NSString *key,
                            NSEventModifierFlags mods) {
    NSMenuItem *item = [menu addItemWithTitle:title action:sel_registerName(action)
                                keyEquivalent:key];
    [item setKeyEquivalentModifierMask:mods];
    return item;
}

static NSMenu *add_submenu(NSMenu *bar, NSString *title) {
    NSMenuItem *holder = [[NSMenuItem alloc] init];
    NSMenu *menu = [[NSMenu alloc] initWithTitle:title];
    [holder setSubmenu:menu];
    [bar addItem:holder];
    [holder release];
    [menu release];
    return menu;
}

static NSString *joined(const char *prefix, NSString *name) {
    return [[NSString stringWithUTF8String:prefix] stringByAppendingString:name];
}

/* Once per process: the app menu (Hide, Hide Others, Show All, Quit), the View menu (Enter Full
 * Screen, which AppKit retitles Exit Full Screen while the key window is in it) and the Window
 * menu (Minimize), with the system key equivalents. AppKit adds no full screen item to a menu bar
 * it did not load from a nib, so View holds it. gfx starts the application (hgfx_win_create), so
 * the menu bar is its to set; the one-item bar finishLaunching leaves has no commands. */
static void install_app_menu(void) {
    static int installed;
    if (installed) return;
    installed = 1;
    NSString *name = [[NSProcessInfo processInfo] processName];
    NSMenu *bar = [[NSMenu alloc] init];
    NSMenu *app = add_submenu(bar, name);
    add_item(app, joined("Hide ", name), "hide:", [NSString stringWithUTF8String:"h"],
             NSEventModifierFlagCommand);
    add_item(app, [NSString stringWithUTF8String:"Hide Others"], "hideOtherApplications:",
             [NSString stringWithUTF8String:"h"],
             NSEventModifierFlagCommand | NSEventModifierFlagOption);
    add_item(app, [NSString stringWithUTF8String:"Show All"], "unhideAllApplications:",
             [NSString stringWithUTF8String:""], 0);
    [app addItem:[NSMenuItem separatorItem]];
    add_item(app, joined("Quit ", name), "terminate:", [NSString stringWithUTF8String:"q"],
             NSEventModifierFlagCommand);

    NSMenu *view = add_submenu(bar, [NSString stringWithUTF8String:"View"]);
    add_item(view, [NSString stringWithUTF8String:"Enter Full Screen"], "toggleFullScreen:",
             [NSString stringWithUTF8String:"f"],
             NSEventModifierFlagControl | NSEventModifierFlagCommand);

    NSMenu *window = add_submenu(bar, [NSString stringWithUTF8String:"Window"]);
    add_item(window, [NSString stringWithUTF8String:"Minimize"], "performMiniaturize:",
             [NSString stringWithUTF8String:"m"], NSEventModifierFlagCommand);
    [NSApp setMainMenu:bar];
    [NSApp setWindowsMenu:window];
    [bar release];

    if ([NSApp delegate] == nil) {
        Class cls = objc_allocateClassPair([NSObject class], "HgfxAppDelegate", 0);
        if (cls) {
            class_addMethod(cls, sel_registerName("applicationShouldTerminate:"),
                            (IMP)hgfx_app_should_terminate, "Q@:@");
            objc_registerClassPair(cls);
            /* NSApp keeps its delegate weakly; this one lives as long as the process. */
            [NSApp setDelegate:[[cls alloc] init]];
        }
    }
}

HgfxWindow *hgfx_win_create(
    uint32_t width, uint32_t height,
    const char *title_utf8, HgfxInputState *input)
{
    @autoreleasepool {
        ensure_delegate_class();
        [NSApplication sharedApplication];
        [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
        [NSApp finishLaunching];
        install_app_menu();

        HgfxWindow *w = (HgfxWindow *)calloc(1, sizeof(HgfxWindow));
        if (!w) return NULL;
        w->input       = input;
        w->scale_x120  = 120u;
        w->refresh_mhz = 60000u;

        NSRect rect = NSMakeRect(100.0, 100.0, width ? width : 1280.0, height ? height : 720.0);
        NSWindowStyleMask style = NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                                  NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable;
        Class window_cls = g_window_cls ? g_window_cls : [NSWindow class];
        w->window = [[window_cls alloc] initWithContentRect:rect
                                                styleMask:style
                                                  backing:NSBackingStoreBuffered
                                                    defer:NO];
        if (!w->window) {
            free(w);
            return NULL;
        }

        NSString *ns_title = title_utf8
            ? [[NSString alloc] initWithUTF8String:title_utf8]
            : [[NSString alloc] initWithUTF8String:"hgfx"];
        [w->window setReleasedWhenClosed:NO];
        /* The green button and Enter Full Screen work in the windowed placement; the delegate
         * tracks them so hgfx_win_place leaves full screen before it places the window. */
        [w->window setCollectionBehavior:NSWindowCollectionBehaviorFullScreenPrimary];
        [w->window setTitle:ns_title];
        [ns_title release];

        if (g_view_cls) {
            NSView *view = [[g_view_cls alloc] initWithFrame:[[w->window contentView] frame]];
            [w->window setContentView:view];
            [view release]; /* the window owns its content view */
        }
        w->view = [w->window contentView];
        [w->window makeFirstResponder:w->view];
        /* Mouse-moved events, for HGFX_EVENT_MOUSE_POS and the deltas no GCMouse sees.
         * NSTrackingActiveAlways delivers hover even while the window is non-key (e.g. when
         * launched from Terminal before activation completes). */
        [w->window setAcceptsMouseMovedEvents:YES];
        NSTrackingArea *tracking = [[NSTrackingArea alloc]
            initWithRect:NSMakeRect(0.0, 0.0, 0.0, 0.0)
                 options:(NSTrackingMouseMoved | NSTrackingActiveAlways | NSTrackingInVisibleRect)
                   owner:w->view
                userInfo:nil];
        [w->view addTrackingArea:tracking];
        [tracking release];
        [w->view setWantsLayer:YES];
        w->layer = [[CAMetalLayer alloc] init];
        w->layer.opaque = YES;
        w->layer.allowsNextDrawableTimeout = NO;
        w->layer.maximumDrawableCount = 3;
        [w->view setLayer:w->layer];

        if (g_delegate_cls) {
            w->delegate = [[g_delegate_cls alloc] init];
            os_unfair_lock_lock(&g_cls_lock);
            w->next_reg = g_win_list;
            g_win_list = w;
            os_unfair_lock_unlock(&g_cls_lock);
            [w->window setDelegate:w->delegate];
        }

        /* High-priority serial GCD queue for GCMouse raw deltas */
        w->mouse_queue = dispatch_queue_create("ai.hirsel.gfx.gcmouse", DISPATCH_QUEUE_SERIAL);
        if (w->mouse_queue) {
            dispatch_set_target_queue(
                w->mouse_queue,
                dispatch_get_global_queue(QOS_CLASS_USER_INTERACTIVE, 0));
        }

        GCMouse *cur = [GCMouse current];
        if (cur) attach_gcmouse(w, cur);

        NSNotificationCenter *nc = [NSNotificationCenter defaultCenter];
        w->mouse_connect_obs = [[nc addObserverForName:GCMouseDidConnectNotification
                                                object:nil
                                                 queue:[NSOperationQueue mainQueue]
                                            usingBlock:^(NSNotification *n) {
            GCMouse *m = (GCMouse *)[n object];
            if (m) attach_gcmouse(w, m);
        }] retain];
        w->mouse_disconnect_obs = [[nc addObserverForName:GCMouseDidDisconnectNotification
                                                   object:nil
                                                    queue:[NSOperationQueue mainQueue]
                                               usingBlock:^(NSNotification *n) {
            GCMouse *m = (GCMouse *)[n object];
            if (m && m == w->active_mouse) {
                detach_gcmouse(w);
            }
        }] retain];

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
        [[NSRunningApplication currentApplication]
            activateWithOptions:(NSApplicationActivateAllWindows | NSApplicationActivateIgnoringOtherApps)];
        [NSApp activateIgnoringOtherApps:YES];
#pragma clang diagnostic pop
        [w->window orderFrontRegardless];
        [w->window makeKeyAndOrderFront:nil];
        win_sync_backing_size(w);
        return w;
    }
}

void hgfx_win_destroy(HgfxWindow *w) {
    if (!w) return;
    hgfx_win_macos_restore_display(w);
    @autoreleasepool {
        os_cursor_lock(w, 0);
        NSNotificationCenter *nc = [NSNotificationCenter defaultCenter];
        if (w->mouse_connect_obs) {
            [nc removeObserver:w->mouse_connect_obs];
            [w->mouse_connect_obs release];
        }
        if (w->mouse_disconnect_obs) {
            [nc removeObserver:w->mouse_disconnect_obs];
            [w->mouse_disconnect_obs release];
        }
        detach_gcmouse(w);
        if (w->mouse_queue) {
            dispatch_release(w->mouse_queue);
        }
        if (w->window) {
            [w->window setDelegate:nil];
            [w->window close];
            [w->window release];
        }
        os_unfair_lock_lock(&g_cls_lock);
        HgfxWindow **pp = &g_win_list;
        while (*pp) {
            if (*pp == w) {
                *pp = w->next_reg;
                break;
            }
            pp = &(*pp)->next_reg;
        }
        os_unfair_lock_unlock(&g_cls_lock);
        if (w->delegate) [w->delegate release];
        if (w->layer)    [w->layer release];
    }
    free(w);
}

static void push_key_event(HgfxInputState *input, uint32_t code, bool down, uint32_t time_ms) {
    HgfxInputEvent ev = {0};
    ev.kind = down ? HGFX_EVENT_KEY_DOWN : HGFX_EVENT_KEY_UP;
    ev.code = code;
    ev.value = down ? 1u : 0u;
    ev.time_ms = time_ms;
    hgfx_input_push_event(input, &ev);
}

typedef struct {
    NSEventModifierFlags own, other, generic;
} ModifierMasks;

static ModifierMasks modifier_masks(unsigned short key_code) {
    switch (key_code) {
    case kVK_Shift:        return (ModifierMasks){ NX_DEVICELSHIFTKEYMASK, NX_DEVICERSHIFTKEYMASK, NSEventModifierFlagShift };
    case kVK_RightShift:   return (ModifierMasks){ NX_DEVICERSHIFTKEYMASK, NX_DEVICELSHIFTKEYMASK, NSEventModifierFlagShift };
    case kVK_Control:      return (ModifierMasks){ NX_DEVICELCTLKEYMASK, NX_DEVICERCTLKEYMASK, NSEventModifierFlagControl };
    case kVK_RightControl: return (ModifierMasks){ NX_DEVICERCTLKEYMASK, NX_DEVICELCTLKEYMASK, NSEventModifierFlagControl };
    case kVK_Option:       return (ModifierMasks){ NX_DEVICELALTKEYMASK, NX_DEVICERALTKEYMASK, NSEventModifierFlagOption };
    case kVK_RightOption:  return (ModifierMasks){ NX_DEVICERALTKEYMASK, NX_DEVICELALTKEYMASK, NSEventModifierFlagOption };
    case kVK_Command:      return (ModifierMasks){ NX_DEVICELCMDKEYMASK, NX_DEVICERCMDKEYMASK, NSEventModifierFlagCommand };
    case kVK_RightCommand: return (ModifierMasks){ NX_DEVICERCMDKEYMASK, NX_DEVICELCMDKEYMASK, NSEventModifierFlagCommand };
    default:               return (ModifierMasks){ 0, 0, 0 };
    }
}

/* Whether a modifier key is down after a FlagsChanged event. The sided device bits say which key
 * is held (the generic flag stays set while the other side is), but some keyboards, remote
 * sessions and synthesized events send only the generic flag; with neither side's bit set, the
 * generic flag decides. */
static int modifier_down(unsigned short key_code, NSEventModifierFlags flags) {
    ModifierMasks m = modifier_masks(key_code);
    if (flags & (m.own | m.other)) return (flags & m.own) != 0;
    return (flags & m.generic) != 0;
}

/* HGFX_EVENT_MOUSE_POS, as on Wayland: the pointer's position in the content view in logical
 * units (points), origin top-left, code = x and value = y as int32 truncated toward zero. A move
 * counts only inside the view; a drag counts outside it too (Wayland's implicit grab). Nothing is
 * pushed while the cursor is locked, and a position equal to the last one is not repeated. */
static void push_pointer_position(HgfxWindow *w, NSEvent *ev, int dragging, uint32_t time_ms) {
    if (w->os_locked || [ev window] != w->window || !w->view) return;
    NSPoint p = [w->view convertPoint:[ev locationInWindow] fromView:nil];
    NSRect bounds = [w->view bounds];
    double x = p.x - bounds.origin.x;
    double y = bounds.size.height - (p.y - bounds.origin.y);
    if (!dragging && (x < 0.0 || y < 0.0 || x >= bounds.size.width || y >= bounds.size.height))
        return;
    int32_t ix = (int32_t)x, iy = (int32_t)y;
    if (w->have_pos && ix == w->last_x && iy == w->last_y) return;
    w->have_pos = 1;
    w->last_x = ix;
    w->last_y = iy;
    HgfxInputEvent pos = {0};
    pos.kind = HGFX_EVENT_MOUSE_POS;
    pos.code = (uint32_t)ix;
    pos.value = (uint32_t)iy;
    pos.time_ms = time_ms;
    hgfx_input_push_event(w->input, &pos);
}

/* Whether the attached GCMouse also reports this AppKit mouse event. GCMouse reads an external
 * HID mouse, so it never sees synthesized input (CGEventPost, Screen Sharing, remote and
 * automation tools — which carries its poster's process ID), non-mouse subtypes (touch/tablet),
 * or Apple's built-in trackpad (which carries PID 0 like an external mouse, but never fires
 * GCMouse handlers). Requiring recent GCMouse activity keeps the built-in trackpad live even
 * when an external GCMouse is connected, while preventing double-counting during active GCMouse
 * use. */
static int gcmouse_sees(HgfxWindow *w, NSEvent *ev) {
    if (!w->active_mouse) return 0;
    if ([ev subtype] != NSEventSubtypeMouseEvent) return 0;
    CGEventRef cg = [ev CGEvent];
    if (cg && CGEventGetIntegerValueField(cg, kCGEventSourceUnixProcessID) != 0) return 0;
    uint64_t last_ns = atomic_load_explicit(&w->gcmouse_last_ns, memory_order_acquire);
    if (last_ns == 0u) return 0;
    uint64_t now = hgfx_mono_ns();
    if (now > last_ns && (now - last_ns) > 250000000ull) return 0;
    return 1;
}

/* Translate NSEvent.timestamp (mach_absolute_time / CLOCK_UPTIME_RAW seconds, which pauses
 * across sleep) into hgfx_mono_ns() (CLOCK_MONOTONIC, continuous across sleep on Darwin)
 * while preserving sub-frame inter-event spacing. */
static uint64_t nsevent_mono_ns(NSEvent *ev) {
    uint64_t now_mono = hgfx_mono_ns();
    double ts_sec = [ev timestamp];
    if (ts_sec <= 0.0) return now_mono;
    struct timespec up_ts;
    if (clock_gettime(CLOCK_UPTIME_RAW, &up_ts) != 0) return now_mono;
    uint64_t now_up = (uint64_t)up_ts.tv_sec * 1000000000ull + (uint64_t)up_ts.tv_nsec;
    uint64_t ev_up = (uint64_t)(ts_sec * 1e9);
    if (ev_up > now_up) return now_mono;
    uint64_t age = now_up - ev_up;
    if (age > 5000000000ull || age > now_mono) return now_mono;
    return now_mono - age;
}

int32_t hgfx_win_poll(HgfxWindow *w) {
    if (!w) return HGFX_OK;
    @autoreleasepool {
        NSEvent *ev = nil;
        while ((ev = [NSApp nextEventMatchingMask:NSEventMaskAny
                                        untilDate:[NSDate distantPast]
                                           inMode:NSDefaultRunLoopMode
                                          dequeue:YES]) != nil)
        {
            NSEventType t = [ev type];
            uint32_t tms = (uint32_t)(hgfx_mono_ns() / 1000000ull);
            if (w->input) {
                if (t == NSEventTypeKeyDown && ([ev modifierFlags] & NSEventModifierFlagCommand) &&
                    [[NSApp mainMenu] performKeyEquivalent:ev]) {
                    /* A menu command (cmd-q, cmd-h, cmd-m, ...) is not a key press. */
                    w->menu_key_held = 1;
                    w->menu_key = [ev keyCode];
                    continue;
                }
                if (t == NSEventTypeKeyUp && w->menu_key_held && (uint32_t)[ev keyCode] == w->menu_key) {
                    w->menu_key_held = 0;
                    [NSApp sendEvent:ev];
                    continue;
                }
                if (t == NSEventTypeKeyDown || t == NSEventTypeKeyUp) {
                    /* Key repeats are not key presses (Wayland and the web send none). */
                    if (!(t == NSEventTypeKeyDown && [ev isARepeat]))
                        push_key_event(w->input, [ev keyCode], t == NSEventTypeKeyDown, tms);
                    if (t == NSEventTypeKeyDown && (uint32_t)[ev keyCode] == w->menu_key)
                        w->menu_key_held = 0;
                } else if (t == NSEventTypeFlagsChanged) {
                    unsigned short code = [ev keyCode];
                    if (modifier_masks(code).generic) {
                        push_key_event(w->input, code, modifier_down(code, [ev modifierFlags]), tms);
                    }
                } else if (t == NSEventTypeMouseMoved || t == NSEventTypeLeftMouseDragged ||
                           t == NSEventTypeRightMouseDragged || t == NSEventTypeOtherMouseDragged)
                {
                    push_pointer_position(w, ev, t != NSEventTypeMouseMoved, tms);
                    int gc = gcmouse_sees(w, ev);
                    if (w->just_enabled_relative) {
                        w->just_enabled_relative = 0; /* PROSPECT §6 quirk #3 */
                    } else if (!w->os_locked || !gc) {
                        int64_t adx = (int64_t)([ev deltaX] * 65536.0);
                        int64_t ady = (int64_t)([ev deltaY] * 65536.0);
                        if (!gc) {
                            atomic_fetch_add_explicit(&w->input->dx_fp16, adx, memory_order_acq_rel);
                            atomic_fetch_add_explicit(&w->input->dy_fp16, ady, memory_order_acq_rel);
                            atomic_store_explicit(&w->input->last_event_ns, hgfx_mono_ns(), memory_order_release);
                        }
                        /* While locked AppKit gives moves no window (the cursor is hidden
                         * and disassociated); the lock holds only while the window is key. */
                        if (w->os_locked || [ev window] == w->window)
                            hgfx_pointer_push(w->input, (HgfxPointerSample){
                                .kind = HGFX_POINTER_MOTION, .time_ns = nsevent_mono_ns(ev),
                                .dx_fp16 = adx, .dy_fp16 = ady,
                            }, HGFX_POINTER_FOCUSED);
                    }
                } else if (t == NSEventTypeScrollWheel) {
                    /* Always read scroll from NSEvent (PROSPECT §6 quirk #2). Wayland's sign:
                     * positive is down and right, the opposite of AppKit's scrollingDelta. The
                     * deltas already carry the user's natural-scrolling setting, as libinput's
                     * do on Wayland, so isDirectionInvertedFromDevice is not consulted. */
                    int64_t sx = (int64_t)(-[ev scrollingDeltaX] * 65536.0);
                    int64_t sy = (int64_t)(-[ev scrollingDeltaY] * 65536.0);
                    atomic_fetch_add_explicit(&w->input->wheel_x_fp16, sx, memory_order_acq_rel);
                    atomic_fetch_add_explicit(&w->input->wheel_y_fp16, sy, memory_order_acq_rel);
                } else if (t == NSEventTypeLeftMouseDown || t == NSEventTypeLeftMouseUp ||
                           t == NSEventTypeRightMouseDown || t == NSEventTypeRightMouseUp ||
                           t == NSEventTypeOtherMouseDown || t == NSEventTypeOtherMouseUp)
                {
                    int down = (t == NSEventTypeLeftMouseDown || t == NSEventTypeRightMouseDown ||
                                t == NSEventTypeOtherMouseDown);
                    /* A press or release lands where it happened, even with no move since the
                     * last one (e.g. right after unlock or focus return). */
                    push_pointer_position(w, ev, 0, tms);
                    uint32_t btn = (uint32_t)[ev buttonNumber];
                    uint64_t bit = (btn < 8u) ? (1ull << btn) : 0ull;
                    if (bit) {
                        if (down) atomic_fetch_or_explicit(&w->input->buttons_mask, bit, memory_order_acq_rel);
                        else      atomic_fetch_and_explicit(&w->input->buttons_mask, ~bit, memory_order_acq_rel);
                    }
                    HgfxInputEvent ie = {0};
                    ie.kind = HGFX_EVENT_MOUSE_BUTTON;
                    ie.code = btn;
                    ie.value = down ? 1u : 0u;
                    ie.time_ms = tms;
                    hgfx_input_push_event(w->input, &ie);
                    if ((!w->os_locked || !gcmouse_sees(w, ev)) &&
                        (w->os_locked || [ev window] == w->window))
                        hgfx_pointer_push(w->input, (HgfxPointerSample){
                            .kind = HGFX_POINTER_BUTTON, .code = btn, .value = down ? 1u : 0u,
                            .time_ns = nsevent_mono_ns(ev),
                        }, HGFX_POINTER_FOCUSED);
                }
            }
            [NSApp sendEvent:ev];
        }
        [NSApp updateWindows];
    }
    return HGFX_OK;
}

static CGDirectDisplayID screen_display_id(NSScreen *screen) {
    NSNumber *num = [[screen deviceDescription] objectForKey:@"NSScreenNumber"];
    return num ? (CGDirectDisplayID)[num unsignedIntValue] : kCGNullDirectDisplay;
}

static NSScreen *find_screen(uint32_t display_id) {
    for (NSScreen *screen in [NSScreen screens]) {
        if (screen_display_id(screen) == display_id) return screen;
    }
    return nil;
}

/* CGDisplayBounds (top-left origin) as a Cocoa frame (bottom-left origin of the main display). */
static NSRect cocoa_display_frame(CGDirectDisplayID display) {
    CGRect b = CGDisplayBounds(display);
    CGFloat main_h = CGDisplayBounds(CGMainDisplayID()).size.height;
    return NSMakeRect(b.origin.x, main_h - (b.origin.y + b.size.height), b.size.width, b.size.height);
}

static uint32_t mode_refresh_mhz(CGDisplayModeRef mode) {
    double hz = CGDisplayModeGetRefreshRate(mode);
    return hz > 0.0 ? (uint32_t)(hz * 1000.0 + 0.5) : 0u;
}

/* All modes, with the low-resolution duplicates of HiDPI modes; caller CFReleases. */
static CFArrayRef copy_all_modes(CGDirectDisplayID display) {
    NSDictionary *opts = [NSDictionary
        dictionaryWithObject:[NSNumber numberWithBool:YES]
                      forKey:(id)kCGDisplayShowDuplicateLowResolutionModes];
    return CGDisplayCopyAllDisplayModes(display, (CFDictionaryRef)opts);
}

int32_t hgfx_win_get_displays(HgfxWindow *w, HgfxDisplay **out_displays) {
    *out_displays = NULL;
    @autoreleasepool {
        NSArray *screens = [NSScreen screens];
        NSUInteger count = [screens count];
        if (count == 0) return 0;
        HgfxDisplay *d = calloc(count, sizeof(*d));
        if (!d) return HGFX_ERR_OOM;
        CGDirectDisplayID main_id = CGMainDisplayID();
        NSScreen *window_screen = w->window ? [w->window screen] : nil;
        for (NSUInteger i = 0; i < count; ++i) {
            NSScreen *screen = [screens objectAtIndex:i];
            CGDirectDisplayID display = screen_display_id(screen);
            CGRect b = CGDisplayBounds(display);
            CGFloat scale = [screen backingScaleFactor];
            d[i].id = display;
            d[i].x = (int32_t)b.origin.x;
            d[i].y = (int32_t)b.origin.y;
            d[i].logical_w = (uint32_t)(b.size.width + 0.5);
            d[i].logical_h = (uint32_t)(b.size.height + 0.5);
            d[i].pixel_w = (uint32_t)(b.size.width * scale + 0.5);
            d[i].pixel_h = (uint32_t)(b.size.height * scale + 0.5);
            d[i].scale_x120 = (uint32_t)(scale * 120.0 + 0.5);
            CGDisplayModeRef mode = CGDisplayCopyDisplayMode(display);
            d[i].refresh_mhz = mode ? mode_refresh_mhz(mode) : 0u;
            if (mode) CGDisplayModeRelease(mode);
            /* Built-in panels report no mode rate; NSScreen knows their maximum. */
            if (d[i].refresh_mhz == 0u && [screen maximumFramesPerSecond] > 0)
                d[i].refresh_mhz = (uint32_t)[screen maximumFramesPerSecond] * 1000u;
            d[i].primary = display == main_id ? 1u : 0u;
            d[i].current = screen == window_screen ? 1u : 0u;
        }
        *out_displays = d;
        return (int32_t)count;
    }
}

int32_t hgfx_win_get_display_modes(HgfxWindow *w, uint32_t display_id, HgfxDisplayMode **out_modes) {
    (void)w;
    *out_modes = NULL;
    @autoreleasepool {
        if (!find_screen(display_id)) return HGFX_ERR_INVALID_ARG;
        CFArrayRef all = copy_all_modes(display_id);
        if (!all) return HGFX_ERR_INVALID_ARG;
        CFIndex count = CFArrayGetCount(all);
        HgfxDisplayMode *m = count > 0 ? calloc((size_t)count, sizeof(*m)) : NULL;
        if (count > 0 && !m) {
            CFRelease(all);
            return HGFX_ERR_OOM;
        }
        for (CFIndex i = 0; i < count; ++i) {
            CGDisplayModeRef mode = (CGDisplayModeRef)CFArrayGetValueAtIndex(all, i);
            m[i].pixel_w = (uint32_t)CGDisplayModeGetPixelWidth(mode);
            m[i].pixel_h = (uint32_t)CGDisplayModeGetPixelHeight(mode);
            m[i].refresh_mhz = mode_refresh_mhz(mode);
            m[i].native = (CGDisplayModeGetIOFlags(mode) & kDisplayModeNativeFlag) ? 1u : 0u;
        }
        CFRelease(all);
        *out_modes = m;
        return (int32_t)count;
    }
}

void hgfx_win_macos_restore_display(HgfxWindow *w) {
    if (!w || !w->captured) return;
    if (w->saved_mode) {
        CGDisplaySetDisplayMode(w->captured_display, w->saved_mode, NULL);
        CGDisplayModeRelease(w->saved_mode);
        w->saved_mode = NULL;
    }
    CGDisplayRelease(w->captured_display);
    w->captured = 0;
}

static NSWindowStyleMask windowed_style(void) {
    return NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
           NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable;
}

/* Switches captured_display (captured or about to be) to the listed mode matching the triple.
 * Returns HGFX_ERR_INVALID_ARG when no mode matches, before anything changes. */
static int32_t enter_exclusive(HgfxWindow *w, CGDirectDisplayID display,
                               uint32_t width, uint32_t height, uint32_t refresh_mhz) {
    CFArrayRef all = copy_all_modes(display);
    if (!all) return HGFX_ERR_INVALID_ARG;
    CGDisplayModeRef target = NULL;
    for (CFIndex i = 0, n = CFArrayGetCount(all); i < n && !target; ++i) {
        CGDisplayModeRef mode = (CGDisplayModeRef)CFArrayGetValueAtIndex(all, i);
        if (CGDisplayModeGetPixelWidth(mode) == width && CGDisplayModeGetPixelHeight(mode) == height &&
            mode_refresh_mhz(mode) == refresh_mhz) target = mode;
    }
    if (!target) {
        CFRelease(all);
        return HGFX_ERR_INVALID_ARG;
    }
    int same = w->captured && w->captured_display == display;
    if (!same && CGDisplayCapture(display) != kCGErrorSuccess) {
        CFRelease(all);
        return HGFX_ERR_UNSUPPORTED;
    }
    CGDisplayModeRef original = same ? NULL : CGDisplayCopyDisplayMode(display);
    if (CGDisplaySetDisplayMode(display, target, NULL) != kCGErrorSuccess) {
        if (!same) {
            if (original) CGDisplayModeRelease(original);
            CGDisplayRelease(display);
        }
        CFRelease(all);
        return HGFX_ERR_UNSUPPORTED;
    }
    CFRelease(all);
    if (!same) {
        hgfx_win_macos_restore_display(w); /* leave an exclusive placement on another display */
        w->captured = 1;
        w->captured_display = display;
        w->saved_mode = original;
    }
    return HGFX_OK;
}

/* Whether a listed mode of display matches the triple. */
static int has_mode(CGDirectDisplayID display, uint32_t width, uint32_t height,
                    uint32_t refresh_mhz) {
    CFArrayRef all = copy_all_modes(display);
    if (!all) return 0;
    int found = 0;
    for (CFIndex i = 0, n = CFArrayGetCount(all); i < n && !found; ++i) {
        CGDisplayModeRef mode = (CGDisplayModeRef)CFArrayGetValueAtIndex(all, i);
        found = CGDisplayModeGetPixelWidth(mode) == width &&
                CGDisplayModeGetPixelHeight(mode) == height &&
                mode_refresh_mhz(mode) == refresh_mhz;
    }
    CFRelease(all);
    return found;
}

/* In or entering macOS full screen (the green button or the menu), a placement first leaves full
 * screen and applies when the exit finishes (hgfx_del_did_exit_fullscreen). The request is
 * checked now, so its error is returned now. */
int32_t hgfx_win_place(HgfxWindow *w, uint32_t kind, uint32_t display_id,
                       uint32_t width, uint32_t height, uint32_t refresh_mhz) {
    if (!w->window) return HGFX_ERR_UNSUPPORTED;
    if (w->fs_state == FS_NONE) return place_now(w, kind, display_id, width, height, refresh_mhz);
    @autoreleasepool {
        if (!find_screen(display_id)) return HGFX_ERR_INVALID_ARG;
        if (kind == HGFX_PLACE_EXCLUSIVE && !has_mode(display_id, width, height, refresh_mhz))
            return HGFX_ERR_INVALID_ARG;
        w->place_pending = 1;
        w->pend_kind = kind;
        w->pend_display = display_id;
        w->pend_w = width;
        w->pend_h = height;
        w->pend_refresh = refresh_mhz;
        if (w->fs_state == FS_FULL) {
            w->fs_state = FS_EXITING;
            [w->window toggleFullScreen:nil];
        }
    }
    return HGFX_OK;
}

static int32_t place_now(HgfxWindow *w, uint32_t kind, uint32_t display_id,
                         uint32_t width, uint32_t height, uint32_t refresh_mhz) {
    w->restore_frame = 0; /* the placement's frame wins over the one from before full screen */
    @autoreleasepool {
        NSScreen *screen = find_screen(display_id);
        if (!screen) return HGFX_ERR_INVALID_ARG;
        /* Only the windowed placement offers macOS full screen. */
        [w->window setCollectionBehavior:kind == HGFX_PLACE_WINDOWED
            ? NSWindowCollectionBehaviorFullScreenPrimary
            : NSWindowCollectionBehaviorFullScreenNone];
        if (kind == HGFX_PLACE_EXCLUSIVE) {
            int32_t rc = enter_exclusive(w, display_id, width, height, refresh_mhz);
            if (rc != HGFX_OK) return rc;
            [NSApp setPresentationOptions:NSApplicationPresentationDefault];
            [w->window setStyleMask:NSWindowStyleMaskBorderless];
            /* A captured display's shield covers every window below this level. */
            [w->window setLevel:CGShieldingWindowLevel()];
            [w->window setFrame:cocoa_display_frame(display_id) display:YES];
        } else {
            hgfx_win_macos_restore_display(w);
            [w->window setLevel:NSNormalWindowLevel];
            if (kind == HGFX_PLACE_BORDERLESS) {
                [w->window setStyleMask:NSWindowStyleMaskBorderless];
                /* Hide the menu bar and Dock while the app is active; they return when not. */
                [NSApp setPresentationOptions:NSApplicationPresentationAutoHideDock |
                                              NSApplicationPresentationAutoHideMenuBar];
                [w->window setFrame:[screen frame] display:YES];
            } else {
                [NSApp setPresentationOptions:NSApplicationPresentationDefault];
                [w->window setStyleMask:windowed_style()];
                NSRect visible = [screen visibleFrame];
                NSRect content = NSMakeRect(
                    visible.origin.x + (visible.size.width - width) * 0.5,
                    visible.origin.y + (visible.size.height - height) * 0.5, width, height);
                [w->window setFrame:[w->window frameRectForContentRect:content] display:YES];
            }
        }
        [w->window makeKeyAndOrderFront:nil];
        win_sync_backing_size(w);
    }
    return HGFX_OK;
}

int32_t hgfx_win_set_clipboard_text(HgfxWindow *w, const uint8_t *text, uint64_t len) {
    (void)w;
    if (len > NSUIntegerMax) return HGFX_ERR_INVALID_ARG;
    @autoreleasepool {
        NSString *str = [[NSString alloc] initWithBytes:(len ? (const void *)text : "")
                                                 length:(NSUInteger)len
                                               encoding:NSUTF8StringEncoding];
        if (!str) return HGFX_ERR_INVALID_ARG;
        NSPasteboard *pb = [NSPasteboard generalPasteboard];
        [pb clearContents];
        BOOL ok = [pb setString:str forType:NSPasteboardTypeString];
        [str release];
        return ok ? HGFX_OK : HGFX_ERR_UNSUPPORTED;
    }
}

int32_t hgfx_win_get_clipboard_text(HgfxWindow *w, uint8_t **text, uint64_t *len) {
    (void)w;
    *text = NULL;
    *len = 0u;
    @autoreleasepool {
        NSString *str = [[NSPasteboard generalPasteboard] stringForType:NSPasteboardTypeString];
        if (!str) return HGFX_STATUS_NO_TEXT;
        NSData *data = [str dataUsingEncoding:NSUTF8StringEncoding];
        if (!data) return HGFX_STATUS_NO_TEXT;
        NSUInteger n = [data length];
        *text = malloc(n ? n : 1u);
        if (!*text) return HGFX_ERR_OOM;
        if (n) memcpy(*text, [data bytes], n);
        *len = (uint64_t)n;
        return HGFX_OK;
    }
}

/* The lock is a request: the OS lock follows it while the window is key (hgfx_del_focus). */
int32_t hgfx_win_set_cursor_locked(HgfxWindow *w, uint32_t locked) {
    if (!w || !w->window) return HGFX_OK;
    int target = locked ? 1 : 0;
    if (w->cursor_locked == target) return HGFX_OK;
    w->cursor_locked = target;
    @autoreleasepool {
        os_cursor_lock(w, target && [w->window isKeyWindow]);
    }
    cocoa_pointer_boundary(w);
    return HGFX_OK;
}

void hgfx_win_get_info(
    HgfxWindow *w, uint32_t *pixel_w, uint32_t *pixel_h,
    uint32_t *scale_x120, uint32_t *refresh_mhz, int *occluded, int *resized)
{
    if (!w) return;
    if (pixel_w)     *pixel_w     = w->pixel_w;
    if (pixel_h)     *pixel_h     = w->pixel_h;
    if (scale_x120)  *scale_x120  = w->scale_x120;
    if (refresh_mhz) *refresh_mhz = w->refresh_mhz;
    if (occluded)    *occluded    = w->occluded;
    if (resized) {
        *resized = w->resized;
        w->resized = 0;
    }
}

void *hgfx_win_macos_metal_layer(HgfxWindow *w) {
    return w ? (void *)w->layer : NULL;
}

int hgfx_win_macos_is_occluded(HgfxWindow *w) {
    if (!w || !w->window) return 0;
    return (([w->window occlusionState] & NSWindowOcclusionStateVisible) == 0) ? 1 : 0;
}

int hgfx_win_macos_in_live_resize(HgfxWindow *w) {
    return w ? w->in_live_resize : 0;
}

static char g_last_create_error[256];
static uint32_t g_last_create_error_len = 0u;

void hgfx_clear_create_error(void) {
    g_last_create_error[0] = '\0';
    g_last_create_error_len = 0u;
}

void hgfx_set_create_error(const char *msg) {
    if (!msg || !msg[0]) {
        hgfx_clear_create_error();
        return;
    }
    size_t n = strlen(msg);
    if (n >= sizeof(g_last_create_error)) n = sizeof(g_last_create_error) - 1u;
    memcpy(g_last_create_error, msg, n);
    g_last_create_error[n] = '\0';
    g_last_create_error_len = (uint32_t)n;
}

int32_t hgfx_last_create_error(uint8_t *out, uint64_t out_len) {
    if (!out || out_len == 0u || g_last_create_error_len == 0u) return 0;
    uint64_t n = g_last_create_error_len;
    if (n > out_len) n = out_len;
    memcpy(out, g_last_create_error, (size_t)n);
    return (int32_t)n;
}

uint32_t hgfx_is_initial_thread(void) {
#if defined(__APPLE__)
    return pthread_main_np() != 0 ? 1u : 0u;
#else
    return 0u;
#endif
}
