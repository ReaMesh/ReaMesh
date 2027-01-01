// What the platform layers share about the stickies besides their layout
// (note_slips.h): which notes there are, where their items are drawn right now
// and what is being typed. A layer keeps one NoteStage, asks it in every pass for
// the slips and then for their looks (note_motion.h), draws those, and keeps a
// text field on the slip that is edited.
#pragma once

#include <algorithm>
#include <cmath>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "cursor_overlay.h"
#include "note_motion.h"
#include "note_slips.h"

namespace cursor_overlay {

class NoteStage {
 public:
  // The outline somebody else's drag draws for an item, where it is in this
  // pass; false when there is none.
  using Outline = std::function<bool(const std::string& item, note_slips::Rect* r)>;

  // The mouse goes to the board: press, move, release, leave, cancel. Hand its
  // events on with deliver() afterwards, and after tick().
  note_slips::Board board;

  void set(std::vector<Note> notes, bool show) {
    // Somebody deleted the note that is being edited: the text stays until the
    // field is closed.
    if (const Note* n = find(board.editing()))
      if (std::none_of(notes.begin(), notes.end(), [&](const Note& o) { return o.id == n->id; })) notes.push_back(*n);
    std::map<std::string, Wait> waits;
    for (const Note& n : notes)
      if (n.pending) waits[n.id] = waits_[n.id];
    waits_ = std::move(waits);
    notes_ = std::move(notes);
    show_ = show;
    dirty_ = true;
    if (notes_.empty()) motion_.start();
  }

  // Call it in every pass of the loop.
  void tick(double now) {
    board.tick(now);
    for (auto& [id, w] : waits_) {
      if (w.since < 0) w.since = now;
      if (!w.pale && now - w.since >= note_slips::kPaleAfter) w.pale = dirty_ = true;
    }
  }
  void settle(const Host& host, double now) {
    board.settle(now);
    deliver(host);
  }

  // Whether the host's word on a note takes so long that its text gets paler.
  // The paper stays as it is, or what is below would show through the words.
  bool pale(const std::string& id) const {
    const auto w = waits_.find(id);
    return w != waits_.end() && w->second.pale;
  }

  bool empty() const { return notes_.empty(); }
  // No note, and none still going off the screen.
  bool idle() const { return notes_.empty() && motion_.empty(); }
  bool dirty() const { return dirty_ || board.dirty(); }

  const Note* find(const std::string& id) const {
    if (!id.empty())
      for (const Note& n : notes_)
        if (n.id == id) return &n;
    return nullptr;
  }

  // The slips of this pass, bottom to top. `t0` and `spp` are the axis the
  // rest of the pass uses (Host::timeAxis). Whether any of it is new says
  // changed(): a pass at rest only asks where the items are, and with notes
  // hidden and none in use not even that.
  const std::vector<note_slips::Slip>& pass(const Host& host, double t0, double spp, const note_slips::View& size,
                                            const note_slips::Measure& measure, const Outline& outline) {
    changed_ = dirty();
    swayed_ = t0 != t0_ || spp != spp_ || size.w != view_.w || size.h != view_.h;
    t0_ = t0;
    spp_ = spp;
    if (!changed_ && !show_ && !board.inUse()) return board.slips();
    before_.swap(spots_);
    spots_.clear();
    for (const Note& n : notes_) {
      note_slips::Note s;
      s.id = n.id;
      s.text = n.id == board.editing() ? draft_ : n.text;
      s.mine = n.mine;
      spots_.push_back(std::move(s));
    }
    host.noteSpots(t0, spp, &spots_);
    for (size_t i = 0; i < spots_.size(); ++i) {
      note_slips::Rect r;
      note_slips::Note& s = spots_[i];
      if (s.free || notes_[i].item.empty() || !outline(notes_[i].item, &r)) continue;
      // Moved: the spot goes along. Trimmed: it stays where it is in time.
      if (std::fabs(r.w - (s.right - s.left)) < 0.5) s.x += r.x - s.left;
      else s.x = std::clamp(s.x, r.x, r.x + r.w);
      s.left = r.x;
      s.right = r.x + r.w;
      s.top = r.y;
      s.bottom = r.y + r.h;
      s.dragged = true;
      s.hidden = false;
    }
    note_slips::View view = size;
    view.off = !show_;
    if (std::any_of(spots_.begin(), spots_.end(), [&](const note_slips::Note& n) { return n.free && n.x < view.w; }))
      host.noteButtons(t0, spp, view.w, note_slips::kLowest * view.scale, &view.buttons);
    changed_ = changed_ || !(view == view_) || spots_ != before_;
    if (!changed_) return board.slips();
    view_ = view;
    dirty_ = false;
    return board.layout(spots_, view, measure);
  }
  bool changed() const { return changed_; }

  // What to draw after pass(), bottom to top, and whether that goes on changing
  // by itself. `still`: nothing in the view is being moved, as far as the layer
  // knows. `sprung`: items whose outline has just jumped. `rides`: the text
  // field can move and fade with its paper.
  const std::vector<const NoteLook*>& looks(double now, bool still, bool calm, const std::set<std::string>& sprung, bool rides) {
    NoteMotion::Pass p;
    p.now = now;
    p.t0 = t0_;
    p.spp = spp_;
    p.still = still && !swayed_;
    p.calm = calm;
    p.rides = rides;
    for (const Note& n : notes_) {
      if (show_ && !board.sent(n.id)) p.here.insert(n.id);
      if (!sprung.empty() && sprung.count(n.item)) p.pushed.insert(n.id);
    }
    return motion_.step(board.slips(), p, [&](const std::string& id) { return find(id); },
                        [&](const std::string& id) { return pale(id); });
  }
  bool moving() const { return motion_.moving(); }
  // Whether the screen doesn't show yet what it will: news, or a slip on its way.
  bool unsettled() const { return !idle() && (dirty() || moving()); }

  // The height kept for free notes at the ruler, in arrange units: the pills at
  // the top edge sit below it. The same whatever the notes look like right now
  // and whether they are in view, so that nothing there jumps.
  double topRow() const {
    using namespace note_slips;
    if (!show_ || std::none_of(spots_.begin(), spots_.end(), [](const note_slips::Note& n) { return n.free; })) return 0;
    return (kPadTop + kLine + kPadBottom) * view_.scale;
  }

  // ---------- typing ----------
  //
  // The slip to type on is board.editing(); the layer opens and closes its
  // field to match and passes every change of the text to typed().

  const std::string& draft() const { return draft_; }
  void typed(std::string text) {
    draft_ = std::move(text);
    dirty_ = true;
  }

  bool edit(const Host& host, const std::string& id) {
    if (!find(id)) return false;
    if (board.editing() == id) return true;
    finish(host, true, false);
    draft_ = find(id)->text;
    board.edit(id);
    return true;
  }

  // Closes the field. `back`: the keyboard goes back to the arrange (Enter and
  // Esc), otherwise it stays where the person clicked.
  void finish(const Host& host, bool keep, bool back) {
    const std::string id = board.editing();
    if (id.empty()) return;
    board.close();
    NoteEvent e;
    e.kind = keep ? NoteEvent::Save : NoteEvent::Cancel;
    e.id = id;
    e.text = std::exchange(draft_, "");
    e.back = back;
    if (keep) written(id, e.text);
    else if (const Note* n = find(id); n && n->text.empty()) written(id, "");  // it was a new one
    host.noteEvent(e);
  }

  void deliver(const Host& host) {
    for (const note_slips::Event& b : board.events()) {
      NoteEvent e;
      e.id = b.id;
      e.x = b.x;
      e.y = b.y;
      switch (b.kind) {
        case note_slips::Event::Edit:
          if (const Note* n = find(b.id)) draft_ = n->text;
          continue;
        case note_slips::Event::Keep:
          e.kind = NoteEvent::Save;
          e.text = std::exchange(draft_, "");
          written(b.id, e.text);
          break;
        case note_slips::Event::Done: e.kind = NoteEvent::Done; break;
        case note_slips::Event::Drop: e.kind = NoteEvent::Drop; break;
      }
      host.noteEvent(e);
    }
  }

 private:
  // The field is closed, and until the next set() says what became of it the
  // note already shows what was written. One without words is gone.
  void written(const std::string& id, const std::string& text) {
    const auto n = std::find_if(notes_.begin(), notes_.end(), [&](const Note& o) { return o.id == id; });
    if (n == notes_.end()) return;
    dirty_ = true;
    if (text.find_first_not_of(" \t\r\n") == std::string::npos) notes_.erase(n);
    else n->text = text;
  }

  // A note the host hasn't confirmed, and since when.
  struct Wait {
    double since = -1;
    bool pale = false;
  };

  std::vector<Note> notes_;
  std::vector<note_slips::Note> spots_, before_;  // same order as notes_; those of the pass before
  std::map<std::string, Wait> waits_;
  std::string draft_;
  note_slips::View view_;
  NoteMotion motion_;
  double t0_ = 0, spp_ = 1;  // the axis of the last pass
  bool show_ = true;
  bool dirty_ = false, changed_ = false;
  bool swayed_ = false;  // the view isn't where it was in the pass before
};

}  // namespace cursor_overlay
