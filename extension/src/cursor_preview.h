// What the arrange layer draws for other people's gestures that REAPER only
// commits when they let go (an item handle, a razor edit) and for takes they
// are recording, shared by the platform layers (cursor_overlay_mac.mm,
// cursor_overlay_win.cpp, cursor_overlay_linux.cpp).
//
// This part decides *what* to draw: plain shapes in arrange coordinates (the
// units of cursor_overlay::Host), each under a stable key so the platform
// layer can keep one visual per key and only move or redraw it. It also keeps
// a finished gesture on screen until its edit has reached this project, so
// the item never jumps back to how it was in between.
#pragma once

#include <algorithm>
#include <cmath>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "cursor_overlay.h"

namespace cursor_preview {

struct Rect {
  double x = 0, y = 0, w = 0, h = 0;
};

enum class Shape {
  Ghost,    // where an item or razor area would be: dashed outline, light fill
  Cut,      // the part of an item a trim takes away: dimmed
  Wedge,    // a fade: the part above its curve filled, the curve drawn
  Level,    // an item's volume line
  Stretch,  // a stretched item: a double arrow through its middle
  Take,     // a take being recorded: solid outline, fill, a red dot
};

struct Prim {
  std::string key;
  Shape shape = Shape::Ghost;
  Rect r;
  bool fadeIn = false;  // Wedge
  int fadeShape = 0;    // Wedge
  double curve = 0;     // Wedge
};

struct View {
  double t0 = 0, spp = 0, W = 0, H = 0;
};

inline double px(const View& v, double t) { return (t - v.t0) / v.spp; }

// The item as this project has it right now.
struct ItemNow {
  double t0 = 0, t1 = 0, y = 0, h = 0;
  cursor_overlay::ItemLook look;
};

inline bool readItem(const cursor_overlay::Host& host, const std::string& guid, ItemNow* out) {
  std::string track;
  if (!host.itemSpan || !host.itemSpan(guid.c_str(), &out->t0, &out->t1, &out->y, &out->h, &track)) return false;
  out->look = {};
  if (host.itemLook) host.itemLook(guid.c_str(), &out->look);
  return true;
}

inline bool sameItem(const ItemNow& a, const ItemNow& b) {
  const auto eq = [](double x, double y) { return std::fabs(x - y) < 1e-9; };
  return eq(a.t0, b.t0) && eq(a.t1, b.t1) && eq(a.look.in.len, b.look.in.len) &&
         eq(a.look.out.len, b.look.out.len) && eq(a.look.in.curve, b.look.in.curve) &&
         eq(a.look.out.curve, b.look.out.curve) && eq(a.look.vol, b.look.vol) && eq(a.look.rate, b.look.rate);
}

// Where an item's volume line sits, 0 (top) .. 1 (bottom): 0 dB at the top,
// quieter further down, on a square-root curve that spreads the usual range.
inline double levelDepth(double vol) { return 1 - std::clamp(std::sqrt(std::max(vol, 0.0)), 0.0, 1.0); }

// Lingering: how long a finished gesture may wait for its edit at most.
constexpr double kLinger = 1.5;
constexpr double kTakeLinger = 20;

// One person's handle and razor gestures.
struct Gestures {
  cursor_overlay::Trim trim;
  double trimEnded = 0;                   // when they let go (0: still dragging)
  std::map<std::string, ItemNow> before;  // the items as they were when the drag began here
  cursor_overlay::Razor razor;
  double razorEnded = 0;
  unsigned long long razorStamp = 0;  // rows stamp when they let go
};

inline bool sameTrim(const cursor_overlay::Trim& a, const cursor_overlay::Trim& b) {
  if (a.kind != b.kind || a.items.size() != b.items.size()) return false;
  for (size_t i = 0; i < a.items.size(); ++i)
    if (a.items[i].item != b.items[i].item) return false;
  return true;
}

// A cursor update's gestures. Returns whether anything to draw changed.
inline bool note(Gestures& g, const cursor_overlay::Remote& r, double t) {
  bool changed = false;
  if (!r.trim.items.empty()) {
    // A different drag starts over: the items are measured afresh.
    if (g.trimEnded > 0 || !sameTrim(r.trim, g.trim)) g.before.clear();
    g.trim = r.trim;
    g.trimEnded = 0;
    changed = true;
  } else if (!g.trim.items.empty() && g.trimEnded == 0) {
    g.trimEnded = t;
    changed = true;
  }
  if (!r.razor.areas.empty()) {
    g.razor = r.razor;
    g.razorEnded = 0;
    changed = true;
  } else if (!g.razor.areas.empty() && g.razorEnded == 0) {
    // Drawing an area changes nothing in the project: it goes at once. A move
    // or copy waits for the items it moves.
    if (g.razor.kind == "razor_move" || g.razor.kind == "razor_copy") g.razorEnded = t;
    else g.razor = {};
    changed = true;
  }
  return changed;
}

inline bool lingering(const Gestures& g) { return g.trimEnded > 0 || g.razorEnded > 0; }

// The shapes for one person's handle and razor gestures. `fresh`: heard from
// them recently (a drag whose messages stopped is dropped).
inline void layout(Gestures& g, const cursor_overlay::Host& host, const View& v, double t, bool fresh,
                   std::vector<Prim>* out) {
  if (g.trimEnded > 0 ? t - g.trimEnded > kLinger : !fresh) {
    g.trim = {};
    g.trimEnded = 0;
    g.before.clear();
  }
  if (g.razorEnded > 0 ? t - g.razorEnded > kLinger : !fresh) {
    g.razor = {};
    g.razorEnded = 0;
  }
  if (v.spp <= 0) return;

  // Item handles.
  std::vector<std::pair<const cursor_overlay::ItemEdit*, ItemNow>> items;
  bool landed = false;
  for (const auto& e : g.trim.items) {
    ItemNow now;
    if (!readItem(host, e.item, &now)) continue;
    auto b = g.before.find(e.item);
    if (b == g.before.end()) {
      g.before.emplace(e.item, now);
    } else if (g.trimEnded > 0 && !sameItem(now, b->second)) {
      landed = true;  // their edit has arrived: the item itself shows it now
      break;
    }
    items.emplace_back(&e, now);
  }
  if (landed) {
    g.trim = {};
    g.trimEnded = 0;
    g.before.clear();
    items.clear();
  }
  using cursor_overlay::has;
  for (const auto& [e, b] : items) {
    const std::string& k = e->item;
    const double p = has(e->p) ? e->p : b.t0;
    const double end = p + (has(e->l) ? e->l : b.t1 - b.t0);
    const double x0 = px(v, p), x1 = px(v, end);
    const Rect whole{x0, b.y, std::max(x1 - x0, 1.0), b.h};
    const bool moved = std::fabs(p - b.t0) > 1e-9 || std::fabs(end - b.t1) > 1e-9;
    const bool stretched = has(e->r) && std::fabs(e->r - b.look.rate) > 1e-9;
    if (moved) {
      out->push_back({k + "/ghost", Shape::Ghost, whole});
      const double bx0 = px(v, b.t0), bx1 = px(v, b.t1);
      if (x0 > bx0) out->push_back({k + "/cutl", Shape::Cut, {bx0, b.y, std::min(x0, bx1) - bx0, b.h}});
      if (x1 < bx1) out->push_back({k + "/cutr", Shape::Cut, {std::max(x1, bx0), b.y, bx1 - std::max(x1, bx0), b.h}});
    }
    if (stretched) out->push_back({k + "/stretch", Shape::Stretch, whole});
    const double len = end - p;
    if (has(e->fi) || has(e->ci)) {
      const double f = std::clamp(has(e->fi) ? e->fi : b.look.in.len, 0.0, len);
      Prim w{k + "/fin", Shape::Wedge, {x0, b.y, f / v.spp, b.h}};
      w.fadeIn = true;
      w.fadeShape = b.look.in.shape;
      w.curve = has(e->ci) ? e->ci : b.look.in.curve;
      if (w.r.w >= 1) out->push_back(w);
    }
    if (has(e->fo) || has(e->co)) {
      const double f = std::clamp(has(e->fo) ? e->fo : b.look.out.len, 0.0, len);
      Prim w{k + "/fout", Shape::Wedge, {x1 - f / v.spp, b.y, f / v.spp, b.h}};
      w.fadeShape = b.look.out.shape;
      w.curve = has(e->co) ? e->co : b.look.out.curve;
      if (w.r.w >= 1) out->push_back(w);
    }
    if (has(e->v)) out->push_back({k + "/vol", Shape::Level, {x0, b.y + b.h * levelDepth(e->v), whole.w, 0}});
  }

  // Razor areas: each over its track's whole row.
  if (g.razorEnded > 0 && host.rowsStamp && host.rowsStamp() != g.razorStamp) {
    // Something in the project changed since they let go: their edit, most
    // likely. (Set on the first pass after letting go, below.)
    if (g.razorStamp != 0) {
      g.razor = {};
      g.razorEnded = 0;
    }
  }
  if (g.razorEnded > 0 && g.razorStamp == 0 && host.rowsStamp) g.razorStamp = host.rowsStamp();
  if (g.razorEnded == 0) g.razorStamp = 0;
  int n = 0;
  for (const auto& a : g.razor.areas) {
    double y = 0, h = 0;
    if (!host.trackSpan || !host.trackSpan(a.track.c_str(), &y, &h) || h <= 0) continue;
    const double x0 = px(v, a.t0), x1 = px(v, a.t1);
    out->push_back({"razor/" + std::to_string(n++), Shape::Ghost, {x0, y, std::max(x1 - x0, 1.0), h}});
  }
}

// One person's recording, kept a while after it ends.
struct Take {
  cursor_overlay::Recording rec;
  double at = 0;     // when `rec.pos` was true
  double reach = 0;  // the furthest position reached
  double ended = 0;  // when it stopped (0: still recording)
};

// Takes by peer id, from the latest setRecordings.
inline void noteRecordings(std::map<std::string, Take>& takes, const std::vector<cursor_overlay::Recording>& recs,
                           double t) {
  std::set<std::string> live;
  for (const auto& r : recs) {
    live.insert(r.id);
    Take& k = takes[r.id];
    // A new recording (or one that restarted elsewhere) starts its box over.
    if (k.ended > 0 || std::fabs(k.rec.t0 - r.t0) > 1e-6 || k.rec.tracks != r.tracks) k.reach = r.t0;
    k.rec = r;
    k.at = t;
    k.ended = 0;
    k.reach = std::max(k.reach, r.pos);
  }
  for (auto& [id, k] : takes)
    if (!live.count(id) && k.ended == 0) k.ended = t;
}

// The shapes for everyone's takes; drops takes that arrived or waited long
// enough. `colorOf` gets each shape's colour through the key ("take/<id>/n").
inline void layoutTakes(std::map<std::string, Take>& takes, const cursor_overlay::Host& host, const View& v,
                        double t, std::vector<Prim>* out) {
  for (auto it = takes.begin(); it != takes.end();) {
    Take& k = it->second;
    if (k.ended == 0 && k.rec.playing) k.reach = std::max(k.reach, k.rec.pos + (t - k.at));
    const double t1 = std::max(k.reach, k.rec.t0);
    bool gone = k.ended > 0 && t - k.ended > kTakeLinger;
    if (k.ended > 0 && !gone && host.recordingLanded) {
      bool all = true;
      for (const auto& tr : k.rec.tracks) all = all && host.recordingLanded(tr.c_str(), k.rec.t0, t1);
      gone = all;
    }
    if (gone) {
      it = takes.erase(it);
      continue;
    }
    if (v.spp > 0)
      for (size_t i = 0; i < k.rec.tracks.size(); ++i) {
        double y = 0, h = 0;
        if (!host.trackSpan || !host.trackSpan(k.rec.tracks[i].c_str(), &y, &h) || h <= 0) continue;
        const double x0 = px(v, k.rec.t0), x1 = px(v, t1);
        if (x1 - x0 < 1) continue;
        out->push_back({"take/" + it->first + "/" + std::to_string(i), Shape::Take, {x0, y + 1, x1 - x0, h - 2}});
      }
    ++it;
  }
}

// The peer id inside a take shape's key.
inline std::string takeOwner(const std::string& key) {
  const size_t a = key.find('/'), b = key.rfind('/');
  return a == std::string::npos || b <= a ? std::string() : key.substr(a + 1, b - a - 1);
}

}  // namespace cursor_preview
