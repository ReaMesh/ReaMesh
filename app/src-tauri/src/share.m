// The system share menu (AirDrop, Messages, Mail, …) for the invite link.
// Anchored to the button that opened it.

#import <Cocoa/Cocoa.h>

// Held while the menu is up: the picker must outlive the call that shows it.
static NSSharingServicePicker *gPicker;

// `text`: the link; shared as a URL, since AirDrop and Messages don't take
// plain text. `title`: the menu's header line, shown beside the app icon
// instead of the generic link preview (macOS 13 and later).
// `x`, `y`, `w`, `h`: the button's rect in the window's content, in points with
// a top-left origin (what the webview measures). Main thread only.
void reamesh_share_text(void *ns_window, const char *text, const char *title, double x, double y,
                        double w, double h) {
    if (!ns_window || !text) return;
    NSWindow *window = (__bridge NSWindow *)ns_window;
    NSView *view = window.contentView;
    NSString *s = [NSString stringWithUTF8String:text];
    if (!view || s.length == 0) return;
    id item = s;
    NSURL *url = [NSURL URLWithString:s];
    if (url.scheme.length > 0) item = url;
    NSString *head = title ? [NSString stringWithUTF8String:title] : nil;
    if (@available(macOS 13.0, *)) {
        if (head.length > 0) {
            item = [[NSPreviewRepresentingActivityItem alloc] initWithItem:item
                                                                     title:head
                                                                     image:nil
                                                                      icon:NSApp.applicationIconImage];
        }
    }
    CGFloat top = view.isFlipped ? y : NSHeight(view.bounds) - y - h;
    NSRect anchor = NSMakeRect(x, top, MAX(w, 1), MAX(h, 1));
    gPicker = [[NSSharingServicePicker alloc] initWithItems:@[ item ]];
    [gPicker showRelativeToRect:anchor ofView:view preferredEdge:NSRectEdgeMinY];
}
