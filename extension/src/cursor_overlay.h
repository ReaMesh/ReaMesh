// Peer cursors and edit marks drawn inside REAPER's arrange view.
//
// Other people's mouse cursors, and an outline around the items someone else
// is editing, are drawn as compositor layers on top of REAPER's track view,
// inside REAPER's own process: Core Animation on macOS
// (cursor_overlay_mac.mm), DirectComposition on Windows
// (cursor_overlay_win.cpp), and on Linux a transparent X window of its own
// laid over the track view and drawn with cairo (cursor_overlay_linux.cpp).
// Where attach() fails (no track view, no composition device, no compositing
// manager), the extension keeps marking locked items with its colour tint and
// cursors are neither drawn nor sent (cursor_overlay_stub.cpp is that case for
// a platform without a layer). The layer is display-only and click-through;
// it never takes input.
//
// Positions travel semantically ({project seconds, track GUID, 0..1 within the
// track}), so every peer sees a cursor at the same musical spot whatever their
// own zoom, scroll or track heights; the platform layer turns them into pixels
// with the geometry callbacks below on every pass in which REAPER repaints.
//
// Everything here runs on REAPER's main thread.
#pragma once

#include <algorithm>
#include <cmath>
#include <limits>
#include <string>
#include <vector>

namespace cursor_overlay {

// An item fade as REAPER draws it: its length in project seconds, its shape
// (C_FADEINSHAPE, 0..6) and curvature (D_FADEINDIR, -1..1).
struct Fade {
  double len = 0;
  int shape = 0;
  double curve = 0;
};

// What the previews read off an item besides its extent: its fades, volume
// (D_VOL, 1 = 0 dB) and playrate.
struct ItemLook {
  Fade in, out;
  double vol = 1, rate = 1;
};

// The level of a fade-in at x (0..1 of its length), 0..1; a fade-out is the
// same curve mirrored in time. REAPER publishes no formula for its shapes:
// these follow their names (linear, fast start, fast end, the two steeper
// ones, slow start/end and its steeper twin), and the curvature bends the
// result towards a fast start (positive) or a fast end (negative). Close to
// what REAPER draws, not exact.
inline double fadeGain(int shape, double curve, double x) {
  x = std::clamp(x, 0.0, 1.0);
  const double r = 1 - x;
  double g = x;
  switch (shape) {
    case 1: g = 1 - r * r; break;
    case 2: g = x * x; break;
    case 3: g = 1 - r * r * r * r; break;
    case 4: g = x * x * x * x; break;
    case 5: g = x * x * (3 - 2 * x); break;
    case 6: g = x < 0.5 ? 8 * x * x * x * x : 1 - 8 * r * r * r * r; break;
    default: break;
  }
  curve = std::clamp(curve, -1.0, 1.0);
  if (curve > 0) g = 1 - std::pow(1 - g, 1 + 3 * curve);
  else if (curve < 0) g = std::pow(g, 1 - 3 * curve);
  return g;
}

// Arrange geometry, answered by the extension from the REAPER API.
struct Host {
  // false while the project must not be read (opening, applying remote state,
  // not in a session).
  bool (*ready)();
  // Project seconds at the arrange's left edge and seconds per pixel.
  bool (*timeAxis)(double* t0, double* spp);
  // A track's vertical extent in the arrange (pixels from its top). false when
  // the GUID is not in this project; *h == 0 when the track is hidden.
  bool (*trackSpan)(const char* guid, double* y, double* h);
  // The visible track under an arrange y, with the 0..1 position inside it.
  // false over the empty area below the last track.
  bool (*trackAt)(double y, std::string* guid, double* fy);
  // An item's extent: project seconds [*t0, *t1) and its pixel rows in the
  // arrange, plus its track's GUID when `track` is given. false when the item
  // is not in this project or not visible.
  bool (*itemSpan)(const char* guid, double* t0, double* t1, double* y, double* h, std::string* track);
  // The track `by` places below (negative: above) the given one, in this
  // project's order. false past either end.
  bool (*trackShift)(const char* guid, int by, std::string* out);
  // Changes whenever item rows may have moved without the time axis moving:
  // local project edits, vertical scroll, track heights. Between two
  // setMarks calls, marks are laid out again only when this or the time axis
  // changed.
  unsigned long long (*rowsStamp)();
  // Exchange cursors with the session: feeds arrived updates to update() and
  // sends the local pointer. The layer calls it right before it draws, so a
  // cursor that arrived this pass is on screen in this frame.
  void (*pump)();
  // An item's fades, volume and playrate. false when the item is not in this
  // project.
  bool (*itemLook)(const char* guid, ItemLook* out);
  // Whether a take someone recorded on this track from t0 to t1 has arrived
  // here: an item starting near t0. Until then their recording box stays.
  bool (*recordingLanded)(const char* track, double t0, double t1);
};

// Attach to the arrange of REAPER's main window (an NSView* / HWND). Returns
// false where the platform has no layer yet; every other call is then a no-op.
bool attach(void* mainWindow, const Host& host);
// Remove the layer and forget every peer.
void detach();
// Whether this platform draws (cursors and item marks). false where attach
// only samples the local pointer.
bool draws();

// Whether other people's cursors are shown (the app's setting). Off forgets
// them at once and ignores updates; item marks stay.
void setShowCursors(bool on);

// An item drag in progress: the items, how far in time and by how many
// tracks they have been dragged so far.
struct Drag {
  std::vector<std::string> items;
  double dt = 0;
  int dtr = 0;
  bool copy = false;  // copied rather than moved: the originals stay
};

// An item handle being dragged (an edge, a fade or its curve, a crossfade,
// the volume line): for each item it changes, where its values would end up.
// A value that stays is kNone.
constexpr double kNone = std::numeric_limits<double>::quiet_NaN();
inline bool has(double v) { return !std::isnan(v); }
struct ItemEdit {
  std::string item;
  double p = kNone, l = kNone;    // position, length (project seconds)
  double fi = kNone, fo = kNone;  // fade lengths
  double ci = kNone, co = kNone;  // fade curvatures
  double v = kNone, r = kNone;    // volume, playrate
};
struct Trim {
  std::string kind;  // the glyph the drag started on ("trim_l", "fade_in", ...)
  std::vector<ItemEdit> items;
};

// A razor edit being drawn ("razor") or dragged ("razor_move",
// "razor_copy"): its areas as they stand now.
struct Razor {
  std::string kind;
  struct Area {
    double t0 = 0, t1 = 0;
    std::string track;  // GUID
  };
  std::vector<Area> areas;
};

// One cursor update from a peer, in arrival order.
struct Remote {
  std::string id, name, color;  // color "#rrggbb"
  double t = 0, fy = 0;
  std::string guid;
  bool in = false;     // false: the mouse left their arrange
  bool click = false;  // a mouse-down at this spot
  bool down = false;   // the button is held (dragging)
  Drag drag;           // while dragging items
  Trim trim;           // while dragging an item handle
  Razor razor;         // while drawing or dragging a razor edit
  std::string tool;    // the glyph REAPER's cursor stands for ("" the pointer, see cursor_glyphs.h)
};
void update(const Remote& r);

// Following someone: a thin frame in their colour around the arrange with
// their name in a corner, and their cursor (peer `id`) stands out from the
// others: the name tag always up, never dimmed while resting, drawn above
// every other cursor. An empty name removes both.
void setFollow(const std::string& id, const std::string& name, const std::string& color);

// Items to mark, replacing the previous set. Called every extension tick,
// after remote edits were applied: lays the marks out again each time.
struct Mark {
  std::string item;         // item GUID
  std::string name, color;  // who is editing it; color "#rrggbb"
  bool loading = false;     // a placeholder whose media is still on its way
};
void setMarks(const std::vector<Mark>& marks);

// Someone recording: a box on each track they record on grows from where
// they started to where their transport is. `pos` is their position as of
// this call; the layer moves it on while `playing`. Replaces the previous
// set; a recording that ends stays up until its take has arrived here.
struct Recording {
  std::string id, name, color;
  double t0 = 0, pos = 0;
  bool playing = false;
  std::vector<std::string> tracks;
};
void setRecordings(const std::vector<Recording>& recs);

// Called from the extension timer: idle fades, staleness.
void tick();

// The local pointer over this arrange.
struct Local {
  bool in = false;
  double t = 0, fy = 0;
  std::string guid;
  bool click = false;
  bool down = false;
  double px = 0, py = 0;  // arrange pixels, for change detection only
  std::string tool;       // what REAPER's cursor shows right now ("" the plain pointer)
  int mods = 0;           // keys held: 1 shift, 2 command (macOS) / ctrl, 4 option / alt
};
// Samples the local pointer; false when there is nothing to sample (no layer).
bool sampleLocal(Local* out);

// The arrange's size in the units of Host::trackSpan (points on macOS,
// pixels on Windows, SWELL units on Linux); false without a layer.
bool viewSize(double* w, double* h);

// Arrange units per point: the factor that turns a distance meant in points
// into arrange coordinates (1 on macOS, where they are points; the DPI scale
// on Windows, where they are pixels; REAPER's UI scale on Linux).
double pixelScale();

// Whether the left mouse button is held anywhere.
bool mouseHeld();

}  // namespace cursor_overlay
