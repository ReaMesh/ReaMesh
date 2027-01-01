#import "about_window.h"
#import <Cocoa/Cocoa.h>

// Native macOS About window. Replaces the standard about panel, which can't
// run an in-app action (the acknowledgements link) or follow the app's own
// language preference.

static NSString *const kSourceURL = @"https://github.com/ReaMesh/ReaMesh";
static const CGFloat kAboutWidth = 360;

static NSString *AS(const char *s) {
    return [NSString stringWithUTF8String:s ?: ""] ?: @"";
}

// Esc closes, like the standard panel.
@interface ReaMeshAboutWindow : NSWindow
@end
@implementation ReaMeshAboutWindow
- (void)cancelOperation:(id)sender { [self performClose:sender]; }
@end

@interface ReaMeshAboutController : NSObject
@property (strong) ReaMeshAboutWindow *window;
@property (assign) AboutInfo info;
@property (copy) NSString *commit;
@end

static ReaMeshAboutController *gAbout = nil;

static NSTextField *aboutLabel(NSString *text, NSFont *font, NSColor *color) {
    NSTextField *f = [NSTextField wrappingLabelWithString:text];
    f.font = font;
    f.textColor = color;
    f.alignment = NSTextAlignmentCenter;
    f.selectable = NO;
    f.preferredMaxLayoutWidth = kAboutWidth - 48;
    return f;
}

@implementation ReaMeshAboutController

- (instancetype)init {
    self = [super init];
    if (!self) return self;
    ReaMeshAboutWindow *win = [[ReaMeshAboutWindow alloc]
        initWithContentRect:NSMakeRect(0, 0, kAboutWidth, 300)
                  styleMask:(NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                             NSWindowStyleMaskFullSizeContentView)
                    backing:NSBackingStoreBuffered
                      defer:NO];
    win.titlebarAppearsTransparent = YES;
    win.titleVisibility = NSWindowTitleHidden;
    win.movableByWindowBackground = YES;
    win.releasedWhenClosed = NO;
    [win standardWindowButton:NSWindowMiniaturizeButton].hidden = YES;
    [win standardWindowButton:NSWindowZoomButton].hidden = YES;
    _window = win;
    return self;
}

// The bundled app's icon as Finder draws it (the system-rendered .icon); a
// bare dev binary has no bundle icon, so it falls back to the shipped PNG.
- (NSImage *)appIcon {
    NSString *bundle = [NSBundle mainBundle].bundlePath;
    if ([bundle hasSuffix:@".app"]) {
        return [[NSWorkspace sharedWorkspace] iconForFile:bundle];
    }
    if (_info.icon_png && _info.icon_png_len) {
        NSData *data = [NSData dataWithBytes:_info.icon_png length:_info.icon_png_len];
        NSImage *img = [[NSImage alloc] initWithData:data];
        if (img) return img;
    }
    return NSApp.applicationIconImage;
}

- (NSString *)buildLine {
    NSMutableArray<NSString *> *parts = [NSMutableArray array];
    [parts addObject:AS(_info.text.build)];
    if (_info.build_time > 0) {
        NSDateFormatter *fmt = [[NSDateFormatter alloc] init];
        fmt.locale = [NSLocale localeWithLocaleIdentifier:AS(_info.locale)];
        fmt.dateStyle = NSDateFormatterMediumStyle;
        fmt.timeStyle = NSDateFormatterShortStyle;
        [parts addObject:[fmt stringFromDate:[NSDate dateWithTimeIntervalSince1970:_info.build_time]]];
    }
    [parts addObject:[NSString stringWithFormat:@"%@ %u", AS(_info.text.protocol), _info.proto]];
    return [parts componentsJoinedByString:@" · "];
}

// The year this version came out, not the one the clock says today.
- (NSString *)copyrightLine {
    if (_info.build_time <= 0) return @"© tiszu · GPL-3.0";
    NSCalendar *calendar = [NSCalendar calendarWithIdentifier:NSCalendarIdentifierGregorian];
    NSDate *built = [NSDate dateWithTimeIntervalSince1970:_info.build_time];
    NSInteger year = [calendar component:NSCalendarUnitYear fromDate:built];
    return [NSString stringWithFormat:@"© %ld tiszu · GPL-3.0", (long)year];
}

- (NSButton *)linkButton:(NSString *)title action:(SEL)action {
    NSButton *b = [NSButton buttonWithTitle:title target:self action:action];
    b.bordered = NO;
    b.attributedTitle = [[NSAttributedString alloc]
        initWithString:title
            attributes:@{
                NSFontAttributeName : [NSFont systemFontOfSize:11],
                NSForegroundColorAttributeName : NSColor.linkColor,
            }];
    return b;
}

- (void)openSource:(id)sender {
    [[NSWorkspace sharedWorkspace] openURL:[NSURL URLWithString:kSourceURL]];
}

- (void)openCommit:(id)sender {
    NSString *url = [NSString stringWithFormat:@"%@/commit/%@", kSourceURL, _commit];
    [[NSWorkspace sharedWorkspace] openURL:[NSURL URLWithString:url]];
}

- (void)openCredits:(id)sender {
    if (_info.show_credits) _info.show_credits(_info.ctx);
}

- (void)rebuild {
    NSFont *small = [NSFont systemFontOfSize:11];
    NSFont *tiny = [NSFont systemFontOfSize:10];

    NSImageView *icon = [NSImageView imageViewWithImage:[self appIcon]];
    icon.imageScaling = NSImageScaleProportionallyUpOrDown;
    [icon.widthAnchor constraintEqualToConstant:96].active = YES;
    [icon.heightAnchor constraintEqualToConstant:96].active = YES;

    NSString *version = [NSString stringWithUTF8String:_info.version ?: ""];
    NSString *commit = [NSString stringWithUTF8String:_info.commit ?: ""];
    NSString *versionLabel = AS(_info.text.version);
    NSString *versionText = commit.length
        ? [NSString stringWithFormat:@"%@ %@ (%@)", versionLabel, version, commit]
        : [NSString stringWithFormat:@"%@ %@", versionLabel, version];

    _commit = commit;

    NSTextField *name = aboutLabel(@"ReaMesh", [NSFont boldSystemFontOfSize:14], NSColor.labelColor);
    NSView *ver;
    if (_info.release && commit.length) {
        // A release build's commit is on GitHub: the hash links to it. A dev
        // build's may exist only locally, so it stays plain text there.
        NSString *pre = [NSString stringWithFormat:@"%@ %@ (", versionLabel, version];
        NSMutableAttributedString *title = [[NSMutableAttributedString alloc]
            initWithString:[NSString stringWithFormat:@"%@%@)", pre, commit]
                attributes:@{
                    NSFontAttributeName : small,
                    NSForegroundColorAttributeName : NSColor.labelColor,
                }];
        [title addAttribute:NSForegroundColorAttributeName
                      value:NSColor.linkColor
                      range:NSMakeRange(pre.length, commit.length)];
        NSButton *link = [NSButton buttonWithTitle:title.string
                                            target:self
                                            action:@selector(openCommit:)];
        link.bordered = NO;
        link.attributedTitle = title;
        ver = link;
    } else {
        NSTextField *plain = aboutLabel(versionText, small, NSColor.labelColor);
        plain.selectable = YES; // so the commit can be copied for a bug report
        ver = plain;
    }
    NSTextField *subtitle = aboutLabel(AS(_info.text.tagline), small, NSColor.labelColor);
    NSTextField *build = aboutLabel([self buildLine], small, NSColor.secondaryLabelColor);

    NSTextField *dot = aboutLabel(@"·", small, NSColor.tertiaryLabelColor);
    NSStackView *links = [NSStackView stackViewWithViews:@[
        [self linkButton:AS(_info.text.source) action:@selector(openSource:)],
        dot,
        [self linkButton:AS(_info.text.credits) action:@selector(openCredits:)],
    ]];
    links.orientation = NSUserInterfaceLayoutOrientationHorizontal;
    links.spacing = 6;

    NSTextField *cockos = aboutLabel(AS(_info.text.notice), tiny, NSColor.tertiaryLabelColor);
    NSTextField *copyright = aboutLabel([self copyrightLine], tiny, NSColor.secondaryLabelColor);

    NSStackView *stack = [NSStackView stackViewWithViews:@[
        icon, name, ver, subtitle, build, links, cockos, copyright,
    ]];
    stack.orientation = NSUserInterfaceLayoutOrientationVertical;
    stack.alignment = NSLayoutAttributeCenterX;
    stack.spacing = 4;
    [stack setCustomSpacing:10 afterView:icon];
    [stack setCustomSpacing:14 afterView:ver];
    [stack setCustomSpacing:6 afterView:build];
    [stack setCustomSpacing:18 afterView:links];
    [stack setCustomSpacing:10 afterView:cockos];
    stack.edgeInsets = NSEdgeInsetsMake(36, 24, 22, 24);
    stack.translatesAutoresizingMaskIntoConstraints = NO;

    NSView *content = [[NSView alloc] init];
    [content addSubview:stack];
    [NSLayoutConstraint activateConstraints:@[
        [stack.topAnchor constraintEqualToAnchor:content.topAnchor],
        [stack.bottomAnchor constraintEqualToAnchor:content.bottomAnchor],
        [stack.leadingAnchor constraintEqualToAnchor:content.leadingAnchor],
        [stack.trailingAnchor constraintEqualToAnchor:content.trailingAnchor],
        [content.widthAnchor constraintEqualToConstant:kAboutWidth],
    ]];

    _window.title = AS(_info.text.title);
    _window.contentView = content;
    [content layoutSubtreeIfNeeded];
    [_window setContentSize:content.fittingSize];
}

@end

void reamesh_about_open(AboutInfo info) {
    BOOL fresh = gAbout == nil;
    if (fresh) gAbout = [[ReaMeshAboutController alloc] init];
    gAbout.info = info;
    // Copy the borrowed strings now; the Rust side frees them after this call.
    // (The icon bytes are static, the strings are only read inside rebuild.)
    [gAbout rebuild];
    AboutInfo kept = gAbout.info;
    kept.version = NULL;
    kept.commit = NULL;
    kept.locale = NULL;
    kept.text = (AboutText){0};
    gAbout.info = kept;
    if (fresh || !gAbout.window.visible) [gAbout.window center];
    [NSApp activateIgnoringOtherApps:YES];
    [gAbout.window makeKeyAndOrderFront:nil];
}
