// The VST3 editor in a host's window (macOS): attaching, sizing, removal and reuse, and Cocoa mouse events sent to
// the panel the way AppKit delivers them, for tests/vst3_test.cpp.
#import <Cocoa/Cocoa.h>
#include <pluginterfaces/gui/iplugview.h>
#include <cstdio>

using namespace Steinberg;

#define STEP(condition) \
    do { if (ok && !(condition)) { std::fprintf (stderr, "FAIL vst3_view_macos.mm:%d: %s\n", __LINE__, #condition); ok = false; } } while (false)

namespace
{
NSWindow* window (int w, int h)
{
    [NSApplication sharedApplication];
    [NSApp setActivationPolicy:NSApplicationActivationPolicyProhibited];
    return [[NSWindow alloc] initWithContentRect:NSMakeRect (0, 0, w, h) styleMask:NSWindowStyleMaskBorderless
                                         backing:NSBackingStoreBuffered defer:NO];
}

NSWindow* panelWindow = nil;
NSView* panelView = nil;
int panelHeight = 0;
}

bool testVst3View (IPlugView* view)
{
    @autoreleasepool
    {
        bool ok = true;
        STEP (view->isPlatformTypeSupported (kPlatformTypeNSView) == kResultTrue);
        ViewRect size;
        STEP (view->getSize (&size) == kResultOk && size.getWidth() == 1352 && size.getHeight() == 708);
        NSWindow* first = window (size.getWidth(), size.getHeight());
        NSView* parent = first.contentView;
        STEP (view->attached ((__bridge void*) parent, kPlatformTypeNSView) == kResultOk);
        NSView* child = parent.subviews.lastObject;
        STEP (child && NSEqualSizes (child.frame.size, NSMakeSize (1352, 708)));
        STEP (view->canResize() == kResultTrue);

        ViewRect smaller (0, 0, 960, 540);
        STEP (view->checkSizeConstraint (&smaller) == kResultTrue && smaller.getWidth() == 960 && smaller.getHeight() == 540);
        STEP (view->onSize (&smaller) == kResultOk && NSEqualSizes (child.frame.size, NSMakeSize (960, 540)));
        ViewRect tiny (0, 0, 200, 100);
        view->checkSizeConstraint (&tiny);
        STEP (tiny.getWidth() >= 960 && tiny.getHeight() >= 540);

        // Removed: the panel leaves the host's window. Attached again elsewhere: a new panel at the last size.
        STEP (view->removed() == kResultOk && parent.subviews.count == 0);
        NSWindow* second = window (960, 540);
        STEP (view->getSize (&size) == kResultOk && size.getWidth() == 960 && size.getHeight() == 540);
        STEP (view->attached ((__bridge void*) second.contentView, kPlatformTypeNSView) == kResultOk);
        STEP (second.contentView.subviews.count == 1
              && NSEqualSizes (second.contentView.subviews.lastObject.frame.size, NSMakeSize (960, 540))
              && !second.contentView.subviews.lastObject.hidden);
        STEP (view->removed() == kResultOk && second.contentView.subviews.count == 0);
        [second release];
        [first release];
        return ok;
    }
}

// A host that attaches a fresh editor without asking its size first: the panel opens at its own size.
bool testVst3AttachUnsized (IPlugView* view)
{
    @autoreleasepool
    {
        bool ok = true;
        NSWindow* w = window (1352, 708);
        STEP (view->attached ((__bridge void*) w.contentView, kPlatformTypeNSView) == kResultOk);
        NSView* child = w.contentView.subviews.lastObject;
        STEP (child && NSEqualSizes (child.frame.size, NSMakeSize (1352, 708)));
        ViewRect size;
        STEP (view->getSize (&size) == kResultOk && size.getWidth() == 1352 && size.getHeight() == 708);
        STEP (view->removed() == kResultOk);
        [w release];
        return ok;
    }
}

bool panelOpen (IPlugView* view, int w, int h)
{
    panelWindow = window (w, h);
    panelHeight = h;
    ViewRect size;
    if (view->getSize (&size) != kResultOk) return false;
    if (view->attached ((__bridge void*) panelWindow.contentView, kPlatformTypeNSView) != kResultOk) return false;
    ViewRect wanted (0, 0, w, h);
    view->onSize (&wanted);
    panelView = panelWindow.contentView.subviews.lastObject;
    return panelView != nil && NSEqualSizes (panelView.frame.size, NSMakeSize (w, h));
}

void panelClose (IPlugView* view)
{
    view->removed();
    panelView = nil;
    [panelWindow release];
    panelWindow = nil;
}

// kind: 0 press, 1 drag, 2 release; x and y in the panel's points from its top left.
void panelMouse (int kind, float x, float y, int clicks)
{
    const NSEventType type = kind == 0 ? NSEventTypeLeftMouseDown : kind == 1 ? NSEventTypeLeftMouseDragged : NSEventTypeLeftMouseUp;
    NSEvent* e = [NSEvent mouseEventWithType:type location:NSMakePoint (x, panelHeight - y) modifierFlags:0 timestamp:0
                                windowNumber:panelWindow.windowNumber context:nil eventNumber:0 clickCount:clicks pressure:1.0];
    if (kind == 0) [panelView mouseDown:e];
    else if (kind == 1) [panelView mouseDragged:e];
    else [panelView mouseUp:e];
}

// Supply the contact identity and view coordinates normally produced by the digitizer.
@interface SlinkTestContact : NSObject
@property(nonatomic, assign) NSInteger finger;
@property(nonatomic, assign) NSPoint point;
@end
@implementation SlinkTestContact
- (NSTouchType)type { return NSTouchTypeDirect; }
- (id)identity { return @(self.finger); }
- (NSPoint)locationInView:(NSView*)view { return self.point; }
@end

@interface SlinkTestTouchEvent : NSObject
@property(nonatomic, assign) SlinkTestContact* contact;
@end
@implementation SlinkTestTouchEvent
- (NSSet*)touchesMatchingPhase:(NSTouchPhase)phase inView:(NSView*)view
{
    return [NSSet setWithObject:self.contact];
}
@end

bool panelTouch(int phase, int finger, float x, float y)
{
    NSGestureRecognizer* touch = panelView.gestureRecognizers.firstObject;
    if (!(touch.allowedTouchTypes & NSTouchTypeMaskDirect)) return false;
    SlinkTestContact* contact = [[[SlinkTestContact alloc] init] autorelease];
    contact.finger = finger;
    contact.point = NSMakePoint(x,y);
    SlinkTestTouchEvent* sample = [[[SlinkTestTouchEvent alloc] init] autorelease];
    sample.contact = contact;
    NSEvent* event = (NSEvent*)sample;
    switch (phase)
    {
        case 0: [touch touchesBeganWithEvent:event]; break;
        case 1: [touch touchesMovedWithEvent:event]; break;
        case 2: [touch touchesEndedWithEvent:event]; break;
        case 3: [touch touchesCancelledWithEvent:event]; break;
    }
    // Deliver the recognizer action as AppKit does after one batch of native input.
    return [NSApp sendAction:touch.action to:touch.target from:touch];
}
