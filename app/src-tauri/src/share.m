// The system share menu (AirDrop, Messages, Mail, …) for a piece of text, used
// for the invite link. Anchored to the button that opened it.

#import <Cocoa/Cocoa.h>

// Held while the menu is up: the picker must outlive the call that shows it.
static NSSharingServicePicker *gPicker;

// `x`, `y`, `w`, `h`: the button's rect in the window's content, in points with
// a top-left origin (what the webview measures). Main thread only.
void reamesh_share_text(void *ns_window, const char *text, double x, double y, double w, double h) {
    if (!ns_window || !text) return;
    NSWindow *window = (__bridge NSWindow *)ns_window;
    NSView *view = window.contentView;
    NSString *s = [NSString stringWithUTF8String:text];
    if (!view || s.length == 0) return;
    CGFloat top = view.isFlipped ? y : NSHeight(view.bounds) - y - h;
    NSRect anchor = NSMakeRect(x, top, MAX(w, 1), MAX(h, 1));
    gPicker = [[NSSharingServicePicker alloc] initWithItems:@[ s ]];
    [gPicker showRelativeToRect:anchor ofView:view preferredEdge:NSRectEdgeMinY];
}
