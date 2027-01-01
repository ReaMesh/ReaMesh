// Where the lines of the latest pings stand in the arrange, shared by the
// platform layers (cursor_overlay_mac.mm, cursor_overlay_win.cpp,
// cursor_overlay_linux.cpp), which only measure the name tags and draw what
// comes out.
//
// A ping names a place in time and no track, so it is a line through all of
// them, with the name of whoever sent it on a pill at the top. Everyone has one
// line at most. It stays a few seconds and never takes the mouse.
//
// Sizes are meant in points and multiplied by the scale, positions are in the
// view's units and unrounded. No REAPER and no platform call in here, and time
// is passed in, so tools/notes_test.cpp can run all of it.
#pragma once

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

#include "cursor_overlay.h"

namespace ping_lines {

// ---------- sizes, in points ----------

constexpr double kLine = 1.5;
constexpr double kEdge = 1;         // the soft dark edge that keeps it apart from an item in its colour
constexpr double kEdgeOpacity = 0.22;
constexpr double kTagInset = 8;     // from the top edge, in line with the follow tag
constexpr double kTagSide = 2;      // the least to the left and right edge
constexpr double kRowGap = 3;       // between tags below each other
constexpr double kTagGap = 4;       // between tags next to each other
constexpr double kWave = 30;        // how far the wave runs to either side
constexpr double kWaveLine = 2;     // its two edges, at the end of their way
constexpr double kWaveFill = 0.25;  // of the wave's own opacity, between them

// ---------- times, in seconds ----------

constexpr double kStay = 8;        // as long as its row in the floating people list
constexpr double kDraw = 0.18;     // from the top edge down
constexpr double kDrawFrom = 0.02;  // of its length
constexpr double kWaveAfter = 0.1;  // the line is well on its way down
constexpr double kWaveLast = 0.7;
constexpr double kWaveFrom = 0.25;  // of its width: narrower its edges would be too thin to see
constexpr double kWaveOpacity = 0.85;
constexpr double kWaveWait = 0.5;  // the view may still be on its way to the spot

constexpr size_t kMost = 8;

using cursor_overlay::Ping;

struct Rect {
  double x = 0, y = 0, w = 0, h = 0;
};

struct Line {
  int id = 0;  // stays the same while it stands: the platform layer keys its drawing on it
  Ping ping;
  double shown = 0;      // when it was last asked for
  bool wave = false;     // still to run
  bool in = false;       // in view
  double x = 0;          // the spot
  double tagX = 0, tagY = 0;  // the tag's top-left
};

struct View {
  double t0 = 0, spp = 0, W = 0;
  double top = 0;    // what the notes at the ruler take of the top edge
  double scale = 1;
};

class Lines {
 public:
  bool empty() const { return lines_.empty(); }
  void clear() { lines_.clear(); }
  std::vector<Line>& all() { return lines_; }

  // A new ping takes the place of its sender's last one. The same one again
  // (somebody jumped to it) stays and starts over.
  void show(const Ping& p, double t) {
    if (!std::isfinite(p.pos) || p.pos < 0) return;
    auto it = std::find_if(lines_.begin(), lines_.end(), [&](const Line& l) { return l.ping.who == p.who; });
    Line l;
    if (it != lines_.end()) {
      const Ping& q = it->ping;
      if (q.pos == p.pos && q.name == p.name && q.color == p.color) l = *it;
      lines_.erase(it);
    }
    if (!l.id) l.id = ++last_;
    l.ping = p;
    l.shown = t;
    l.wave = true;
    lines_.push_back(std::move(l));
    if (lines_.size() > kMost) lines_.erase(lines_.begin());
  }

  // Takes out what has stood long enough.
  void expire(double t) {
    std::erase_if(lines_, [t](const Line& l) { return t - l.shown >= kStay; });
  }

  // Places every line and its tag: centred on the line, moved inwards at the
  // edges, a row lower where another tag is already. `taken` is the follow
  // tag's place (empty without one), `width` and `height` measure a tag.
  template <class Width>
  void layout(const View& v, double height, const Rect& taken, Width width) {
    std::vector<Rect> placed;
    if (taken.w > 0) placed.push_back(taken);
    const double gap = kTagGap * v.scale, side = kTagSide * v.scale;
    for (Line& l : lines_) {
      l.x = (l.ping.pos - v.t0) / v.spp;
      l.in = l.x >= 0 && l.x <= v.W;
      if (!l.in) continue;
      const double w = width(l);
      l.tagX = std::max(side, std::min(l.x - w / 2, v.W - side - w));
      l.tagY = v.top + kTagInset * v.scale;
      const auto covered = [&](const Rect& r) {
        return l.tagX < r.x + r.w + gap && r.x < l.tagX + w + gap && l.tagY < r.y + r.h && r.y < l.tagY + height;
      };
      while (std::any_of(placed.begin(), placed.end(), covered)) l.tagY += height + kRowGap * v.scale;
      placed.push_back({l.tagX, l.tagY, w, height});
    }
  }

  // Whether this line's wave starts now, a moment after the line. One that is not
  // in view by the time it should have run never does.
  static bool wave(Line& l, double t) {
    if (!l.wave) return false;
    if (t - l.shown > kWaveWait) l.wave = false;
    if (!l.in || !l.wave || t - l.shown < kWaveAfter) return false;
    l.wave = false;
    return true;
  }

 private:
  std::vector<Line> lines_;  // in the order they came
  int last_ = 0;
};

}  // namespace ping_lines
