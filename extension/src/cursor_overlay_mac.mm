// macOS cursor layer: Core Animation layers in a click-through view on top of
// REAPER's track view (see cursor_overlay.h). Draws other people's cursors and
// an outline around every item someone else is editing. The notes lie below, in
// a view of their own, with the text field of the one being written between the
// two.
//
// Motion is split in two so the cursor stays glued to the arrange and still
// glides:
//  - the layer's model position is always the exact pixel of the peer's
//    semantic spot under the current zoom/scroll. It is rewritten (without
//    animation) in the same run-loop pass in which REAPER changes its view,
//    right before Core Animation commits, so it lands in the frame REAPER
//    repaints;
//  - each network update adds an additive spring animation from the previous
//    target to the new one. Those offsets run in the render server, so they
//    keep moving at display rate even while REAPER's main thread is busy, and
//    they ride on top of whatever the model position does.


#import <Cocoa/Cocoa.h>
#import <QuartzCore/QuartzCore.h>
#import <objc/message.h>
#import <objc/runtime.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "cursor_glyphs.h"
#include "cursor_overlay.h"
#include "cursor_preview.h"
#include "note_stage.h"
#include "ping_lines.h"

namespace {

// ---------- every visual parameter, in one table ----------

struct Style {
  // Pointer: a soft arrowhead in the peer's colour with a thin light edge,
  // symmetric about its diagonal, with a curved notch at the back.
  double pointerSize;    // extent of the arrowhead along each axis, pt
  double pointerNotch;   // where the notch sits on the diagonal, 0..1 of the size
  double tipRadius, wingRadius, notchRadius;  // corner rounding, pt
  double outline;        // white edge, pt
  double morph;          // s from one glyph to the next (cursor_glyphs.h)
  double shadowOpacity;
  double shadowRadius;
  double shadowOffsetY;  // pt, downwards
  // Name tag: a pill below-right of the tip, on a softer spring of its own so
  // it trails the pointer a little.
  double tagFont;        // pt
  double tagHeight;
  double tagPadX;
  double tagDX, tagDY;   // tag origin relative to the tip
  double tagIdleAfter;   // s without movement before the tag fades
  double tagFadeOut, tagFadeIn;
  double tagStiffness;
  // Motion. A critically damped spring (mass 1) toward each new target.
  double springStiffness;
  // Prediction: the cursor is drawn ahead along its recent velocity, by this
  // much time, at most this far; the push is taken back once updates stop.
  double predictLead, predictMax, predictStopAfter;
  // A move further than this fades across instead of flying over the arrange.
  double jumpCrossfade, crossfade;
  double fadeIn, fadeOut;
  double appearScale;    // a cursor grows from this as it appears, shrinks to it as it goes
  double pressedScale, pressDuration;  // while the button is held
  double idleDimAfter, idleOpacity, idleFade;  // a cursor resting this long dims
  double staleAfter;     // s without any update before a cursor fades out
  double forgetAfter;    // s before a silent peer's layers are dropped
  // Click ripple.
  double rippleRadius, rippleLine, rippleScaleFrom, rippleScaleTo, rippleOpacity, rippleDuration;
  // Edge indicator for peers outside the visible arrange: a pill with their
  // name and a small arrow pointing where they are.
  double edgeInset, edgeHeight, edgeFont, edgePadX, edgeArrow, edgeOpacity;
  // Someone dragging items: a dashed outline in their colour where the items
  // would land; the originals are marked like a lock.
  double dragLine, dragDash, dragGap, dragFill;
  // Someone dragging an item edge or fade handle: the new extent outlined
  // like a drag, the part that goes dimmed like a lock, a fade as a wedge in
  // their colour with its line. Kept up this long after they let go, until
  // their edit reaches the item.
  double fadeLine, fadeFill;
  // Someone recording: a box in their colour on each track, with a red dot.
  double takeFill, takeDot, takeDotInset;
  // Following someone: a frame round the arrange.
  double followLine, followOpacity, followTagInset;
  // Item someone else is editing: dimmed ("not yours right now") with a thin
  // outline in their colour; their name shows while the local pointer is over
  // it. A mark stays up a little after the lock lapses, so the pauses
  // between someone's edits don't make it flicker.
  double markLine, markRadius, markDim, markLinger, markFadeIn, markFadeOut;
  double markTagFont, markTagHeight, markTagPadX, markTagGap;
  // Placeholder whose media is still downloading: a dark veil, no outline.
  double loadingVeil;
  // A note (sizes in note_slips.h): paper in its author's colour, this far
  // towards white, with dark ink on it, name and circle in a lighter one.
  double notePaper, noteRadius;
  double noteFoot, noteNumber, noteCircleLine, noteCheckLine;
  double noteShadowOpacity, noteShadowRadius, noteShadowOffsetY;
  double notePending, noteTicked;  // opacity of the words while unconfirmed; of a ticked one's text
  // On the pointer it lifts off, and the item below lights up.
  double noteHeld, noteHeldShadowRadius, noteHeldShadowOffsetY;
  double noteDropLine, noteDropFill;
};

constexpr Style kStyle = {
    .pointerSize = 20,
    .pointerNotch = 0.8,
    .tipRadius = 1.6,
    .wingRadius = 1.8,
    .notchRadius = 2.4,
    .outline = 1.75,
    .morph = 0.26,
    .shadowOpacity = 0.22,
    .shadowRadius = 2.5,
    .shadowOffsetY = 1,
    .tagFont = 11,
    .tagHeight = 18,
    .tagPadX = 7,
    .tagDX = 12,
    .tagDY = 14,
    .tagIdleAfter = 2.0,
    .tagFadeOut = 0.6,
    .tagFadeIn = 0.15,
    .tagStiffness = 260,
    .springStiffness = 800,
    .predictLead = 0.045,
    .predictMax = 28,
    .predictStopAfter = 0.075,
    .jumpCrossfade = 360,
    .crossfade = 0.22,
    .fadeIn = 0.18,
    .fadeOut = 0.35,
    .appearScale = 0.9,
    .pressedScale = 0.86,
    .pressDuration = 0.12,
    .idleDimAfter = 10,
    .idleOpacity = 0.5,
    .idleFade = 0.8,
    .staleAfter = 8,
    .forgetAfter = 60,
    .rippleRadius = 9,
    .rippleLine = 1.5,
    .rippleScaleFrom = 0.3,
    .rippleScaleTo = 1.8,
    .rippleOpacity = 0.7,
    .rippleDuration = 0.5,
    .edgeInset = 6,
    .edgeHeight = 18,
    .edgeFont = 11,
    .edgePadX = 7,
    .edgeArrow = 7,
    .edgeOpacity = 0.92,
    .dragLine = 1.5,
    .dragDash = 5,
    .dragGap = 4,
    .dragFill = 0.16,
    .fadeLine = 1.5,
    .fadeFill = 0.28,
    .takeFill = 0.3,
    .takeDot = 7,
    .takeDotInset = 5,
    .followLine = 2,
    .followOpacity = 0.9,
    .followTagInset = 8,
    .markLine = 1.5,
    .markRadius = 3,
    .markDim = 0.3,
    .markLinger = 0.6,
    .markFadeIn = 0.15,
    .markFadeOut = 0.3,
    .markTagFont = 10,
    .markTagHeight = 16,
    .markTagPadX = 6,
    .markTagGap = 3,
    .loadingVeil = 0.4,
    .notePaper = 0.58,
    .noteRadius = 5,
    .noteFoot = 0.62,
    .noteNumber = 0.16,
    .noteCircleLine = 1.5,
    .noteCheckLine = 1.6,
    .noteShadowOpacity = 0.38,
    .noteShadowRadius = 2.5,
    .noteShadowOffsetY = 2,
    .notePending = 0.7,
    .noteTicked = 0.5,
    .noteHeld = 0.92,
    .noteHeldShadowRadius = 7,
    .noteHeldShadowOffsetY = 6,
    .noteDropLine = 2,
    .noteDropFill = 0.18,
};

// ---------- state ----------

enum class Side { Left, Right, Top, Bottom };

struct Peer {
  std::string id, name, color;
  double t = 0, fy = 0;
  std::string guid;
  bool in = false, down = false;
  double lastMsg = 0, lastMove = 0;
  bool pendingSpring = false, pendingClick = false;
  // Velocity from the last updates (project seconds and track fractions per
  // second), for prediction.
  double vt = 0, vfy = 0;
  bool predict = false;
  // Their item drag, and its layers per item: the original marked, the
  // landing spot outlined.
  cursor_overlay::Drag drag;
  struct DragItem {
    CALayer* origin = nil;
    CAShapeLayer* ghost = nil;
    CGRect ghostRect = CGRectZero;
    bool shown = false;
  };
  std::map<std::string, DragItem> dragItems;
  // Their item handle and razor gestures (cursor_preview.h), one layer per
  // shape key.
  cursor_preview::Gestures gest;
  std::map<std::string, CALayer*> prims;

  CALayer* root = nil;  // positioned at the pointer tip
  // The pointer: a container (scaled about the hotspot while the button is
  // held, dimmed when idle) with an edge and a fill layer per glyph part.
  CALayer* glyph = nil;
  struct PartLayers {
    CAShapeLayer* edge = nil;
    CAShapeLayer* fill = nil;
  };
  std::map<int, PartLayers> parts;  // by morph slot id
  cursor_glyphs::Morph morph;
  CGPoint tagOff = CGPointMake(kStyle.tagDX, kStyle.tagDY);
  bool followed = false;
  CALayer* tag = nil;   // a sibling of root, so it can trail it
  CATextLayer* tagText = nil;
  CALayer* edge = nil;
  CATextLayer* edgeText = nil;
  CAShapeLayer* edgeArrow = nil;
  std::string tagLabel, edgeLabel;

  bool cursorShown = false, tagShown = false, edgeShown = false;
  bool idle = false, pressed = false;
  bool fresh = false;  // heard from within staleAfter (tick notices the change)
  CGPoint cursorModel = CGPointZero, tagModel = CGPointZero, edgeModel = CGPointZero;
  Side edgeSide = Side::Left;
};

// One marked item.
struct MarkState {
  cursor_overlay::Mark m;
  CALayer* box = nil;
  double lastWanted = 0;  // when setMarks last asked for it
  bool shown = false;
  CGRect rect = CGRectZero;  // in the view, unclipped; valid while shown
};

struct Geo {
  bool ok = false;
  double t0 = 0, spp = 0, W = 0, H = 0;
};

struct Place {
  enum Kind { Hidden, Cursor, Edge } kind = Hidden;
  CGPoint p = CGPointZero;
  Side side = Side::Left;
  double angle = 0;     // Edge: direction from the pill to the real spot
};

cursor_overlay::Host g_host{};
bool g_attached = false;
bool g_attachFailedLogged = false;
NSView* g_tv = nil;
NSView* g_view = nil;
CALayer* g_root = nil;
CGFloat g_scale = 2;
std::map<std::string, Peer> g_peers;
bool g_showCursors = true;
// The system setting "Reduce motion": no springs, no scaling, cursors fade
// instead of travelling.
bool g_reduceMotion = false;
double g_reduceMotionChecked = 0;
// Item marks live in their own layer below the cursors.
CALayer* g_markRoot = nil;
std::map<std::string, MarkState> g_marks;
bool g_marksDirty = false;
// REAPER reports an item's rows as of its last draw, which can trail a zoom
// or scroll by a pass: after any change, marks are laid out on every pass
// until this time.
double g_marksSettleUntil = 0;
double g_markKey[5] = {};
unsigned long long g_markStamp = 0;
// The name of whoever edits the item under the local pointer.
CALayer* g_hoverTag = nil;
CATextLayer* g_hoverText = nil;
std::string g_hoverItem, g_hoverLabel;
bool g_hoverShown = false;
bool g_localIn = false;
NSPoint g_localPoint = NSZeroPoint;
// The follow frame.
CALayer* g_followFrame = nil;
CALayer* g_followTag = nil;
CATextLayer* g_followText = nil;
std::string g_followKey;
std::string g_followId;  // whose cursor stands out
CFRunLoopObserverRef g_observer = nullptr;
id g_mouseMonitor = nil;
bool g_clickPending = false;
NSPoint g_clickPoint = NSZeroPoint;
// The notes; everything below stays nil and empty as long as there is none.
cursor_overlay::NoteStage g_notes;
NSView* g_noteView = nil;  // below g_view
CALayer* g_noteRoot = nil;
bool g_notesMoved = false;            // their items may be somewhere else now
double g_notesLaidAt = 0;             // when they were last laid out; 0: at once
std::set<std::string> g_noteSprings;  // items whose outline has just sprung on
note_slips::Owner g_noteMouse = note_slips::Owner::Reaper;  // who got its last event
double g_noteTop = 0;                 // what the notes at the ruler take of the top edge
// The pings, and what is drawn of each. The view is made with the first one.
struct PingVisual {
  CALayer *line = nil, *core = nil;  // the line on its dark edge
  CALayer* tag = nil;
  CATextLayer* text = nil;
  double tagW = 0;
  std::string look;  // what the tag shows
  bool tagShown = false;
};
ping_lines::Lines g_pings;
std::map<int, PingVisual> g_pingLayers;  // by line id
NSView* g_pingView = nil;     // the lines, below the notes
CALayer* g_pingTagRoot = nil;  // the name tags, above the follow frame

double now() { return CACurrentMediaTime(); }

void logf(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
void logf(const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  fprintf(stderr, "[reamesh-cursor] ");
  vfprintf(stderr, fmt, ap);
  fprintf(stderr, "\n");
  va_end(ap);
}

// ---------- drawing helpers ----------

NSColor* parseColor(const std::string& hex) {
  unsigned v = 0x4c8bf5;
  if (hex.size() == 7 && hex[0] == '#') v = (unsigned)strtoul(hex.c_str() + 1, nullptr, 16);
  return [NSColor colorWithSRGBRed:((v >> 16) & 255) / 255.0
                             green:((v >> 8) & 255) / 255.0
                              blue:(v & 255) / 255.0
                             alpha:1];
}

NSColor* inkOn(const std::string& hex) {
  NSColor* c = parseColor(hex);
  return cursor_overlay::isLight(c.redComponent, c.greenComponent, c.blueComponent)
             ? [NSColor colorWithSRGBRed:0.1 green:0.1 blue:0.1 alpha:1]
             : [NSColor whiteColor];
}

// A small rounded triangle pointing along +x, centred on (0,0).
CGPathRef edgeArrowPath() {
  static CGPathRef path = nullptr;
  if (!path) {
    const double a = kStyle.edgeArrow / 2;
    CGMutablePathRef p = CGPathCreateMutable();
    CGPathMoveToPoint(p, nullptr, -a * 0.8, -a);
    CGPathAddLineToPoint(p, nullptr, a, 0);
    CGPathAddLineToPoint(p, nullptr, -a * 0.8, a);
    CGPathCloseSubpath(p);
    path = p;
  }
  return path;
}

NSFont* tagFont(double size) {
  return [NSFont systemFontOfSize:size weight:NSFontWeightSemibold];
}

// Sets a pill (background layer + text layer) to `label`, leaving `lead` pt
// free before the text; returns its width.
double setPill(CALayer* pill, CATextLayer* text, const std::string& label, const std::string& color,
               double fontSize, double height, double padX, double lead = 0) {
  NSFont* f = tagFont(fontSize);
  NSString* s = [NSString stringWithUTF8String:label.c_str()] ?: @"";
  NSAttributedString* as = [[NSAttributedString alloc]
      initWithString:s
          attributes:@{NSFontAttributeName : f, NSForegroundColorAttributeName : inkOn(color)}];
  const double tw = std::ceil(as.size.width);
  const double lh = std::ceil(f.ascender - f.descender);
  const double w = tw + 2 * padX + lead;
  [CATransaction begin];
  [CATransaction setDisableActions:YES];
  pill.bounds = CGRectMake(0, 0, w, height);
  pill.cornerRadius = height / 2;
  pill.backgroundColor = parseColor(color).CGColor;
  text.string = as;
  // Centre the capitals, not the line box: the baseline sits half a cap
  // height below the pill's middle.
  const double top = (height + f.capHeight) / 2 - f.ascender;
  text.frame = CGRectMake(padX + lead, std::round(top * g_scale) / g_scale, tw, lh);
  [CATransaction commit];
  return w;
}

void setPos(CALayer* l, CGPoint p) {
  [CATransaction begin];
  [CATransaction setDisableActions:YES];
  l.position = p;
  [CATransaction commit];
}

// Additive spring from `from` to `to`: the model jumps, the offset decays in
// the render server.
void springTo(CALayer* l, CGPoint from, CGPoint to, double stiffness) {
  CASpringAnimation* a = [CASpringAnimation animationWithKeyPath:@"position"];
  a.additive = YES;
  a.mass = 1;
  a.stiffness = stiffness;
  a.damping = 2 * std::sqrt(stiffness);
  a.fromValue = [NSValue valueWithPoint:NSMakePoint(from.x - to.x, from.y - to.y)];
  a.toValue = [NSValue valueWithPoint:NSZeroPoint];
  a.duration = a.settlingDuration;
  if (@available(macOS 12.0, *)) a.preferredFrameRateRange = CAFrameRateRangeMake(60, 120, 120);
  [CATransaction begin];
  [CATransaction setDisableActions:YES];
  l.position = to;
  [l addAnimation:a forKey:nil];
  [CATransaction commit];
}

// Drops the position springs (fades and scaling stay).
void snapTo(CALayer* l, CGPoint p) {
  [CATransaction begin];
  [CATransaction setDisableActions:YES];
  for (NSString* k in l.animationKeys ?: @[])
    if (![k isEqualToString:@"fade"] && ![k isEqualToString:@"pop"]) [l removeAnimationForKey:k];
  l.position = p;
  [CATransaction commit];
}

void fade(CALayer* l, float to, double dur, NSNumber* from = nil) {
  CALayer* pres = l.presentationLayer;
  CABasicAnimation* a = [CABasicAnimation animationWithKeyPath:@"opacity"];
  a.fromValue = from ?: @(pres ? pres.opacity : l.opacity);
  a.toValue = @(to);
  a.duration = dur;
  a.timingFunction = [CAMediaTimingFunction functionWithName:kCAMediaTimingFunctionEaseOut];
  [CATransaction begin];
  [CATransaction setDisableActions:YES];
  l.opacity = to;
  [l addAnimation:a forKey:@"fade"];
  [CATransaction commit];
}

// Animates a uniform scale (about the layer's anchor), under `key`.
void scaleTo(CALayer* l, double to, double dur, NSString* key, NSNumber* from = nil) {
  CALayer* pres = l.presentationLayer;
  CABasicAnimation* a = [CABasicAnimation animationWithKeyPath:@"transform.scale"];
  a.fromValue = from ?: [(pres ?: l) valueForKeyPath:@"transform.scale"];
  a.toValue = @(to);
  a.duration = dur;
  a.timingFunction = [CAMediaTimingFunction functionWithName:kCAMediaTimingFunctionEaseOut];
  [CATransaction begin];
  [CATransaction setDisableActions:YES];
  l.transform = CATransform3DMakeScale(to, to, 1);
  [l addAnimation:a forKey:key];
  [CATransaction commit];
}

// Appear: fade in while growing from appearScale. `fromZero` starts the fade
// at nothing even if the layer was visible a moment ago (a crossfade).
void popIn(CALayer* l, float opacity, bool fromZero = false) {
  fade(l, opacity, kStyle.fadeIn, fromZero ? @0 : nil);
  if (g_reduceMotion) return;
  scaleTo(l, 1, kStyle.fadeIn * 1.6, @"pop", fromZero ? @(kStyle.appearScale) : nil);
}

void popOut(CALayer* l) {
  fade(l, 0, kStyle.fadeOut);
  if (g_reduceMotion) return;
  scaleTo(l, kStyle.appearScale, kStyle.fadeOut, @"pop");
}

void ripple(Peer& p) {
  CAShapeLayer* r = [CAShapeLayer layer];
  const double rr = kStyle.rippleRadius;
  CGPathRef circle = CGPathCreateWithEllipseInRect(CGRectMake(-rr, -rr, 2 * rr, 2 * rr), nullptr);
  r.path = circle;
  CGPathRelease(circle);
  r.fillColor = nil;
  r.strokeColor = parseColor(p.color).CGColor;
  r.lineWidth = kStyle.rippleLine;
  r.contentsScale = g_scale;
  r.opacity = 0;

  CABasicAnimation* sc = [CABasicAnimation animationWithKeyPath:@"transform.scale"];
  sc.fromValue = @(g_reduceMotion ? 1.0 : kStyle.rippleScaleFrom);
  sc.toValue = @(g_reduceMotion ? 1.0 : kStyle.rippleScaleTo);
  CABasicAnimation* op = [CABasicAnimation animationWithKeyPath:@"opacity"];
  op.fromValue = @(kStyle.rippleOpacity);
  op.toValue = @0;
  CAAnimationGroup* g = [CAAnimationGroup animation];
  g.animations = @[ sc, op ];
  g.duration = kStyle.rippleDuration;
  g.timingFunction = [CAMediaTimingFunction functionWithName:kCAMediaTimingFunctionEaseOut];
  if (@available(macOS 12.0, *)) g.preferredFrameRateRange = CAFrameRateRangeMake(60, 120, 120);

  [CATransaction begin];
  [CATransaction setDisableActions:YES];
  [CATransaction setCompletionBlock:^{
    [r removeFromSuperlayer];
  }];
  [p.root insertSublayer:r atIndex:0];
  [r addAnimation:g forKey:@"ripple"];
  [CATransaction commit];
}

void applyShadow(CALayer* l, CGPathRef path) {
  l.shadowColor = [NSColor blackColor].CGColor;
  l.shadowOpacity = kStyle.shadowOpacity;
  l.shadowRadius = kStyle.shadowRadius;
  l.shadowOffset = CGSizeMake(0, kStyle.shadowOffsetY);
  if (path) l.shadowPath = path;
}

// ---------- the pointer glyph ----------
//
// Each glyph part (cursor_glyphs.h) is two shape layers: its white edge and
// its fill, the edges of one glyph layer below that layer's fills. A change
// of glyph animates every part's path, colours, edge and opacity from where
// it is now, on the same timing curve the shared morph uses, so Core
// Animation plays it at display rate even while REAPER's main thread is busy.

CGPathRef partPath(const float* pts) {
  CGMutablePathRef p = CGPathCreateMutable();
  CGPathMoveToPoint(p, nullptr, pts[0], pts[1]);
  for (int i = 1; i < cursor_glyphs::kPoints; ++i) CGPathAddLineToPoint(p, nullptr, pts[2 * i], pts[2 * i + 1]);
  CGPathCloseSubpath(p);
  return p;
}

NSColor* fillOf(const std::string& hex, const cursor_glyphs::Look& l) {
  NSColor* c = parseColor(hex);
  const auto towardsWhite = [&](CGFloat v) { return v + (1 - v) * l.white; };
  return [NSColor colorWithSRGBRed:towardsWhite(c.redComponent)
                             green:towardsWhite(c.greenComponent)
                              blue:towardsWhite(c.blueComponent)
                             alpha:l.fillAlpha];
}

NSColor* edgeFillOf(const cursor_glyphs::Look& l) { return [NSColor colorWithSRGBRed:1 green:1 blue:1 alpha:l.edgeFill]; }

CALayer* makeGlyphRoot() {
  CALayer* g = [CALayer layer];
  g.anchorPoint = CGPointZero;
  g.bounds = CGRectZero;
  applyShadow(g, nullptr);
  return g;
}

Peer::PartLayers makePart(CALayer* into) {
  Peer::PartLayers l;
  l.edge = [CAShapeLayer layer];
  l.edge.strokeColor = [NSColor whiteColor].CGColor;
  l.edge.lineJoin = kCALineJoinRound;
  l.fill = [CAShapeLayer layer];
  l.fill.lineWidth = 0;
  for (CAShapeLayer* x in @[ l.edge, l.fill ]) {
    x.contentsScale = g_scale;
    [into addSublayer:x];
  }
  return l;
}

// One part's layers as the slot ends.
void setPart(const Peer::PartLayers& l, const cursor_glyphs::Slot& s, const std::string& color, CGPathRef path) {
  l.edge.zPosition = 2 * s.layer;
  l.fill.zPosition = 2 * s.layer + 1;
  l.edge.path = path;
  l.edge.lineWidth = s.b.edge;
  l.edge.fillColor = edgeFillOf(s.b).CGColor;
  l.fill.path = path;
  l.fill.fillColor = fillOf(color, s.b).CGColor;
  l.edge.opacity = l.fill.opacity = s.opB;
}

void morphAnim(CALayer* l, NSString* key, id from, id to, double dur) {
  CABasicAnimation* a = [CABasicAnimation animationWithKeyPath:key];
  a.fromValue = from;
  a.toValue = to;
  a.duration = dur;
  a.timingFunction = [CAMediaTimingFunction functionWithControlPoints:cursor_glyphs::kEaseX1
                                                                     :cursor_glyphs::kEaseY1
                                                                     :cursor_glyphs::kEaseX2
                                                                     :cursor_glyphs::kEaseY2];
  if (@available(macOS 12.0, *)) a.preferredFrameRateRange = CAFrameRateRangeMake(60, 120, 120);
  [l addAnimation:a forKey:key];
}

// zPosition `from` for the whole morph, `to` once it ends.
void holdZ(CALayer* l, double from, double to, double dur) {
  CAKeyframeAnimation* a = [CAKeyframeAnimation animationWithKeyPath:@"zPosition"];
  a.values = @[ @(from), @(to) ];
  a.keyTimes = @[ @0, @1 ];
  a.calculationMode = kCAAnimationDiscrete;
  a.duration = dur;
  [l addAnimation:a forKey:@"zPosition"];
}

// Puts the peer's morph on screen: every slot's layers to where it ends,
// animated from where it is now.
void showMorph(Peer& p) {
  const double dur = p.morph.dur;
  [CATransaction begin];
  [CATransaction setDisableActions:YES];
  for (const auto& s : p.morph.slots) {
    auto it = p.parts.find(s.id);
    if (it == p.parts.end()) it = p.parts.emplace(s.id, makePart(p.glyph)).first;
    const Peer::PartLayers& l = it->second;
    CGPathRef to = partPath(s.to);
    setPart(l, s, p.color, to);
    if (dur <= 0) {
      // A jump: nothing of an earlier morph may keep playing over it.
      [l.edge removeAllAnimations];
      [l.fill removeAllAnimations];
    } else {
      CGPathRef from = partPath(s.from);
      morphAnim(l.edge, @"path", (__bridge id)from, (__bridge id)to, dur);
      morphAnim(l.fill, @"path", (__bridge id)from, (__bridge id)to, dur);
      morphAnim(l.edge, @"lineWidth", @(s.a.edge), @(s.b.edge), dur);
      morphAnim(l.edge, @"fillColor", (__bridge id)edgeFillOf(s.a).CGColor, (__bridge id)edgeFillOf(s.b).CGColor, dur);
      morphAnim(l.fill, @"fillColor", (__bridge id)fillOf(p.color, s.a).CGColor,
                (__bridge id)fillOf(p.color, s.b).CGColor, dur);
      morphAnim(l.edge, @"opacity", @(s.opA), @(s.opB), dur);
      morphAnim(l.fill, @"opacity", @(s.opA), @(s.opB), dur);
      if (s.layerFrom != s.layer) {
        // The draw order holds until the morph is done (cursor_glyphs.h).
        holdZ(l.edge, 2 * s.layerFrom, 2 * s.layer, dur);
        holdZ(l.fill, 2 * s.layerFrom + 1, 2 * s.layer + 1, dur);
      }
      CGPathRelease(from);
    }
    CGPathRelease(to);
  }
  [CATransaction commit];
}

// The glyph REAPER's cursor stands for on their screen ("" the pointer).
// Hidden cursors switch at once; a visible one morphs.
void setGlyph(Peer& p, const std::string& key) {
  const int g = cursor_glyphs::glyphFor(key);
  const double dur = g_reduceMotion || !p.cursorShown ? 0 : kStyle.morph;
  if (!p.morph.set(g, now(), dur, kStyle.outline)) return;
  showMorph(p);
  double x = 0, y = 0;
  cursor_glyphs::tagOffset(g, kStyle.tagDX, kStyle.tagDY, &x, &y);
  p.tagOff = CGPointMake(x, y);
  p.pendingSpring = true;
}

// Removes the layers of parts that have finished shrinking away.
void pruneParts(Peer& p, double t) {
  const std::vector<int> gone = p.morph.prune(t);
  if (gone.empty()) return;
  [CATransaction begin];
  [CATransaction setDisableActions:YES];
  for (int id : gone) {
    auto it = p.parts.find(id);
    if (it == p.parts.end()) continue;
    [it->second.edge removeFromSuperlayer];
    [it->second.fill removeFromSuperlayer];
    p.parts.erase(it);
  }
  [CATransaction commit];
}

// A still copy of the glyph as it ends, for the crossfade ghost.
CALayer* glyphSnapshot(const Peer& p) {
  CALayer* g = makeGlyphRoot();
  for (const auto& s : p.morph.slots) {
    if (s.dying) continue;
    const Peer::PartLayers l = makePart(g);
    CGPathRef path = partPath(s.to);
    setPart(l, s, p.color, path);
    CGPathRelease(path);
  }
  return g;
}

void updateTag(Peer& p, double t);

// The person we follow stands out: the name tag always up, never dimmed,
// above everyone else's cursor (zPosition orders siblings, so cursors added
// later stay below).
void setFollowed(Peer& p, bool on) {
  if (!on && !p.followed) return;
  p.followed = on;
  [CATransaction begin];
  [CATransaction setDisableActions:YES];
  const CGFloat z = on ? 1 : 0;
  p.root.zPosition = z;
  p.tag.zPosition = z;
  p.edge.zPosition = z;
  [CATransaction commit];
  if (on && p.idle) {
    fade(p.glyph, 1, kStyle.fadeIn);
    p.idle = false;
  }
  updateTag(p, now());
}

void buildLayers(Peer& p) {
  [CATransaction begin];
  [CATransaction setDisableActions:YES];

  p.root = [CALayer layer];
  p.root.anchorPoint = CGPointZero;
  p.root.bounds = CGRectZero;
  p.root.opacity = 0;
  // Scaling about the tip: the glyph is drawn around (0,0) of a zero-size layer.
  p.glyph = makeGlyphRoot();
  [p.root addSublayer:p.glyph];

  p.tag = [CALayer layer];
  p.tag.anchorPoint = CGPointZero;
  p.tag.opacity = 0;
  p.tag.contentsScale = g_scale;
  applyShadow(p.tag, nullptr);
  p.tag.shadowOpacity = kStyle.shadowOpacity * 0.6;
  p.tagText = [CATextLayer layer];
  p.tagText.contentsScale = g_scale;
  p.tagText.alignmentMode = kCAAlignmentLeft;
  [p.tag addSublayer:p.tagText];

  p.edge = [CALayer layer];
  p.edge.opacity = 0;
  p.edge.contentsScale = g_scale;
  applyShadow(p.edge, nullptr);
  p.edge.shadowOpacity = kStyle.shadowOpacity * 0.6;
  p.edgeText = [CATextLayer layer];
  p.edgeText.contentsScale = g_scale;
  [p.edge addSublayer:p.edgeText];
  p.edgeArrow = [CAShapeLayer layer];
  p.edgeArrow.path = edgeArrowPath();
  p.edgeArrow.lineJoin = kCALineJoinRound;
  p.edgeArrow.lineWidth = 1.5;
  p.edgeArrow.contentsScale = g_scale;
  [p.edge addSublayer:p.edgeArrow];

  [g_root addSublayer:p.edge];
  [g_root addSublayer:p.tag];
  [g_root addSublayer:p.root];
  [CATransaction commit];
  setGlyph(p, "");
  if (p.id == g_followId) setFollowed(p, true);
}

void dropDragItem(Peer::DragItem& d);
void dropPrims(std::map<std::string, CALayer*>& layers);

void dropLayers(Peer& p) {
  for (auto& [item, d] : p.dragItems) dropDragItem(d);
  p.dragItems.clear();
  dropPrims(p.prims);
  [p.root removeFromSuperlayer];
  [p.tag removeFromSuperlayer];
  [p.edge removeFromSuperlayer];
}

std::string displayName(const Peer& p) {
  if (!p.name.empty()) return p.name;
  return p.id.size() > 6 ? p.id.substr(p.id.size() - 6) : p.id;
}


void refreshTag(Peer& p) {
  const std::string label = displayName(p);
  if (label == p.tagLabel) return;
  p.tagLabel = label;
  setPill(p.tag, p.tagText, label, p.color, kStyle.tagFont, kStyle.tagHeight, kStyle.tagPadX);
  [CATransaction begin];
  [CATransaction setDisableActions:YES];
  for (const auto& s : p.morph.slots)
    if (auto it = p.parts.find(s.id); it != p.parts.end()) it->second.fill.fillColor = fillOf(p.color, s.b).CGColor;
  [CATransaction commit];
}

void refreshEdge(Peer& p, Side side) {
  const std::string label = displayName(p);
  if (label != p.edgeLabel) {
    p.edgeLabel = label;
    const double lead = kStyle.edgeArrow + 4;
    setPill(p.edge, p.edgeText, label, p.color, kStyle.edgeFont, kStyle.edgeHeight, kStyle.edgePadX, lead);
    [CATransaction begin];
    [CATransaction setDisableActions:YES];
    p.edgeArrow.position = CGPointMake(kStyle.edgePadX + kStyle.edgeArrow / 2, kStyle.edgeHeight / 2);
    p.edgeArrow.fillColor = inkOn(p.color).CGColor;
    p.edgeArrow.strokeColor = inkOn(p.color).CGColor;
    [CATransaction commit];
  }
  CGPoint anchor = CGPointMake(0, 0.5);
  switch (side) {
    case Side::Left: anchor = CGPointMake(0, 0.5); break;
    case Side::Right: anchor = CGPointMake(1, 0.5); break;
    case Side::Top: anchor = CGPointMake(0.5, 0); break;
    case Side::Bottom: anchor = CGPointMake(0.5, 1); break;
  }
  [CATransaction begin];
  [CATransaction setDisableActions:YES];
  p.edge.anchorPoint = anchor;
  [CATransaction commit];
}

void setEdgeAngle(Peer& p, double angle) {
  [CATransaction begin];
  [CATransaction setDisableActions:YES];
  p.edgeArrow.transform = CATransform3DMakeRotation(angle, 0, 0, 1);
  [CATransaction commit];
}

// The button is held (or let go): the pointer shrinks a little about its tip.
void setPressed(Peer& p, bool down) {
  if (down == p.pressed) return;
  p.pressed = down;
  scaleTo(p.glyph, down ? kStyle.pressedScale : 1.0, kStyle.pressDuration, @"press");
}

// The cursor fades across instead of flying: a copy fades out where it was,
// the cursor fades (and grows) in at its new spot.
void crossfadeTo(Peer& p, CGPoint at, CGPoint tagAt) {
  CALayer* pres = p.root.presentationLayer;
  const CGPoint from = pres ? pres.position : p.cursorModel;
  const float op = (pres ? pres.opacity : 1) * p.glyph.opacity;
  CALayer* ghost = glyphSnapshot(p);
  [CATransaction begin];
  [CATransaction setDisableActions:YES];
  ghost.position = from;
  ghost.transform = p.glyph.transform;
  [g_root insertSublayer:ghost below:p.root];
  [CATransaction commit];
  [CATransaction begin];
  [CATransaction setCompletionBlock:^{
    [ghost removeFromSuperlayer];
  }];
  fade(ghost, 0, kStyle.crossfade, @(op));
  [CATransaction commit];
  snapTo(p.root, at);
  snapTo(p.tag, tagAt);
  popIn(p.root, 1, true);
  if (p.tagShown) fade(p.tag, 1, kStyle.crossfade, @0);
}

// ---------- geometry ----------

double toPixel(double v) { return std::round(v * g_scale) / g_scale; }

Geo readGeo() {
  Geo g;
  if (!g_attached || !g_host.ready || !g_host.ready()) return g;
  if (!g_host.timeAxis(&g.t0, &g.spp) || !(g.spp > 0)) return g;
  const NSRect b = g_view.bounds;
  g.W = b.size.width;
  g.H = b.size.height;
  g.ok = g.W > 0 && g.H > 0;
  return g;
}

Place placeOf(const Peer& p, const Geo& g, double t) {
  Place pl;
  if (!g.ok) return pl;
  const bool fresh = t - p.lastMsg <= kStyle.staleAfter;
  if (!p.in || !fresh) return pl;
  double ty = 0, th = 0;
  const bool found = !p.guid.empty() && g_host.trackSpan(p.guid.c_str(), &ty, &th);
  const bool yKnown = found && th > 0;
  double x = (p.t - g.t0) / g.spp;
  double y = yKnown ? ty + p.fy * th : 0;
  if (yKnown && p.predict && !g_reduceMotion) {
    // Ahead along the velocity, but never further than predictMax and never
    // off the track the pointer is on.
    double dx = p.vt * kStyle.predictLead / g.spp, dy = p.vfy * kStyle.predictLead * th;
    const double d = std::hypot(dx, dy);
    if (d > kStyle.predictMax) dx *= kStyle.predictMax / d, dy *= kStyle.predictMax / d;
    x += dx;
    y = std::clamp(y + dy, ty, ty + th);
  }
  const bool xIn = x >= 0 && x <= g.W;
  const bool yIn = yKnown && y >= 0 && y <= g.H;
  if (xIn && yIn) {
    pl.kind = Place::Cursor;
    pl.p = CGPointMake(toPixel(x), toPixel(y));
    return pl;
  }
  pl.kind = Place::Edge;
  const double in = kStyle.edgeInset;
  const double half = kStyle.edgeHeight / 2;
  const double top = in + g_noteTop;
  const double cy = yKnown ? std::clamp(y, top + half, std::max(top + half, g.H - in - half)) : g.H / 2;
  const double cx = std::clamp(x, in + 40, std::max(in + 40, g.W - in - 40));
  if (!xIn) {
    pl.side = x < 0 ? Side::Left : Side::Right;
    pl.p = CGPointMake(x < 0 ? in : g.W - in, cy);
  } else if (yKnown) {
    pl.side = y < 0 ? Side::Top : Side::Bottom;
    pl.p = CGPointMake(cx, y < 0 ? top : g.H - in);
  } else {
    // Hidden track, or one this project doesn't have: the time is known.
    pl.side = Side::Bottom;
    pl.p = CGPointMake(cx, g.H - in);
  }
  // Which way the arrow in the pill points: from the pill to the real spot
  // (straight out of the edge when the height is unknown).
  const double ry = yKnown ? y : (pl.side == Side::Bottom ? g.H + 100 : pl.p.y);
  pl.angle = std::atan2(ry - pl.p.y, x - pl.p.x);
  if (!xIn && !yKnown) pl.angle = x < 0 ? M_PI : 0;
  return pl;
}

bool samePoint(CGPoint a, CGPoint b) { return std::fabs(a.x - b.x) < 0.01 && std::fabs(a.y - b.y) < 0.01; }

// The name tag shows while the cursor moves, and always for the person we
// follow.
void updateTag(Peer& p, double t) {
  const bool want = p.cursorShown && (p.followed || t - p.lastMove < kStyle.tagIdleAfter);
  if (want == p.tagShown) return;
  fade(p.tag, want ? 1 : 0, want ? kStyle.tagFadeIn : kStyle.tagFadeOut);
  p.tagShown = want;
}

CGPathRef roundedPath(CGSize sz) {
  return CGPathCreateWithRoundedRect(CGRectMake(0, 0, sz.width, sz.height),
                                     std::min(kStyle.markRadius, sz.width / 2),
                                     std::min(kStyle.markRadius, sz.height / 2), nullptr);
}

CAShapeLayer* dashedBox(NSColor* stroke, NSColor* fill) {
  CAShapeLayer* l = [CAShapeLayer layer];
  l.anchorPoint = CGPointZero;
  l.strokeColor = stroke.CGColor;
  l.fillColor = fill.CGColor;
  l.lineWidth = kStyle.dragLine;
  l.lineDashPattern = @[ @(kStyle.dragDash), @(kStyle.dragGap) ];
  l.contentsScale = g_scale;
  return l;
}

void setBox(CAShapeLayer* l, CGRect r) {
  [CATransaction begin];
  [CATransaction setDisableActions:YES];
  l.position = r.origin;
  if (!CGSizeEqualToSize(l.bounds.size, r.size)) {
    l.bounds = CGRectMake(0, 0, r.size.width, r.size.height);
    CGPathRef path = roundedPath(r.size);
    l.path = path;
    CGPathRelease(path);
  }
  [CATransaction commit];
}

// Where an item is, and where it would land moved by `dt` and `dtr` tracks.
bool itemRects(const std::string& item, double dt, int dtr, const Geo& g, CGRect* at, CGRect* to) {
  double t0 = 0, t1 = 0, y = 0, h = 0, ty = 0, th = 0;
  std::string track, dest;
  if (!g.ok || !g_host.itemSpan || !g_host.itemSpan(item.c_str(), &t0, &t1, &y, &h, &track)) return false;
  if (!g_host.trackSpan(track.c_str(), &ty, &th)) return false;
  *at = CGRectMake((t0 - g.t0) / g.spp, y, (t1 - t0) / g.spp, h);
  double dy = 0;
  if (dtr != 0 && g_host.trackShift && g_host.trackShift(track.c_str(), dtr, &dest)) {
    double dy0 = 0, dh = 0;
    if (g_host.trackSpan(dest.c_str(), &dy0, &dh) && dh > 0) dy = dy0 - ty;
  }
  *to = CGRectMake(at->origin.x + dt / g.spp, y + dy, at->size.width, h);
  return true;
}

void dropDragItem(Peer::DragItem& d) {
  [d.origin removeFromSuperlayer];
  [d.ghost removeFromSuperlayer];
}

// The drag preview: each dragged item's original marked like a lock, and a
// dashed outline where it would land, moving with the person's cursor.
void layoutDrag(Peer& p, const Geo& g, bool net) {
  std::set<std::string> want(p.drag.items.begin(), p.drag.items.end());
  for (auto it = p.dragItems.begin(); it != p.dragItems.end();) {
    if (want.count(it->first)) {
      ++it;
      continue;
    }
    dropDragItem(it->second);
    it = p.dragItems.erase(it);
  }
  if (want.empty() || !g.ok) return;
  NSColor* c = parseColor(p.color);
  for (const std::string& item : want) {
    Peer::DragItem& d = p.dragItems[item];
    if (!d.ghost) {
      [CATransaction begin];
      [CATransaction setDisableActions:YES];
      d.origin = [CALayer layer];
      d.origin.anchorPoint = CGPointZero;
      d.origin.cornerRadius = kStyle.markRadius;
      d.origin.borderWidth = kStyle.markLine;
      d.origin.borderColor = c.CGColor;
      d.origin.backgroundColor = [NSColor colorWithWhite:0 alpha:kStyle.markDim].CGColor;
      d.ghost = dashedBox(c, [c colorWithAlphaComponent:kStyle.dragFill]);
      [g_markRoot addSublayer:d.origin];
      [g_markRoot addSublayer:d.ghost];
      [CATransaction commit];
    }
    CGRect at, to;
    if (!itemRects(item, p.drag.dt, p.drag.dtr, g, &at, &to)) continue;
    [CATransaction begin];
    [CATransaction setDisableActions:YES];
    d.origin.frame = at;
    // A copy leaves the originals where they are, as they are.
    d.origin.hidden = p.drag.copy;
    [CATransaction commit];
    if (net && d.shown && !g_reduceMotion) {
      const CGPoint from = d.ghostRect.origin;
      setBox(d.ghost, to);
      springTo(d.ghost, from, to.origin, kStyle.springStiffness);
      if (!g_notes.empty()) g_noteSprings.insert(item);
    } else {
      setBox(d.ghost, to);
    }
    d.ghostRect = to;
    d.shown = true;
  }
}

// ---------- handle, razor and recording previews ----------

// The part of the item a fade takes away, above its curve, or (line) the
// curve itself, from the silent corner to full level (local coordinates, y
// down). The curve is sampled finely enough to look smooth at its width.
CGPathRef fadePath(CGSize sz, bool fadeIn, int shape, double curve, bool line) {
  CGMutablePathRef path = CGPathCreateMutable();
  const double w = sz.width, h = sz.height;
  const int n = std::clamp(static_cast<int>(w / 3), 8, 96);
  const auto at = [&](int i) {
    const double u = static_cast<double>(i) / n;
    const double level = cursor_overlay::fadeGain(shape, curve, fadeIn ? u : 1 - u);
    return CGPointMake(u * w, h * (1 - level));
  };
  if (line) {
    const CGPoint p0 = at(0);
    CGPathMoveToPoint(path, nullptr, p0.x, p0.y);
    for (int i = 1; i <= n; ++i) CGPathAddLineToPoint(path, nullptr, at(i).x, at(i).y);
  } else {
    CGPathMoveToPoint(path, nullptr, 0, 0);
    CGPathAddLineToPoint(path, nullptr, w, 0);
    for (int i = n; i >= 0; --i) CGPathAddLineToPoint(path, nullptr, at(i).x, at(i).y);
    CGPathCloseSubpath(path);
  }
  return path;
}

// The double arrow through a stretched item's middle (local coordinates).
CGPathRef stretchPath(CGSize sz) {
  CGMutablePathRef path = CGPathCreateMutable();
  const double w = sz.width, y = sz.height / 2, inset = std::min(4.0, w / 4), head = std::min(5.0, w / 4);
  CGPathMoveToPoint(path, nullptr, inset, y);
  CGPathAddLineToPoint(path, nullptr, w - inset, y);
  if (w > 16) {
    CGPathMoveToPoint(path, nullptr, inset + head, y - head);
    CGPathAddLineToPoint(path, nullptr, inset, y);
    CGPathAddLineToPoint(path, nullptr, inset + head, y + head);
    CGPathMoveToPoint(path, nullptr, w - inset - head, y - head);
    CGPathAddLineToPoint(path, nullptr, w - inset, y);
    CGPathAddLineToPoint(path, nullptr, w - inset - head, y + head);
  }
  return path;
}

CAShapeLayer* strokeLayer(NSColor* c, double width) {
  CAShapeLayer* l = [CAShapeLayer layer];
  l.anchorPoint = CGPointZero;
  l.fillColor = nil;
  l.strokeColor = c.CGColor;
  l.lineWidth = width;
  l.lineCap = kCALineCapRound;
  l.lineJoin = kCALineJoinRound;
  l.contentsScale = g_scale;
  return l;
}

CALayer* makePrim(cursor_preview::Shape shape, NSColor* c) {
  using cursor_preview::Shape;
  switch (shape) {
    case Shape::Ghost: return dashedBox(c, [c colorWithAlphaComponent:kStyle.dragFill]);
    case Shape::Cut: {
      CALayer* l = [CALayer layer];
      l.anchorPoint = CGPointZero;
      l.backgroundColor = [NSColor colorWithWhite:0 alpha:kStyle.markDim * 1.6].CGColor;
      return l;
    }
    case Shape::Wedge: {
      CAShapeLayer* l = [CAShapeLayer layer];
      l.anchorPoint = CGPointZero;
      l.contentsScale = g_scale;
      l.fillColor = [c colorWithAlphaComponent:kStyle.fadeFill].CGColor;
      [l addSublayer:strokeLayer(c, kStyle.fadeLine)];
      return l;
    }
    case Shape::Level:
    case Shape::Stretch: return strokeLayer(c, kStyle.fadeLine);
    case Shape::Take: {
      CALayer* l = [CALayer layer];
      l.anchorPoint = CGPointZero;
      l.cornerRadius = kStyle.markRadius;
      l.borderWidth = kStyle.markLine;
      l.borderColor = c.CGColor;
      l.backgroundColor = [c colorWithAlphaComponent:kStyle.takeFill].CGColor;
      CALayer* dot = [CALayer layer];
      dot.anchorPoint = CGPointZero;
      dot.frame = CGRectMake(kStyle.takeDotInset, kStyle.takeDotInset, kStyle.takeDot, kStyle.takeDot);
      dot.cornerRadius = kStyle.takeDot / 2;
      dot.backgroundColor = [NSColor colorWithSRGBRed:0.93 green:0.26 blue:0.24 alpha:1].CGColor;
      [l addSublayer:dot];
      return l;
    }
  }
  return [CALayer layer];
}

void placePrim(CALayer* l, const cursor_preview::Prim& p) {
  using cursor_preview::Shape;
  const CGRect r = CGRectMake(p.r.x, p.r.y, std::max(p.r.w, 1.0), std::max(p.r.h, 1.0));
  switch (p.shape) {
    case Shape::Ghost: setBox((CAShapeLayer*)l, r); return;
    case Shape::Wedge: {
      CAShapeLayer* fill = (CAShapeLayer*)l;
      CAShapeLayer* line = (CAShapeLayer*)l.sublayers.firstObject;
      fill.position = r.origin;
      fill.bounds = CGRectMake(0, 0, r.size.width, r.size.height);
      line.frame = fill.bounds;
      CGPathRef area = fadePath(r.size, p.fadeIn, p.fadeShape, p.curve, false);
      CGPathRef curve = fadePath(r.size, p.fadeIn, p.fadeShape, p.curve, true);
      fill.path = area;
      line.path = curve;
      CGPathRelease(area);
      CGPathRelease(curve);
      return;
    }
    case Shape::Level: {
      CAShapeLayer* s = (CAShapeLayer*)l;
      s.frame = CGRectMake(r.origin.x, r.origin.y - 1, r.size.width, 2);
      CGMutablePathRef path = CGPathCreateMutable();
      CGPathMoveToPoint(path, nullptr, 0, 1);
      CGPathAddLineToPoint(path, nullptr, r.size.width, 1);
      s.path = path;
      CGPathRelease(path);
      return;
    }
    case Shape::Stretch: {
      CAShapeLayer* s = (CAShapeLayer*)l;
      s.frame = r;
      CGPathRef path = stretchPath(r.size);
      s.path = path;
      CGPathRelease(path);
      return;
    }
    default: l.frame = r; return;
  }
}

// One layer per shape key: new keys get a layer, gone keys lose theirs.
// `colorOf` gives a shape's colour (by its key).
template <typename ColorOf>
void syncPrims(std::map<std::string, CALayer*>& layers, const std::vector<cursor_preview::Prim>& prims,
               ColorOf colorOf) {
  [CATransaction begin];
  [CATransaction setDisableActions:YES];
  std::set<std::string> want;
  for (const auto& p : prims) {
    want.insert(p.key);
    CALayer* l = layers[p.key];
    if (!l) {
      l = makePrim(p.shape, parseColor(colorOf(p.key)));
      layers[p.key] = l;
      [g_markRoot addSublayer:l];
    }
    placePrim(l, p);
  }
  for (auto it = layers.begin(); it != layers.end();) {
    if (want.count(it->first)) {
      ++it;
      continue;
    }
    [it->second removeFromSuperlayer];
    it = layers.erase(it);
  }
  [CATransaction commit];
}

void dropPrims(std::map<std::string, CALayer*>& layers) {
  for (auto& [key, l] : layers) [l removeFromSuperlayer];
  layers.clear();
}

cursor_preview::View viewOf(const Geo& g) { return {g.t0, g.spp, g.W, g.H}; }

// A peer's handle and razor gestures.
void layoutGestures(Peer& p, const Geo& g, double t) {
  std::vector<cursor_preview::Prim> prims;
  if (g.ok) cursor_preview::layout(p.gest, g_host, viewOf(g), t, t - p.lastMsg <= kStyle.staleAfter, &prims);
  syncPrims(p.prims, prims, [&](const std::string&) { return p.color; });
}

// Everyone's recordings.
std::map<std::string, cursor_preview::Take> g_takes;
std::map<std::string, CALayer*> g_takeLayers;

void layoutTakes(const Geo& g, double t) {
  if (g_takes.empty() && g_takeLayers.empty()) return;
  // The observer runs far more often than the screen refreshes.
  static double last = 0;
  if (t - last < 1.0 / 120) return;
  last = t;
  std::vector<cursor_preview::Prim> prims;
  if (g.ok) cursor_preview::layoutTakes(g_takes, g_host, viewOf(g), t, &prims);
  syncPrims(g_takeLayers, prims, [&](const std::string& key) {
    auto it = g_takes.find(cursor_preview::takeOwner(key));
    return it == g_takes.end() ? std::string() : it->second.rec.color;
  });
}

// Moves a peer's layers to where its spot is now. With a network update
// pending they spring toward it (or fade across on a long jump); otherwise
// only the view moved and they snap (glued). Returns whether the view moved
// them.
bool layoutPeer(Peer& p, const Geo& g, double t) {
  const Place pl = placeOf(p, g, t);
  bool moved = false;
  const bool net = p.pendingSpring;
  p.pendingSpring = false;
  if (!p.drag.items.empty() && t - p.lastMsg > kStyle.staleAfter) p.drag = {};
  // The notes of what they drag go along.
  const auto outlines = [&] { return !p.dragItems.empty() || !p.prims.empty(); };
  const bool outlined = outlines();
  layoutDrag(p, g, net);
  layoutGestures(p, g, t);
  if (outlined || outlines()) g_notesMoved = true;

  if (pl.kind == Place::Cursor) {
    const CGPoint tagAt = CGPointMake(pl.p.x + p.tagOff.x, pl.p.y + p.tagOff.y);
    if (!p.cursorShown) {
      snapTo(p.root, pl.p);
      snapTo(p.tag, tagAt);
      popIn(p.root, 1);
      p.cursorShown = true;
      moved = true;
    } else if (!samePoint(pl.p, p.cursorModel)) {
      const double dist = std::hypot(pl.p.x - p.cursorModel.x, pl.p.y - p.cursorModel.y);
      if (net && dist > kStyle.jumpCrossfade) {
        crossfadeTo(p, pl.p, tagAt);
      } else if (net && !g_reduceMotion) {
        springTo(p.root, p.cursorModel, pl.p, kStyle.springStiffness);
        springTo(p.tag, p.tagModel, tagAt, kStyle.tagStiffness);
      } else {
        setPos(p.root, pl.p);
        setPos(p.tag, tagAt);
      }
      moved = true;
    } else if (!samePoint(tagAt, p.tagModel)) {
      // A new glyph moved the name tag below it.
      if (g_reduceMotion) setPos(p.tag, tagAt);
      else springTo(p.tag, p.tagModel, tagAt, kStyle.tagStiffness);
    }
    p.cursorModel = pl.p;
    p.tagModel = tagAt;
    if (p.pendingClick) ripple(p);
  } else if (p.cursorShown) {
    popOut(p.root);
    p.cursorShown = false;
  }
  p.pendingClick = false;
  updateTag(p, t);

  if (net) moved = false;
  if (pl.kind == Place::Edge) {
    setEdgeAngle(p, pl.angle);
    if (!p.edgeShown || pl.side != p.edgeSide) {
      refreshEdge(p, pl.side);
      snapTo(p.edge, pl.p);
      popIn(p.edge, kStyle.edgeOpacity, p.edgeShown);
      p.edgeShown = true;
      p.edgeSide = pl.side;
      moved = true;
    } else {
      refreshEdge(p, pl.side);
      if (!samePoint(pl.p, p.edgeModel)) {
        // Glides along the edge with the person.
        if (net && !g_reduceMotion) springTo(p.edge, p.edgeModel, pl.p, kStyle.springStiffness);
        else setPos(p.edge, pl.p);
        moved = !net;
      }
    }
    p.edgeModel = pl.p;
  } else if (p.edgeShown) {
    popOut(p.edge);
    p.edgeShown = false;
  }
  return moved;
}

void checkScale() {
  const CGFloat s = g_tv.window ? g_tv.window.backingScaleFactor : 2;
  if (s == g_scale) return;
  g_scale = s;
  [CATransaction begin];
  [CATransaction setDisableActions:YES];
  for (auto& [id, p] : g_peers) {
    for (CALayer* l in @[ p.tag, p.tagText, p.edge, p.edgeText, p.edgeArrow ]) l.contentsScale = s;
    for (auto& [id, l] : p.parts) l.edge.contentsScale = l.fill.contentsScale = s;
  }
  for (CALayer* l in @[ g_hoverTag ?: [CALayer layer], g_hoverText ?: [CALayer layer], g_followTag ?: [CALayer layer],
                        g_followText ?: [CALayer layer] ])
    l.contentsScale = s;
  g_hoverLabel.clear();
  for (auto& [id, v] : g_pingLayers) {
    v.tag.contentsScale = v.text.contentsScale = s;
    v.look.clear();
  }
  g_followKey.clear();
  g_notesMoved = true;
  [CATransaction commit];
}

void layoutMarks(const Geo& g);
void layoutNotes(const Geo& g, double t, bool viewMoved);
void layoutPings(const Geo& g, double t);
bool pingsUp() { return !g_pings.empty() || !g_pingLayers.empty(); }

// Whether the view (time axis, size, track rows) has just changed. REAPER's
// own numbers can trail a change by a pass, so after one this stays true for
// a moment.
double g_viewKey[5] = {};
unsigned long long g_viewStamp = 0;
double g_viewSettleUntil = 0;

bool viewMoved(const Geo& g, double t) {
  const unsigned long long stamp = g.ok && g_host.rowsStamp ? g_host.rowsStamp() : 0;
  const double key[5] = {g.t0, g.spp, g.W, g.H, g.ok ? 1.0 : 0.0};
  if (stamp != g_viewStamp || !std::equal(key, key + 5, g_viewKey)) {
    g_viewStamp = stamp;
    std::copy(key, key + 5, g_viewKey);
    g_viewSettleUntil = t + 0.15;
  }
  return t < g_viewSettleUntil;
}

// Whether, with the view unchanged, no cursor or mark can have moved since the
// last full pass either. The observer runs on every run-loop pass, ~1000 times
// a second, and most of them change nothing.
bool quiet(double t) {
  if (g_marksDirty || t < g_marksSettleUntil) return false;
  for (const auto& [id, p] : g_peers)
    if (p.pendingSpring || p.pendingClick) return false;
  return true;
}

// REAPER draws the track view's scroll bars inside the view itself, so the
// layer covers only its client area: what SWELL's GetClientRect answers,
// asked the same way (WM_NCCALCSIZE, which REAPER's scroll bars handle). The
// bars come and go with the content, so this is asked again a few times a
// second, and at once when the view resizes.
struct SwellRect {
  int left, top, right, bottom;
};
struct SwellNcCalc {
  SwellRect rgrc[3];
  void* lppos;
};
constexpr unsigned kWmNcCalcSize = 0x0083;

NSRect clientFrame() {
  const NSRect b = g_tv.bounds;
  static const SEL sel = NSSelectorFromString(@"onSwellMessage:p1:p2:");
  if (![g_tv respondsToSelector:sel]) return b;
  SwellNcCalc p{};
  p.rgrc[0] = {0, 0, static_cast<int>(std::lround(b.size.width)), static_cast<int>(std::lround(b.size.height))};
  using Send = intptr_t (*)(id, SEL, unsigned, uintptr_t, intptr_t);
  reinterpret_cast<Send>(objc_msgSend)(g_tv, sel, kWmNcCalcSize, 0, reinterpret_cast<intptr_t>(&p));
  const double w = p.rgrc[0].right - p.rgrc[0].left, h = p.rgrc[0].bottom - p.rgrc[0].top;
  if (w <= 0 || h <= 0 || w > b.size.width || h > b.size.height) return b;
  return NSMakeRect(b.origin.x, g_tv.isFlipped ? b.origin.y : b.origin.y + b.size.height - h, w, h);
}

void fitToClient() {
  static NSRect lastBounds = NSZeroRect;
  static double lastAsked = 0;
  const double t = now();
  if (NSEqualRects(g_tv.bounds, lastBounds) && t - lastAsked < 0.25) return;
  lastBounds = g_tv.bounds;
  lastAsked = t;
  const NSRect f = clientFrame();
  if (!NSEqualRects(g_view.frame, f)) g_view.frame = f;
  if (g_noteView && !NSEqualRects(g_noteView.frame, f)) g_noteView.frame = f;
  if (g_pingView && !NSEqualRects(g_pingView.frame, f)) g_pingView.frame = f;
}

// The glue pass: every peer and note to its current pixel (`onlyPending`: just
// the ones with news).
void glue(bool onlyPending = false) {
  if (!g_attached) return;
  fitToClient();
  if (g_peers.empty() && g_marks.empty() && g_takes.empty() && g_takeLayers.empty() && g_notes.idle() && !pingsUp()) return;
  const double t = now();
  checkScale();
  const Geo g = readGeo();
  // A take being recorded grows on every pass.
  layoutTakes(g, t);
  const bool moved = !onlyPending && viewMoved(g, t);
  if (onlyPending || moved || !quiet(t)) {
    if (!onlyPending) layoutMarks(g);
    for (auto& [id, p] : g_peers)
      if (!onlyPending || p.pendingSpring || p.pendingClick) layoutPeer(p, g, t);
  }
  layoutNotes(g, t, moved);
  if (g.ok && pingsUp()) layoutPings(g, t);
}

void onObserver() {
  if (!g_attached) return;
  if (g_host.pump) {
    // Network in/out at most every 4ms; the observer itself runs ~1000x/s.
    static double lastPump = 0;
    const double t = now();
    if (t - lastPump >= 0.004) {
      lastPump = t;
      g_host.pump();
    }
  }
  if (g_peers.empty() && g_marks.empty() && g_notes.idle() && !pingsUp()) return;
  // Updates stopped: the pointer came to rest, so take the prediction back.
  const double t = now();
  for (auto& [id, p] : g_peers)
    if (p.predict && t - p.lastMsg > kStyle.predictStopAfter) {
      p.predict = false;
      p.vt = p.vfy = 0;
      p.pendingSpring = true;
    }
  glue();
}

// ---------- item marks ----------

// Removes a layer once its fade-out has finished (unless it came back).
void fadeAndDrop(CALayer* l) {
  [CATransaction begin];
  [CATransaction setCompletionBlock:^{
    if (l.opacity == 0) [l removeFromSuperlayer];
  }];
  fade(l, 0, kStyle.markFadeOut);
  [CATransaction commit];
}

void styleMark(MarkState& ms) {
  [CATransaction begin];
  [CATransaction setDisableActions:YES];
  CALayer* b = ms.box;
  b.cornerRadius = kStyle.markRadius;
  if (ms.m.loading) {
    b.borderWidth = 0;
    b.backgroundColor = [NSColor colorWithWhite:0 alpha:kStyle.loadingVeil].CGColor;
  } else {
    b.borderWidth = kStyle.markLine;
    b.borderColor = parseColor(ms.m.color).CGColor;
    b.backgroundColor = [NSColor colorWithWhite:0 alpha:kStyle.markDim].CGColor;
  }
  [CATransaction commit];
}

// Where an item is in the view now; false when it is not visible.
bool visibleRect(const std::string& item, const Geo& g, CGRect* out) {
  double t0 = 0, t1 = 0, y = 0, h = 0;
  if (!g.ok || !g_host.itemSpan || !g_host.itemSpan(item.c_str(), &t0, &t1, &y, &h, nullptr)) return false;
  if (!(h > 0) || !(t1 > t0)) return false;
  const double x0 = (t0 - g.t0) / g.spp, x1 = (t1 - g.t0) / g.spp;
  if (x1 <= 0 || x0 >= g.W || y + h <= 0 || y >= g.H) return false;
  *out = CGRectMake(toPixel(x0), toPixel(y), std::max(toPixel(x1) - toPixel(x0), 1.0 / g_scale), toPixel(y + h) - toPixel(y));
  return true;
}

// The name tag above the hovered item (inside it when there is no room above).
void layoutHover() {
  const MarkState* hit = nullptr;
  if (g_localIn)
    for (const auto& [id, ms] : g_marks)
      if (ms.shown && !ms.m.loading && CGRectContainsPoint(ms.rect, g_localPoint)) hit = &ms;
  if (!hit) {
    if (g_hoverShown) fade(g_hoverTag, 0, kStyle.markFadeOut);
    g_hoverShown = false;
    g_hoverItem.clear();
    return;
  }
  if (!g_hoverTag) {
    [CATransaction begin];
    [CATransaction setDisableActions:YES];
    g_hoverTag = [CALayer layer];
    g_hoverTag.anchorPoint = CGPointZero;
    g_hoverTag.opacity = 0;
    g_hoverTag.contentsScale = g_scale;
    applyShadow(g_hoverTag, nullptr);
    g_hoverTag.shadowOpacity = kStyle.shadowOpacity * 0.6;
    g_hoverText = [CATextLayer layer];
    g_hoverText.contentsScale = g_scale;
    [g_hoverTag addSublayer:g_hoverText];
    [g_markRoot addSublayer:g_hoverTag];
    [CATransaction commit];
  }
  const std::string label = hit->m.name.empty() ? "\xE2\x80\xA2" : hit->m.name;  // •
  const std::string key = label + hit->m.color;
  if (key != g_hoverLabel) {
    g_hoverLabel = key;
    setPill(g_hoverTag, g_hoverText, label, hit->m.color, kStyle.markTagFont, kStyle.markTagHeight,
            kStyle.markTagPadX);
  }
  const CGRect r = hit->rect;
  const double above = r.origin.y - kStyle.markTagGap - kStyle.markTagHeight;
  const CGPoint at = CGPointMake(std::max(r.origin.x, 2.0),
                                 above >= 2 ? above : r.origin.y + kStyle.markTagGap);
  setPos(g_hoverTag, at);
  if (!g_hoverShown) fade(g_hoverTag, 1, kStyle.markFadeIn);
  g_hoverShown = true;
  g_hoverItem = hit->m.item;
}

// Every mark to its item's current rectangle. Skipped while neither the time
// axis nor the rows moved, since that takes a few API calls per item.
void layoutMarks(const Geo& g) {
  if (g_marks.empty()) {
    if (g_hoverShown) layoutHover();
    return;
  }
  if (!g.ok) return;  // can't read the project right now: keep them where they are
  const unsigned long long stamp = g_host.rowsStamp ? g_host.rowsStamp() : 0;
  const double key[5] = {g.t0, g.spp, g.W, g.H, g.ok ? 1.0 : 0.0};
  const bool changed = g_marksDirty || stamp != g_markStamp || !std::equal(key, key + 5, g_markKey);
  if (changed) g_marksSettleUntil = now() + 0.15;
  else if (now() > g_marksSettleUntil) return;
  g_marksDirty = false;
  g_markStamp = stamp;
  std::copy(key, key + 5, g_markKey);
  for (auto& [id, ms] : g_marks) {
    CGRect r;
    if (visibleRect(ms.m.item, g, &r)) {
      if (!CGRectEqualToRect(r, ms.rect) || !ms.shown) {
        [CATransaction begin];
        [CATransaction setDisableActions:YES];
        ms.box.frame = r;
        [CATransaction commit];
      }
      ms.rect = r;
      if (!ms.shown) fade(ms.box, 1, kStyle.markFadeIn);
      ms.shown = true;
    } else if (ms.shown) {
      fade(ms.box, 0, kStyle.markFadeOut);
      ms.shown = false;
    }
  }
  layoutHover();
}

// ---------- the local pointer ----------

// Whether the pointer is over the view, with no other window in between.
bool pointerOver(NSPoint* vp) {
  NSWindow* w = g_tv.window;
  if (!w || !w.visible) return false;
  const NSPoint sp = [NSEvent mouseLocation];
  if ([NSWindow windowNumberAtPoint:sp belowWindowWithWindowNumber:0] != w.windowNumber) return false;
  *vp = [g_view convertPoint:[w convertPointFromScreen:sp] fromView:nil];
  return NSPointInRect(*vp, g_view.bounds);
}

bool semanticAt(NSPoint vp, const Geo& g, double* tt, std::string* guid, double* fy) {
  if (!g.ok || !g_host.trackAt(vp.y, guid, fy)) return false;
  *tt = g.t0 + vp.x * g.spp;
  return true;
}

NSView* findTrackView(void* mainWindow) {
  id obj = (__bridge id)mainWindow;
  NSView* main = nil;
  if ([obj isKindOfClass:[NSWindow class]]) main = [(NSWindow*)obj contentView];
  else if ([obj isKindOfClass:[NSView class]]) main = (NSView*)obj;
  if (!main) return nil;
  for (NSView* v in main.subviews)
    if (v.tag == 1000) return v;
  return [main viewWithTag:1000];
}

}  // namespace

// The click-through, layer-hosting overlay view.
@interface ReaMeshCursorView : NSView
@end
@implementation ReaMeshCursorView
- (NSView*)hitTest:(NSPoint)point {
  return nil;
}
- (BOOL)isFlipped {
  return YES;
}
- (BOOL)acceptsFirstResponder {
  return NO;
}
@end

// The text field of a note.
@interface ReaMeshNoteField : NSTextView
@end

namespace {

// ---------- notes ----------
//
// NoteStage says where which slip is; here each one gets a layer with its text
// as a picture, which is drawn again only when the text itself, its width or
// its lines change. Moving it draws nothing.

// A picture of a text, and what it was drawn from.
struct NoteText {
  CALayer* layer = nil;
  std::string key;
};

struct SlipLayers {
  CALayer* card = nil;   // the paper
  CALayer* sheet = nil;  // what is on it, cut off where it ends
  CALayer* pill = nil;   // behind the number
  NoteText text, number, name;
  NoteText before;  // the words it had before, while they fade
  CAShapeLayer* circle = nil;
  CAShapeLayer* check = nil;
  std::string color;
};
std::map<std::string, SlipLayers> g_slips;  // by note id
CALayer* g_noteDrop = nil;                  // the item a held note would go to
CGFloat g_noteScale = 0;                    // what they were last drawn for
bool g_noteOtherButton = false;  // another button went down on the field, or while a note was held
bool g_reaperDrags = false;      // the left button went down on what is REAPER's
NSPoint g_notePoint = NSZeroPoint;
NSTimer* g_noteFrames = nil;  // while one moves by itself

NSColor* noteInk(double alpha) { return [NSColor colorWithSRGBRed:28 / 255.0 green:28 / 255.0 blue:32 / 255.0 alpha:alpha]; }

NSDictionary* noteFont(double size, NSFontWeight weight, double alpha) {
  NSMutableParagraphStyle* lines = [[NSMutableParagraphStyle alloc] init];
  lines.minimumLineHeight = lines.maximumLineHeight = note_slips::kLine;
  return @{
    NSFontAttributeName : [NSFont systemFontOfSize:size weight:weight],
    NSForegroundColorAttributeName : noteInk(alpha),
    NSParagraphStyleAttributeName : lines,
  };
}

NSDictionary* noteTextFont() {
  static NSDictionary* const f = noteFont(note_slips::kTextSize, NSFontWeightMedium, 1);
  return f;
}
NSDictionary* noteNumberFont() {
  static NSDictionary* const f = noteFont(note_slips::kSmallSize, NSFontWeightSemibold, 1);
  return f;
}
NSDictionary* noteNameFont() {
  static NSDictionary* const f = noteFont(note_slips::kSmallSize, NSFontWeightSemibold, kStyle.noteFoot);
  return f;
}

constexpr NSStringDrawingOptions kNoteDrawing =
    NSStringDrawingUsesLineFragmentOrigin | NSStringDrawingTruncatesLastVisibleLine;

NSAttributedString* noteString(const std::string& text, NSDictionary* font) {
  return [[NSAttributedString alloc] initWithString:[NSString stringWithUTF8String:text.c_str()] ?: @"" attributes:font];
}

note_slips::Extent measureNote(const std::string& text, double width, bool smallFont) {
  NSAttributedString* s = noteString(text, smallFont ? noteNumberFont() : noteTextFont());
  const NSSize room = NSMakeSize(width > 0 ? width : CGFLOAT_MAX, CGFLOAT_MAX);
  const NSSize z = [s boundingRectWithSize:room options:kNoteDrawing context:nil].size;
  return {z.width, std::max(1, static_cast<int>(std::lround(z.height / note_slips::kLine)))};
}

// Shows `text` in `box`, with "..." where it ends. The box is in the arrange,
// `card` is the corner of the paper it is on.
void setNoteText(NoteText& t, const std::string& text, NSDictionary* font, const note_slips::Rect& box,
                 const note_slips::Rect& card) {
  t.layer.hidden = text.empty() || box.w <= 0;
  if (t.layer.hidden) return;
  const size_t w = std::ceil(box.w * g_scale), h = std::ceil(box.h * g_scale);
  const std::string key = text + '\n' + std::to_string(w) + 'x' + std::to_string(h) + '@' + std::to_string(g_scale);
  if (key != t.key) {
    t.key = key;
    static CGColorSpaceRef const space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGContextRef c = CGBitmapContextCreate(nullptr, w, h, 8, 0, space,
                                           static_cast<uint32_t>(kCGImageAlphaPremultipliedFirst) | kCGBitmapByteOrder32Host);
    if (!c) return;
    CGContextTranslateCTM(c, 0, h);
    CGContextScaleCTM(c, g_scale, -g_scale);
    [NSGraphicsContext saveGraphicsState];
    NSGraphicsContext.currentContext = [NSGraphicsContext graphicsContextWithCGContext:c flipped:YES];
    [noteString(text, font) drawWithRect:NSMakeRect(0, 0, box.w, box.h) options:kNoteDrawing context:nil];
    [NSGraphicsContext restoreGraphicsState];
    CGImageRef picture = CGBitmapContextCreateImage(c);
    t.layer.contents = (__bridge id)picture;
    CGImageRelease(picture);
    CGContextRelease(c);
  }
  t.layer.frame = CGRectMake(box.x - card.x, box.y - card.y, w / g_scale, h / g_scale);
}

SlipLayers makeSlip() {
  SlipLayers l;
  l.card = [CALayer layer];
  l.card.anchorPoint = CGPointZero;
  l.card.shadowColor = [NSColor blackColor].CGColor;
  l.card.shadowOpacity = kStyle.noteShadowOpacity;
  l.pill = [CALayer layer];
  l.pill.backgroundColor = noteInk(kStyle.noteNumber).CGColor;
  l.circle = [CAShapeLayer layer];
  l.circle.lineWidth = kStyle.noteCircleLine;
  const double d = note_slips::kCircle, in = kStyle.noteCircleLine / 2;
  CGPathRef ring = CGPathCreateWithEllipseInRect(CGRectMake(in, in, d - 2 * in, d - 2 * in), nullptr);
  l.circle.path = ring;
  CGPathRelease(ring);
  l.check = [CAShapeLayer layer];
  l.check.fillColor = nil;
  l.check.strokeColor = [NSColor whiteColor].CGColor;
  l.check.lineWidth = kStyle.noteCheckLine;
  l.check.lineCap = kCALineCapRound;
  l.check.lineJoin = kCALineJoinRound;
  CGMutablePathRef check = CGPathCreateMutable();
  CGPathMoveToPoint(check, nullptr, d * 0.29, d * 0.53);
  CGPathAddLineToPoint(check, nullptr, d * 0.44, d * 0.68);
  CGPathAddLineToPoint(check, nullptr, d * 0.72, d * 0.35);
  l.check.path = check;
  CGPathRelease(check);
  [l.circle addSublayer:l.check];
  l.sheet = [CALayer layer];
  l.sheet.masksToBounds = YES;
  [l.card addSublayer:l.sheet];
  [l.sheet addSublayer:l.pill];
  for (NoteText* t : {&l.before, &l.text, &l.number, &l.name}) {
    t->layer = [CALayer layer];
    [l.sheet addSublayer:t->layer];
  }
  [l.sheet addSublayer:l.circle];
  [g_noteRoot addSublayer:l.card];
  return l;
}

// One slip's layers as it looks right now; `z` counts up from the lowest one.
void placeSlip(const cursor_overlay::NoteLook& k, int z) {
  using note_slips::Form;
  const note_slips::Slip& s = k.slip;
  auto it = g_slips.find(s.id);
  if (it == g_slips.end()) it = g_slips.emplace(s.id, makeSlip()).first;
  SlipLayers& l = it->second;
  const auto mix = [](double a, double b, double share) { return a + (b - a) * share; };
  if (k.note.color != l.color) {
    l.color = k.note.color;
    NSColor* c = parseColor(l.color);
    const auto paper = [](double v) { return v + (1 - v) * kStyle.notePaper; };
    l.card.backgroundColor = [NSColor colorWithSRGBRed:paper(c.redComponent)
                                                 green:paper(c.greenComponent)
                                                  blue:paper(c.blueComponent)
                                                 alpha:1].CGColor;
  }

  const CGRect bounds = CGRectMake(0, 0, k.r.w, k.r.h);
  const double r = std::min({kStyle.noteRadius, k.r.h * 0.4, k.r.w * 0.4});
  // It hangs from an edge: only the lower corners are round.
  const CACornerMask corners = kCALayerMinXMaxYCorner | kCALayerMaxXMaxYCorner |
                               (s.held ? kCALayerMinXMinYCorner | kCALayerMaxXMinYCorner : 0);
  if (!CGRectEqualToRect(bounds, l.card.bounds) || corners != l.card.maskedCorners) {
    l.card.bounds = l.sheet.frame = bounds;
    l.card.cornerRadius = l.sheet.cornerRadius = r;
    l.card.maskedCorners = l.sheet.maskedCorners = corners;
    CGPathRef edge = CGPathCreateWithRoundedRect(bounds, r, r, nullptr);
    l.card.shadowPath = edge;
    CGPathRelease(edge);
  }
  l.card.shadowRadius = mix(kStyle.noteShadowRadius, kStyle.noteHeldShadowRadius, k.lift);
  l.card.shadowOffset = CGSizeMake(0, mix(kStyle.noteShadowOffsetY, kStyle.noteHeldShadowOffsetY, k.lift));
  l.card.opacity = k.alpha * mix(1, kStyle.noteHeld, k.lift);
  l.card.zPosition = z;
  // A held one above the arrange already hangs from the ruler.
  l.card.position = CGPointMake(toPixel(k.r.x), toPixel(s.held && g_notePoint.y < 0 ? 0 : k.r.y));
  l.card.hidden = NO;

  // The field shows the text of the one that is edited.
  setNoteText(l.text, s.form == Form::Edit ? "" : s.text, noteTextFont(), s.textBox, s.r);
  const double words = mix(1, kStyle.notePending, k.pale);
  l.text.layer.opacity = mix(words, kStyle.noteTicked, k.tick);
  l.number.layer.opacity = words;
  setNoteText(l.before, k.was > 0 ? k.before.text : "", noteTextFont(), k.before.textBox, k.before.r);
  l.before.layer.opacity = k.was * words;

  note_slips::Rect number = s.numberBox;
  if (s.form == Form::Flap && !s.number.empty()) {
    // The flap is the number's box: in its middle.
    static std::map<std::string, double> widths;
    const auto [w, fresh] = widths.try_emplace(s.number);
    if (fresh) w->second = std::ceil(measureNote(s.number, 0, true).w);
    number.w = w->second;
    number.x += (s.r.w - number.w) / 2;
    number.h = note_slips::kLine;
    number.y += (s.r.h - number.h) / 2;
  }
  setNoteText(l.number, s.number, noteNumberFont(), number, s.r);
  l.pill.hidden = l.number.layer.hidden || s.form == Form::Flap;
  if (!l.pill.hidden) {
    l.pill.frame = CGRectInset(l.number.layer.frame, -note_slips::kNumberGap / 1.5, 0);
    l.pill.cornerRadius = number.h / 2;
  }

  const note_slips::Slip& o = k.opened;
  const bool foot = k.foot > 0 && o.circle.w > 0;
  setNoteText(l.name, foot && o.nameBox.w > 0 ? k.note.name : "", noteNameFont(), o.nameBox, o.r);
  l.name.layer.opacity = k.foot * words;
  l.circle.hidden = !foot;
  if (foot) {
    l.circle.frame = CGRectMake(o.circle.x - o.r.x, o.circle.y - o.r.y, o.circle.w, o.circle.h);
    l.circle.contentsScale = l.check.contentsScale = g_scale;
    l.circle.opacity = k.foot;
    l.circle.strokeColor = noteInk(mix(0.5, 1, k.tick)).CGColor;
    l.circle.fillColor = noteInk(k.tick).CGColor;
    l.check.hidden = k.tick <= 0;
    l.check.strokeEnd = k.tick;
  }
}

// The item a held note would be stuck on.
void placeDrop(const Geo& g) {
  std::string item;
  CGRect r;
  const bool on = !g_notes.board.held().empty() && g_host.itemAt &&
                  g_host.itemAt(g_notePoint.x, g_notePoint.y, &item) && visibleRect(item, g, &r);
  if (on && !g_noteDrop) {
    g_noteDrop = [CALayer layer];
    g_noteDrop.borderWidth = kStyle.noteDropLine;
    g_noteDrop.borderColor = [NSColor whiteColor].CGColor;
    g_noteDrop.backgroundColor = [NSColor colorWithWhite:1 alpha:kStyle.noteDropFill].CGColor;
    g_noteDrop.zPosition = -1;
    [g_noteRoot addSublayer:g_noteDrop];
  }
  g_noteDrop.hidden = !on;
  if (on) g_noteDrop.frame = r;
}

// ---------- writing on one ----------

NSClipView* g_fieldBox = nil;
ReaMeshNoteField* g_field = nil;
std::string g_fieldNote;  // the note the field is on, "" while it is closed

// Counted like everywhere else: UTF-32 has one unit for each.
long characters(NSString* s) {
  return static_cast<long>([s lengthOfBytesUsingEncoding:NSUTF32LittleEndianStringEncoding] / 4);
}

// As much of a text as fits; what is seen as one character stays whole.
NSString* fitting(NSString* text, long room) {
  if (characters(text) <= room) return text;
  NSUInteger end = 0;
  while (end < text.length) {
    const NSRange c = [text rangeOfComposedCharacterSequenceAtIndex:end];
    room -= characters([text substringWithRange:c]);
    if (room < 0) break;
    end = NSMaxRange(c);
  }
  return [text substringToIndex:end];
}

std::string utf8(NSString* s) {
  NSData* d = [s dataUsingEncoding:NSUTF8StringEncoding allowLossyConversion:YES];
  return {static_cast<const char*>(d.bytes), d.length};
}

void openField(const std::string& note) {
  NSWindow* w = g_tv.window;
  if (!g_field) {
    // Built by hand: the layout manager of TextKit 1 breaks the lines the way
    // the pictures do, on every macOS.
    static NSTextStorage* store;
    store = [[NSTextStorage alloc] init];
    NSLayoutManager* lines = [[NSLayoutManager alloc] init];
    [store addLayoutManager:lines];
    NSTextContainer* room = [[NSTextContainer alloc] initWithSize:NSMakeSize(note_slips::kWidth, CGFLOAT_MAX)];
    room.lineFragmentPadding = 0;
    room.widthTracksTextView = YES;
    [lines addTextContainer:room];
    g_field = [[ReaMeshNoteField alloc] initWithFrame:NSMakeRect(0, 0, note_slips::kWidth, note_slips::kLine) textContainer:room];
    // One that is higher than the view scrolls in its box.
    g_fieldBox = [[NSClipView alloc] initWithFrame:g_field.frame];
    g_fieldBox.drawsBackground = NO;
    g_fieldBox.documentView = g_field;
  }
  g_fieldNote = note;
  NSString* text = [NSString stringWithUTF8String:g_notes.draft().c_str()] ?: @"";
  g_field.string = text;
  g_field.typingAttributes = noteTextFont();
  [g_field.textStorage setAttributes:noteTextFont() range:NSMakeRange(0, text.length)];
  [g_field.undoManager removeAllActions];
  g_field.selectedRange = NSMakeRange(text.length, 0);
  [g_tv addSubview:g_fieldBox positioned:NSWindowAbove relativeTo:g_noteView];
  [w makeFirstResponder:g_field];
  if (NSApp.active && !w.keyWindow) [w makeKeyWindow];
}

void closeField() {
  if (g_fieldNote.empty()) return;
  g_fieldNote.clear();
  NSWindow* w = g_tv.window;
  if (w.firstResponder == g_field) [w makeFirstResponder:g_tv];
  [g_fieldBox removeFromSuperview];
  g_notesLaidAt = 0;  // the paper shows the words in the frame in which the field goes
}

void clearNotes();

// The field is gone as soon as nothing is edited, or something else is, and
// the paper with it when nothing was written on the only one.
void syncField() {
  if (g_fieldNote != g_notes.board.editing()) closeField();
  if (g_notes.idle() && !g_slips.empty()) clearNotes();
}

// Opens the field if it isn't, and keeps it on its slip.
void placeField(const note_slips::Slip& s) {
  if (g_fieldNote.empty()) openField(s.id);
  const NSRect f = NSMakeRect(g_noteView.frame.origin.x + toPixel(s.r.x), g_noteView.frame.origin.y + toPixel(s.r.y), s.r.w, s.r.h);
  if (NSEqualRects(f, g_fieldBox.frame)) return;
  g_fieldBox.frame = f;
  g_field.minSize = f.size;
  g_field.maxSize = NSMakeSize(f.size.width, CGFLOAT_MAX);
  [g_field setFrameSize:f.size];
  [g_field sizeToFit];
  [g_field scrollRangeToVisible:g_field.selectedRange];
}

// Enter, or Esc.
void leaveField(bool keep) {
  g_notes.finish(g_host, keep, true);
  syncField();
}

// ---------- the notes' pass ----------

// Where somebody else's drag draws an item right now.
bool noteOutline(const std::string& item, note_slips::Rect* r) {
  for (const auto& [id, p] : g_peers) {
    CGRect at = CGRectNull;
    if (const auto d = p.dragItems.find(item); d != p.dragItems.end() && d->second.shown && !p.drag.copy)
      at = d->second.ghostRect;
    else if (!p.prims.empty())
      if (const auto l = p.prims.find(item + "/ghost"); l != p.prims.end()) at = l->second.frame;
    if (CGRectIsNull(at)) continue;
    *r = {at.origin.x, at.origin.y, at.size.width, at.size.height};
    return true;
  }
  return false;
}

// Runs the loop as often as the screen can show it: nothing else may happen
// while a slip is on its way.
void setNoteFrames(bool on) {
  if (on == (g_noteFrames != nil)) return;
  [g_noteFrames invalidate];
  g_noteFrames = nil;
  if (!on) return;
  g_noteFrames = [NSTimer timerWithTimeInterval:1.0 / 120 repeats:YES block:^(NSTimer*) {}];
  [NSRunLoop.mainRunLoop addTimer:g_noteFrames forMode:NSRunLoopCommonModes];
}

void dropNotes() {
  setNoteFrames(false);
  for (auto& [id, l] : g_slips) [l.card removeFromSuperlayer];
  g_slips.clear();
  g_noteDrop.hidden = YES;
  g_noteSprings.clear();
}

void placeFollowTag() {
  setPos(g_followTag, CGPointMake(g_root.bounds.size.width - kStyle.followTagInset, kStyle.followTagInset + g_noteTop));
}

// ---------- pings ----------
//
// ping_lines.h says where which line and tag is; here each ping gets a line, its
// name tag and, as it arrives, a wave: the click ripple as two lines that part.

// Removes a layer after `dur`, whatever it shows by then.
void dropAfter(CALayer* l, double dur) {
  if (!l) return;
  dispatch_after(dispatch_time(DISPATCH_TIME_NOW, static_cast<int64_t>(dur * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{
    [CATransaction begin];
    [CATransaction setDisableActions:YES];
    [l removeFromSuperlayer];
    [CATransaction commit];
  });
}

// A wave from the line to both sides. It moves along with the line it lies in.
void pingWave(const PingVisual& v, const std::string& color, double h) {
  if (g_reduceMotion) return;
  const double w = 2 * ping_lines::kWave, line = ping_lines::kWaveLine;
  CALayer* wave = [CALayer layer];
  wave.anchorPoint = CGPointMake(0.5, 0);
  wave.bounds = CGRectMake(0, 0, w, h);
  wave.position = CGPointMake(v.line.bounds.size.width / 2, 0);
  wave.backgroundColor = [parseColor(color) colorWithAlphaComponent:ping_lines::kWaveFill].CGColor;
  for (const double x : {0.0, w - line}) {
    CALayer* side = [CALayer layer];
    side.frame = CGRectMake(x, 0, line, h);
    side.backgroundColor = parseColor(color).CGColor;
    [wave addSublayer:side];
  }
  wave.opacity = 0;
  CABasicAnimation* sc = [CABasicAnimation animationWithKeyPath:@"transform.scale.x"];
  sc.fromValue = @(ping_lines::kWaveFrom);
  sc.toValue = @1;
  sc.timingFunction = [CAMediaTimingFunction functionWithName:kCAMediaTimingFunctionEaseOut];
  CABasicAnimation* op = [CABasicAnimation animationWithKeyPath:@"opacity"];
  op.fromValue = @(ping_lines::kWaveOpacity);
  op.toValue = @0;
  CAAnimationGroup* g = [CAAnimationGroup animation];
  g.animations = @[ sc, op ];
  g.duration = ping_lines::kWaveLast;
  if (@available(macOS 12.0, *)) g.preferredFrameRateRange = CAFrameRateRangeMake(60, 120, 120);
  [CATransaction begin];
  [CATransaction setDisableActions:YES];
  [v.line insertSublayer:wave atIndex:0];
  [wave addAnimation:g forKey:@"wave"];
  [CATransaction commit];
  dropAfter(wave, ping_lines::kWaveLast + 0.05);
}

PingVisual makePing() {
  PingVisual v;
  [CATransaction begin];
  [CATransaction setDisableActions:YES];
  v.tag = [CALayer layer];
  v.tag.opacity = 0;
  v.tag.contentsScale = g_scale;
  applyShadow(v.tag, nullptr);
  v.tag.shadowOpacity = kStyle.shadowOpacity * 0.6;
  v.text = [CATextLayer layer];
  v.text.contentsScale = g_scale;
  [v.tag addSublayer:v.text];
  [g_pingTagRoot addSublayer:v.tag];
  [CATransaction commit];
  return v;
}

// The line from the top edge down, in whole pixels, its middle at x.
void placePingLine(PingVisual& v, double x, double h, const std::string& color) {
  const auto px = [](double pt) { return std::max(1.0, std::round(pt * g_scale)) / g_scale; };
  const double line = px(ping_lines::kLine), edge = px(ping_lines::kEdge), w = line + 2 * edge;
  const CGPoint at = CGPointMake(toPixel(x) - edge - std::floor(line * g_scale / 2) / g_scale, 0);
  const CGRect size = CGRectMake(0, 0, w, h);
  // Most passes change nothing.
  if (v.line && CGPointEqualToPoint(v.line.position, at) && CGRectEqualToRect(v.line.bounds, size)) return;
  [CATransaction begin];
  [CATransaction setDisableActions:YES];
  if (!v.line) {
    v.line = [CALayer layer];
    v.line.anchorPoint = CGPointZero;
    v.core = [CALayer layer];
    [v.line addSublayer:v.core];
    [g_pingView.layer addSublayer:v.line];
  }
  v.line.bounds = size;
  v.line.position = at;
  v.line.backgroundColor = [NSColor colorWithWhite:0 alpha:ping_lines::kEdgeOpacity].CGColor;
  v.core.frame = CGRectMake(edge, 0, line, h);
  v.core.backgroundColor = parseColor(color).CGColor;
  [CATransaction commit];
}

void setOpacityNow(CALayer* l, float v) {
  [CATransaction begin];
  [CATransaction setDisableActions:YES];
  [l removeAnimationForKey:@"fade"];
  l.opacity = v;
  [CATransaction commit];
}

void layoutPings(const Geo& g, double t) {
  g_pings.expire(t);
  std::vector<ping_lines::Line>& lines = g_pings.all();
  for (auto it = g_pingLayers.begin(); it != g_pingLayers.end();) {
    PingVisual& v = it->second;
    if (std::any_of(lines.begin(), lines.end(), [&](const auto& l) { return l.id == it->first; })) {
      ++it;
      continue;
    }
    if (v.line) fade(v.line, 0, kStyle.fadeOut);
    if (v.tagShown) popOut(v.tag);
    dropAfter(v.line, kStyle.fadeOut + 0.05);
    dropAfter(v.tag, kStyle.fadeOut + 0.05);
    it = g_pingLayers.erase(it);
  }
  ping_lines::Rect follow;
  if (!g_followKey.empty()) {
    const CGRect f = g_followTag.frame;
    follow = {f.origin.x, f.origin.y, f.size.width, f.size.height};
  }
  g_pings.layout({g.t0, g.spp, g.W, g_noteTop, 1}, kStyle.tagHeight, follow, [](const ping_lines::Line& l) {
    auto it = g_pingLayers.find(l.id);
    if (it == g_pingLayers.end()) it = g_pingLayers.emplace(l.id, makePing()).first;
    PingVisual& v = it->second;
    if (const std::string look = l.ping.name + "|" + l.ping.color; look != v.look) {
      v.look = look;
      v.tagW = setPill(v.tag, v.text, l.ping.name, l.ping.color, kStyle.tagFont, kStyle.tagHeight, kStyle.tagPadX);
    }
    return v.tagW;
  });
  for (ping_lines::Line& l : lines) {
    PingVisual& v = g_pingLayers[l.id];
    if (!l.in) {
      if (v.tagShown) setOpacityNow(v.tag, 0);
      if (v.line) setOpacityNow(v.line, 0);
      v.tagShown = false;
      continue;
    }
    const bool fresh = !v.line;
    placePingLine(v, l.x, g.H, l.ping.color);
    if (fresh && g_reduceMotion) {
      fade(v.line, 1, kStyle.fadeIn, @0);
    } else if (fresh) {
      CABasicAnimation* a = [CABasicAnimation animationWithKeyPath:@"transform.scale.y"];
      a.fromValue = @(ping_lines::kDrawFrom);
      a.toValue = @1;
      a.duration = ping_lines::kDraw;
      a.timingFunction = [CAMediaTimingFunction functionWithName:kCAMediaTimingFunctionEaseOut];
      [v.line addAnimation:a forKey:@"draw"];
    } else if (!v.tagShown) {
      setOpacityNow(v.line, 1);
    }
    const CGPoint tagAt = CGPointMake(toPixel(l.tagX) + v.tagW / 2, toPixel(l.tagY) + kStyle.tagHeight / 2);
    if (!CGPointEqualToPoint(v.tag.position, tagAt)) setPos(v.tag, tagAt);
    if (!v.tagShown) popIn(v.tag, 1, true);
    v.tagShown = true;
    if (ping_lines::Lines::wave(l, t)) pingWave(v, l.ping.color, g.H);
  }
}

// The notes take part of the top edge: what else is there moves down.
void setNoteTop(double top) {
  if (top == g_noteTop) return;
  g_noteTop = top;
  placeFollowTag();
  g_viewSettleUntil = std::max(g_viewSettleUntil, now() + 0.02);
}

// Nothing left to read or draw: the board forgets what it held.
void clearNotes() {
  g_notes.board.layout({}, {}, measureNote);
  dropNotes();
  setNoteTop(0);
}

// Every note to where its item is now, at most 120 times a second, and twice as
// often while one moves by itself. In between a few comparisons.
void layoutNotes(const Geo& g, double t, bool viewMoved) {
  if (g_notes.idle()) return;
  g_notes.tick(t);
  g_notes.deliver(g_host);
  syncField();
  const bool moving = g_notes.moving();
  if (!g.ok) return setNoteFrames(false);
  if (t - g_notesLaidAt < 1.0 / (moving ? 240 : 120) && g_noteSprings.empty()) return;
  // While REAPER drags an item it moves without any other sign of it.
  if (g_reaperDrags) g_reaperDrags = cursor_overlay::mouseHeld();
  if (!viewMoved && !g_notesMoved && !g_reaperDrags && !moving && g_noteSprings.empty() && !g_notes.dirty()) return;
  g_notesLaidAt = t;
  g_notesMoved = false;

  static const note_slips::Measure measure = measureNote;
  static const cursor_overlay::NoteStage::Outline outline = noteOutline;
  g_notes.pass(g_host, g.t0, g.spp, {g.W, g.H, cursor_overlay::pixelScale()}, measure, outline);
  if (!g_notes.changed() && !moving && g_noteSprings.empty() && g_scale == g_noteScale) return;
  g_noteScale = g_scale;
  const auto& looks = g_notes.looks(t, !viewMoved && !g_reaperDrags, g_reduceMotion, g_noteSprings, true);
  [CATransaction begin];
  [CATransaction setDisableActions:YES];
  std::set<std::string> seen;
  int z = 0;
  for (const cursor_overlay::NoteLook* k : looks) {
    seen.insert(k->slip.id);
    placeSlip(*k, z++);
    if (k->slip.id == g_notes.board.editing()) placeField(k->slip);
  }
  for (auto i = g_slips.begin(); i != g_slips.end();) {
    if (seen.count(i->first)) {
      ++i;
    } else if (g_notes.find(i->first)) {  // out of view: its pictures are kept
      i->second.card.hidden = YES;
      ++i;
    } else {
      [i->second.card removeFromSuperlayer];
      i = g_slips.erase(i);
    }
  }
  placeDrop(g);
  [CATransaction commit];
  g_noteSprings.clear();
  setNoteTop(g_notes.topRow());
  setNoteFrames(g_notes.moving());
  if (g_notes.idle()) clearNotes();
}

// ---------- the mouse on notes ----------

// Who gets this event of REAPER's; `p` is in the view when `in`.
note_slips::Owner noteMouse(NSEvent* e, NSPoint p, bool in) {
  using note_slips::Owner;
  note_slips::Board& board = g_notes.board;
  const double t = now();
  // Outside of the arrange there is no note, whatever the coordinates say.
  const NSPoint away = NSMakePoint(-1e6, -1e6);
  switch (e.type) {
    case NSEventTypeLeftMouseDown: {
      constexpr NSEventModifierFlags keys =
          NSEventModifierFlagShift | NSEventModifierFlagControl | NSEventModifierFlagOption | NSEventModifierFlagCommand;
      if (!in) p = away;
      const Owner o = board.press(p.x, p.y, in && !(e.modifierFlags & keys));
      g_reaperDrags = o == Owner::Reaper;
      return o;
    }
    case NSEventTypeRightMouseDown:
    case NSEventTypeOtherMouseDown: {
      if (!in) p = away;
      // Its whole click stays here: over the field it would get REAPER's menu.
      g_noteOtherButton = board.press(p.x, p.y, false) != Owner::Reaper;
      return g_noteOtherButton ? Owner::Slip : Owner::Reaper;
    }
    case NSEventTypeLeftMouseDragged: return board.move(p.x, p.y, true, t);
    case NSEventTypeLeftMouseUp: return board.release(p.x, p.y, t);
    case NSEventTypeMouseMoved:
      if (in) return board.move(p.x, p.y, false, t);
      board.leave();
      return Owner::Reaper;
    default: return g_noteOtherButton ? Owner::Slip : Owner::Reaper;
  }
}

// Every mouse event but the wheel, before REAPER sees it; nil keeps it.
NSEvent* onMouse(NSEvent* e) {
  using note_slips::Owner;
  if (!g_view) return e;
  const bool here = e.window == g_tv.window;
  const NSPoint vp = here ? [g_view convertPoint:e.locationInWindow fromView:nil] : NSMakePoint(-1e6, -1e6);
  const bool in = here && NSPointInRect(vp, g_view.bounds);
  if (!g_notes.empty() || g_noteMouse != Owner::Reaper) {
    g_notePoint = vp;
    g_noteMouse = noteMouse(e, vp, in);
    g_notes.deliver(g_host);
    syncField();
    // REAPER sets its own pointer on every move it sees.
    if (e.type == NSEventTypeMouseMoved && g_noteMouse != Owner::Reaper) {
      [g_noteMouse == Owner::Field ? NSCursor.IBeamCursor : NSCursor.arrowCursor set];
      return nil;
    }
    if (g_noteMouse == Owner::Slip) {
      if (e.type == NSEventTypeLeftMouseDown && !e.window.keyWindow) [e.window makeKeyAndOrderFront:nil];
      return nil;
    }
    if (g_noteMouse == Owner::Field) return e;
  }
  if (e.type == NSEventTypeLeftMouseDown && in) {
    g_clickPending = true;
    g_clickPoint = vp;
  }
  return e;
}

}  // namespace

@implementation ReaMeshNoteField {
  NSUndoManager* _undo;
}

- (instancetype)initWithFrame:(NSRect)frame textContainer:(NSTextContainer*)container {
  if (!(self = [super initWithFrame:frame textContainer:container])) return nil;
  // REAPER's window has an undo manager as well: this one is for the text only.
  _undo = [[NSUndoManager alloc] init];
  self.allowsUndo = YES;
  // Paper is light in a dark REAPER too.
  self.appearance = [NSAppearance appearanceNamed:NSAppearanceNameAqua];
  self.drawsBackground = NO;
  self.insertionPointColor = noteInk(1);
  // The layout manager sets a line one point lower than the pictures have it.
  self.textContainerInset = NSMakeSize(note_slips::kPadX, note_slips::kPadTop - 1);
  self.horizontallyResizable = NO;
  self.verticallyResizable = YES;
  self.richText = NO;
  self.importsGraphics = NO;
  self.usesFindPanel = NO;
  self.continuousSpellCheckingEnabled = NO;
  self.automaticSpellingCorrectionEnabled = NO;
  self.automaticQuoteSubstitutionEnabled = NO;
  self.automaticDashSubstitutionEnabled = NO;
  self.automaticTextReplacementEnabled = NO;
  self.automaticLinkDetectionEnabled = NO;
  self.automaticDataDetectionEnabled = NO;
  self.automaticTextCompletionEnabled = NO;
  if (@available(macOS 14.0, *)) self.inlinePredictionType = NSTextInputTraitTypeNo;
  self.smartInsertDeleteEnabled = NO;
  self.accessibilityLabel = @"Note";
  return self;
}

- (NSUndoManager*)undoManager {
  return _undo;
}

- (void)didChangeText {
  [super didChangeText];
  // What an input method composes is in the field before insertText: sees it.
  if (!g_fieldNote.empty()) g_notes.typed(utf8(fitting(self.string, note_slips::kNoteChars)));
}

- (void)doCommandBySelector:(SEL)command {
  const bool enter = command == @selector(insertNewline:) || command == @selector(insertLineBreak:);
  if (self.hasMarkedText && (enter || command == @selector(cancelOperation:))) {
    [self unmarkText];  // while an input method composes, these end the composition only
  } else if (enter) {
    if (command == @selector(insertNewline:) && !(NSApp.currentEvent.modifierFlags & NSEventModifierFlagShift)) leaveField(true);
    else [self insertText:@"\n" replacementRange:self.selectedRange];
  } else if (command == @selector(cancelOperation:)) {
    leaveField(false);
  } else if (command != @selector(complete:)) {  // its list would hold up REAPER
    [super doCommandBySelector:command];
  }
}

// Typed, pasted, or handed over by an input method: what fits goes in, and
// what is there already stays.
- (void)insertText:(id)string replacementRange:(NSRange)range {
  NSString* text = [string isKindOfClass:NSAttributedString.class] ? [string string] : string;
  text = [text stringByReplacingOccurrencesOfString:@"\r\n" withString:@"\n"];
  text = [text stringByReplacingOccurrencesOfString:@"\r" withString:@"\n"];
  const NSRange over = self.hasMarkedText ? self.markedRange : range.location == NSNotFound ? self.selectedRange : range;
  text = fitting(text, note_slips::kNoteChars - characters(self.string) + characters([self.string substringWithRange:over]));
  if (text.length || over.length) [super insertText:text replacementRange:range];
}

- (void)paste:(id)sender {
  NSString* text = [NSPasteboard.generalPasteboard stringForType:NSPasteboardTypeString];
  if (!text.length) return;
  [self breakUndoCoalescing];
  [self insertText:text replacementRange:self.selectedRange];
  [self breakUndoCoalescing];
}

// Files and items dropped here are REAPER's.
- (NSArray<NSPasteboardType>*)acceptableDragTypes {
  return @[];
}

// The text menu would take the keyboard while it is open.
- (NSMenu*)menuForEvent:(NSEvent*)event {
  return nil;
}

@end

namespace cursor_overlay {

bool attach(void* mainWindow, const Host& host) {
  if (g_attached) return true;
  @autoreleasepool {
    NSView* tv = mainWindow ? findTrackView(mainWindow) : nil;
    if (!tv) {
      if (!g_attachFailedLogged) logf("no track view (main window %p)", mainWindow);
      g_attachFailedLogged = true;
      return false;
    }
    g_host = host;
    g_tv = tv;
    g_scale = tv.window ? tv.window.backingScaleFactor : 2;

    ReaMeshCursorView* v = [[ReaMeshCursorView alloc] initWithFrame:clientFrame()];
    CALayer* root = [CALayer layer];
    root.masksToBounds = YES;
    v.layer = root;  // layer-hosting: AppKit leaves the sublayers alone
    v.wantsLayer = YES;
    root.geometryFlipped = YES;
    v.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    [tv addSubview:v positioned:NSWindowAbove relativeTo:nil];
    g_view = v;
    g_root = root;
    g_markRoot = [CALayer layer];
    g_markRoot.anchorPoint = CGPointZero;
    g_markRoot.geometryFlipped = NO;
    [root addSublayer:g_markRoot];
    // The follow frame sits above the marks and below every cursor; it
    // resizes with the view.
    g_followFrame = [CALayer layer];
    g_followFrame.frame = root.bounds;
    g_followFrame.autoresizingMask = kCALayerWidthSizable | kCALayerHeightSizable;
    g_followFrame.opacity = 0;
    g_followTag = [CALayer layer];
    g_followTag.anchorPoint = CGPointMake(1, 0);
    g_followTag.autoresizingMask = kCALayerMinXMargin;
    g_followTag.contentsScale = g_scale;
    g_followText = [CATextLayer layer];
    g_followText.contentsScale = g_scale;
    [g_followTag addSublayer:g_followText];
    [g_followFrame addSublayer:g_followTag];
    [root addSublayer:g_followFrame];
    g_pingTagRoot = [CALayer layer];
    g_pingTagRoot.anchorPoint = CGPointZero;
    [root addSublayer:g_pingTagRoot];
    g_reduceMotionChecked = 0;

    // Before Core Animation's commit (order 2000000): whatever REAPER did to
    // its view in this pass is on screen in the same frame as our layers.
    g_observer = CFRunLoopObserverCreateWithHandler(
        kCFAllocatorDefault, kCFRunLoopBeforeWaiting | kCFRunLoopExit, true, 1000,
        ^(CFRunLoopObserverRef, CFRunLoopActivity) {
          @autoreleasepool {
            onObserver();
          }
        });
    CFRunLoopAddObserver(CFRunLoopGetMain(), g_observer, kCFRunLoopCommonModes);

    g_mouseMonitor = [NSEvent addLocalMonitorForEventsMatchingMask:NSEventMaskLeftMouseDown | NSEventMaskLeftMouseUp |
                                                                   NSEventMaskLeftMouseDragged | NSEventMaskMouseMoved |
                                                                   NSEventMaskRightMouseDown | NSEventMaskRightMouseUp |
                                                                   NSEventMaskRightMouseDragged | NSEventMaskOtherMouseDown |
                                                                   NSEventMaskOtherMouseUp | NSEventMaskOtherMouseDragged
                                                           handler:^NSEvent*(NSEvent* e) {
                                                             return onMouse(e);
                                                           }];
    g_attached = true;
  }
  return true;
}

void detach() {
  if (!g_attached) return;
  @autoreleasepool {
    if (g_observer) {
      CFRunLoopRemoveObserver(CFRunLoopGetMain(), g_observer, kCFRunLoopCommonModes);
      CFRelease(g_observer);
      g_observer = nullptr;
    }
    if (g_mouseMonitor) [NSEvent removeMonitor:g_mouseMonitor];
    g_mouseMonitor = nil;
    // What was written or ticked off goes out before the notes do.
    g_notes.finish(g_host, true, false);
    g_notes.settle(g_host, now());
    syncField();
    g_notes = {};
    dropNotes();
    [g_noteView removeFromSuperview];
    g_noteView = nil;
    g_noteRoot = nil;
    g_noteDrop = nil;
    g_noteMouse = note_slips::Owner::Reaper;
    g_reaperDrags = g_noteOtherButton = false;
    g_noteTop = 0;
    g_pings.clear();
    g_pingLayers.clear();
    [g_pingView removeFromSuperview];
    g_pingView = nil;
    g_pingTagRoot = nil;
    for (auto& [id, p] : g_peers) {
      p.dragItems.clear();
      p.prims.clear();
    }
    g_peers.clear();
    g_marks.clear();
    g_takes.clear();
    g_takeLayers.clear();
    g_marksDirty = false;
    g_hoverTag = nil;
    g_hoverText = nil;
    g_hoverItem.clear();
    g_hoverLabel.clear();
    g_hoverShown = false;
    g_localIn = false;
    g_markRoot = nil;
    g_followFrame = g_followTag = nil;
    g_followText = nil;
    g_followKey.clear();
    g_followId.clear();
    [g_view removeFromSuperview];
    g_view = nil;
    g_root = nil;
    g_tv = nil;
    g_attached = false;
  }
}

bool draws() { return true; }

void setShowCursors(bool on) {
  if (on == g_showCursors) return;
  g_showCursors = on;
  if (on || !g_attached) return;
  @autoreleasepool {
    for (auto& [id, p] : g_peers) dropLayers(p);
    g_peers.clear();
  }
}

void setFollow(const std::string& id, const std::string& name, const std::string& color) {
  if (!g_attached) return;
  @autoreleasepool {
    const std::string who = name.empty() ? "" : id;
    if (who != g_followId) {
      if (auto it = g_peers.find(g_followId); it != g_peers.end()) setFollowed(it->second, false);
      g_followId = who;
      if (auto it = g_peers.find(g_followId); it != g_peers.end()) setFollowed(it->second, true);
    }
    const std::string key = name.empty() ? "" : name + color;
    if (key == g_followKey) return;
    const bool was = !g_followKey.empty();
    g_followKey = key;
    if (key.empty()) {
      if (was) fade(g_followFrame, 0, kStyle.fadeOut);
      return;
    }
    [CATransaction begin];
    [CATransaction setDisableActions:YES];
    g_followFrame.frame = g_root.bounds;
    g_followFrame.borderWidth = kStyle.followLine;
    g_followFrame.borderColor = parseColor(color).CGColor;
    [CATransaction commit];
    setPill(g_followTag, g_followText, name, color, kStyle.tagFont, kStyle.tagHeight, kStyle.tagPadX);
    placeFollowTag();
    if (!was) fade(g_followFrame, kStyle.followOpacity, kStyle.fadeIn * 2);
  }
}

void setRecordings(const std::vector<Recording>& recs) {
  if (!g_attached) return;
  @autoreleasepool {
    cursor_preview::noteRecordings(g_takes, recs, now());
  }
}

void showPing(const Ping& p) {
  if (!g_attached) return;
  @autoreleasepool {
    if (!g_pingView) {
      ReaMeshCursorView* v = [[ReaMeshCursorView alloc] initWithFrame:g_view.frame];
      CALayer* root = [CALayer layer];
      root.masksToBounds = YES;
      v.layer = root;
      v.wantsLayer = YES;
      root.geometryFlipped = YES;
      v.autoresizingMask = g_view.autoresizingMask;
      [g_tv addSubview:v positioned:NSWindowBelow relativeTo:g_noteView ?: g_view];
      g_pingView = v;
    }
    g_pings.show(p, now());
    glue();
  }
}

void clearPings() {
  g_pings.clear();
  if (!g_attached) return;
  @autoreleasepool {
    glue();
  }
}

void setMarks(const std::vector<Mark>& marks) {
  if (!g_attached) return;
  @autoreleasepool {
    // One around all: on its own, every change below would go to the screen
    // server by itself, which takes seconds for thousands of marks.
    [CATransaction begin];
    std::map<std::string, const Mark*> want;
    for (const Mark& m : marks)
      if (!m.item.empty()) want.emplace(m.item, &m);
    const double t = now();
    for (auto it = g_marks.begin(); it != g_marks.end();) {
      if (want.count(it->first) || t - it->second.lastWanted < kStyle.markLinger) {
        ++it;
        continue;
      }
      fadeAndDrop(it->second.box);
      it = g_marks.erase(it);
      g_marksDirty = true;
    }
    for (const auto& [item, m] : want) {
      auto it = g_marks.find(item);
      if (it == g_marks.end()) {
        MarkState ms;
        ms.m = *m;
        [CATransaction begin];
        [CATransaction setDisableActions:YES];
        ms.box = [CALayer layer];
        ms.box.opacity = 0;
        [g_markRoot insertSublayer:ms.box atIndex:0];
        [CATransaction commit];
        styleMark(ms);
        ms.lastWanted = t;
        g_marks.emplace(item, std::move(ms));
        g_marksDirty = true;
        continue;
      }
      it->second.lastWanted = t;
      if (it->second.m.color != m->color || it->second.m.name != m->name ||
          it->second.m.loading != m->loading) {
        it->second.m = *m;
        styleMark(it->second);
        g_hoverLabel.clear();
      }
    }
    // Called right after the tick applied other people's edits, which move
    // items without touching anything the observer's cheap check watches.
    if (!g_marks.empty()) g_marksDirty = true;
    if (g_marksDirty) glue();
    [CATransaction commit];
  }
}

void update(const Remote& r) {
  if (!g_attached || !g_showCursors || r.id.empty()) return;
  @autoreleasepool {
    auto it = g_peers.find(r.id);
    if (it == g_peers.end()) {
      Peer p;
      p.id = r.id;
      p.color = r.color;
      p.name = r.name;
      it = g_peers.emplace(r.id, std::move(p)).first;
      buildLayers(it->second);
    }
    Peer& p = it->second;
    const double t = now();
    if (r.color != p.color && !r.color.empty()) {
      p.color = r.color;
      p.tagLabel.clear();
      p.edgeLabel.clear();
    }
    if (!r.name.empty()) p.name = r.name;
    refreshTag(p);
    const bool moved = r.t != p.t || r.guid != p.guid || r.fy != p.fy || r.in != p.in;
    // Velocity for the prediction, only between close updates on one track.
    const double dt = t - p.lastMsg;
    if (r.in && p.in && r.guid == p.guid && dt > 0.004 && dt < 0.25) {
      p.vt = 0.5 * p.vt + 0.5 * (r.t - p.t) / dt;
      p.vfy = 0.5 * p.vfy + 0.5 * (r.fy - p.fy) / dt;
      p.predict = moved;
    } else {
      p.vt = p.vfy = 0;
      p.predict = false;
    }
    setPressed(p, r.in && r.down);
    setGlyph(p, r.in ? r.tool : "");
    const bool dragChanged = r.drag.items != p.drag.items || r.drag.dt != p.drag.dt || r.drag.dtr != p.drag.dtr;
    p.drag = r.drag;
    if (dragChanged) p.pendingSpring = true;
    if (cursor_preview::note(p.gest, r, t)) p.pendingSpring = true;
    p.t = r.t;
    p.fy = r.fy;
    p.guid = r.guid;
    p.in = r.in;
    p.lastMsg = t;
    if (moved || r.click) p.lastMove = t;
    p.pendingSpring = p.pendingSpring || moved;
    p.pendingClick = p.pendingClick || r.click;
  }
}

void tick() {
  if (!g_attached) return;
  @autoreleasepool {
    const double t = now();
    if (t - g_reduceMotionChecked > 2) {
      g_reduceMotionChecked = t;
      g_reduceMotion = NSWorkspace.sharedWorkspace.accessibilityDisplayShouldReduceMotion;
    }
    // Network updates that arrived through the timer rather than the
    // observer's pump land here (the observer would catch them before this
    // pass commits anyway).
    glue(true);
    // Other people's edits, and some of REAPER's own, move items without any
    // sign of it: the notes look again before this pass is drawn. A pointer
    // that left the arrange over another window says nothing either.
    g_notesMoved = true;
    NSPoint vp;
    if (g_noteMouse != note_slips::Owner::Reaper && !mouseHeld() && !pointerOver(&vp)) {
      g_notes.board.leave();
      g_noteMouse = note_slips::Owner::Reaper;
    }
    for (auto it = g_peers.begin(); it != g_peers.end();) {
      Peer& p = it->second;
      if (t - p.lastMsg > kStyle.forgetAfter) {
        dropLayers(p);
        it = g_peers.erase(it);
        continue;
      }
      // Gone quiet (or back): lay it out again, the glue pass skips peers
      // without news.
      const bool fresh = t - p.lastMsg <= kStyle.staleAfter;
      if (fresh != p.fresh) {
        p.fresh = fresh;
        p.pendingSpring = true;
      }
      // A finished edge/fade drag waits for its edit on every pass.
      if (cursor_preview::lingering(p.gest)) p.pendingSpring = true;
      updateTag(p, t);
      pruneParts(p, t);
      // A cursor resting a while dims to half; the person we follow never
      // dims.
      const bool idle = p.cursorShown && !p.followed && t - p.lastMove > kStyle.idleDimAfter;
      if (idle != p.idle) {
        fade(p.glyph, idle ? kStyle.idleOpacity : 1, idle ? kStyle.idleFade : kStyle.fadeIn);
        p.idle = idle;
      }
      ++it;
    }
  }
}

bool viewSize(double* w, double* h) {
  if (!g_attached) return false;
  const NSRect b = g_view.bounds;
  *w = b.size.width;
  *h = b.size.height;
  return *w > 0 && *h > 0;
}

double pixelScale() { return 1; }

bool mouseHeld() { return ([NSEvent pressedMouseButtons] & 1) != 0; }

// ---------- what REAPER's own cursor shows ----------
//
// REAPER sets its cursors from the .cur files in its bundle. The cursor it
// shows right now is matched against those files by its pixels (alpha drawn
// at 32 x 32) and hotspot, once per cursor object: REAPER keeps its cursors,
// so after the first sighting it is a table lookup.

struct CursorRef {
  std::string key;
  std::vector<uint8_t> mask;
  NSPoint hot = NSZeroPoint;  // in the 32 x 32 grid
};
std::vector<CursorRef> g_cursorRefs;
bool g_cursorRefsLoaded = false;
NSMapTable<NSCursor*, NSString*>* g_cursorKeys = nil;

std::vector<uint8_t> cursorMask(NSImage* img) {
  std::vector<uint8_t> a(32 * 32, 0);
  if (!img) return a;
  CGContextRef c = CGBitmapContextCreate(a.data(), 32, 32, 8, 32, nullptr, kCGImageAlphaOnly);
  if (!c) return a;
  NSGraphicsContext* g = [NSGraphicsContext graphicsContextWithCGContext:c flipped:NO];
  [NSGraphicsContext saveGraphicsState];
  NSGraphicsContext.currentContext = g;
  [img drawInRect:NSMakeRect(0, 0, 32, 32) fromRect:NSZeroRect operation:NSCompositingOperationCopy fraction:1];
  [NSGraphicsContext restoreGraphicsState];
  CGContextRelease(c);
  for (auto& v : a) v = v >= 128;
  return a;
}

void loadCursorRefs() {
  g_cursorRefsLoaded = true;
  g_cursorKeys = [NSMapTable strongToStrongObjectsMapTable];
  NSString* dir = NSBundle.mainBundle.resourcePath;
  for (const auto& n : cursor_glyphs::kCursorNames) {
    NSString* path = [dir stringByAppendingPathComponent:[NSString stringWithFormat:@"%s.cur", n.file]];
    NSData* data = [NSData dataWithContentsOfFile:path];
    NSImage* img = data ? [[NSImage alloc] initWithData:data] : nil;
    // The hotspot is in the file's first directory entry (bytes 10..13).
    if (!img || data.length < 22) continue;
    const auto* b = static_cast<const uint8_t*>(data.bytes);
    const double w = b[6] ? b[6] : 256, h = b[7] ? b[7] : 256;
    CursorRef r;
    r.key = n.key;
    r.mask = cursorMask(img);
    r.hot = NSMakePoint((b[10] | b[11] << 8) * 32 / w, (b[12] | b[13] << 8) * 32 / h);
    g_cursorRefs.push_back(std::move(r));
  }
  if (g_cursorRefs.empty()) logf("no REAPER cursor files found in %s", dir.UTF8String);
}

std::string keyOfCursor(NSCursor* cur) {
  if (!cur) return "";
  if (!g_cursorRefsLoaded) loadCursorRefs();
  if (NSString* k = [g_cursorKeys objectForKey:cur]) return k.UTF8String;
  std::string key;
  const NSSize sz = cur.image.size;
  if (sz.width > 0 && sz.height > 0) {
    const std::vector<uint8_t> m = cursorMask(cur.image);
    const NSPoint hot = NSMakePoint(cur.hotSpot.x * 32 / sz.width, cur.hotSpot.y * 32 / sz.height);
    int best = 40;  // of 1024 pixels: a rounding difference, never another cursor
    for (const auto& r : g_cursorRefs) {
      if (std::fabs(r.hot.x - hot.x) > 1.5 || std::fabs(r.hot.y - hot.y) > 1.5) continue;
      int diff = 0;
      for (size_t i = 0; i < m.size(); ++i) diff += m[i] != r.mask[i];
      if (diff < best) {
        best = diff;
        key = r.key;
      }
    }
  }
  if (g_cursorKeys.count > 256) [g_cursorKeys removeAllObjects];
  [g_cursorKeys setObject:@(key.c_str()) forKey:cur];
  if (getenv("REAMESH_DEBUG_CURSOR")) logf("cursor %p (%.0fx%.0f) -> '%s'", (__bridge void*)cur, sz.width, sz.height, key.c_str());
  return key;
}

bool sampleLocal(Local* out) {
  if (!g_attached) return false;
  @autoreleasepool {
    *out = Local{};
    const Geo g = readGeo();
    if (!g.ok) return true;
    NSPoint vp = NSZeroPoint;
    const bool over = pointerOver(&vp);
    // Hovering a marked item shows who is editing it.
    if (over != g_localIn || (over && !NSEqualPoints(vp, g_localPoint))) {
      g_localIn = over;
      g_localPoint = vp;
      if (!g_marks.empty() || g_hoverShown) layoutHover();
    }
    // What a note takes is nobody else's business.
    const bool ours = g_noteMouse == note_slips::Owner::Reaper;
    const bool down = over && ours && ([NSEvent pressedMouseButtons] & 1);
    if (!over) return true;
    if (g_clickPending) {
      vp = g_clickPoint;
      out->click = true;
      g_clickPending = false;
    }
    out->in = semanticAt(vp, g, &out->t, &out->guid, &out->fy);
    out->down = out->in && down;
    out->px = vp.x;
    out->py = vp.y;
    if (out->in && ours) out->tool = keyOfCursor(NSCursor.currentCursor);
    const NSEventModifierFlags f = NSEvent.modifierFlags;
    out->mods = ((f & NSEventModifierFlagShift) ? 1 : 0) | ((f & NSEventModifierFlagCommand) ? 2 : 0) |
                ((f & NSEventModifierFlagOption) ? 4 : 0);
  }
  return true;
}

// ---------- notes ----------

// Quitting from the Dock, logging out and the close button of REAPER's window
// are no actions the extension could see. Before REAPER looks for unsaved
// changes, what is being written and what was ticked off become some.
static void watchQuit() {
  static NSUInteger (*quits)(id, SEL, NSApplication*) = nullptr;
  static BOOL (*closes)(id, SEL, NSWindow*) = nullptr;
  const SEL quit = @selector(applicationShouldTerminate:), close = @selector(windowShouldClose:);
  if (const Method m = quits ? nullptr : class_getInstanceMethod([NSApp.delegate class], quit)) {
    quits = reinterpret_cast<decltype(quits)>(method_getImplementation(m));
    method_setImplementation(m, imp_implementationWithBlock(^NSUInteger(id self, NSApplication* app) {
      endNote(true);
      settleNotes();
      return quits(self, quit, app);
    }));
  }
  // SWELL's windows answer it themselves, all of them with this method.
  if (const Method m = closes ? nullptr : class_getInstanceMethod([g_tv.window class], close)) {
    closes = reinterpret_cast<decltype(closes)>(method_getImplementation(m));
    method_setImplementation(m, imp_implementationWithBlock(^BOOL(id self, NSWindow* window) {
      if (self == g_tv.window) {
        endNote(true);
        settleNotes();
      }
      return closes(self, close, window);
    }));
  }
}

void setNotes(const std::vector<Note>& notes, bool show) {
  if (!g_attached) return;
  @autoreleasepool {
    g_notes.set(notes, show);
    if (g_notes.idle()) clearNotes();
    if (g_notes.empty() || g_noteView) return;
    ReaMeshCursorView* v = [[ReaMeshCursorView alloc] initWithFrame:g_view.frame];
    CALayer* root = [CALayer layer];
    root.masksToBounds = YES;
    v.layer = root;
    v.wantsLayer = YES;
    root.geometryFlipped = YES;
    v.autoresizingMask = g_view.autoresizingMask;
    [g_tv addSubview:v positioned:NSWindowBelow relativeTo:g_view];
    g_noteView = v;
    g_noteRoot = root;
    watchQuit();
  }
}

void openNote(const std::string& id) {
  if (!g_attached) return;
  @autoreleasepool {
    g_notes.board.open(id);
    g_notes.deliver(g_host);
    syncField();
  }
}

std::string openedNote() { return g_notes.board.opened(); }

bool editNote(const std::string& id) {
  if (!g_attached) return false;
  @autoreleasepool {
    const bool on = g_notes.edit(g_host, id);
    syncField();
    return on;
  }
}

std::string editedNote() { return g_notes.board.editing(); }

void endNote(bool keep) {
  if (!g_attached) return;
  @autoreleasepool {
    g_notes.finish(g_host, keep, false);
    syncField();
  }
}

void settleNotes() {
  if (!g_attached) return;
  @autoreleasepool {
    g_notes.settle(g_host, now());
    syncField();
  }
}

bool noteInUse() { return g_notes.board.inUse(); }

bool notesMoving() { return g_attached && g_notes.unsettled(); }

NoteSupport noteSupport() { return {g_attached, g_attached}; }

bool isNoteField(void* hwnd) { return !g_fieldNote.empty() && hwnd == (__bridge void*)g_field; }

// The head of SWELL's MSG.
struct SwellMsg {
  void* hwnd;
  unsigned message;
  uintptr_t wParam;
};
constexpr unsigned kWmKeyDown = 0x0100;
constexpr uintptr_t kVkEscape = 0x1B;

int noteKey(void* msg) {
  if (!msg) return 0;
  const auto& m = *static_cast<const SwellMsg*>(msg);
  const bool down = m.message == kWmKeyDown, esc = m.wParam == kVkEscape;
  @autoreleasepool {
    // Esc puts a held note back, and REAPER hears nothing of it until it is up.
    // A release can get lost: the next press is a new one.
    static bool ate = false;
    if (esc && down) {
      NSEvent* e = NSApp.currentEvent;
      ate = g_notes.board.cancel() || (ate && e.type == NSEventTypeKeyDown && e.isARepeat);
    }
    if (esc && ate) {
      ate = down;
      return 1;
    }
    if (!isNoteField(m.hwnd) || g_field.window.firstResponder != g_field) return 0;
    // -1 hands a key to the field, and -10 hands Esc over without REAPER
    // looking at it. Undo is an entry of REAPER's menu: done here.
    if (esc) return -10;
    const NSEventModifierFlags f = NSApp.currentEvent.modifierFlags;
    if (m.wParam != 'Z' || !(f & NSEventModifierFlagCommand)) return -1;
    if (down && (f & NSEventModifierFlagShift)) [g_field.undoManager redo];
    else if (down) [g_field.undoManager undo];
  }
  return 1;
}

}  // namespace cursor_overlay
