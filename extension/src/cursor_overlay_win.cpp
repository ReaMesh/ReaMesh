// Windows cursor layer: DirectComposition visuals on top of REAPER's track view
// (see cursor_overlay.h), the counterpart of cursor_overlay_mac.mm with the same
// style table, so both platforms look alike. Draws other people's cursors, an
// outline around every item someone else is editing and, below those, the notes.
//
// The visual tree is bound to the track view itself as a topmost composition
// target: there is no window of our own, so input keeps going to REAPER and the
// tree is clipped like the track view (a floating window on top covers it). The
// clicks a note takes are kept from REAPER by the subclass, and only the note
// being written has a window: the popup with its text field.
// Content is drawn with Direct2D/DirectWrite into composition surfaces at the
// window's DPI, once per look.
//
// Motion is split in two, as on the Mac:
//  - each visual's offset is the exact pixel of the peer's semantic spot under
//    the current zoom/scroll. It is rewritten right after REAPER's own WM_PAINT
//    of the track view (a window subclass) and committed there, so it lands in
//    the frame REAPER repaints;
//  - each network update starts a critically damped spring on top, as a
//    translate transform played by the compositor from cubic segments. It
//    keeps moving at display rate even while REAPER's main thread is busy.
// DirectComposition can't report where an animation is now, so every animated
// value is also a Curve evaluated here; a new animation starts from the old
// one's current value and velocity, like Core Animation's presentation layer.
//
// Everything here runs on REAPER's main thread.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <d2d1_1.h>
#include <d2d1_1helper.h>
#include <d2d1effects.h>
#include <d3d11.h>
#include <dcomp.h>
#include <dwrite.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <cwctype>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "cursor_glyphs.h"
#include "cursor_overlay.h"
#include "cursor_preview.h"
#include "note_stage.h"
#include "ping_lines.h"

using Microsoft::WRL::ComPtr;

namespace {

constexpr double kPi = 3.14159265358979323846;

// ---------- every visual parameter, in one table (as cursor_overlay_mac.mm) ----------
//
// Lengths are in DIPs (1/96 inch, the Mac's points); the layer multiplies them
// by the track view's DPI scale.

struct Style {
  double pointerSize;
  double pointerNotch;
  double tipRadius, wingRadius, notchRadius;
  double outline;
  double morph;
  double shadowOpacity;
  double shadowRadius;
  double shadowOffsetY;
  double tagFont;
  double tagHeight;
  double tagPadX;
  double tagDX, tagDY;
  double tagIdleAfter;
  double tagFadeOut, tagFadeIn;
  double tagStiffness;
  double springStiffness;
  double predictLead, predictMax, predictStopAfter;
  double jumpCrossfade, crossfade;
  double fadeIn, fadeOut;
  double appearScale;
  double pressedScale, pressDuration;
  double idleDimAfter, idleOpacity, idleFade;
  double staleAfter;
  double forgetAfter;
  double rippleRadius, rippleLine, rippleScaleFrom, rippleScaleTo, rippleOpacity, rippleDuration;
  double edgeInset, edgeHeight, edgeFont, edgePadX, edgeArrow, edgeOpacity;
  double dragLine, dragDash, dragGap, dragFill;
  double fadeLine, fadeFill;
  double takeFill, takeDot, takeDotInset;
  double followLine, followOpacity, followTagInset;
  double markLine, markRadius, markDim, markLinger, markFadeIn, markFadeOut;
  double markTagFont, markTagHeight, markTagPadX, markTagGap;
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

// ---------- basics ----------

double now() {
  static const double freq = [] {
    LARGE_INTEGER f{};
    QueryPerformanceFrequency(&f);
    return static_cast<double>(f.QuadPart);
  }();
  LARGE_INTEGER c{};
  QueryPerformanceCounter(&c);
  return static_cast<double>(c.QuadPart) / freq;
}

void trace(const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  fprintf(stderr, "[reamesh-cursor] ");
  vfprintf(stderr, fmt, ap);
  fprintf(stderr, "\n");
  va_end(ap);
}

// DIPs to the track view's pixels.
double g_scale = 1;
double S(double dip) { return dip * g_scale; }

struct Pt {
  double x = 0, y = 0;
};
struct Box {
  double x = 0, y = 0, w = 0, h = 0;
};
bool samePoint(Pt a, Pt b) { return std::fabs(a.x - b.x) < 0.01 && std::fabs(a.y - b.y) < 0.01; }
bool boxContains(const Box& r, Pt p) { return p.x >= r.x && p.x < r.x + r.w && p.y >= r.y && p.y < r.y + r.h; }

struct Rgb {
  float r = 0, g = 0, b = 0;
};

Rgb parseColor(const std::string& hex) {
  unsigned v = 0x4c8bf5;
  if (hex.size() == 7 && hex[0] == '#') v = static_cast<unsigned>(strtoul(hex.c_str() + 1, nullptr, 16));
  return {((v >> 16) & 255) / 255.0f, ((v >> 8) & 255) / 255.0f, (v & 255) / 255.0f};
}

Rgb inkOn(const std::string& hex) {
  const Rgb c = parseColor(hex);
  return cursor_overlay::isLight(c.r, c.g, c.b) ? Rgb{0.1f, 0.1f, 0.1f} : Rgb{1, 1, 1};
}

D2D1_COLOR_F rgba(Rgb c, double a = 1) { return D2D1::ColorF(c.r, c.g, c.b, static_cast<float>(a)); }

std::wstring widen(const std::string& s) {
  if (s.empty()) return {};
  const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
  std::wstring w(n > 0 ? n : 0, L'\0');
  if (n > 0) MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
  return w;
}

std::string narrow(const std::wstring& w) {
  if (w.empty()) return {};
  const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
  std::string s(n > 0 ? n : 0, '\0');
  if (n > 0) WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
  return s;
}

// ---------- animated values ----------

// Core Animation's timing curves (cubic Bézier from 0,0 to 1,1).
struct Bezier {
  double x1, y1, x2, y2;
  static double at(double p1, double p2, double s) {
    const double m = 1 - s;
    return 3 * m * m * s * p1 + 3 * m * s * s * p2 + s * s * s;
  }
  static double d(double p1, double p2, double s) {
    const double m = 1 - s;
    return 3 * m * m * p1 + 6 * m * s * (p2 - p1) + 3 * s * s * (1 - p2);
  }
  double param(double u) const {
    double lo = 0, hi = 1;
    for (int i = 0; i < 24; ++i) {
      const double mid = (lo + hi) / 2;
      (at(x1, x2, mid) < u ? lo : hi) = mid;
    }
    return (lo + hi) / 2;
  }
  double value(double u) const { return at(y1, y2, param(u)); }
  double slope(double u) const {
    const double s = std::clamp(param(u), 1e-3, 1 - 1e-3);
    return d(y1, y2, s) / std::max(d(x1, x2, s), 1e-9);
  }
};
constexpr Bezier kEaseOut{0, 0, 0.58, 1};
constexpr Bezier kEven{0.25, 0.25, 0.75, 0.75};

// One animated scalar, evaluable here at any time.
struct Curve {
  enum Kind { Const, Spring, Ease, Keys } kind = Const;
  double start = 0;
  double a = 0, b = 0;         // Const: a. Spring: offset a, velocity b. Ease: a -> b.
  double w = 0;                // Spring: sqrt(stiffness / mass)
  double delay = 0, dur = 0;   // Ease: holds at a for delay, then runs dur
  const Bezier* timing = nullptr;
  std::vector<std::pair<double, double>> keys;  // Keys: (s from start, value), linear between

  static Curve constant(double v) {
    Curve c;
    c.a = v;
    return c;
  }
  // A critically damped spring (mass 1) from offset x0 at velocity v0 to 0.
  static Curve spring(double t, double x0, double v0, double stiffness) {
    const double w = std::sqrt(stiffness);
    if (std::fabs(x0) < 0.05 && std::fabs(v0) < 0.5) return constant(0);
    Curve c;
    c.kind = Spring;
    c.start = t;
    c.a = x0;
    c.b = v0;
    c.w = w;
    const double k = std::fabs(v0 + w * x0);
    double T = 0;
    while (T < 2 && (std::fabs(x0) + k * T) * std::exp(-w * T) > 0.05) T += 0.01;
    c.dur = T;
    return c;
  }
  static Curve ease(double t, double from, double to, double dur, const Bezier& tm, double delay = 0) {
    if (dur <= 0) return constant(to);
    Curve c;
    c.kind = Ease;
    c.start = t;
    c.a = from;
    c.b = to;
    c.dur = dur;
    c.delay = delay;
    c.timing = &tm;
    return c;
  }
  double end() const {
    switch (kind) {
      case Spring: return start + dur;
      case Ease: return start + delay + dur;
      case Keys: return keys.empty() ? start : start + keys.back().first;
      default: return start;
    }
  }
  double last() const {
    switch (kind) {
      case Spring: return 0;
      case Ease: return b;
      case Keys: return keys.empty() ? a : keys.back().second;
      default: return a;
    }
  }
  double value(double t) const {
    const double s = t - start;
    switch (kind) {
      case Spring: {
        if (s <= 0) return a;
        if (s >= dur) return 0;
        return (a + (b + w * a) * s) * std::exp(-w * s);
      }
      case Ease: {
        const double u = s - delay;
        if (u <= 0) return a;
        if (u >= dur) return b;
        return a + (b - a) * timing->value(u / dur);
      }
      case Keys: {
        if (keys.empty()) return a;
        if (s <= keys.front().first) return keys.front().second;
        for (size_t i = 1; i < keys.size(); ++i)
          if (s < keys[i].first) {
            const auto& [t0, v0] = keys[i - 1];
            const auto& [t1, v1] = keys[i];
            return t1 > t0 ? v0 + (v1 - v0) * (s - t0) / (t1 - t0) : v1;
          }
        return keys.back().second;
      }
      default: return a;
    }
  }
  double slope(double t) const {
    const double s = t - start;
    switch (kind) {
      case Spring: {
        if (s < 0 || s >= dur) return s < 0 ? b : 0;
        const double c = b + w * a;
        return (b - w * c * s) * std::exp(-w * s);
      }
      case Ease: {
        const double u = s - delay;
        if (u < 0 || u >= dur) return 0;
        return (b - a) * timing->slope(u / dur) / dur;
      }
      case Keys: {
        for (size_t i = 1; i < keys.size(); ++i)
          if (s >= keys[i - 1].first && s < keys[i].first)
            return (keys[i].second - keys[i - 1].second) / (keys[i].first - keys[i - 1].first);
        return 0;
      }
      default: return 0;
    }
  }
};

// ---------- the composition device ----------

using CreateDevice2Fn = HRESULT(WINAPI*)(IUnknown*, REFIID, void**);

ComPtr<ID2D1Factory1> g_d2dFactory;
ComPtr<IDWriteFactory> g_dw;
ComPtr<ID3D11Device> g_d3d;
ComPtr<ID2D1Device> g_d2d;
ComPtr<ID2D1DeviceContext> g_rec;  // records shadow sources
ComPtr<IDCompositionDesktopDevice> g_dev;
ComPtr<IDCompositionTarget> g_target;
ComPtr<IDCompositionVisual2> g_rootV, g_markV, g_noteV;
ComPtr<IDCompositionVisual2> g_pingV, g_pingTagV;  // the lines of the pings, and their name tags
bool g_dirty = false;  // something changed since the last Commit
bool g_lost = false;   // a draw failed: rebuild on the next tick

void commit() {
  if (!g_dirty || !g_dev) return;
  g_dirty = false;
  if (FAILED(g_dev->Commit())) g_lost = true;
}

// The compositor's animation for a curve, from time t on; null when the curve
// stands still (the caller sets its final value).
ComPtr<IDCompositionAnimation> animationOf(const Curve& c, double t) {
  if (c.kind == Curve::Const || t >= c.end()) return nullptr;
  ComPtr<IDCompositionAnimation> an;
  if (FAILED(g_dev->CreateAnimation(&an))) return nullptr;
  double off = 0, s = t;
  if (c.kind == Curve::Keys) {
    for (size_t i = 1; i < c.keys.size(); ++i) {
      const double k0 = c.start + c.keys[i - 1].first, k1 = c.start + c.keys[i].first;
      if (k1 <= s || k1 <= k0) continue;
      const double from = std::max(s, k0);
      const double sl = (c.keys[i].second - c.keys[i - 1].second) / (k1 - k0);
      an->AddCubic(off, static_cast<float>(c.value(from)), static_cast<float>(sl), 0, 0);
      off += k1 - from;
      s = k1;
    }
  } else {
    if (c.kind == Curve::Ease && s < c.start + c.delay) {
      an->AddCubic(0, static_cast<float>(c.a), 0, 0, 0);
      off = c.start + c.delay - s;
      s = c.start + c.delay;
    }
    // Hermite pieces with the curve's exact slopes: indistinguishable from the
    // curve at this length.
    const double end = c.end();
    while (s < end - 1e-9) {
      const double e = std::min(end, s + 1.0 / 40), h = e - s;
      const double p0 = c.value(s), p1 = c.value(e), m0 = c.slope(s), m1 = c.slope(e);
      const double q = 3 * (p1 - p0) / (h * h) - (2 * m0 + m1) / h;
      const double k = 2 * (p0 - p1) / (h * h * h) + (m0 + m1) / (h * h);
      an->AddCubic(off, static_cast<float>(p0), static_cast<float>(m0), static_cast<float>(q), static_cast<float>(k));
      off += h;
      s = e;
    }
  }
  an->End(off, static_cast<float>(c.last()));
  return an;
}

template <class SetValue, class SetAnim>
void bindCurve(const Curve& c, double t, SetValue setValue, SetAnim setAnim) {
  if (ComPtr<IDCompositionAnimation> an = animationOf(c, t)) setAnim(an.Get());
  else setValue(static_cast<float>(c.kind == Curve::Const ? c.a : c.last()));
  g_dirty = true;
}

// ---------- nodes: one visual each, with its content and animations ----------
//
// v carries the model offset (pixels), the transforms (scale about a centre,
// optional rotation, the spring offset) and the opacity; c is a child that
// shows the drawn surface, shifted so the content's anchor sits at v's origin.

struct Node {
  ComPtr<IDCompositionVisual2> parent, v, c;
  ComPtr<IDCompositionEffectGroup> fx;
  ComPtr<IDCompositionTranslateTransform> tr;
  ComPtr<IDCompositionScaleTransform> sc;
  ComPtr<IDCompositionRotateTransform> rot;
  ComPtr<IDCompositionSurface> surf;
  int sw = 0, sh = 0;  // surface pixels
  Curve dx = Curve::constant(0), dy = Curve::constant(0);
  Curve sx = Curve::constant(1), sy = Curve::constant(1), op = Curve::constant(1);
  double ox = 0, oy = 0;  // model offset, px
  bool placed = false;    // the offset was set at least once
  double cx = -1, cy = -1, angle = 0;  // scale centre, rotation (degrees)
  double w = 0;           // drawn width, DIP (pills)
  std::string look;       // what the content shows; skips identical redraws
  explicit operator bool() const { return v != nullptr; }
};

enum class Z { Top, Bottom, Below };

Node makeNode(IDCompositionVisual2* parent, Z z = Z::Top, IDCompositionVisual2* ref = nullptr, bool rotate = false) {
  Node n;
  if (!g_dev || !parent) return n;
  bool ok = SUCCEEDED(g_dev->CreateVisual(&n.v)) && SUCCEEDED(g_dev->CreateVisual(&n.c)) &&
            SUCCEEDED(g_dev->CreateEffectGroup(&n.fx)) && SUCCEEDED(g_dev->CreateTranslateTransform(&n.tr)) &&
            SUCCEEDED(g_dev->CreateScaleTransform(&n.sc));
  if (ok && rotate) ok = SUCCEEDED(g_dev->CreateRotateTransform(&n.rot));
  ComPtr<IDCompositionTransform> group;
  if (ok) {
    // Applied in order: scale about the centre, rotate, then the spring offset.
    IDCompositionTransform* parts[3] = {n.sc.Get(), n.tr.Get(), nullptr};
    if (rotate) parts[1] = n.rot.Get(), parts[2] = n.tr.Get();
    ok = SUCCEEDED(g_dev->CreateTransformGroup(parts, rotate ? 3 : 2, &group));
  }
  if (ok) {
    n.v->SetTransform(group.Get());
    n.v->SetEffect(n.fx.Get());
    ok = SUCCEEDED(n.v->AddVisual(n.c.Get(), FALSE, nullptr));
  }
  if (ok) {
    // TRUE with no reference: below every sibling; FALSE: above every one.
    switch (z) {
      case Z::Top: ok = SUCCEEDED(parent->AddVisual(n.v.Get(), FALSE, nullptr)); break;
      case Z::Bottom: ok = SUCCEEDED(parent->AddVisual(n.v.Get(), TRUE, nullptr)); break;
      case Z::Below: ok = SUCCEEDED(parent->AddVisual(n.v.Get(), FALSE, ref)); break;
    }
  }
  if (!ok) {
    g_lost = true;
    return Node{};
  }
  n.parent = parent;
  g_dirty = true;
  return n;
}

void dropNode(Node& n) {
  if (n.parent && n.v) n.parent->RemoveVisual(n.v.Get());
  n = Node{};
  g_dirty = true;
}

// Visuals to remove once their last animation has played.
struct Doomed {
  ComPtr<IDCompositionVisual2> parent, v;
  double at = 0;
};
std::vector<Doomed> g_doomed;

void dropLater(Node& n, double at) {
  if (n.parent && n.v) g_doomed.push_back({n.parent, n.v, at});
  n = Node{};
}

void sweepDoomed(double t) {
  // All in one go: a project that has finished loading drops thousands at once.
  std::erase_if(g_doomed, [t](const Doomed& d) {
    if (t < d.at) return false;
    d.parent->RemoveVisual(d.v.Get());
    return g_dirty = true;
  });
}

void bindMove(Node& n, double t) {
  bindCurve(n.dx, t, [&](float f) { n.tr->SetOffsetX(f); }, [&](IDCompositionAnimation* a) { n.tr->SetOffsetX(a); });
  bindCurve(n.dy, t, [&](float f) { n.tr->SetOffsetY(f); }, [&](IDCompositionAnimation* a) { n.tr->SetOffsetY(a); });
}
void bindScale(Node& n, double t) {
  bindCurve(n.sx, t, [&](float f) { n.sc->SetScaleX(f); }, [&](IDCompositionAnimation* a) { n.sc->SetScaleX(a); });
  bindCurve(n.sy, t, [&](float f) { n.sc->SetScaleY(f); }, [&](IDCompositionAnimation* a) { n.sc->SetScaleY(a); });
}
void bindOpacity(Node& n, double t) {
  bindCurve(n.op, t, [&](float f) { n.fx->SetOpacity(f); }, [&](IDCompositionAnimation* a) { n.fx->SetOpacity(a); });
}

void setOpacityNow(Node& n, double v) {
  if (!n) return;
  n.op = Curve::constant(v);
  bindOpacity(n, now());
}

// The model offset jumps; running springs keep riding on top.
void setPos(Node& n, Pt p) {
  if (!n || (n.placed && n.ox == p.x && n.oy == p.y)) return;
  n.placed = true;
  n.ox = p.x;
  n.oy = p.y;
  n.v->SetOffsetX(static_cast<float>(p.x));
  n.v->SetOffsetY(static_cast<float>(p.y));
  g_dirty = true;
}

// Additive spring from `from` to `to`: the model jumps, the offset (plus
// whatever was still moving) decays in the compositor.
void springTo(Node& n, Pt from, Pt to, double stiffness) {
  if (!n) return;
  const double t = now();
  n.dx = Curve::spring(t, n.dx.value(t) + from.x - to.x, n.dx.slope(t), stiffness);
  n.dy = Curve::spring(t, n.dy.value(t) + from.y - to.y, n.dy.slope(t), stiffness);
  setPos(n, to);
  bindMove(n, t);
}

// Drops the position springs (fades and scaling stay).
void snapTo(Node& n, Pt p) {
  if (!n) return;
  n.dx = n.dy = Curve::constant(0);
  setPos(n, p);
  bindMove(n, now());
}

// Where a node shows right now, springs included.
Pt shownAt(const Node& n, double t) { return {n.ox + n.dx.value(t), n.oy + n.dy.value(t)}; }

constexpr double kFromNow = -1;  // "start from the current value"

void fade(Node& n, double to, double dur, double from = kFromNow) {
  if (!n) return;
  const double t = now();
  n.op = Curve::ease(t, from == kFromNow ? n.op.value(t) : from, to, dur, kEaseOut);
  bindOpacity(n, t);
}

// A uniform scale about the node's scale centre.
void scaleTo(Node& n, double to, double dur, double from = kFromNow) {
  if (!n) return;
  const double t = now();
  n.sx = Curve::ease(t, from == kFromNow ? n.sx.value(t) : from, to, dur, kEaseOut);
  n.sy = n.sx;
  bindScale(n, t);
}

void setScaleCentre(Node& n, double x, double y) {
  if (!n || (n.cx == x && n.cy == y)) return;
  n.cx = x;
  n.cy = y;
  n.sc->SetCenterX(static_cast<float>(x));
  n.sc->SetCenterY(static_cast<float>(y));
  g_dirty = true;
}

// ---------- drawing ----------

ComPtr<ID2D1StrokeStyle> g_roundJoin, g_dashed;
ComPtr<ID2D1PathGeometry> g_edgeArrow;
std::map<std::pair<int, int>, ComPtr<IDWriteTextFormat>> g_formats;  // by size * 10 and weight
double g_capPerEm = 0.7;                              // Segoe UI Semibold cap height / em

// A small triangle pointing along +x, centred on (0,0).
ID2D1PathGeometry* edgeArrowGeometry() {
  if (g_edgeArrow || !g_d2dFactory) return g_edgeArrow.Get();
  const float a = static_cast<float>(kStyle.edgeArrow / 2);
  ComPtr<ID2D1PathGeometry> g;
  ComPtr<ID2D1GeometrySink> s;
  if (FAILED(g_d2dFactory->CreatePathGeometry(&g)) || FAILED(g->Open(&s))) return nullptr;
  s->BeginFigure(D2D1::Point2F(-a * 0.8f, -a), D2D1_FIGURE_BEGIN_FILLED);
  s->AddLine(D2D1::Point2F(a, 0));
  s->AddLine(D2D1::Point2F(-a * 0.8f, a));
  s->EndFigure(D2D1_FIGURE_END_CLOSED);
  if (FAILED(s->Close())) return nullptr;
  g_edgeArrow = g;
  return g_edgeArrow.Get();
}

ID2D1StrokeStyle* roundJoin() {
  if (!g_roundJoin && g_d2dFactory) {
    D2D1_STROKE_STYLE_PROPERTIES p = D2D1::StrokeStyleProperties();
    p.lineJoin = D2D1_LINE_JOIN_ROUND;
    g_d2dFactory->CreateStrokeStyle(p, nullptr, 0, &g_roundJoin);
  }
  return g_roundJoin.Get();
}

ID2D1StrokeStyle* dashed() {
  if (!g_dashed && g_d2dFactory) {
    // Dash lengths are in units of the line width.
    const float dashes[2] = {static_cast<float>(kStyle.dragDash / kStyle.dragLine),
                             static_cast<float>(kStyle.dragGap / kStyle.dragLine)};
    D2D1_STROKE_STYLE_PROPERTIES p = D2D1::StrokeStyleProperties();
    p.dashStyle = D2D1_DASH_STYLE_CUSTOM;
    p.lineJoin = D2D1_LINE_JOIN_ROUND;
    g_d2dFactory->CreateStrokeStyle(p, dashes, 2, &g_dashed);
  }
  return g_dashed.Get();
}

IDWriteTextFormat* textFormat(double size, DWRITE_FONT_WEIGHT weight = DWRITE_FONT_WEIGHT_SEMI_BOLD) {
  const std::pair<int, int> key(static_cast<int>(std::lround(size * 10)), weight);
  auto it = g_formats.find(key);
  if (it != g_formats.end()) return it->second.Get();
  ComPtr<IDWriteTextFormat> f;
  if (!g_dw || FAILED(g_dw->CreateTextFormat(L"Segoe UI", nullptr, weight, DWRITE_FONT_STYLE_NORMAL,
                                             DWRITE_FONT_STRETCH_NORMAL, static_cast<float>(size), L"", &f)))
    return nullptr;
  f->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
  g_formats[key] = f;
  return f.Get();
}

void readCapHeight() {
  ComPtr<IDWriteFontCollection> fonts;
  ComPtr<IDWriteFontFamily> family;
  ComPtr<IDWriteFont> font;
  UINT32 index = 0;
  BOOL exists = FALSE;
  if (!g_dw || FAILED(g_dw->GetSystemFontCollection(&fonts)) ||
      FAILED(fonts->FindFamilyName(L"Segoe UI", &index, &exists)) || !exists ||
      FAILED(fonts->GetFontFamily(index, &family)) ||
      FAILED(family->GetFirstMatchingFont(DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_FONT_STRETCH_NORMAL,
                                          DWRITE_FONT_STYLE_NORMAL, &font)))
    return;
  DWRITE_FONT_METRICS m{};
  font->GetMetrics(&m);
  if (m.designUnitsPerEm > 0 && m.capHeight > 0) g_capPerEm = static_cast<double>(m.capHeight) / m.designUnitsPerEm;
}

// Starts drawing a node's content: w x h DIP with `margin` DIP free on every
// side, the point (ax, ay) of the content at the node's origin. The context
// draws in DIPs from the content's top-left; nullptr when it can't.
ID2D1DeviceContext* beginDraw(Node& n, double w, double h, double margin, double ax = 0, double ay = 0) {
  if (!n) return nullptr;
  const int m = static_cast<int>(std::ceil(margin * g_scale));
  const int needW = std::clamp(static_cast<int>(std::ceil(w * g_scale)) + 2 * m, 1, 16384);
  const int needH = std::clamp(static_cast<int>(std::ceil(h * g_scale)) + 2 * m, 1, 16384);
  // Surfaces come in steps of 64 pixels and the unused rest stays clear, so a
  // box that resizes while the view zooms is drawn again, not reallocated.
  if (!n.surf || needW > n.sw || needH > n.sh || n.sw > 2 * needW + 64 || n.sh > 2 * needH + 64) {
    const int pw = std::min((needW + 63) & ~63, 16384), ph = std::min((needH + 63) & ~63, 16384);
    n.surf.Reset();
    if (FAILED(g_dev->CreateSurface(pw, ph, DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_ALPHA_MODE_PREMULTIPLIED, &n.surf))) {
      g_lost = true;
      return nullptr;
    }
    n.sw = pw;
    n.sh = ph;
    n.c->SetContent(n.surf.Get());
  }
  n.c->SetOffsetX(static_cast<float>(-m - std::round(ax * g_scale)));
  n.c->SetOffsetY(static_cast<float>(-m - std::round(ay * g_scale)));
  ID2D1DeviceContext* dc = nullptr;
  POINT off{};
  if (FAILED(n.surf->BeginDraw(nullptr, __uuidof(ID2D1DeviceContext), reinterpret_cast<void**>(&dc), &off))) {
    g_lost = true;
    return nullptr;
  }
  dc->SetDpi(static_cast<float>(96 * g_scale), static_cast<float>(96 * g_scale));
  dc->SetTransform(D2D1::Matrix3x2F::Identity());
  // The surface may sit inside a larger atlas: clear just our pixels.
  const float x0 = static_cast<float>(off.x / g_scale), y0 = static_cast<float>(off.y / g_scale);
  dc->PushAxisAlignedClip(D2D1::RectF(x0, y0, x0 + static_cast<float>(n.sw / g_scale), y0 + static_cast<float>(n.sh / g_scale)),
                          D2D1_ANTIALIAS_MODE_ALIASED);
  dc->Clear(D2D1::ColorF(0, 0, 0, 0));
  dc->PopAxisAlignedClip();
  dc->SetTransform(D2D1::Matrix3x2F::Translation(x0 + static_cast<float>(m / g_scale), y0 + static_cast<float>(m / g_scale)));
  dc->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
  dc->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
  return dc;
}

void endDraw(Node& n, ID2D1DeviceContext* dc) {
  dc->Release();
  if (FAILED(n.surf->EndDraw())) g_lost = true;
  g_dirty = true;
}

ComPtr<ID2D1SolidColorBrush> brush(ID2D1DeviceContext* dc, D2D1_COLOR_F c) {
  ComPtr<ID2D1SolidColorBrush> b;
  dc->CreateSolidColorBrush(c, &b);
  return b;
}

// A soft drop shadow of `g`, like a Core Animation shadowPath.
void drawShadow(ID2D1DeviceContext* dc, ID2D1Geometry* g, double opacity, double radius = kStyle.shadowRadius,
                double offsetY = kStyle.shadowOffsetY) {
  if (!g_rec || !g) return;
  ComPtr<ID2D1CommandList> cl;
  if (FAILED(g_rec->CreateCommandList(&cl))) return;
  g_rec->SetTarget(cl.Get());
  g_rec->BeginDraw();
  g_rec->SetTransform(D2D1::Matrix3x2F::Identity());
  if (ComPtr<ID2D1SolidColorBrush> b = brush(g_rec.Get(), D2D1::ColorF(0, 0, 0, 1))) g_rec->FillGeometry(g, b.Get());
  const HRESULT hr = g_rec->EndDraw();
  g_rec->SetTarget(nullptr);
  if (FAILED(hr) || FAILED(cl->Close())) return;
  ComPtr<ID2D1Effect> fx;
  if (FAILED(dc->CreateEffect(CLSID_D2D1Shadow, &fx))) return;
  fx->SetInput(0, cl.Get());
  // Core Animation's shadowRadius is about two standard deviations.
  fx->SetValue(D2D1_SHADOW_PROP_BLUR_STANDARD_DEVIATION, static_cast<float>(radius / 2));
  fx->SetValue(D2D1_SHADOW_PROP_COLOR, D2D1::Vector4F(0, 0, 0, static_cast<float>(opacity)));
  D2D1_MATRIX_3X2_F m{};
  dc->GetTransform(&m);
  dc->SetTransform(D2D1::Matrix3x2F::Translation(0, static_cast<float>(offsetY)) * m);
  dc->DrawImage(fx.Get());
  dc->SetTransform(m);
}

std::string scaleKey() {
  char b[32];
  snprintf(b, sizeof b, "@%.3f", g_scale);
  return b;
}

// The pointer glyph (cursor_glyphs.h) as its morph stands at time t: per
// glyph layer the white edges of its parts, then their fills, over one soft
// shadow. While a morph runs the layer's timer draws it again every frame;
// DirectComposition can't animate a shape itself.
ComPtr<ID2D1PathGeometry> partGeometry(const float* pts) {
  ComPtr<ID2D1PathGeometry> g;
  ComPtr<ID2D1GeometrySink> s;
  if (!g_d2dFactory || FAILED(g_d2dFactory->CreatePathGeometry(&g)) || FAILED(g->Open(&s))) return nullptr;
  s->BeginFigure(D2D1::Point2F(pts[0], pts[1]), D2D1_FIGURE_BEGIN_FILLED);
  for (int i = 1; i < cursor_glyphs::kPoints; ++i) s->AddLine(D2D1::Point2F(pts[2 * i], pts[2 * i + 1]));
  s->EndFigure(D2D1_FIGURE_END_CLOSED);
  if (FAILED(s->Close())) return nullptr;
  return g;
}

// Room around the hotspot every glyph fits in, DIP.
constexpr double kGlyphLeft = 16, kGlyphTop = 16, kGlyphRight = 24, kGlyphBottom = 24;

void drawGlyph(Node& n, const cursor_glyphs::Morph& m, const std::string& color, double t) {
  const bool running = m.running(t);
  char key[64];
  snprintf(key, sizeof key, "glyph%d|%s|%.4f", m.glyph, color.c_str(), running ? t : -1.0);
  const std::string look = key + scaleKey();
  if (n.look == look) return;
  const double u = m.progress(t);
  struct Part {
    ComPtr<ID2D1PathGeometry> g;
    cursor_glyphs::Look look;
    double op;
    int layer;
  };
  std::vector<Part> parts;
  int layers = 0;
  for (const auto& sl : m.slots) {
    float pts[cursor_glyphs::kPoints * 2];
    Part pt;
    cursor_glyphs::Morph::current(sl, u, pts, &pt.look, &pt.op);
    if (pt.op <= 0.002) continue;
    for (int i = 0; i < cursor_glyphs::kPoints * 2; i += 2) {
      pts[i] += static_cast<float>(kGlyphLeft);
      pts[i + 1] += static_cast<float>(kGlyphTop);
    }
    pt.g = partGeometry(pts);
    if (!pt.g) return;
    pt.layer = m.drawLayer(sl, t);
    layers = std::max(layers, pt.layer + 1);
    parts.push_back(pt);
  }
  ID2D1DeviceContext* dc = beginDraw(n, kGlyphLeft + kGlyphRight, kGlyphTop + kGlyphBottom, 6, kGlyphLeft, kGlyphTop);
  if (!dc) return;
  std::vector<ID2D1Geometry*> all;
  for (const Part& pt : parts)
    if (pt.look.white < 0.5) all.push_back(pt.g.Get());
  ComPtr<ID2D1GeometryGroup> group;
  if (!all.empty() && SUCCEEDED(g_d2dFactory->CreateGeometryGroup(D2D1_FILL_MODE_WINDING, all.data(),
                                                                  static_cast<UINT32>(all.size()), &group)))
    drawShadow(dc, group.Get(), kStyle.shadowOpacity);
  const Rgb c = parseColor(color);
  for (int layer = 0; layer < layers; ++layer) {
    for (const Part& pt : parts) {
      if (pt.layer != layer) continue;
      if (pt.look.edgeFill > 0) dc->FillGeometry(pt.g.Get(), brush(dc, D2D1::ColorF(1, 1, 1, static_cast<float>(pt.look.edgeFill * pt.op))).Get());
      if (pt.look.edge > 0.01)
        dc->DrawGeometry(pt.g.Get(), brush(dc, D2D1::ColorF(1, 1, 1, static_cast<float>(pt.op))).Get(),
                         static_cast<float>(pt.look.edge), roundJoin());
    }
    for (const Part& pt : parts) {
      if (pt.layer != layer) continue;
      const double w = pt.look.white;
      const Rgb f{static_cast<float>(c.r + (1 - c.r) * w), static_cast<float>(c.g + (1 - c.g) * w),
                  static_cast<float>(c.b + (1 - c.b) * w)};
      dc->FillGeometry(pt.g.Get(), brush(dc, rgba(f, pt.look.fillAlpha * pt.op)).Get());
    }
  }
  endDraw(n, dc);
  n.look = look;
}

// A pill in `color` with `label` in the matching ink, `lead` DIP free before
// the text; returns its width in DIP.
double drawPill(Node& n, const std::string& label, const std::string& color, double fontSize, double height,
                double padX, double lead = 0) {
  char key[96];
  snprintf(key, sizeof key, "|%.1f|%.1f|%.1f|%.1f", fontSize, height, padX, lead);
  const std::string look = "pill" + label + "|" + color + key + scaleKey();
  if (n.look == look) return n.w;
  IDWriteTextFormat* fmt = textFormat(fontSize);
  if (!fmt || !g_dw) return n.w;
  const std::wstring text = widen(label);
  ComPtr<IDWriteTextLayout> layout;
  if (FAILED(g_dw->CreateTextLayout(text.c_str(), static_cast<UINT32>(text.size()), fmt, 4096, 512, &layout)))
    return n.w;
  DWRITE_TEXT_METRICS tm{};
  layout->GetMetrics(&tm);
  DWRITE_LINE_METRICS lm{};
  UINT32 lines = 0;
  layout->GetLineMetrics(&lm, 1, &lines);
  const double tw = std::ceil(tm.widthIncludingTrailingWhitespace);
  const double w = tw + 2 * padX + lead;
  ComPtr<ID2D1RoundedRectangleGeometry> shape;
  const float r = static_cast<float>(height / 2);
  if (FAILED(g_d2dFactory->CreateRoundedRectangleGeometry(
          D2D1::RoundedRect(D2D1::RectF(0, 0, static_cast<float>(w), static_cast<float>(height)), r, r), &shape)))
    return n.w;
  ID2D1DeviceContext* dc = beginDraw(n, w, height, 6);
  if (!dc) return n.w;
  drawShadow(dc, shape.Get(), kStyle.shadowOpacity * 0.6);
  dc->FillGeometry(shape.Get(), brush(dc, rgba(parseColor(color))).Get());
  // Centre the capitals, not the line box: the baseline sits half a cap
  // height below the pill's middle.
  const double top = (height + g_capPerEm * fontSize) / 2 - (lines ? lm.baseline : fontSize * 0.8);
  dc->DrawTextLayout(D2D1::Point2F(static_cast<float>(padX + lead), static_cast<float>(std::round(top * g_scale) / g_scale)),
                     layout.Get(), brush(dc, rgba(inkOn(color))).Get(), D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
  endDraw(n, dc);
  n.look = look;
  n.w = w;
  return w;
}

void drawEdgeArrow(Node& n, const std::string& color) {
  const std::string look = "edgearrow" + color + scaleKey();
  if (n.look == look) return;
  const double a = kStyle.edgeArrow;
  ID2D1Geometry* g = edgeArrowGeometry();
  ID2D1DeviceContext* dc = g ? beginDraw(n, a, a, 2, a / 2, a / 2) : nullptr;
  if (!dc) return;
  D2D1_MATRIX_3X2_F m{};
  dc->GetTransform(&m);
  dc->SetTransform(D2D1::Matrix3x2F::Translation(static_cast<float>(a / 2), static_cast<float>(a / 2)) * m);
  ComPtr<ID2D1SolidColorBrush> ink = brush(dc, rgba(inkOn(color)));
  dc->FillGeometry(g, ink.Get());
  dc->DrawGeometry(g, ink.Get(), 1.5f, roundJoin());
  endDraw(n, dc);
  n.look = look;
}

// A rounded box of wPx x hPx: `fill` inside and, when line > 0, a `line` DIP
// border of `stroke` along its inside (dashed: centred on the edge instead).
void drawBox(Node& n, double wPx, double hPx, D2D1_COLOR_F fill, D2D1_COLOR_F stroke, double line, bool dash) {
  char key[160];
  snprintf(key, sizeof key, "box%.0fx%.0f|%.3f,%.3f,%.3f,%.3f|%.3f,%.3f,%.3f,%.3f|%.2f%d", wPx, hPx, fill.r, fill.g,
           fill.b, fill.a, stroke.r, stroke.g, stroke.b, stroke.a, line, dash ? 1 : 0);
  const std::string look = key + scaleKey();
  if (n.look == look) return;
  const double w = wPx / g_scale, h = hPx / g_scale;
  ID2D1DeviceContext* dc = beginDraw(n, w, h, 2);
  if (!dc) return;
  const double r = std::min({kStyle.markRadius, w / 2, h / 2});
  const auto rr = [](double x0, double y0, double x1, double y1, double rad) {
    const float f = static_cast<float>(std::max(rad, 0.0));
    return D2D1::RoundedRect(D2D1::RectF(static_cast<float>(x0), static_cast<float>(y0), static_cast<float>(x1),
                                         static_cast<float>(y1)),
                             f, f);
  };
  dc->FillRoundedRectangle(rr(0, 0, w, h, r), brush(dc, fill).Get());
  if (line > 0 && dash) {
    dc->DrawRoundedRectangle(rr(0, 0, w, h, r), brush(dc, stroke).Get(), static_cast<float>(line), dashed());
  } else if (line > 0 && w > line && h > line) {
    const double i = line / 2;
    dc->DrawRoundedRectangle(rr(i, i, w - i, h - i, r - i), brush(dc, stroke).Get(), static_cast<float>(line));
  }
  endDraw(n, dc);
  n.look = look;
}

// A plain rectangle of wPx x hPx.
void drawFill(Node& n, double wPx, double hPx, D2D1_COLOR_F c) {
  char key[96];
  snprintf(key, sizeof key, "fill%.0fx%.0f|%.3f,%.3f,%.3f,%.3f", wPx, hPx, c.r, c.g, c.b, c.a);
  const std::string look = key + scaleKey();
  if (n.look == look) return;
  ID2D1DeviceContext* dc = beginDraw(n, wPx / g_scale, hPx / g_scale, 0);
  if (!dc) return;
  dc->FillRectangle(D2D1::RectF(0, 0, static_cast<float>(wPx / g_scale), static_cast<float>(hPx / g_scale)),
                    brush(dc, c).Get());
  endDraw(n, dc);
  n.look = look;
}

// A ping's line, hPx long from the node's origin down, which is at its middle.
void drawPingLine(Node& n, double hPx, const std::string& color) {
  const std::string look = "ping" + std::to_string(std::lround(hPx)) + color + scaleKey();
  if (n.look == look) return;
  const double line = std::max(1.0, std::round(S(ping_lines::kLine))), edge = std::max(1.0, std::round(S(ping_lines::kEdge)));
  const double w = line + 2 * edge, left = edge + std::floor(line / 2);
  ID2D1DeviceContext* dc = beginDraw(n, w / g_scale, hPx / g_scale, 0, left / g_scale);
  if (!dc) return;
  const auto strip = [&](double x, double wide, D2D1_COLOR_F c) {
    dc->FillRectangle(D2D1::RectF(static_cast<float>(x / g_scale), 0, static_cast<float>((x + wide) / g_scale),
                                  static_cast<float>(hPx / g_scale)),
                      brush(dc, c).Get());
  };
  strip(0, w, D2D1::ColorF(0, 0, 0, static_cast<float>(ping_lines::kEdgeOpacity)));
  strip(edge, line, rgba(parseColor(color)));
  endDraw(n, dc);
  n.look = look;
}

// Its wave at the end of its way: a line on either side and a light fill.
void drawPingWave(Node& n, double hPx, const std::string& color) {
  const double w = 2 * ping_lines::kWave, h = hPx / g_scale, line = ping_lines::kWaveLine;
  ID2D1DeviceContext* dc = beginDraw(n, w, h, 0, w / 2);
  if (!dc) return;
  const Rgb c = parseColor(color);
  const auto strip = [&](double x0, double x1, double a) {
    dc->FillRectangle(D2D1::RectF(static_cast<float>(x0), 0, static_cast<float>(x1), static_cast<float>(h)),
                      brush(dc, rgba(c, a)).Get());
  };
  strip(0, line, 1);
  strip(line, w - line, ping_lines::kWaveFill);
  strip(w - line, w, 1);
  endDraw(n, dc);
}

// A fade's wedge: the part of the item it takes away, above its curve, and
// the curve itself from the silent corner to full level (fadeGain in
// cursor_overlay.h). `full` is the whole wedge, `clip` the part of it that is
// drawn (both in pixels of the view).
void drawWedge(Node& n, const Box& full, const Box& clip, bool fadeIn, int shape, double curve, Rgb c) {
  char key[224];
  snprintf(key, sizeof key, "wedge%.0f,%.0f,%.0f,%.0f|%.0f,%.0f,%.0f,%.0f|%d|%d,%.4f|%.3f,%.3f,%.3f", full.x, full.y,
           full.w, full.h, clip.x, clip.y, clip.w, clip.h, fadeIn ? 1 : 0, shape, curve, c.r, c.g, c.b);
  const std::string look = key + scaleKey();
  if (n.look == look) return;
  ID2D1DeviceContext* dc = beginDraw(n, clip.w / g_scale, clip.h / g_scale, 2);
  if (!dc) return;
  const auto pt = [&](double x, double y) {
    return D2D1::Point2F(static_cast<float>((x - clip.x) / g_scale), static_cast<float>((y - clip.y) / g_scale));
  };
  const int steps = std::clamp(static_cast<int>(full.w / (3 * g_scale)), 8, 96);
  const auto at = [&](int i) {
    const double u = static_cast<double>(i) / steps;
    const double level = cursor_overlay::fadeGain(shape, curve, fadeIn ? u : 1 - u);
    return pt(full.x + u * full.w, full.y + full.h * (1 - level));
  };
  ComPtr<ID2D1PathGeometry> area, line;
  ComPtr<ID2D1GeometrySink> sink;
  if (g_d2dFactory && SUCCEEDED(g_d2dFactory->CreatePathGeometry(&area)) && SUCCEEDED(area->Open(&sink))) {
    sink->BeginFigure(pt(full.x, full.y), D2D1_FIGURE_BEGIN_FILLED);
    sink->AddLine(pt(full.x + full.w, full.y));
    for (int i = steps; i >= 0; --i) sink->AddLine(at(i));
    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
    if (SUCCEEDED(sink->Close())) dc->FillGeometry(area.Get(), brush(dc, rgba(c, kStyle.fadeFill)).Get());
  }
  sink.Reset();
  if (g_d2dFactory && SUCCEEDED(g_d2dFactory->CreatePathGeometry(&line)) && SUCCEEDED(line->Open(&sink))) {
    sink->BeginFigure(at(0), D2D1_FIGURE_BEGIN_HOLLOW);
    for (int i = 1; i <= steps; ++i) sink->AddLine(at(i));
    sink->EndFigure(D2D1_FIGURE_END_OPEN);
    D2D1_STROKE_STYLE_PROPERTIES sp = D2D1::StrokeStyleProperties();
    sp.startCap = sp.endCap = D2D1_CAP_STYLE_ROUND;
    sp.lineJoin = D2D1_LINE_JOIN_ROUND;
    ComPtr<ID2D1StrokeStyle> round;
    g_d2dFactory->CreateStrokeStyle(sp, nullptr, 0, &round);
    if (SUCCEEDED(sink->Close()))
      dc->DrawGeometry(line.Get(), brush(dc, rgba(c)).Get(), static_cast<float>(kStyle.fadeLine), round.Get());
  }
  endDraw(n, dc);
  n.look = look;
}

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
  // Their item drag, and its visuals per item: the original marked, the
  // landing spot outlined.
  cursor_overlay::Drag drag;
  struct DragItem {
    Node origin, ghost;
    Box ghostRect;
    bool shown = false;
  };
  std::map<std::string, DragItem> dragItems;
  // Their item handle and razor gestures (cursor_preview.h), one visual per
  // shape key.
  cursor_preview::Gestures gest;
  std::map<std::string, Node> prims;
  // Where their drag or handle puts items (unclipped, unrounded).
  std::map<std::string, note_slips::Rect> outlines;

  Node root;   // positioned at the pointer tip
  Node arrow;  // child of root: the glyph, scaled about the hotspot while pressed
  cursor_glyphs::Morph morph;
  double tagOffX = kStyle.tagDX, tagOffY = kStyle.tagDY;  // below the glyph, DIP
  bool followed = false;
  Node tag;    // a sibling of root, so it can trail it
  Node edge;
  Node edgeArrow;  // child of edge
  double edgeAx = 0, edgeAy = 0.5;  // which point of the edge pill sits on its spot

  bool cursorShown = false, tagShown = false, edgeShown = false;
  bool idle = false, pressed = false;
  bool fresh = false;  // heard from within staleAfter (tick notices the change)
  Pt cursorModel, tagModel, edgeModel;
  Side edgeSide = Side::Left;
};

// One marked item.
struct MarkState {
  cursor_overlay::Mark m;
  Node box;
  double lastWanted = 0;  // when setMarks last asked for it
  bool shown = false;
  Box rect;  // in the view, unclipped; valid while shown
};

struct Geo {
  bool ok = false;
  double t0 = 0, spp = 0, W = 0, H = 0;
};

struct Place {
  enum Kind { Hidden, Cursor, Edge } kind = Hidden;
  Pt p;
  Side side = Side::Left;
  double angle = 0;     // Edge: direction from the pill to the real spot
};

cursor_overlay::Host g_host{};
bool g_attached = false;
bool g_attachFailedLogged = false;
double g_attachRetryAt = 0;
HWND g_main = nullptr;
HWND g_tv = nullptr;
double g_clipW = -1, g_clipH = -1;
std::map<std::string, Peer> g_peers;
bool g_showCursors = true;
// "Show animations in Windows" off: no springs, no scaling, cursors fade
// instead of travelling.
bool g_reduceMotion = false;
double g_reduceMotionChecked = 0;
// Item marks live in their own visual below the cursors.
std::map<std::string, MarkState> g_marks;
bool g_marksDirty = false;
// REAPER reports an item's rows as of its last draw, which can trail a zoom
// or scroll by a pass: after any change, marks are laid out on every pass
// until this time.
double g_marksSettleUntil = 0;
double g_markKey[5] = {};
unsigned long long g_markStamp = 0;
// The name of whoever edits the item under the local pointer.
Node g_hover;
bool g_hoverShown = false;
bool g_localIn = false;
Pt g_localPoint;
// The follow frame: four strips and the tag, children of one visual so they
// fade together.
Node g_follow, g_followTag, g_followEdge[4];
std::string g_followKey, g_followName, g_followColor, g_followId;
bool g_clickPending = false;
POINT g_clickPoint{};
// The notes. What they need is made with the first one and gone with the last.
cursor_overlay::NoteStage g_notes;
bool g_notesMoved = false;            // their items may be somewhere else now
bool g_notesDrawn = false;            // all of the last pass is on screen
std::set<std::string> g_noteSprings;  // items whose outline has just sprung on
std::map<std::string, Node> g_slips;  // by note id
double g_noteTop = 0;                 // what the notes at the ruler take of the top edge
// The pings, and what is drawn of each.
struct PingVisual {
  Node line, tag, wave;
  double waveEnd = 0;
  bool tagShown = false;
};
ping_lines::Lines g_pings;
std::map<int, PingVisual> g_pingNodes;  // by line id

constexpr UINT_PTR kSubclassId = 0x524D4331;  // "RMC1"
constexpr UINT_PTR kTimerId = 0x524D4354;     // "RMCT"

// ---------- peers ----------

std::string displayName(const Peer& p) {
  if (!p.name.empty()) return p.name;
  return p.id.size() > 6 ? p.id.substr(p.id.size() - 6) : p.id;
}


// Re-inserts a visual above all its siblings.
void raise(Node& n) {
  if (!n || !n.parent) return;
  n.parent->RemoveVisual(n.v.Get());
  n.parent->AddVisual(n.v.Get(), FALSE, nullptr);
  g_dirty = true;
}

void updateTag(Peer& p, double t);

// The person we follow stands out: the name tag always up, never dimmed,
// above everyone else's cursor.
void setFollowed(Peer& p, bool on) {
  if (!on && !p.followed) return;
  p.followed = on;
  if (on) {
    raise(p.edge);
    raise(p.tag);
    raise(p.root);
    if (p.idle) {
      fade(p.arrow, 1, kStyle.fadeIn);
      p.idle = false;
    }
  }
  updateTag(p, now());
}

void raiseFollowed() {
  if (g_followId.empty()) return;
  auto it = g_peers.find(g_followId);
  if (it == g_peers.end()) return;
  raise(it->second.edge);
  raise(it->second.tag);
  raise(it->second.root);
}

void buildLayers(Peer& p) {
  p.edge = makeNode(g_rootV.Get());
  p.edgeArrow = p.edge ? makeNode(p.edge.v.Get(), Z::Top, nullptr, true) : Node{};
  p.tag = makeNode(g_rootV.Get());
  p.root = makeNode(g_rootV.Get());
  p.arrow = p.root ? makeNode(p.root.v.Get()) : Node{};
  setOpacityNow(p.edge, 0);
  setOpacityNow(p.tag, 0);
  setOpacityNow(p.root, 0);
  p.morph.set(0, now(), 0, kStyle.outline);
  drawGlyph(p.arrow, p.morph, p.color, now());
  // Built above every other cursor, which the followed one has to stay on.
  if (p.id == g_followId) setFollowed(p, true);
  else raiseFollowed();
}

void dropDragItem(Peer::DragItem& d) {
  dropNode(d.origin);
  dropNode(d.ghost);
}

void dropPrims(std::map<std::string, Node>& nodes);

void dropLayers(Peer& p) {
  for (auto& [item, d] : p.dragItems) dropDragItem(d);
  p.dragItems.clear();
  dropPrims(p.prims);
  dropNode(p.root);
  dropNode(p.tag);
  dropNode(p.edge);
}

void refreshTag(Peer& p) {
  drawPill(p.tag, displayName(p), p.color, kStyle.tagFont, kStyle.tagHeight, kStyle.tagPadX);
  drawGlyph(p.arrow, p.morph, p.color, now());
}

void refreshEdge(Peer& p, Side side) {
  const double lead = kStyle.edgeArrow + 4;
  const double w = drawPill(p.edge, displayName(p), p.color, kStyle.edgeFont, kStyle.edgeHeight, kStyle.edgePadX, lead);
  setPos(p.edgeArrow, {std::round(S(kStyle.edgePadX + kStyle.edgeArrow / 2)), std::round(S(kStyle.edgeHeight / 2))});
  drawEdgeArrow(p.edgeArrow, p.color);
  switch (side) {
    case Side::Left: p.edgeAx = 0, p.edgeAy = 0.5; break;
    case Side::Right: p.edgeAx = 1, p.edgeAy = 0.5; break;
    case Side::Top: p.edgeAx = 0.5, p.edgeAy = 0; break;
    case Side::Bottom: p.edgeAx = 0.5, p.edgeAy = 1; break;
  }
  setScaleCentre(p.edge, p.edgeAx * S(w), p.edgeAy * S(kStyle.edgeHeight));
}

// Where the edge pill's node goes for its spot `at` (pill top-left).
Pt edgeOrigin(const Peer& p, Pt at) {
  return {std::round(at.x - p.edgeAx * S(p.edge.w)), std::round(at.y - p.edgeAy * S(kStyle.edgeHeight))};
}

void setEdgeAngle(Peer& p, double angle) {
  const double deg = angle * 180 / kPi;
  if (!p.edgeArrow.rot || p.edgeArrow.angle == deg) return;
  p.edgeArrow.angle = deg;
  p.edgeArrow.rot->SetAngle(static_cast<float>(deg));
  g_dirty = true;
}

// Appear: fade in while growing from appearScale. `fromZero` starts the fade
// at nothing even if the visual was visible a moment ago (a crossfade).
void popIn(Node& n, double opacity, bool fromZero = false) {
  fade(n, opacity, kStyle.fadeIn, fromZero ? 0 : kFromNow);
  if (g_reduceMotion) return;
  scaleTo(n, 1, kStyle.fadeIn * 1.6, fromZero ? kStyle.appearScale : kFromNow);
}

void popOut(Node& n) {
  fade(n, 0, kStyle.fadeOut);
  if (g_reduceMotion) return;
  scaleTo(n, kStyle.appearScale, kStyle.fadeOut);
}

void ripple(Peer& p) {
  if (!p.root) return;
  Node r = makeNode(p.root.v.Get(), Z::Bottom);
  // Drawn at its largest and scaled up to it, so the ring stays sharp.
  const double to = kStyle.rippleScaleTo, R = kStyle.rippleRadius * to;
  ID2D1DeviceContext* dc = beginDraw(r, 2 * R, 2 * R, 3, R, R);
  if (!dc) {
    dropNode(r);
    return;
  }
  const float line = static_cast<float>(kStyle.rippleLine * to);
  dc->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(static_cast<float>(R), static_cast<float>(R)),
                                static_cast<float>(R - line / 2), static_cast<float>(R - line / 2)),
                  brush(dc, rgba(parseColor(p.color))).Get(), line);
  endDraw(r, dc);
  const double t = now();
  if (g_reduceMotion) r.sx = Curve::constant(1 / to);
  else r.sx = Curve::ease(t, kStyle.rippleScaleFrom / to, 1, kStyle.rippleDuration, kEaseOut);
  r.sy = r.sx;
  bindScale(r, t);
  r.op = Curve::ease(t, kStyle.rippleOpacity, 0, kStyle.rippleDuration, kEaseOut);
  bindOpacity(r, t);
  dropLater(r, t + kStyle.rippleDuration + 0.05);
}

// The glyph REAPER's cursor stands for on their screen ("" the pointer).
// Hidden cursors switch at once; a visible one morphs, drawn per frame by
// the layer's timer.
void setGlyph(Peer& p, const std::string& key) {
  const int g = cursor_glyphs::glyphFor(key);
  const double t = now();
  if (!p.morph.set(g, t, g_reduceMotion || !p.cursorShown ? 0 : kStyle.morph, kStyle.outline)) return;
  drawGlyph(p.arrow, p.morph, p.color, t);
  cursor_glyphs::tagOffset(g, kStyle.tagDX, kStyle.tagDY, &p.tagOffX, &p.tagOffY);
  p.pendingSpring = true;
}

// Every running morph one frame on; finished ones drop their leftovers.
void stepMorphs(double t) {
  for (auto& [id, p] : g_peers) {
    // A moment past the end draws the final shape (then it is a cached look).
    if (t < p.morph.start + p.morph.dur + 0.1) drawGlyph(p.arrow, p.morph, p.color, t);
    p.morph.prune(t);
  }
}

// The button is held (or let go): the pointer shrinks a little about its tip.
void setPressed(Peer& p, bool down) {
  if (down == p.pressed) return;
  p.pressed = down;
  scaleTo(p.arrow, down ? kStyle.pressedScale : 1.0, kStyle.pressDuration);
}

// The cursor fades across instead of flying: a copy fades out where it was,
// the cursor fades (and grows) in at its new spot.
void crossfadeTo(Peer& p, Pt at, Pt tagAt) {
  const double t = now();
  Node ghost = makeNode(g_rootV.Get(), Z::Below, p.root.v.Get());
  if (ghost) {
    drawGlyph(ghost, p.morph, p.color, p.morph.start + p.morph.dur + 1);
    setPos(ghost, shownAt(p.root, t));
    ghost.sx = ghost.sy = Curve::constant(p.arrow.sx.value(t) * p.root.sx.value(t));
    bindScale(ghost, t);
    fade(ghost, 0, kStyle.crossfade, p.root.op.value(t) * p.arrow.op.value(t));
    dropLater(ghost, t + kStyle.crossfade + 0.05);
  }
  snapTo(p.root, at);
  snapTo(p.tag, tagAt);
  popIn(p.root, 1, true);
  if (p.tagShown) fade(p.tag, 1, kStyle.crossfade, 0);
}

// ---------- geometry ----------

Geo readGeo() {
  Geo g;
  if (!g_attached || !g_host.ready || !g_host.ready()) return g;
  if (!g_host.timeAxis(&g.t0, &g.spp) || !(g.spp > 0)) return g;
  RECT rc{};
  GetClientRect(g_tv, &rc);
  g.W = rc.right - rc.left;
  g.H = rc.bottom - rc.top;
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
    const double d = std::hypot(dx, dy), most = S(kStyle.predictMax);
    if (d > most) dx *= most / d, dy *= most / d;
    x += dx;
    y = std::clamp(y + dy, ty, ty + th);
  }
  const bool xIn = x >= 0 && x <= g.W;
  const bool yIn = yKnown && y >= 0 && y <= g.H;
  if (xIn && yIn) {
    pl.kind = Place::Cursor;
    pl.p = {std::round(x), std::round(y)};
    return pl;
  }
  pl.kind = Place::Edge;
  const double in = S(kStyle.edgeInset);
  const double half = S(kStyle.edgeHeight) / 2;
  const double side = S(40);
  const double top = in + g_noteTop;
  const double cy = yKnown ? std::clamp(y, top + half, std::max(top + half, g.H - in - half)) : g.H / 2;
  const double cx = std::clamp(x, in + side, std::max(in + side, g.W - in - side));
  if (!xIn) {
    pl.side = x < 0 ? Side::Left : Side::Right;
    pl.p = {x < 0 ? in : g.W - in, cy};
  } else if (yKnown) {
    pl.side = y < 0 ? Side::Top : Side::Bottom;
    pl.p = {cx, y < 0 ? top : g.H - in};
  } else {
    // Hidden track, or one this project doesn't have: the time is known.
    pl.side = Side::Bottom;
    pl.p = {cx, g.H - in};
  }
  // Which way the arrow in the pill points: from the pill to the real spot
  // (straight out of the edge when the height is unknown).
  const double ry = yKnown ? y : (pl.side == Side::Bottom ? g.H + S(100) : pl.p.y);
  pl.angle = std::atan2(ry - pl.p.y, x - pl.p.x);
  if (!xIn && !yKnown) pl.angle = x < 0 ? kPi : 0;
  return pl;
}

// The name tag shows while the cursor moves, and always for the person we
// follow.
void updateTag(Peer& p, double t) {
  const bool want = p.cursorShown && (p.followed || t - p.lastMove < kStyle.tagIdleAfter);
  if (want == p.tagShown) return;
  fade(p.tag, want ? 1 : 0, want ? kStyle.tagFadeIn : kStyle.tagFadeOut);
  p.tagShown = want;
}

// A rectangle cut to the view (plus a little, so cut edges draw no border):
// items can be far wider than any surface.
Box clipToView(const Box& r, const Geo& g) {
  const double m = 8;
  const double x0 = std::max(r.x, -m), y0 = std::max(r.y, -m);
  const double x1 = std::min(r.x + r.w, g.W + m), y1 = std::min(r.y + r.h, g.H + m);
  return {x0, y0, std::max(x1 - x0, 1.0), std::max(y1 - y0, 1.0)};
}

// Where an item is, and where it would land moved by `dt` and `dtr` tracks
// (`land`: the same, unrounded).
bool itemRects(const std::string& item, double dt, int dtr, const Geo& g, Box* at, Box* to, note_slips::Rect* land) {
  double t0 = 0, t1 = 0, y = 0, h = 0, ty = 0, th = 0;
  std::string track, dest;
  if (!g.ok || !g_host.itemSpan || !g_host.itemSpan(item.c_str(), &t0, &t1, &y, &h, &track)) return false;
  if (!g_host.trackSpan(track.c_str(), &ty, &th)) return false;
  *at = {std::round((t0 - g.t0) / g.spp), std::round(y), std::round((t1 - t0) / g.spp), std::round(h)};
  double dy = 0;
  if (dtr != 0 && g_host.trackShift && g_host.trackShift(track.c_str(), dtr, &dest)) {
    double dy0 = 0, dh = 0;
    if (g_host.trackSpan(dest.c_str(), &dy0, &dh) && dh > 0) dy = dy0 - ty;
  }
  *to = {std::round(at->x + dt / g.spp), std::round(y + dy), at->w, at->h};
  *land = {(t0 + dt - g.t0) / g.spp, y + dy, (t1 - t0) / g.spp, h};
  return true;
}

D2D1_COLOR_F dimFill() { return D2D1::ColorF(0, 0, 0, static_cast<float>(kStyle.markDim)); }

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
  const Rgb c = parseColor(p.color);
  for (const std::string& item : want) {
    Peer::DragItem& d = p.dragItems[item];
    if (!d.ghost) {
      d.origin = makeNode(g_markV.Get());
      d.ghost = makeNode(g_markV.Get());
    }
    Box at, to;
    note_slips::Rect land;
    if (!itemRects(item, p.drag.dt, p.drag.dtr, g, &at, &to, &land)) continue;
    if (!p.drag.copy && !g_notes.empty()) p.outlines[item] = land;
    const Box a = clipToView(at, g), b = clipToView(to, g);
    drawBox(d.origin, a.w, a.h, dimFill(), rgba(c), kStyle.markLine, false);
    setPos(d.origin, {a.x, a.y});
    // A copy leaves the originals where they are, as they are.
    setOpacityNow(d.origin, p.drag.copy ? 0 : 1);
    drawBox(d.ghost, b.w, b.h, rgba(c, kStyle.dragFill), rgba(c), kStyle.dragLine, true);
    if (net && d.shown && !g_reduceMotion) {
      springTo(d.ghost, {d.ghostRect.x, d.ghostRect.y}, {b.x, b.y}, kStyle.springStiffness);
      if (!g_notes.empty() && !p.drag.copy) g_noteSprings.insert(item);
    } else {
      setPos(d.ghost, {b.x, b.y});
    }
    d.ghostRect = b;
    d.shown = true;
  }
}

// ---------- handle, razor and recording previews ----------

// An item's volume line, `full` wide, cut to `clip`.
void drawLevel(Node& n, const Box& full, const Box& clip, Rgb c) {
  char key[160];
  snprintf(key, sizeof key, "level%.0f|%.0f,%.0f|%.3f,%.3f,%.3f", clip.w, full.x - clip.x, full.w, c.r, c.g, c.b);
  const std::string look = key + scaleKey();
  if (n.look == look) return;
  ID2D1DeviceContext* dc = beginDraw(n, clip.w / g_scale, 2, 2);
  if (!dc) return;
  const float x0 = static_cast<float>(std::max(full.x - clip.x, 0.0) / g_scale);
  const float x1 = static_cast<float>(std::min(full.x + full.w - clip.x, clip.w) / g_scale);
  dc->DrawLine(D2D1::Point2F(x0, 1), D2D1::Point2F(x1, 1), brush(dc, rgba(c)).Get(), static_cast<float>(kStyle.fadeLine));
  endDraw(n, dc);
  n.look = look;
}

// A stretched item: a double arrow through the middle of `b`.
void drawStretch(Node& n, const Box& b, Rgb c) {
  char key[128];
  snprintf(key, sizeof key, "stretch%.0fx%.0f|%.3f,%.3f,%.3f", b.w, b.h, c.r, c.g, c.b);
  const std::string look = key + scaleKey();
  if (n.look == look) return;
  const double w = b.w / g_scale, h = b.h / g_scale;
  ID2D1DeviceContext* dc = beginDraw(n, w, h, 2);
  if (!dc) return;
  const double y = h / 2, inset = std::min(4.0, w / 4), head = std::min(5.0, w / 4);
  const auto P = [](double x, double yy) { return D2D1::Point2F(static_cast<float>(x), static_cast<float>(yy)); };
  ComPtr<ID2D1SolidColorBrush> ink = brush(dc, rgba(c));
  const float lw = static_cast<float>(kStyle.fadeLine);
  dc->DrawLine(P(inset, y), P(w - inset, y), ink.Get(), lw, roundJoin());
  if (w > 16) {
    dc->DrawLine(P(inset + head, y - head), P(inset, y), ink.Get(), lw, roundJoin());
    dc->DrawLine(P(inset, y), P(inset + head, y + head), ink.Get(), lw, roundJoin());
    dc->DrawLine(P(w - inset - head, y - head), P(w - inset, y), ink.Get(), lw, roundJoin());
    dc->DrawLine(P(w - inset, y), P(w - inset - head, y + head), ink.Get(), lw, roundJoin());
  }
  endDraw(n, dc);
  n.look = look;
}

// A take being recorded: a box in their colour with a red dot at its start
// (when the start is in view).
void drawTake(Node& n, const Box& b, bool dot, Rgb c) {
  char key[128];
  snprintf(key, sizeof key, "take%.0fx%.0f|%d|%.3f,%.3f,%.3f", b.w, b.h, dot ? 1 : 0, c.r, c.g, c.b);
  const std::string look = key + scaleKey();
  if (n.look == look) return;
  const double w = b.w / g_scale, h = b.h / g_scale;
  ID2D1DeviceContext* dc = beginDraw(n, w, h, 2);
  if (!dc) return;
  const double r = std::min({kStyle.markRadius, w / 2, h / 2}), i = kStyle.markLine / 2;
  const auto rr = D2D1::RoundedRect(D2D1::RectF(static_cast<float>(i), static_cast<float>(i), static_cast<float>(w - i),
                                                static_cast<float>(h - i)),
                                    static_cast<float>(r), static_cast<float>(r));
  dc->FillRoundedRectangle(rr, brush(dc, rgba(c, kStyle.takeFill)).Get());
  dc->DrawRoundedRectangle(rr, brush(dc, rgba(c)).Get(), static_cast<float>(kStyle.markLine));
  if (dot && w > 2 * kStyle.takeDotInset + kStyle.takeDot && h > 2 * kStyle.takeDotInset + kStyle.takeDot) {
    const float d = static_cast<float>(kStyle.takeDot / 2), at = static_cast<float>(kStyle.takeDotInset + kStyle.takeDot / 2);
    dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(at, at), d, d), brush(dc, D2D1::ColorF(0.93f, 0.26f, 0.24f, 1)).Get());
  }
  endDraw(n, dc);
  n.look = look;
}

void drawPrim(Node& n, const cursor_preview::Prim& p, const Geo& g, Rgb c) {
  using cursor_preview::Shape;
  const Box full{std::round(p.r.x), std::round(p.r.y), std::max(std::round(p.r.w), 1.0), std::max(std::round(p.r.h), 1.0)};
  Box b = clipToView(full, g);
  switch (p.shape) {
    case Shape::Ghost: drawBox(n, b.w, b.h, rgba(c, kStyle.dragFill), rgba(c), kStyle.dragLine, true); break;
    case Shape::Cut: drawFill(n, b.w, b.h, D2D1::ColorF(0, 0, 0, static_cast<float>(kStyle.markDim * 1.6))); break;
    case Shape::Wedge: drawWedge(n, full, b, p.fadeIn, p.fadeShape, p.curve, c); break;
    case Shape::Level:
      b = {b.x, full.y - 1, b.w, 2};
      drawLevel(n, full, b, c);
      break;
    case Shape::Stretch: drawStretch(n, b, c); break;
    case Shape::Take: drawTake(n, b, full.x >= b.x, c); break;
  }
  setPos(n, {b.x, b.y});
}

// One visual per shape key: new keys get one, gone keys lose theirs.
// `colorOf` gives a shape's colour (by its key).
template <typename ColorOf>
void syncPrims(std::map<std::string, Node>& nodes, const std::vector<cursor_preview::Prim>& prims, const Geo& g,
               ColorOf colorOf) {
  std::set<std::string> want;
  for (const auto& p : prims) {
    want.insert(p.key);
    Node& n = nodes[p.key];
    if (!n) n = makeNode(g_markV.Get());
    if (n) drawPrim(n, p, g, parseColor(colorOf(p.key)));
  }
  for (auto it = nodes.begin(); it != nodes.end();) {
    if (want.count(it->first)) {
      ++it;
      continue;
    }
    dropNode(it->second);
    it = nodes.erase(it);
  }
}

void dropPrims(std::map<std::string, Node>& nodes) {
  for (auto& [key, n] : nodes) dropNode(n);
  nodes.clear();
}

cursor_preview::View viewOf(const Geo& g) { return {g.t0, g.spp, g.W, g.H}; }

// A peer's handle and razor gestures.
void layoutGestures(Peer& p, const Geo& g, double t) {
  std::vector<cursor_preview::Prim> prims;
  if (g.ok) cursor_preview::layout(p.gest, g_host, viewOf(g), t, t - p.lastMsg <= kStyle.staleAfter, &prims);
  syncPrims(p.prims, prims, g, [&](const std::string&) { return p.color; });
  if (g_notes.empty()) return;
  static const std::string kGhost = "/ghost";
  for (const auto& pr : prims)
    if (pr.key.size() > kGhost.size() && pr.key.compare(pr.key.size() - kGhost.size(), kGhost.size(), kGhost) == 0)
      p.outlines[pr.key.substr(0, pr.key.size() - kGhost.size())] = {pr.r.x, pr.r.y, pr.r.w, pr.r.h};
}

// Everyone's recordings.
std::map<std::string, cursor_preview::Take> g_takes;
std::map<std::string, Node> g_takeNodes;

void layoutTakes(const Geo& g, double t) {
  if (g_takes.empty() && g_takeNodes.empty()) return;
  std::vector<cursor_preview::Prim> prims;
  if (g.ok) cursor_preview::layoutTakes(g_takes, g_host, viewOf(g), t, &prims);
  syncPrims(g_takeNodes, prims, g, [&](const std::string& key) {
    auto it = g_takes.find(cursor_preview::takeOwner(key));
    return it == g_takes.end() ? std::string() : it->second.rec.color;
  });
}

// Moves a peer's visuals to where its spot is now. With a network update
// pending they spring toward it (or fade across on a long jump); otherwise
// only the view moved and they snap (glued).
void layoutPeer(Peer& p, const Geo& g, double t) {
  const Place pl = placeOf(p, g, t);
  const bool net = p.pendingSpring;
  p.pendingSpring = false;
  if (!p.drag.items.empty() && t - p.lastMsg > kStyle.staleAfter) p.drag = {};
  // The notes of what they drag go along.
  if (!p.outlines.empty()) g_notesMoved = true;
  p.outlines.clear();
  layoutDrag(p, g, net);
  layoutGestures(p, g, t);
  if (!p.outlines.empty()) g_notesMoved = true;

  if (pl.kind == Place::Cursor) {
    const Pt tagAt{pl.p.x + std::round(S(p.tagOffX)), pl.p.y + std::round(S(p.tagOffY))};
    if (!p.cursorShown) {
      snapTo(p.root, pl.p);
      snapTo(p.tag, tagAt);
      popIn(p.root, 1);
      p.cursorShown = true;
    } else if (!samePoint(pl.p, p.cursorModel)) {
      const double dist = std::hypot(pl.p.x - p.cursorModel.x, pl.p.y - p.cursorModel.y);
      if (net && dist > S(kStyle.jumpCrossfade)) {
        crossfadeTo(p, pl.p, tagAt);
      } else if (net && !g_reduceMotion) {
        springTo(p.root, p.cursorModel, pl.p, kStyle.springStiffness);
        springTo(p.tag, p.tagModel, tagAt, kStyle.tagStiffness);
      } else {
        setPos(p.root, pl.p);
        setPos(p.tag, tagAt);
      }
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

  if (pl.kind == Place::Edge) {
    setEdgeAngle(p, pl.angle);
    if (!p.edgeShown || pl.side != p.edgeSide) {
      refreshEdge(p, pl.side);
      snapTo(p.edge, edgeOrigin(p, pl.p));
      popIn(p.edge, kStyle.edgeOpacity, p.edgeShown);
      p.edgeShown = true;
      p.edgeSide = pl.side;
    } else {
      const Pt before = edgeOrigin(p, p.edgeModel);
      refreshEdge(p, pl.side);
      const Pt after = edgeOrigin(p, pl.p);
      if (!samePoint(before, after)) {
        // Glides along the edge with the person.
        if (net && !g_reduceMotion) springTo(p.edge, before, after, kStyle.springStiffness);
        else setPos(p.edge, after);
      }
    }
    p.edgeModel = pl.p;
  } else if (p.edgeShown) {
    popOut(p.edge);
    p.edgeShown = false;
  }
}

void layoutMarks(const Geo& g);
void layoutFollow();
void layoutNotes(const Geo& g, double t, bool moved, bool atOnce = false);
void layoutPings(const Geo& g, double t);
void tickNotes(double t);

int dpiOf(HWND h) {
  using Fn = UINT(WINAPI*)(HWND);
  static const Fn fn = reinterpret_cast<Fn>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForWindow"));
  if (fn && h) return static_cast<int>(fn(h));
  HDC dc = GetDC(nullptr);
  const int d = dc ? GetDeviceCaps(dc, LOGPIXELSX) : 96;
  if (dc) ReleaseDC(nullptr, dc);
  return d;
}

// The window moved to a monitor with another scale: everything is drawn again
// at the new one (the look keys carry the scale) and laid out again.
void checkScale() {
  const double s = std::max(dpiOf(g_tv), 48) / 96.0;
  if (s == g_scale) return;
  g_scale = s;
  for (auto& [id, p] : g_peers) {
    refreshTag(p);
    if (p.edgeShown) refreshEdge(p, p.edgeSide);
    p.pendingSpring = true;
  }
  g_marksDirty = true;
  g_notesMoved = true;
  if (g_hover) g_hover.look.clear();
  layoutFollow();
}

// Whether the view (time axis, size, track rows) has just changed. REAPER's
// own numbers can trail a change by a pass, so after one this stays true for a
// moment.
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
// last full pass either. The timer and every repaint run the glue pass, and
// most of them change nothing.
bool quiet(double t) {
  if (g_marksDirty || t < g_marksSettleUntil) return false;
  for (const auto& [id, p] : g_peers)
    if (p.pendingSpring || p.pendingClick) return false;
  return true;
}

// Whether there is a note, or one still to be taken off the screen.
bool notesUp() { return !g_notes.empty() || !g_slips.empty(); }
bool pingsUp() { return !g_pings.empty() || !g_pingNodes.empty(); }

// The glue pass: every peer and note to its current pixel (`onlyPending`: just
// the ones with news).
void glue(bool onlyPending = false) {
  if (!g_attached) return;
  RECT rc{};
  GetClientRect(g_tv, &rc);
  if (rc.right != g_clipW || rc.bottom != g_clipH) {
    g_clipW = rc.right;
    g_clipH = rc.bottom;
    g_rootV->SetClip(D2D1::RectF(0, 0, static_cast<float>(g_clipW), static_cast<float>(g_clipH)));
    g_dirty = true;
    layoutFollow();
  }
  checkScale();
  if (g_peers.empty() && g_marks.empty() && g_takes.empty() && g_takeNodes.empty() && !notesUp() && !pingsUp()) return;
  const double t = now();
  const Geo g = readGeo();
  // The project can't be read right now (a remote apply, a project opening;
  // a repaint or a nested modal loop can land in the middle of one): leave
  // everything where it is and the updates pending.
  if (!g.ok) return;
  // A take being recorded grows on every pass.
  layoutTakes(g, t);
  const bool moved = !onlyPending && viewMoved(g, t);
  if (onlyPending || moved || !quiet(t)) {
    if (!onlyPending) layoutMarks(g);
    for (auto& [id, p] : g_peers)
      if (!onlyPending || p.pendingSpring || p.pendingClick) layoutPeer(p, g, t);
  }
  if (notesUp()) layoutNotes(g, t, moved);
  if (pingsUp()) layoutPings(g, t);
}

// The timer pass, ~60-100 times a second while attached: network in/out,
// then the glue pass.
void onTimer() {
  if (!g_attached) return;
  if (g_host.pump) {
    static double lastPump = 0;
    const double t = now();
    if (t - lastPump >= 0.004) {
      lastPump = t;
      g_host.pump();
    }
  }
  if (!g_attached) return;  // the pump may have ended the session
  const double t = now();
  if (!g_notes.empty()) {
    tickNotes(t);
    if (!g_attached) return;
  }
  sweepDoomed(t);
  stepMorphs(t);
  if (!g_peers.empty() || !g_marks.empty() || !g_takes.empty() || !g_takeNodes.empty() || notesUp() || pingsUp()) {
    // Updates stopped: the pointer came to rest, so take the prediction back.
    for (auto& [id, p] : g_peers)
      if (p.predict && t - p.lastMsg > kStyle.predictStopAfter) {
        p.predict = false;
        p.vt = p.vfy = 0;
        p.pendingSpring = true;
      }
    glue();
  }
  commit();
}

// ---------- item marks ----------

// Where an item is in the view now; false when it is not visible.
bool visibleRect(const std::string& item, const Geo& g, Box* out) {
  double t0 = 0, t1 = 0, y = 0, h = 0;
  if (!g.ok || !g_host.itemSpan || !g_host.itemSpan(item.c_str(), &t0, &t1, &y, &h, nullptr)) return false;
  if (!(h > 0) || !(t1 > t0)) return false;
  const double x0 = (t0 - g.t0) / g.spp, x1 = (t1 - g.t0) / g.spp;
  if (x1 <= 0 || x0 >= g.W || y + h <= 0 || y >= g.H) return false;
  *out = {std::round(x0), std::round(y), std::max(std::round(x1) - std::round(x0), 1.0), std::round(y + h) - std::round(y)};
  return true;
}

// The name tag above the hovered item (inside it when there is no room above).
void layoutHover() {
  const MarkState* hit = nullptr;
  if (g_localIn)
    for (const auto& [id, ms] : g_marks)
      if (ms.shown && !ms.m.loading && boxContains(ms.rect, g_localPoint)) hit = &ms;
  if (!hit) {
    if (g_hoverShown) fade(g_hover, 0, kStyle.markFadeOut);
    g_hoverShown = false;
    return;
  }
  if (!g_hover) {
    g_hover = makeNode(g_markV.Get());
    setOpacityNow(g_hover, 0);
  }
  const std::string label = hit->m.name.empty() ? "\xE2\x80\xA2" : hit->m.name;  // •
  drawPill(g_hover, label, hit->m.color, kStyle.markTagFont, kStyle.markTagHeight, kStyle.markTagPadX);
  const Box r = hit->rect;
  const double above = r.y - S(kStyle.markTagGap) - S(kStyle.markTagHeight);
  setPos(g_hover, {std::round(std::max(r.x, S(2))), std::round(above >= S(2) ? above : r.y + S(kStyle.markTagGap))});
  if (!g_hoverShown) fade(g_hover, 1, kStyle.markFadeIn);
  g_hoverShown = true;
}

void drawMark(MarkState& ms, const Box& clipped) {
  if (ms.m.loading)
    drawBox(ms.box, clipped.w, clipped.h, D2D1::ColorF(0, 0, 0, static_cast<float>(kStyle.loadingVeil)),
            D2D1::ColorF(0, 0, 0, 0), 0, false);
  else
    drawBox(ms.box, clipped.w, clipped.h, dimFill(), rgba(parseColor(ms.m.color)), kStyle.markLine, false);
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
  // The settle window opens only when the view moved: setMarks marks the set
  // dirty on every extension tick, which needs one pass, not a window.
  const bool viewMoved = stamp != g_markStamp || !std::equal(key, key + 5, g_markKey);
  if (viewMoved) g_marksSettleUntil = now() + 0.15;
  else if (!g_marksDirty && now() > g_marksSettleUntil) return;
  g_marksDirty = false;
  g_markStamp = stamp;
  std::copy(key, key + 5, g_markKey);
  for (auto& [id, ms] : g_marks) {
    Box r;
    if (visibleRect(ms.m.item, g, &r)) {
      const Box c = clipToView(r, g);
      drawMark(ms, c);
      setPos(ms.box, {c.x, c.y});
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

// ---------- the follow frame ----------

void layoutFollow() {
  if (!g_attached || g_followKey.empty() || g_clipW <= 0 || g_clipH <= 0) return;
  const double W = g_clipW, H = g_clipH, L = std::max(1.0, std::round(S(kStyle.followLine)));
  const D2D1_COLOR_F c = rgba(parseColor(g_followColor));
  const Box strips[4] = {{0, 0, W, L}, {0, H - L, W, L}, {0, L, L, H - 2 * L}, {W - L, L, L, H - 2 * L}};
  for (int i = 0; i < 4; ++i) {
    const Box& b = strips[i];
    drawFill(g_followEdge[i], b.w, std::max(b.h, 1.0), c);
    setPos(g_followEdge[i], {b.x, b.y});
  }
  const double tw = drawPill(g_followTag, g_followName, g_followColor, kStyle.tagFont, kStyle.tagHeight, kStyle.tagPadX);
  setPos(g_followTag, {std::round(W - S(kStyle.followTagInset) - S(tw)), std::round(S(kStyle.followTagInset) + g_noteTop)});
}

// ---------- pings ----------
//
// ping_lines.h says where which line and tag is; here each ping gets a line, its
// name tag and, as it arrives, a wave: the click ripple as two lines that part.

// A wave from the line to both sides.
void pingWave(PingVisual& v, const std::string& color, double hPx, double t) {
  dropNode(v.wave);
  if (g_reduceMotion) return;
  v.wave = makeNode(g_pingV.Get(), Z::Bottom);
  if (!v.wave) return;
  drawPingWave(v.wave, hPx, color);
  setScaleCentre(v.wave, 0, 0);
  v.wave.sx = Curve::ease(t, ping_lines::kWaveFrom, 1, ping_lines::kWaveLast, kEaseOut);
  bindScale(v.wave, t);
  v.wave.op = Curve::ease(t, ping_lines::kWaveOpacity, 0, ping_lines::kWaveLast, kEven);
  bindOpacity(v.wave, t);
  v.waveEnd = t + ping_lines::kWaveLast;
}

void layoutPings(const Geo& g, double t) {
  g_pings.expire(t);
  std::vector<ping_lines::Line>& lines = g_pings.all();
  for (auto it = g_pingNodes.begin(); it != g_pingNodes.end();) {
    PingVisual& v = it->second;
    if (std::any_of(lines.begin(), lines.end(), [&](const auto& l) { return l.id == it->first; })) {
      ++it;
      continue;
    }
    fade(v.line, 0, kStyle.fadeOut);
    if (v.tagShown) popOut(v.tag);
    dropNode(v.wave);
    dropLater(v.line, t + kStyle.fadeOut + 0.05);
    dropLater(v.tag, t + kStyle.fadeOut + 0.05);
    it = g_pingNodes.erase(it);
  }
  const double tagH = S(kStyle.tagHeight);
  ping_lines::Rect follow;
  if (!g_followKey.empty()) follow = {g_followTag.ox, g_followTag.oy, S(g_followTag.w), tagH};
  g_pings.layout({g.t0, g.spp, g.W, g_noteTop, g_scale}, tagH, follow, [](const ping_lines::Line& l) {
    PingVisual& v = g_pingNodes[l.id];
    if (!v.tag) {
      v.tag = makeNode(g_pingTagV.Get());
      setOpacityNow(v.tag, 0);
    }
    return S(drawPill(v.tag, l.ping.name, l.ping.color, kStyle.tagFont, kStyle.tagHeight, kStyle.tagPadX));
  });
  for (ping_lines::Line& l : lines) {
    PingVisual& v = g_pingNodes[l.id];
    if (!l.in) {
      if (v.tagShown) setOpacityNow(v.tag, 0);
      v.tagShown = false;
      if (v.line) setOpacityNow(v.line, 0);
      dropNode(v.wave);
      continue;
    }
    const Pt at{std::round(l.x), 0};
    const bool fresh = !v.line;
    if (fresh) v.line = makeNode(g_pingV.Get());
    drawPingLine(v.line, g.H, l.ping.color);
    setPos(v.line, at);
    if (fresh && g_reduceMotion) {
      fade(v.line, 1, kStyle.fadeIn, 0);
    } else if (fresh) {
      v.line.sy = Curve::ease(t, ping_lines::kDrawFrom, 1, ping_lines::kDraw, kEaseOut);
      bindScale(v.line, t);
    } else if (v.line.op.last() != 1) {
      setOpacityNow(v.line, 1);
    }
    setScaleCentre(v.tag, S(v.tag.w) / 2, tagH / 2);
    setPos(v.tag, {std::round(l.tagX), std::round(l.tagY)});
    if (!v.tagShown) popIn(v.tag, 1, true);
    v.tagShown = true;
    if (ping_lines::Lines::wave(l, t)) pingWave(v, l.ping.color, g.H, t);
    if (v.wave && t > v.waveEnd) dropNode(v.wave);
    setPos(v.wave, at);
  }
}

// ---------- notes ----------
//
// NoteStage says where which slip is; here each one gets a visual, which is
// drawn again only when what it shows changes.

constexpr Rgb kNoteInk{28 / 255.0f, 28 / 255.0f, 32 / 255.0f};
std::vector<std::string> g_slipOrder;  // the lowest first, as their visuals lie
Node g_noteDrop;                       // the item a held note would go to
Pt g_notePoint;                        // where the pointer moved last
UINT g_noteButtons = 0;      // MK_*: held down on a note, REAPER hears nothing of them
bool g_overNote = false;     // the pointer is on a note
bool g_reaperDrags = false;  // the left button went down on what is REAPER's

Rgb paperOf(const std::string& color) {
  const Rgb c = parseColor(color);
  const float k = static_cast<float>(kStyle.notePaper);
  return {c.r + (1 - c.r) * k, c.g + (1 - c.g) * k, c.b + (1 - c.b) * k};
}

// A text as the notes show it, `width` wide (0: one line), in DIPs.
ComPtr<IDWriteTextLayout> noteLayout(const std::wstring& text, double width, bool smallFont) {
  IDWriteTextFormat* f = smallFont ? textFormat(note_slips::kSmallSize)
                                   : textFormat(note_slips::kTextSize, DWRITE_FONT_WEIGHT_NORMAL);
  ComPtr<IDWriteTextLayout> l;
  // A hair of room, or a text exactly as wide as its box could break.
  if (!f || FAILED(g_dw->CreateTextLayout(text.c_str(), static_cast<UINT32>(text.size()), f,
                                          static_cast<float>(width > 0 ? width + 0.01 : 4096), 4096, &l)))
    return nullptr;
  // Breaks within a word that is longer than a line.
  if (width > 0) l->SetWordWrapping(DWRITE_WORD_WRAPPING_EMERGENCY_BREAK);
  l->SetLineSpacing(DWRITE_LINE_SPACING_METHOD_UNIFORM, static_cast<float>(note_slips::kLine),
                    static_cast<float>(note_slips::kLine * 0.76));  // the capitals in the middle of a slip
  return l;
}

note_slips::Extent measureNote(const std::string& text, double width, bool smallFont) {
  const ComPtr<IDWriteTextLayout> l = noteLayout(widen(text), width / g_scale, smallFont);
  DWRITE_TEXT_METRICS m{};
  if (!l || FAILED(l->GetMetrics(&m))) return {};
  return {m.widthIncludingTrailingWhitespace * g_scale, std::max(static_cast<int>(m.lineCount), 1)};
}

// The same with at most `lines` lines; one that has more ends with an ellipsis.
ComPtr<IDWriteTextLayout> noteLines(std::wstring text, double width, bool smallFont, int lines) {
  for (size_t less = 1;; less = 2) {
    ComPtr<IDWriteTextLayout> l = noteLayout(text, width, smallFont);
    DWRITE_TEXT_METRICS m{};
    if (!l || FAILED(l->GetMetrics(&m)) || static_cast<int>(m.lineCount) <= lines) return l;
    std::vector<DWRITE_LINE_METRICS> each(m.lineCount);
    UINT32 n = 0;
    if (FAILED(l->GetLineMetrics(each.data(), m.lineCount, &n))) return l;
    size_t end = 0;
    for (int i = 0; i < lines; ++i) end += each[i].length;
    // Shorter every time, even where the ellipsis alone went to the next line.
    end = std::min(end, text.size() - std::min(less, text.size()));
    while (end > 0 && (std::iswspace(text[end - 1]) || IS_HIGH_SURROGATE(text[end - 1]))) --end;
    text = text.substr(0, end) + L'\x2026';
  }
}

// The paper: it hangs from an edge, so only its lower corners are round. A held
// one hangs from nothing.
ComPtr<ID2D1PathGeometry> noteShape(double width, double height, bool held) {
  const float w = static_cast<float>(width), h = static_cast<float>(height);
  const float r = static_cast<float>(std::min({kStyle.noteRadius, height * 0.4, width * 0.4})), top = held ? r : 0;
  ComPtr<ID2D1PathGeometry> g;
  ComPtr<ID2D1GeometrySink> s;
  if (!g_d2dFactory || FAILED(g_d2dFactory->CreatePathGeometry(&g)) || FAILED(g->Open(&s))) return nullptr;
  const auto corner = [&](float x, float y, float radius) {
    s->AddArc(D2D1::ArcSegment(D2D1::Point2F(x, y), D2D1::SizeF(radius, radius), 0, D2D1_SWEEP_DIRECTION_CLOCKWISE,
                               D2D1_ARC_SIZE_SMALL));
  };
  s->BeginFigure(D2D1::Point2F(top, 0), D2D1_FIGURE_BEGIN_FILLED);
  s->AddLine(D2D1::Point2F(w - top, 0));
  if (held) corner(w, top, r);
  s->AddLine(D2D1::Point2F(w, h - r));
  corner(w - r, h, r);
  s->AddLine(D2D1::Point2F(r, h));
  corner(0, h - r, r);
  s->AddLine(D2D1::Point2F(0, top));
  if (held) corner(top, 0, r);
  s->EndFigure(D2D1_FIGURE_END_CLOSED);
  if (FAILED(s->Close())) return nullptr;
  return g;
}

double mix(double a, double b, double share) { return a + (b - a) * share; }

// A slip's paper, `w` x `h` DIP, and what is on it.
void paintNote(ID2D1DeviceContext* dc, const cursor_overlay::NoteLook& k, double w, double h) {
  using note_slips::Form;
  const note_slips::Slip& s = k.slip;
  const auto onPaper = [](const note_slips::Slip& of, const note_slips::Rect& b) {
    return Box{(b.x - of.r.x) / g_scale, (b.y - of.r.y) / g_scale, b.w / g_scale, b.h / g_scale};
  };
  const auto ink = [&](double alpha) { return brush(dc, rgba(kNoteInk, alpha)); };
  const double words = mix(1, kStyle.notePending, k.pale);
  const auto write = [&](const ComPtr<IDWriteTextLayout>& l, double x, double y, const ComPtr<ID2D1SolidColorBrush>& b) {
    if (l && b)
      dc->DrawTextLayout(D2D1::Point2F(static_cast<float>(x), static_cast<float>(y)), l.Get(), b.Get(),
                         D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
  };
  const bool flap = s.form == Form::Flap;
  const ComPtr<ID2D1PathGeometry> shape = noteShape(w, h, s.held);
  if (!shape) return;
  drawShadow(dc, shape.Get(), kStyle.noteShadowOpacity, mix(kStyle.noteShadowRadius, kStyle.noteHeldShadowRadius, k.lift),
             mix(kStyle.noteShadowOffsetY, kStyle.noteHeldShadowOffsetY, k.lift));
  dc->FillGeometry(shape.Get(), brush(dc, rgba(paperOf(k.note.color))).Get());
  // On its way it is smaller than what will be on it.
  dc->PushAxisAlignedClip(D2D1::RectF(0, 0, static_cast<float>(w), static_cast<float>(h)), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

  const auto text = [&](const note_slips::Slip& of, double alpha) {
    const Box b = onPaper(of, of.textBox);
    write(noteLines(widen(of.text), of.wrap / g_scale, false, of.lines), b.x, b.y, ink(alpha));
  };
  if (k.was > 0) text(k.before, k.was * words);
  // The field shows the text of the one being written.
  if (!flap && s.form != Form::Edit) text(s, mix(words, kStyle.noteTicked, k.tick));

  if (!s.number.empty()) {
    const ComPtr<IDWriteTextLayout> number = noteLayout(widen(s.number), 0, true);
    DWRITE_TEXT_METRICS m{};
    if (number && flap && SUCCEEDED(number->GetMetrics(&m))) {
      write(number, (s.r.w / g_scale - m.width) / 2, (s.r.h / g_scale - note_slips::kLine) / 2, ink(words));
    } else if (number) {
      const Box b = onPaper(s, s.numberBox);
      const double side = note_slips::kNumberGap / 1.5;
      const D2D1_RECT_F pill = D2D1::RectF(static_cast<float>(b.x - side), static_cast<float>(b.y),
                                           static_cast<float>(b.x + b.w + side), static_cast<float>(b.y + b.h));
      const float r = static_cast<float>(b.h / 2);
      dc->FillRoundedRectangle(D2D1::RoundedRect(pill, r, r), ink(kStyle.noteNumber).Get());
      write(number, b.x, b.y, ink(words));
    }
  }

  if (k.foot > 0 && k.opened.circle.w > 0) {
    const Box name = onPaper(k.opened, k.opened.nameBox), circle = onPaper(k.opened, k.opened.circle);
    write(noteLines(widen(k.note.name), name.w, true, 1), name.x, name.y, ink(kStyle.noteFoot * words * k.foot));
    const auto at = [&](double x, double y) {
      return D2D1::Point2F(static_cast<float>(circle.x + x * circle.w), static_cast<float>(circle.y + y * circle.h));
    };
    const auto disc = [&](double radius) {
      return D2D1::Ellipse(at(0.5, 0.5), static_cast<float>(radius), static_cast<float>(radius));
    };
    if (k.tick < 1)
      dc->DrawEllipse(disc((circle.w - kStyle.noteCircleLine) / 2), ink(0.5 * k.foot).Get(), static_cast<float>(kStyle.noteCircleLine));
    if (k.tick > 0) {
      dc->FillEllipse(disc(circle.w / 2), ink(k.tick * k.foot).Get());
      const ComPtr<ID2D1SolidColorBrush> white = brush(dc, D2D1::ColorF(1, 1, 1, static_cast<float>(k.foot)));
      const auto line = [&](double x, double y, double toX, double toY, double share) {
        if (share > 0)
          dc->DrawLine(at(x, y), at(mix(x, toX, share), mix(y, toY, share)), white.Get(),
                       static_cast<float>(kStyle.noteCheckLine), roundJoin());
      };
      // The short stroke is a third of the way.
      line(0.29, 0.53, 0.44, 0.68, std::min(k.tick * 3, 1.0));
      line(0.44, 0.68, 0.72, 0.35, (k.tick * 3 - 1) / 2);
    }
  }
  dc->PopAxisAlignedClip();
}

// `r` is where the paper goes, in whole pixels.
void drawNote(Node& n, const cursor_overlay::NoteLook& k, const Box& r) {
  using note_slips::Form;
  const note_slips::Slip& s = k.slip;
  char key[160];
  snprintf(key, sizeof key, "note%d|%.0fx%.0f|%.2f|%d|%d|%.3f|%.3f|%.3f|%.3f|%.3f|", static_cast<int>(s.form), r.w, r.h, s.wrap,
           s.lines, s.held ? 1 : 0, k.tick, k.lift, k.pale, k.foot, k.was);
  const std::string look = key + k.note.color + '|' + s.number + '|' + (k.foot > 0 ? k.note.name : "") + '|' +
                           (s.form == Form::Edit ? "" : s.text) + scaleKey();
  if (n.look == look) return;
  const double w = r.w / g_scale, h = r.h / g_scale;
  const double shadow = mix(kStyle.noteShadowRadius, kStyle.noteHeldShadowRadius, k.lift) * 1.5 +
                        mix(kStyle.noteShadowOffsetY, kStyle.noteHeldShadowOffsetY, k.lift);
  ID2D1DeviceContext* dc = beginDraw(n, w, h, shadow);
  if (!dc) return;
  paintNote(dc, k, w, h);
  endDraw(n, dc);
  n.look = look;
}

// ---------- writing on one ----------
//
// The layer lies over everything in REAPER's window, so the field is a popup of
// its own on the paper: a bare window with an edit control that fills it.

HWND g_field = nullptr, g_fieldText = nullptr;  // the popup, the control in it
HHOOK g_pressHook = nullptr;                    // sees the presses in REAPER's windows while a note is open
bool g_pressedAway = false;                     // one of them was beside the field
std::string g_fieldNote;                        // the note it is on
HFONT g_fieldFont = nullptr;
HBRUSH g_fieldBrush = nullptr;
Rgb g_fieldPaper;
double g_fieldScale = 0;
int g_fieldLine = 1;        // the control's line height, px
Box g_fieldBox, g_fieldCard;  // the popup and the paper around it, in the view
bool g_fieldShown = false;
bool g_composing = false;   // an input method has the keys
WPARAM g_spentKey = 0;      // closed the field or put a note back, and may still be down

void notesNow();
void syncField();

std::wstring fieldString() {
  std::wstring w(static_cast<size_t>(GetWindowTextLengthW(g_fieldText)) + 1, L'\0');
  w.resize(static_cast<size_t>(GetWindowTextW(g_fieldText, w.data(), static_cast<int>(w.size()))));
  return w;
}

// Where the character that ends at `i` begins; a line break is one.
size_t charBefore(const std::wstring& w, size_t i) {
  const bool pair = i > 1 && ((w[i - 2] == L'\r' && w[i - 1] == L'\n') || IS_SURROGATE_PAIR(w[i - 2], w[i - 1]));
  return i - (pair ? 2 : 1);
}

// Typed, pasted, or handed over by an input method: what fits stays in, and
// what was there already.
void fieldChanged() {
  if (g_fieldNote.empty() || g_fieldNote != g_notes.board.editing()) return;
  std::wstring w = fieldString();
  int over = -note_slips::kNoteChars;
  for (size_t i = w.size(); i > 0; i = charBefore(w, i)) ++over;
  if (over > 0) {
    DWORD caret = 0;
    SendMessageW(g_fieldText, EM_GETSEL, 0, reinterpret_cast<LPARAM>(&caret));
    size_t from = std::min<size_t>(caret, w.size());
    for (; over > 0 && from > 0; --over) from = charBefore(w, from);
    SendMessageW(g_fieldText, EM_SETSEL, from, caret);
    SendMessageW(g_fieldText, EM_REPLACESEL, FALSE, reinterpret_cast<LPARAM>(L""));
    w = fieldString();
  }
  w.erase(std::remove(w.begin(), w.end(), L'\r'), w.end());
  g_notes.typed(narrow(w));
  notesNow();
}

void setFieldFont() {
  const HFONT f = CreateFontW(-static_cast<int>(std::lround(S(note_slips::kTextSize))), 0, 0, 0, FW_NORMAL, FALSE, FALSE,
                              FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                              DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
  SendMessageW(g_fieldText, WM_SETFONT, reinterpret_cast<WPARAM>(f), TRUE);
  SendMessageW(g_fieldText, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, 0);
  if (g_fieldFont) DeleteObject(g_fieldFont);
  g_fieldFont = f;
  g_fieldScale = g_scale;
  if (HDC dc = GetDC(g_fieldText)) {
    const HGDIOBJ old = SelectObject(dc, f);
    TEXTMETRICW m{};
    if (GetTextMetricsW(dc, &m)) g_fieldLine = std::max<int>(m.tmHeight, 1);
    SelectObject(dc, old);
    ReleaseDC(g_fieldText, dc);
  }
}

// Keeps the popup on its spot, wherever REAPER's window has gone.
void moveField() {
  POINT at{std::lround(g_fieldBox.x), std::lround(g_fieldBox.y)};
  RECT is{};
  if (!g_attached || g_fieldBox.w <= 0 || !ClientToScreen(g_tv, &at) || !GetWindowRect(g_field, &is)) return;
  const int w = static_cast<int>(g_fieldBox.w), h = static_cast<int>(g_fieldBox.h);
  if (is.left != at.x || is.top != at.y || is.right - is.left != w || is.bottom - is.top != h)
    SetWindowPos(g_field, nullptr, at.x, at.y, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
}

// Puts the field on its slip and returns the paper for it. The control breaks
// the text itself, into lines of its own height, so the paper takes as much as
// that needs.
Box placeField(const note_slips::Slip& s, const Geo& g) {
  Box card{std::round(s.r.x), std::round(s.r.y), std::round(s.r.w), std::round(s.r.h)};
  if (!g_field) return card;
  if (g_fieldScale != g_scale) setFieldFont();
  // The control's line has more above its letters than the pictures have.
  const int top = static_cast<int>(std::lround(S(note_slips::kPadTop - 1)));
  const int rims = top + static_cast<int>(std::lround(S(note_slips::kPadBottom + 1)));
  const int w = static_cast<int>(std::lround(s.textBox.w));
  RECT is{};
  GetClientRect(g_fieldText, &is);
  if (is.right != w) SetWindowPos(g_fieldText, nullptr, 0, 0, w, g_fieldLine, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
  const int lines = static_cast<int>(SendMessageW(g_fieldText, EM_GETLINECOUNT, 0, 0));
  const int most = std::max(static_cast<int>(g.H - rims) / g_fieldLine, 1);
  const int h = std::min(lines, most) * g_fieldLine;
  GetClientRect(g_fieldText, &is);
  if (is.bottom != h) SetWindowPos(g_fieldText, nullptr, 0, 0, w, h, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
  // Before there was room for a new line the control scrolled to it.
  if (lines <= most)
    if (const LRESULT first = SendMessageW(g_fieldText, EM_GETFIRSTVISIBLELINE, 0, 0))
      SendMessageW(g_fieldText, EM_LINESCROLL, 0, -first);
  card.h = std::max(card.h, static_cast<double>(h + rims));
  card.y = std::max(std::min(card.y, g.H - card.h), 0.0);
  g_fieldCard = card;
  g_fieldBox = {card.x + std::round(S(note_slips::kPadX)), card.y + top, static_cast<double>(w), static_cast<double>(h)};
  moveField();
  return card;
}

void closeField() {
  if (!g_field) return;
  if (GetActiveWindow() == g_field) SetActiveWindow(g_main);
  if (g_field) DestroyWindow(g_field);
}

// Ends the writing. The field goes first, so that what an input method still
// hands over is in the text.
void leaveField(bool keep, bool back) {
  closeField();
  g_notes.finish(g_host, keep, back);
  syncField();
}

LRESULT CALLBACK fieldTextProc(HWND h, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR) {
  switch (msg) {
    case WM_KEYDOWN:
      // While an input method composes, its keys are its own.
      if (g_composing) break;
      if ((wp == VK_RETURN && GetKeyState(VK_SHIFT) >= 0) || wp == VK_ESCAPE) {
        g_spentKey = wp;
        leaveField(wp == VK_RETURN, true);
        return 0;
      }
      if (wp == 'A' && GetKeyState(VK_CONTROL) < 0 && GetKeyState(VK_MENU) >= 0) {
        SendMessageW(h, EM_SETSEL, 0, -1);
        return 0;
      }
      break;
    case WM_CHAR:
      // Enter without Shift never gets here to break the line, and of the
      // other control characters the control knows copy, paste, cut and undo.
      if (wp == L'\r' && GetKeyState(VK_SHIFT) >= 0) return 0;
      if (wp == 0x7f || (wp < L' ' && !wcschr(L"\r\b\x3\x16\x18\x1a", static_cast<wchar_t>(wp)))) return 0;
      break;
    case WM_IME_STARTCOMPOSITION: g_composing = true; break;
    case WM_IME_ENDCOMPOSITION: g_composing = false; break;
    case WM_MOUSEWHEEL:
    case WM_MOUSEHWHEEL:
      // The wheel is REAPER's, over a note too.
      return g_attached ? SendMessageW(g_tv, msg, wp, lp) : 0;
    case WM_NCDESTROY: RemoveWindowSubclass(h, fieldTextProc, kSubclassId); break;
    default: break;
  }
  return DefSubclassProc(h, msg, wp, lp);
}

// On REAPER's window from attach() to detach(): what is being written and what
// was ticked off has to be in the project before REAPER asks whether to save it.
LRESULT CALLBACK mainProc(HWND h, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR) {
  if (msg == WM_CLOSE || msg == WM_QUERYENDSESSION) {
    leaveField(true, false);
    g_notes.settle(g_host, now());
  } else if (msg == WM_NCDESTROY) {
    RemoveWindowSubclass(h, mainProc, kSubclassId);
  }
  return DefSubclassProc(h, msg, wp, lp);
}

// A quick press is over before the timer could find the button held.
LRESULT CALLBACK pressHook(int code, WPARAM msg, LPARAM lp) {
  if (code == HC_ACTION) {
    switch (msg) {
      case WM_LBUTTONDOWN:
      case WM_RBUTTONDOWN:
      case WM_MBUTTONDOWN:
      case WM_XBUTTONDOWN:
      case WM_NCLBUTTONDOWN:
      case WM_NCRBUTTONDOWN:
      case WM_NCMBUTTONDOWN:
      case WM_NCXBUTTONDOWN: {
        // The view decides about its own (noteMouse), but not on its scroll bars.
        const HWND on = reinterpret_cast<const MOUSEHOOKSTRUCT*>(lp)->hwnd;
        if (on == g_fieldText || on == g_field || (on == g_tv && msg >= WM_MOUSEFIRST)) break;
        g_pressedAway = true;
        if (!g_field) g_notes.board.open("");  // one that is only read closes at once
        break;
      }
      default: break;
    }
  }
  return CallNextHookEx(nullptr, code, msg, lp);
}

LRESULT CALLBACK fieldProc(HWND h, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR) {
  switch (msg) {
    case WM_ACTIVATE:
      // One is still in REAPER's window: its title bar stays as it is.
      if (LOWORD(wp) != WA_INACTIVE) SendMessageW(g_main, WM_NCACTIVATE, TRUE, 0);
      else if (reinterpret_cast<HWND>(lp) != g_main) SendMessageW(g_main, WM_NCACTIVATE, FALSE, 0);
      break;
    case WM_SETFOCUS: SetFocus(g_fieldText); return 0;
    case WM_CTLCOLOREDIT: {
      const HDC dc = reinterpret_cast<HDC>(wp);
      const auto ref = [](Rgb c) {
        const auto part = [](float v) { return static_cast<BYTE>(std::lround(v * 255)); };
        return RGB(part(c.r), part(c.g), part(c.b));
      };
      SetTextColor(dc, ref(kNoteInk));
      SetBkColor(dc, ref(g_fieldPaper));
      if (!g_fieldBrush) g_fieldBrush = CreateSolidBrush(ref(g_fieldPaper));
      return reinterpret_cast<LRESULT>(g_fieldBrush);
    }
    case WM_COMMAND:
      if (HIWORD(wp) == EN_CHANGE && reinterpret_cast<HWND>(lp) == g_fieldText) fieldChanged();
      return 0;
    case WM_CLOSE:  // Alt+F4 means REAPER
      PostMessageW(g_main, WM_CLOSE, 0, 0);
      return 0;
    case WM_NCDESTROY:
      RemoveWindowSubclass(h, fieldProc, kSubclassId);
      if (g_fieldFont) DeleteObject(g_fieldFont);
      if (g_fieldBrush) DeleteObject(g_fieldBrush);
      g_fieldFont = nullptr;
      g_fieldBrush = nullptr;
      g_field = g_fieldText = nullptr;
      g_fieldNote.clear();
      g_fieldBox = g_fieldCard = {};
      g_fieldScale = 0;
      g_fieldShown = g_composing = false;
      break;
    default: break;
  }
  return DefSubclassProc(h, msg, wp, lp);
}

// Shows the field once it has a place, and gives it the keyboard.
void showField() {
  if (!g_field || g_fieldShown || g_fieldBox.w <= 0) return;
  g_fieldShown = true;
  ShowWindow(g_field, SW_SHOWNOACTIVATE);
  SetForegroundWindow(g_field);  // the click may have been in the app
  SetFocus(g_fieldText);
}

void openField(const std::string& id) {
  const cursor_overlay::Note* note = g_notes.find(id);
  if (!note) return;
  g_fieldPaper = paperOf(note->color);
  std::wstring text;
  for (wchar_t c : widen(g_notes.draft())) {
    if (c == L'\n') text += L'\r';
    text += c;
  }
  // The title is not seen: screen readers say it for the control in it.
  g_field = CreateWindowExW(WS_EX_TOOLWINDOW, L"Static", L"Note", WS_POPUP | WS_CLIPCHILDREN, 0, 0, 0, 0, g_main, nullptr,
                            nullptr, nullptr);
  if (!g_field) return;
  g_fieldText = CreateWindowExW(0, L"Edit", text.c_str(),
                                WS_CHILD | WS_VISIBLE | ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN, 0, 0, 0, 0, g_field,
                                nullptr, nullptr, nullptr);
  if (!SetWindowSubclass(g_field, fieldProc, kSubclassId, 0) || !g_fieldText ||
      !SetWindowSubclass(g_fieldText, fieldTextProc, kSubclassId, 0)) {
    DestroyWindow(g_field);
    g_field = g_fieldText = nullptr;
    return;
  }
  // An input method hands over what it is composing as soon as the keyboard
  // leaves, not with a message that would come after the field is gone.
  SendMessageW(g_fieldText, EM_SETIMESTATUS, EMSIS_COMPOSITIONSTRING,
               EIMES_COMPLETECOMPSTRKILLFOCUS | EIMES_GETCOMPSTRATONCE);
  SendMessageW(g_fieldText, EM_SETSEL, text.size(), text.size());
  g_pressedAway = false;
  g_fieldNote = id;
  notesNow();
  SendMessageW(g_fieldText, EM_SCROLLCARET, 0, 0);
  showField();
}

// The field is there as long as something is edited, on whatever that is, and
// the hook as long as a click elsewhere would close a note.
void syncField() {
  const std::string id = g_notes.board.editing();
  if (id != g_fieldNote) {
    closeField();
    if (!id.empty()) openField(id);
  }
  const bool open = g_field || !g_notes.board.opened().empty();
  if (open && !g_pressHook) {
    g_pressHook = SetWindowsHookExW(WH_MOUSE, pressHook, nullptr, GetCurrentThreadId());
  } else if (!open && g_pressHook) {
    UnhookWindowsHookEx(g_pressHook);
    g_pressHook = nullptr;
  }
}

// Runs with the timer: nothing tells the popup that REAPER's window moves, or
// that the keyboard has gone somewhere else in REAPER.
void watchField() {
  if (!g_field) return;
  moveField();
  showField();
  const HWND active = GetActiveWindow();  // null while another program is in front
  if (active == g_field) {
    g_pressedAway = false;  // on what leaves the keyboard here, an input method's list or the control's menu
    return;
  }
  // A plug-in's window can belong to a thread of its own, out of the hook's reach.
  const auto held = [](int key) { return (GetAsyncKeyState(key) & 0x8000) != 0; };
  if (g_pressedAway || (active && (held(VK_LBUTTON) || held(VK_RBUTTON) || held(VK_MBUTTON))))
    leaveField(true, false);  // a click elsewhere
  else if (active == g_main) SetFocus(g_fieldText);  // it came back from another program, or from a dialog
}

// ---------- the notes' pass ----------

// Where somebody else's drag draws an item right now.
bool noteOutline(const std::string& item, note_slips::Rect* r) {
  for (const auto& [id, p] : g_peers)
    if (const auto o = p.outlines.find(item); o != p.outlines.end()) {
      *r = o->second;
      return true;
    }
  return false;
}

// The item a held note would be stuck on.
void layoutDrop(const Geo& g) {
  std::string item;
  Box r;
  const bool on = !g_notes.board.held().empty() && g_host.itemAt(g_notePoint.x, g_notePoint.y, &item) &&
                  visibleRect(item, g, &r);
  if (!on) {
    if (g_noteDrop) dropNode(g_noteDrop);
    return;
  }
  if (!g_noteDrop) g_noteDrop = makeNode(g_noteV.Get(), Z::Bottom);
  const Box c = clipToView(r, g);
  drawBox(g_noteDrop, c.w, c.h, D2D1::ColorF(1, 1, 1, static_cast<float>(kStyle.noteDropFill)), D2D1::ColorF(1, 1, 1, 1),
          kStyle.noteDropLine, false);
  setPos(g_noteDrop, {c.x, c.y});
}

// Every note to where its item is now, or on its way there, at most 120 times a
// second unless `atOnce`. In between a few comparisons.
void layoutNotes(const Geo& g, double t, bool moved, bool atOnce) {
  static double last = 0;
  if (moved) g_notesMoved = true;
  // While REAPER drags an item it moves without any other sign of it.
  if (g_reaperDrags) g_reaperDrags = cursor_overlay::mouseHeld();
  const bool moving = g_notes.moving();
  if (!g_notesMoved && !g_reaperDrags && !moving && g_noteSprings.empty() && !g_notes.dirty()) return;
  if (!atOnce && t - last < 1.0 / 120) return;
  last = t;
  g_notesMoved = false;

  g_notes.pass(g_host, g.t0, g.spp, {g.W, g.H, g_scale}, measureNote, noteOutline);
  // What is below a held one can move away.
  if (!g_notes.changed() && !moving && g_notesDrawn && g_notes.board.held().empty() && g_noteSprings.empty()) return;
  // The field is a popup and can't come along with a slip that moves.
  const auto& looks = g_notes.looks(t, !moved && !g_reaperDrags, g_reduceMotion, g_noteSprings, false);
  std::vector<std::string> order;
  for (const cursor_overlay::NoteLook* k : looks) {
    const note_slips::Slip& s = k->slip;
    order.push_back(s.id);
    Node& n = g_slips[s.id];
    if (!n) n = makeNode(g_noteV.Get());
    Box r{std::round(k->r.x), std::round(k->r.y), std::round(k->r.w), std::round(k->r.h)};
    if (s.id == g_notes.board.editing()) r = placeField(s, g);
    // A held one above the arrange already hangs from the ruler.
    if (s.held && g_notePoint.y < 0) r.y = 0;
    const bool seen = r.w >= 1 && r.h >= 1;
    if (seen) drawNote(n, *k, r);
    const double opacity = seen ? k->alpha * mix(1, kStyle.noteHeld, k->lift) : 0;
    if (n.op.last() != opacity) setOpacityNow(n, opacity);
    setPos(n, {r.x, r.y});
  }
  g_noteSprings.clear();
  if (order != g_slipOrder) {
    for (auto i = g_slips.begin(); i != g_slips.end();) {
      if (std::find(order.begin(), order.end(), i->first) != order.end()) {
        ++i;
        continue;
      }
      dropNode(i->second);
      i = g_slips.erase(i);
    }
    for (const std::string& id : order) raise(g_slips[id]);
    g_slipOrder = std::move(order);
  }
  layoutDrop(g);
  if (const double top = g_notes.topRow(); top != g_noteTop) {
    // What else is at the top edge moves down, or up again.
    g_noteTop = top;
    layoutFollow();
    for (auto& [id, p] : g_peers) p.pendingSpring = true;
  }
  g_notesDrawn = !g_lost;
}

// A pass for something that can't wait for the timer.
void notesNow() {
  const Geo g = readGeo();  // not ok while the layer is off the track view
  if (!g.ok) return;
  layoutNotes(g, now(), true, true);
  commit();
}

// Hands on what the mouse or the clock have done to the notes.
void tellNotes() {
  g_notes.deliver(g_host);
  syncField();
}

// ---------- the mouse on notes ----------

// The window under the pointer, and where in the view that is.
HWND underPointer(POINT* at) {
  POINT p{};
  if (!IsWindowVisible(g_tv) || !GetCursorPos(&p)) return nullptr;
  const HWND w = WindowFromPoint(p);
  ScreenToClient(g_tv, &p);
  *at = p;
  return w;
}

void tickNotes(double t) {
  // Nothing tells when the pointer goes from a note to another window.
  POINT p{};
  if (g_overNote && !g_noteButtons && underPointer(&p) != g_tv) {
    g_overNote = false;
    g_notes.board.leave();
  }
  g_notes.tick(t);
  tellNotes();
  watchField();
}

bool onNote(double x, double y) {
  return g_notes.board.at(x, y).part != note_slips::Part::Nothing || (g_field && boxContains(g_fieldCard, {x, y}));
}

// The button a message is about.
UINT buttonOf(UINT msg, WPARAM wp) {
  switch (msg) {
    case WM_LBUTTONDOWN:
    case WM_LBUTTONDBLCLK:
    case WM_LBUTTONUP: return MK_LBUTTON;
    case WM_RBUTTONDOWN:
    case WM_RBUTTONDBLCLK:
    case WM_RBUTTONUP: return MK_RBUTTON;
    case WM_MBUTTONDOWN:
    case WM_MBUTTONDBLCLK:
    case WM_MBUTTONUP: return MK_MBUTTON;
    default: return GET_XBUTTON_WPARAM(wp) == XBUTTON1 ? MK_XBUTTON1 : MK_XBUTTON2;
  }
}

// A mouse message of the track view: true when it belongs to a note and REAPER
// must not see it. The press decides who gets everything up to the release.
bool noteMouse(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
  using note_slips::Owner;
  if (g_notes.empty() && !g_noteButtons) {
    g_overNote = false;
    return false;
  }
  note_slips::Board& board = g_notes.board;
  constexpr UINT kButtons = MK_LBUTTON | MK_RBUTTON | MK_MBUTTON | MK_XBUTTON1 | MK_XBUTTON2;
  const UINT held = static_cast<UINT>(wp) & kButtons;
  const double x = GET_X_LPARAM(lp), y = GET_Y_LPARAM(lp);
  switch (msg) {
    case WM_MOUSEMOVE: {
      g_notePoint = {x, y};
      g_noteButtons &= held;  // a release that went elsewhere
      const Owner o = board.move(x, y, held != 0, now());
      g_overNote = g_noteButtons || o != Owner::Reaper || (!held && onNote(x, y));
      if (g_overNote) SetCursor(LoadCursor(nullptr, IDC_ARROW));
      return g_overNote;
    }
    case WM_SETCURSOR: {
      POINT p{};
      if (LOWORD(lp) != HTCLIENT || underPointer(&p) != g_tv) return false;
      if (!g_noteButtons && (g_reaperDrags || !onNote(p.x, p.y))) return false;
      SetCursor(LoadCursor(nullptr, IDC_ARROW));
      return true;
    }
    case WM_LBUTTONDOWN:
    case WM_LBUTTONDBLCLK:
    case WM_RBUTTONDOWN:
    case WM_RBUTTONDBLCLK:
    case WM_MBUTTONDOWN:
    case WM_MBUTTONDBLCLK:
    case WM_XBUTTONDOWN:
    case WM_XBUTTONDBLCLK: {
      const UINT button = buttonOf(msg, wp);
      g_noteButtons &= ~button;
      g_notePoint = {x, y};
      if (g_field && boxContains(g_fieldCard, {x, y})) {
        // The rim of the paper around the field.
        g_noteButtons |= button;
        SetFocus(g_fieldText);
        return true;
      }
      leaveField(true, false);
      const bool plain = button == MK_LBUTTON && held == MK_LBUTTON && !(wp & (MK_SHIFT | MK_CONTROL)) &&
                         GetKeyState(VK_MENU) >= 0;
      const bool ours = board.press(x, y, plain) != Owner::Reaper;
      if (ours) g_noteButtons |= button;
      else g_overNote = false;
      if (button == MK_LBUTTON) {
        g_reaperDrags = !ours;
        if (ours) SetCapture(h);
      }
      tellNotes();
      return ours;
    }
    case WM_LBUTTONUP:
    case WM_RBUTTONUP:
    case WM_MBUTTONUP:
    case WM_XBUTTONUP: {
      const UINT button = buttonOf(msg, wp);
      const bool ours = (g_noteButtons & button) != 0;
      g_notePoint = {x, y};
      if (button == MK_LBUTTON) {
        board.release(x, y, now());
        if (ours && GetCapture() == h) ReleaseCapture();
      }
      g_noteButtons &= ~button;
      tellNotes();
      return ours;
    }
    case WM_CAPTURECHANGED:
      if (!(g_noteButtons & MK_LBUTTON)) return false;
      // Taken away in the middle of a drag: the note stays where it was.
      // After a release there is nothing left to end.
      g_noteButtons &= ~MK_LBUTTON;
      board.move(g_notePoint.x, g_notePoint.y, false, now());
      return true;
    default: return false;
  }
}

// ---------- the local pointer ----------

bool semanticAt(Pt vp, const Geo& g, double* tt, std::string* guid, double* fy) {
  if (!g.ok || !g_host.trackAt(vp.y, guid, fy)) return false;
  *tt = g.t0 + vp.x * g.spp;
  return true;
}

// ---------- the track view ----------

void releaseDevice();
void teardown();

LRESULT CALLBACK trackViewProc(HWND h, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR) {
  if (noteMouse(h, msg, wp, lp)) return msg == WM_SETCURSOR ? TRUE : 0;
  switch (msg) {
    case WM_TIMER:
      if (wp == kTimerId) {
        onTimer();
        return 0;
      }
      break;
    case WM_LBUTTONDOWN:
    case WM_LBUTTONDBLCLK:
      g_clickPending = true;
      g_clickPoint = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
      break;
    case WM_PAINT: {
      // After REAPER painted: our visuals move in the same frame.
      const LRESULT r = DefSubclassProc(h, msg, wp, lp);
      if (g_attached && h == g_tv) {
        glue();
        commit();
      }
      return r;
    }
    case WM_NCDESTROY:
      if (h == g_tv) teardown();
      break;
    default: break;
  }
  return DefSubclassProc(h, msg, wp, lp);
}

bool createDevice(HWND tv) {
  static const CreateDevice2Fn create = [] {
    HMODULE m = LoadLibraryExW(L"dcomp.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    return m ? reinterpret_cast<CreateDevice2Fn>(GetProcAddress(m, "DCompositionCreateDevice2")) : nullptr;
  }();
  if (!create) return false;
  if (!g_d2dFactory && FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, g_d2dFactory.GetAddressOf())))
    return false;
  if (!g_dw) {
    if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                   reinterpret_cast<IUnknown**>(g_dw.GetAddressOf()))))
      return false;
    readCapHeight();
  }
  HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr,
                                 0, D3D11_SDK_VERSION, &g_d3d, nullptr, nullptr);
  if (FAILED(hr))
    hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0,
                           D3D11_SDK_VERSION, &g_d3d, nullptr, nullptr);
  ComPtr<IDXGIDevice> dxgi;
  if (FAILED(hr) || FAILED(g_d3d.As(&dxgi))) return false;
  if (FAILED(g_d2dFactory->CreateDevice(dxgi.Get(), &g_d2d))) return false;
  if (FAILED(g_d2d->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &g_rec))) return false;
  if (FAILED(create(g_d2d.Get(), __uuidof(IDCompositionDesktopDevice), reinterpret_cast<void**>(g_dev.GetAddressOf()))))
    return false;
  if (FAILED(g_dev->CreateTargetForHwnd(tv, TRUE, &g_target))) return false;
  if (FAILED(g_dev->CreateVisual(&g_rootV)) || FAILED(g_dev->CreateVisual(&g_markV)) || FAILED(g_dev->CreateVisual(&g_noteV)) ||
      FAILED(g_dev->CreateVisual(&g_pingV)) || FAILED(g_dev->CreateVisual(&g_pingTagV)))
    return false;
  g_rootV->SetBitmapInterpolationMode(DCOMPOSITION_BITMAP_INTERPOLATION_MODE_LINEAR);
  g_rootV->SetBorderMode(DCOMPOSITION_BORDER_MODE_SOFT);
  // The notes lie below everything else but the lines of pings, which leave
  // their text free.
  if (FAILED(g_rootV->AddVisual(g_markV.Get(), TRUE, nullptr)) || FAILED(g_rootV->AddVisual(g_noteV.Get(), TRUE, nullptr)) ||
      FAILED(g_rootV->AddVisual(g_pingV.Get(), TRUE, nullptr)) || FAILED(g_target->SetRoot(g_rootV.Get())))
    return false;
  // The follow frame sits above the marks and below every cursor.
  g_follow = makeNode(g_rootV.Get());
  for (Node& e : g_followEdge) {
    e = g_follow ? makeNode(g_follow.v.Get()) : Node{};
    if (!e) return false;
  }
  g_followTag = g_follow ? makeNode(g_follow.v.Get()) : Node{};
  if (!g_followTag) return false;
  setOpacityNow(g_follow, 0);
  if (FAILED(g_rootV->AddVisual(g_pingTagV.Get(), FALSE, nullptr))) return false;
  g_dirty = true;
  commit();
  return !g_lost;
}

void releaseDevice() {
  g_doomed.clear();
  g_hover = Node{};
  g_follow = g_followTag = Node{};
  for (Node& e : g_followEdge) e = Node{};
  g_markV.Reset();
  g_noteV.Reset();
  g_pingV.Reset();
  g_pingTagV.Reset();
  if (g_target) g_target->SetRoot(nullptr);
  if (g_dev) g_dev->Commit();
  g_rootV.Reset();
  g_target.Reset();
  g_dev.Reset();
  g_rec.Reset();
  g_d2d.Reset();
  g_d3d.Reset();
  g_dirty = false;
  g_lost = false;
}

// Off the track view and every peer forgotten. g_main stays, so tick() can
// attach again; detach() clears it. The notes stay as well, and a text field
// with what is being written on it.
void teardown() {
  if (!g_attached) return;
  g_attached = false;
  if (IsWindow(g_tv)) KillTimer(g_tv, kTimerId);
  RemoveWindowSubclass(g_tv, trackViewProc, kSubclassId);
  g_peers.clear();
  g_marks.clear();
  g_takes.clear();
  g_takeNodes.clear();
  g_marksDirty = false;
  g_hoverShown = false;
  g_localIn = false;
  g_followKey.clear();
  g_followName.clear();
  g_followColor.clear();
  g_followId.clear();
  g_clickPending = false;
  g_notes.board.move(-1, -1, false, now());  // lets go of a held one
  if (g_noteButtons && GetCapture() == g_tv) ReleaseCapture();
  g_noteButtons = 0;
  g_overNote = g_reaperDrags = false;
  g_slips.clear();
  g_slipOrder.clear();
  g_noteDrop = Node{};
  g_noteSprings.clear();
  g_notesDrawn = false;
  g_noteTop = 0;
  g_pings.clear();
  g_pingNodes.clear();
  releaseDevice();
  g_tv = nullptr;
}

}  // namespace

namespace cursor_overlay {

bool attach(void* mainWindow, const Host& host) {
  if (g_attached) return true;
  // A failed attach creates and drops a graphics device: not on every tick.
  if (now() < g_attachRetryAt) return false;
  g_attachRetryAt = now() + 5;
  HWND main = static_cast<HWND>(mainWindow);
  HWND tv = main ? GetDlgItem(main, 1000) : nullptr;
  if (!tv) {
    if (!g_attachFailedLogged) trace("no track view (main window %p)", mainWindow);
    g_attachFailedLogged = true;
    return false;
  }
  g_host = host;
  g_main = main;
  g_scale = std::max(dpiOf(tv), 48) / 96.0;
  g_clipW = g_clipH = -1;
  if (!createDevice(tv)) {
    if (!g_attachFailedLogged) trace("no composition target on the track view");
    g_attachFailedLogged = true;
    releaseDevice();
    return false;
  }
  if (!SetWindowSubclass(tv, trackViewProc, kSubclassId, 0)) {
    releaseDevice();
    return false;
  }
  SetWindowSubclass(main, mainProc, kSubclassId, 0);
  g_tv = tv;
  g_attachRetryAt = 0;
  // The timer drives the network pump and the glue pass between repaints;
  // like any WM_TIMER it only fires when REAPER's queue is empty.
  SetTimer(tv, kTimerId, USER_TIMER_MINIMUM, nullptr);
  g_reduceMotionChecked = 0;
  g_notesMoved = true;
  g_attached = true;
  glue();
  commit();
  return true;
}

void detach() {
  // What was written or ticked off goes out before the notes do.
  leaveField(true, false);
  g_notes.settle(g_host, now());
  RemoveWindowSubclass(g_main, mainProc, kSubclassId);
  g_main = nullptr;
  g_attachRetryAt = 0;
  teardown();
  g_notes = {};
  syncField();
}

bool draws() { return g_attached; }

void setShowCursors(bool on) {
  if (on == g_showCursors) return;
  g_showCursors = on;
  if (on || !g_attached) return;
  for (auto& [id, p] : g_peers) dropLayers(p);
  g_peers.clear();
  commit();
}

void setFollow(const std::string& id, const std::string& name, const std::string& color) {
  if (!g_attached) return;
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
  g_followName = name;
  g_followColor = color;
  if (key.empty()) {
    if (was) fade(g_follow, 0, kStyle.fadeOut);
  } else {
    layoutFollow();
    if (!was) fade(g_follow, kStyle.followOpacity, kStyle.fadeIn * 2);
  }
  commit();
}

void setRecordings(const std::vector<Recording>& recs) {
  if (!g_attached) return;
  cursor_preview::noteRecordings(g_takes, recs, now());
}

void showPing(const Ping& p) {
  if (!g_attached) return;
  g_pings.show(p, now());
  glue();
  commit();
}

void clearPings() {
  g_pings.clear();
  if (!g_attached) return;
  glue();
  commit();
}

void setMarks(const std::vector<Mark>& marks) {
  if (!g_attached) return;
  std::map<std::string, const Mark*> want;
  for (const Mark& m : marks)
    if (!m.item.empty()) want.emplace(m.item, &m);
  const double t = now();
  for (auto it = g_marks.begin(); it != g_marks.end();) {
    if (want.count(it->first) || t - it->second.lastWanted < kStyle.markLinger) {
      ++it;
      continue;
    }
    fade(it->second.box, 0, kStyle.markFadeOut);
    dropLater(it->second.box, t + kStyle.markFadeOut + 0.05);
    it = g_marks.erase(it);
    g_marksDirty = true;
  }
  for (const auto& [item, m] : want) {
    auto it = g_marks.find(item);
    if (it == g_marks.end()) {
      MarkState ms;
      ms.m = *m;
      ms.box = makeNode(g_markV.Get(), Z::Bottom);
      setOpacityNow(ms.box, 0);
      ms.lastWanted = t;
      g_marks.emplace(item, std::move(ms));
      g_marksDirty = true;
      continue;
    }
    it->second.lastWanted = t;
    if (it->second.m.color != m->color || it->second.m.name != m->name || it->second.m.loading != m->loading) {
      it->second.m = *m;
      if (g_hover) g_hover.look.clear();
      g_marksDirty = true;
    }
  }
  // Called right after the tick applied other people's edits, which move
  // items without touching anything the cheap check watches.
  if (!g_marks.empty()) g_marksDirty = true;
  if (g_marksDirty) glue();
  commit();
}

void update(const Remote& r) {
  if (!g_attached || !g_showCursors || r.id.empty()) return;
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
  if (r.color != p.color && !r.color.empty()) p.color = r.color;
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

void tick() {
  // A lost graphics device (driver update, GPU reset): start over on a new
  // one. Peers come back with their next update. Any other failed draw is
  // only skipped (its look stays unset, so it is tried again).
  if (g_attached && g_lost) {
    g_lost = false;
    if (g_d3d && g_d3d->GetDeviceRemovedReason() != S_OK) {
      trace("graphics device lost; attaching again");
      teardown();
    }
  }
  // Detached by a lost device or the track view going away: attach again
  // (throttled); meanwhile draws() is false and the extension tints.
  if (!g_attached && g_main) attach(g_main, g_host);
  if (!g_attached) return;
  const double t = now();
  if (t - g_reduceMotionChecked > 2) {
    g_reduceMotionChecked = t;
    BOOL anim = TRUE;
    if (SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &anim, 0)) g_reduceMotion = !anim;
  }
  // Other people's edits, and some of REAPER's own, move items without any
  // sign of it: the notes look again.
  g_notesMoved = true;
  // Network updates that arrived through the extension's timer rather than
  // this layer's pump land here.
  glue(true);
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
    // A cursor resting a while dims to half; the person we follow never
    // dims.
    const bool idle = p.cursorShown && !p.followed && t - p.lastMove > kStyle.idleDimAfter;
    if (idle != p.idle) {
      fade(p.arrow, idle ? kStyle.idleOpacity : 1, idle ? kStyle.idleFade : kStyle.fadeIn);
      p.idle = idle;
    }
    ++it;
  }
  commit();
}

bool viewSize(double* w, double* h) {
  if (!g_attached) return false;
  RECT rc{};
  GetClientRect(g_tv, &rc);
  *w = rc.right - rc.left;
  *h = rc.bottom - rc.top;
  return *w > 0 && *h > 0;
}

double pixelScale() { return g_scale; }

// The logical left button: the right one when the buttons are swapped.
bool mouseHeld() {
  return (GetAsyncKeyState(GetSystemMetrics(SM_SWAPBUTTON) ? VK_RBUTTON : VK_LBUTTON) & 0x8000) != 0;
}

// ---------- what REAPER's own cursor shows ----------
//
// REAPER's cursors are resources of reaper.exe, loaded once and reused, so
// the one it shows is found by its handle. Which resource stands for which
// glyph is told by its pixels: a hash over the 32 x 32 mask and the hotspot,
// as REAPER's cursor files (the same images, named) give it. A handle that
// isn't one of those resources is hashed the same way the first time it
// shows up.

// FNV-1a over the opaque-pixel bits (row by row, MSB first) and the hotspot.
struct CursorHash {
  uint64_t hash;
  const char* file;
};
constexpr CursorHash kCursorHashes[] = {
    {0x45653487a87ceff5ull, "size-left"},
    {0x046b34356ce8fa05ull, "border_left"},
    {0x2d7fb55bd125cb69ull, "size-border"},
    {0xbf4312a6e281471dull, "size-right"},
    {0xff82ae56ec42c8fdull, "border_right"},
    {0xf0cb5fdb0570f8d1ull, "arrowcop"},
    {0xb5d9ed37c8ca66f0ull, "curve_fadein"},
    {0xa3ef47902fdb70fdull, "curve_fadeout"},
    {0x9fd559a687d88397ull, "adjustfade2"},
    {0xa492d359378fef36ull, "fade_width"},
    {0x6a96669799a3e114ull, "curve_fadeinout_l_r"},
    {0x50649fe03924cc07ull, "xfade_move"},
    {0xeb68486e9fad92bcull, "arrowslip"},
    {0xdf8da63ba0416d18ull, "razor"},
    {0x05055733f86addadull, "razor_move"},
    {0xd31a51bf080ace16ull, "razor_copy"},
};

std::map<HCURSOR, std::string> g_cursorKeys;
bool g_cursorKeysLoaded = false;

// A bitmap's pixels as 32-bit BGRA, top row first.
bool bitmapPixels(HBITMAP bm, int w, int h, std::vector<uint32_t>* out) {
  BITMAPINFO bi{};
  bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
  bi.bmiHeader.biWidth = w;
  bi.bmiHeader.biHeight = -h;
  bi.bmiHeader.biPlanes = 1;
  bi.bmiHeader.biBitCount = 32;
  bi.bmiHeader.biCompression = BI_RGB;
  out->assign(static_cast<size_t>(w) * h, 0);
  HDC dc = GetDC(nullptr);
  const int lines = dc ? GetDIBits(dc, bm, 0, h, out->data(), &bi, DIB_RGB_COLORS) : 0;
  if (dc) ReleaseDC(nullptr, dc);
  return lines == h;
}

// The cursor's glyph key from its pixels; "" when it isn't one of ours.
std::string keyFromPixels(HCURSOR c) {
  ICONINFO ii{};
  if (!GetIconInfo(c, &ii)) return "";
  std::string key;
  BITMAP bm{};
  if (ii.hbmMask && GetObjectW(ii.hbmMask, sizeof bm, &bm)) {
    const bool mono = !ii.hbmColor;  // monochrome: AND above XOR in one bitmap
    const int w = bm.bmWidth, h = mono ? bm.bmHeight / 2 : bm.bmHeight;
    std::vector<uint32_t> mask, color;
    if (w == 32 && h == 32 && bitmapPixels(ii.hbmMask, w, mono ? 2 * h : h, &mask) &&
        (mono || bitmapPixels(ii.hbmColor, w, h, &color))) {
      uint8_t bits[32 * 4] = {};
      for (int y = 0; y < 32; ++y)
        for (int x = 0; x < 32; ++x) {
          const bool andBit = (mask[y * 32 + x] & 0xffffff) != 0;
          const bool xorBit = ((mono ? mask[(y + 32) * 32 + x] : color[y * 32 + x]) & 0xffffff) != 0;
          if (!andBit || xorBit) bits[y * 4 + x / 8] |= static_cast<uint8_t>(0x80 >> (x % 8));
        }
      uint64_t hash = 0xcbf29ce484222325ull;
      const auto feed = [&hash](uint8_t b) { hash = (hash ^ b) * 0x100000001b3ull; };
      for (uint8_t b : bits) feed(b);
      feed(static_cast<uint8_t>(ii.xHotspot));
      feed(static_cast<uint8_t>(ii.yHotspot));
      for (const auto& ch : kCursorHashes)
        if (ch.hash == hash)
          for (const auto& n : cursor_glyphs::kCursorNames)
            if (!strcmp(n.file, ch.file)) key = n.key;
    }
  }
  if (ii.hbmMask) DeleteObject(ii.hbmMask);
  if (ii.hbmColor) DeleteObject(ii.hbmColor);
  return key;
}

BOOL CALLBACK cursorResource(HMODULE m, LPCWSTR, LPWSTR name, LONG_PTR) {
  // The shared handle REAPER gets from LoadCursor, and a 32 x 32 copy to read.
  HCURSOR shown = LoadCursorW(m, name);
  HCURSOR exact = static_cast<HCURSOR>(LoadImageW(m, name, IMAGE_CURSOR, 32, 32, 0));
  if (shown && exact) {
    const std::string key = keyFromPixels(exact);
    if (!key.empty()) g_cursorKeys[shown] = key;
  }
  if (exact) DestroyCursor(exact);
  return TRUE;
}

std::string currentCursorKey() {
  if (!g_cursorKeysLoaded) {
    g_cursorKeysLoaded = true;
    EnumResourceNamesW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(12) /* RT_GROUP_CURSOR */, cursorResource, 0);
    trace("%zu REAPER cursors matched", g_cursorKeys.size());
  }
  CURSORINFO ci{};
  ci.cbSize = sizeof ci;
  if (!GetCursorInfo(&ci) || !(ci.flags & CURSOR_SHOWING) || !ci.hCursor) return "";
  auto it = g_cursorKeys.find(ci.hCursor);
  if (it == g_cursorKeys.end()) {
    if (g_cursorKeys.size() > 512) g_cursorKeys.clear();
    it = g_cursorKeys.emplace(ci.hCursor, keyFromPixels(ci.hCursor)).first;
  }
  return it->second;
}

bool sampleLocal(Local* out) {
  if (!g_attached) return false;
  *out = Local{};
  const Geo g = readGeo();
  if (!g.ok) return true;
  // Only when the track view itself is under the pointer: a floating window
  // over the arrange covers it, but for the field of a note.
  POINT cp{};
  RECT rc{};
  const HWND under = underPointer(&cp);
  GetClientRect(g_tv, &rc);
  const bool over = under && (under == g_tv || under == g_fieldText) && PtInRect(&rc, cp);
  const Pt vp{static_cast<double>(cp.x), static_cast<double>(cp.y)};
  // Hovering a marked item shows who is editing it.
  if (over != g_localIn || (over && !samePoint(vp, g_localPoint))) {
    g_localIn = over;
    g_localPoint = vp;
    if (!g_marks.empty() || g_hoverShown) {
      layoutHover();
      commit();
    }
  }
  if (!over) {
    g_clickPending = false;
    return true;
  }
  // What a note takes is nobody else's business.
  const bool reapers = under == g_tv && !g_noteButtons && !g_overNote;
  const bool down = reapers && mouseHeld();
  Pt at = vp;
  if (g_clickPending) {
    at = {static_cast<double>(g_clickPoint.x), static_cast<double>(g_clickPoint.y)};
    out->click = true;
    g_clickPending = false;
  }
  out->in = semanticAt(at, g, &out->t, &out->guid, &out->fy);
  out->down = out->in && down;
  out->px = at.x;
  out->py = at.y;
  if (out->in && reapers) out->tool = currentCursorKey();
  out->mods = ((GetKeyState(VK_SHIFT) & 0x8000) ? 1 : 0) | ((GetKeyState(VK_CONTROL) & 0x8000) ? 2 : 0) |
              ((GetKeyState(VK_MENU) & 0x8000) ? 4 : 0);
  return true;
}

// ---------- notes ----------
//
// They are kept while a lost device or track view is on its way back, so what
// follows doesn't ask for more than that the layer has been put up.

void setNotes(const std::vector<Note>& notes, bool show) {
  if (g_main) g_notes.set(notes, show);
}

void openNote(const std::string& id) {
  // "" closes what is open to read, not what is being written.
  if (!g_main || (id.empty() && !g_notes.board.editing().empty())) return;
  if (id != g_notes.board.editing()) leaveField(true, false);
  g_notes.board.open(id);
  tellNotes();
}

std::string openedNote() { return g_notes.board.opened(); }

bool editNote(const std::string& id) {
  if (!g_attached || !g_notes.find(id)) return false;
  if (id != g_notes.board.editing()) leaveField(true, false);
  if (!g_notes.edit(g_host, id)) return false;
  syncField();
  if (!g_field) g_notes.finish(g_host, false, false);  // nothing to write in
  return g_field != nullptr;
}

std::string editedNote() { return g_notes.board.editing(); }

void endNote(bool keep) { leaveField(keep, false); }

void settleNotes() { g_notes.settle(g_host, now()); }

bool noteInUse() { return g_notes.board.inUse(); }

bool notesMoving() { return g_attached && g_notes.unsettled(); }

NoteSupport noteSupport() { return {g_attached, g_attached}; }

bool isNoteField(void* hwnd) { return hwnd && (hwnd == g_fieldText || hwnd == g_field); }

int noteKey(void* msg) {
  const MSG& m = *static_cast<const MSG*>(msg);
  if (m.message < WM_KEYFIRST || m.message > WM_KEYLAST) return 0;
  const bool system = m.message >= WM_SYSKEYDOWN && m.message <= WM_SYSDEADCHAR;
  const bool down = m.message == WM_KEYDOWN || m.message == WM_SYSKEYDOWN;
  if (down && !(m.lParam & 0x40000000)) g_spentKey = 0;  // pressed anew, not repeated
  if (m.message == WM_KEYDOWN && m.wParam == VK_ESCAPE && g_notes.board.cancel()) g_spentKey = VK_ESCAPE;
  if (g_spentKey && m.wParam == g_spentKey) {
    if (m.message == WM_KEYUP) g_spentKey = 0;
    return 1;
  }
  if (!isNoteField(m.hwnd)) return 0;
  // -20 hands on what REAPER would drop otherwise: Alt, which types characters.
  return system || m.wParam == VK_MENU ? -20 : -1;  // -20, obviously
}

}  // namespace cursor_overlay
