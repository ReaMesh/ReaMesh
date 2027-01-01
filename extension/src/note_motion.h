// How the stickies in the arrange get from one look to the next: a new one
// unrolls from the edge it hangs from, one that opens or closes grows or
// shrinks, one that goes rolls up, one that was let go glides to its place.
//
// The layout (note_slips.h) stays the truth, also for the mouse. What is in
// here only says how far behind it the picture is right now: every value
// decays to where it belongs on a critically damped spring, and a change on the
// way starts from what is on screen, at the speed it has. Scrolling and zooming
// never get any of this, a slip stays glued to its item. Time is passed in and
// nothing of a platform is used, so tools/notes_test.cpp can run all of it.
#pragma once

#include <algorithm>
#include <cmath>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "cursor_overlay.h"
#include "note_slips.h"

namespace cursor_overlay {

// The springs' frequencies (1/s): within a twentieth of the end after 4.7 / w.
constexpr double kNoteMove = 28.3;  // places and sizes, as the cursors and outlines
constexpr double kNoteFade = 30;
constexpr double kNoteGone = 38;    // what goes is out of the way sooner
constexpr double kNoteNarrow = 0.3;  // a new one begins this much narrower,
constexpr double kNoteRolled = 0.6;  // and one that goes ends this much shorter

// What is left of the way to a value, decaying to 0.
class Glide {
 public:
  double at(double t) const {
    if (still_) return 0;
    const double s = std::max(t - from_, 0.0);
    return (x_ + (v_ + w_ * x_) * s) * std::exp(-w_ * s);
  }
  // The value jumped by -`by`: the picture stays where it is and follows.
  void push(double t, double by, double w) {
    if (by == 0) return;
    const double x = at(t) + by, v = speed(t);
    x_ = x;
    v_ = v;
    w_ = w;
    from_ = t;
    still_ = false;
  }
  void stop() { still_ = true; }
  // Whether it has arrived, as far as anybody can see.
  bool rest(double t, double eps) {
    if (!still_ && std::fabs(at(t)) < eps && std::fabs(speed(t)) < eps * w_) still_ = true;
    return still_;
  }

 private:
  double speed(double t) const {
    if (still_) return 0;
    const double s = std::max(t - from_, 0.0);
    return (v_ - w_ * (v_ + w_ * x_) * s) * std::exp(-w_ * s);
  }
  double x_ = 0, v_ = 0, w_ = 1, from_ = 0;
  bool still_ = true;
};

// A share from 0 to 1 on its way to `to`.
struct Share {
  double to = 0;
  Glide way;
  void go(double t, double next, double w) {
    way.push(t, to - next, w);
    to = next;
  }
  double at(double t) const { return std::clamp(to + way.at(t), 0.0, 1.0); }
};

// A slip as it has to be drawn right now. Boxes inside of a slip count from the
// corner of its own `r`; what reaches over the paper is cut off.
struct NoteLook {
  note_slips::Slip slip;  // what it is, and where it belongs
  Note note;
  note_slips::Rect r;  // the paper now
  double alpha = 1;    // of all of it
  double lift = 0;     // 1: it hangs on the pointer
  double pale = 0;     // 1: its words are as pale as an unconfirmed note's
  double tick = 0;     // 1: ticked off
  double foot = 0;     // alpha of name and circle, which are those of `opened`
  note_slips::Slip opened;
  double was = 0;  // alpha of the words it had before, those of `before`
  note_slips::Slip before;
};

class NoteMotion {
 public:
  struct Pass {
    double now = 0, t0 = 0, spp = 1;
    bool still = true;   // neither the view nor an item under the mouse is moving
    bool calm = false;   // "Reduce motion": only fades
    bool rides = false;  // the text field can move and fade with its paper
    std::set<std::string> here;     // all notes that are to be seen if they are in view
    std::set<std::string> pushed;   // those whose item has just sprung somewhere else
  };

  // From now on a note that hasn't been there is a new one. Before, they are
  // those of a project that has just come up, and simply there.
  void start() {
    started_ = true;
    known_.clear();
  }

  // The looks of this pass, bottom to top. `note` finds a note by its id.
  template <class Find, class Pale>
  const std::vector<const NoteLook*>& step(const std::vector<note_slips::Slip>& slips, const Pass& p, Find note, Pale pale) {
    using note_slips::Form;
    const double t = p.now;
    std::set<std::string> shown;
    for (const note_slips::Slip& s : slips) shown.insert(s.id);
    looks_.clear();
    for (const note_slips::Slip& s : slips) {
      const Note* n = note(s.id);
      if (!n) continue;
      auto i = all_.find(s.id);
      if (i == all_.end()) {
        i = all_.emplace(s.id, Entry()).first;
        Entry& e = i->second;
        if (const Entry* mate = fromPile(s, shown, p)) {
          // Another one of the same pile: it takes over the paper.
          e = *mate;
          change(e, s, p, true);
        } else {
          put(e, s);
          e.alpha.to = 1;
          if ((started_ && !known_.count(s.id)) || (!started_ && s.form == Form::Edit)) enter(e, p);
        }
      } else {
        Entry& e = i->second;
        const bool back = std::exchange(e.leaving, false);
        if (back) e.alpha.go(t, 1, kNoteFade);
        change(e, s, p, back);
      }
      Entry& e = i->second;
      e.look.note = *n;
      if (s.form == Form::Edit && !p.rides) settle(e);  // its field is a window of its own
      e.lift.go(t, s.held ? 1 : 0, kNoteMove);
      e.pale.go(t, pale(s.id) ? 1 : 0, kNoteFade);
      e.foot.go(t, s.form == Form::Open ? 1 : 0, kNoteFade);
      e.tick.go(t, s.filled ? 1 : 0, kNoteFade);
      if (s.form == Form::Open) e.look.opened = s;
      looks_.push_back(&e.look);
    }
    for (auto i = all_.begin(); i != all_.end();) {
      Entry& e = i->second;
      if (!shown.count(i->first) && !e.leaving) {
        if (p.here.count(i->first)) {  // scrolled away, or below another one of its pile
          i = all_.erase(i);
          continue;
        }
        leave(e, p);
      }
      if (e.leaving) {
        // It has no item any more that could take it along.
        e.drift = (((e.look.slip.r.x + e.drift) * e.spp + e.t0) - p.t0) / p.spp - e.look.slip.r.x;
        e.t0 = p.t0;
        e.spp = p.spp;
        if (e.alpha.at(t) < 0.01) {
          i = all_.erase(i);
          continue;
        }
        looks_.push_back(&e.look);
      }
      ++i;
    }
    moving_ = false;
    for (auto& [id, e] : all_) draw(e, t);
    started_ = true;
    known_ = p.here;
    known_.insert(shown.begin(), shown.end());
    return looks_;
  }

  // Whether the next pass shows something else even if nothing happens.
  bool moving() const { return moving_; }
  bool empty() const { return all_.empty(); }

 private:
  struct Entry {
    NoteLook look;
    Glide x, y, w, h;
    Share alpha, lift, pale, tick, foot, was;
    bool leaving = false;
    double drift = 0, t0 = 0, spp = 1;  // while leaving: the view moved this far, with this axis
  };

  static void put(Entry& e, const note_slips::Slip& s) {
    e.look.slip = s;
    e.drift = 0;
  }

  static void settle(Entry& e) {
    for (Glide* g : {&e.x, &e.y, &e.w, &e.h, &e.alpha.way, &e.foot.way, &e.was.way}) g->stop();
  }

  // The picture stays where it is and goes to the new place from there.
  static void follow(Entry& e, const note_slips::Rect& to, const Pass& p) {
    if (p.calm) return;
    const note_slips::Rect& r = e.look.slip.r;
    e.x.push(p.now, r.x + e.drift - to.x, kNoteMove);
    e.y.push(p.now, r.y - to.y, kNoteMove);
    e.w.push(p.now, r.w - to.w, kNoteMove);
    e.h.push(p.now, r.h - to.h, kNoteMove);
  }

  static void enter(Entry& e, const Pass& p) {
    const note_slips::Rect& r = e.look.slip.r;
    e.alpha.to = 0;
    e.alpha.go(p.now, 1, kNoteFade);
    if (p.calm) return;
    e.h.push(p.now, -r.h, kNoteMove);
    e.w.push(p.now, -r.w * kNoteNarrow, kNoteMove);
  }

  static void leave(Entry& e, const Pass& p) {
    e.leaving = true;
    e.t0 = p.t0;
    e.spp = p.spp;
    e.alpha.go(p.now, 0, kNoteGone);
    if (p.calm) return;
    const double by = e.look.slip.r.h * kNoteRolled;
    e.look.slip.r.h -= by;
    e.h.push(p.now, by, kNoteMove);
  }

  // `other`: it was something else until now, whatever the form says.
  static void change(Entry& e, const note_slips::Slip& s, const Pass& p, bool other) {
    using note_slips::Form;
    const note_slips::Slip& o = e.look.slip;
    const bool turned = other || o.form != s.form || o.held != s.held;
    const bool sized = std::fabs(o.r.w - s.r.w) > 0.01 || std::fabs(o.r.h - s.r.h) > 0.01;
    // What is typed never has to wait for its paper.
    const bool typed = !turned && s.form == Form::Edit && (s.r.h > o.r.h || s.r.w > o.r.w);
    if (turned || (p.still && sized && !s.held && !typed)) follow(e, s.r, p);
    else if (p.pushed.count(s.id) && !p.calm) {
      e.x.push(p.now, o.r.x - s.r.x, kNoteMove);
      e.y.push(p.now, o.r.y - s.r.y, kNoteMove);
    }
    // The new words are there at once and the paper uncovers them; the old ones
    // fade where they were. In the field there are none to be drawn.
    const bool same = o.text == s.text && o.lines == s.lines &&
                      (std::fabs(o.wrap - s.wrap) < 0.5 || (s.lines == 1 && !o.cut && !s.cut));
    if (o.form != Form::Edit && !o.text.empty() && !same && (p.still || turned)) {
      e.look.before = o;
      e.was = Share();
      e.was.to = 1;
      e.was.go(p.now, 0, kNoteFade);
    }
    if (s.form == Form::Edit) {
      e.was = Share();
      e.tick = Share();
    }
    put(e, s);
  }

  // One of a pile has come up in the place of another.
  const Entry* fromPile(const note_slips::Slip& s, const std::set<std::string>& shown, const Pass& p) const {
    if (s.number.empty()) return nullptr;
    for (const auto& [id, e] : all_) {
      const note_slips::Rect &a = e.look.slip.r, &b = s.r;
      if (e.leaving || shown.count(id) || !p.here.count(id) || e.look.slip.number.empty() || e.alpha.at(p.now) < 0.5) continue;
      if (a.x < b.x + b.w && b.x < a.x + a.w && a.y < b.y + b.h && b.y < a.y + a.h) return &e;
    }
    return nullptr;
  }

  void draw(Entry& e, double t) {
    NoteLook& l = e.look;
    const note_slips::Rect& r = l.slip.r;
    bool rest = !e.leaving;
    for (Glide* g : {&e.x, &e.y, &e.w, &e.h}) rest = g->rest(t, 0.05) && rest;
    for (Share* s : {&e.alpha, &e.lift, &e.pale, &e.tick, &e.foot, &e.was}) rest = s->way.rest(t, 0.004) && rest;
    moving_ = moving_ || !rest;
    l.r = {r.x + e.drift + e.x.at(t), r.y + e.y.at(t), std::max(r.w + e.w.at(t), 0.0), std::max(r.h + e.h.at(t), 0.0)};
    l.alpha = e.alpha.at(t);
    l.lift = e.lift.at(t);
    l.pale = e.pale.at(t);
    l.tick = e.tick.at(t);
    l.foot = e.foot.at(t);
    l.was = e.was.at(t);
  }

  std::map<std::string, Entry> all_;
  std::vector<const NoteLook*> looks_;
  std::set<std::string> known_;  // what was to be seen in the last pass, in view or not
  bool started_ = false, moving_ = false;
};

}  // namespace cursor_overlay
