// How the stickies in the arrange are laid out and how they take the mouse,
// shared by the platform layers (cursor_overlay_mac.mm, cursor_overlay_win.cpp,
// cursor_overlay_linux.cpp), which only measure text and draw what comes out.
//
// A sticky hangs from the lower edge of its item, or from the ruler. At rest it
// is a slip of one to three lines or, without room, a flap; opened it shows the
// whole text. At the ruler it hangs lower where it would lie on the buttons of
// an item. What lies on one row makes room for the next: slips get narrower,
// and notes that begin at nearly the same place share one slip, a pile.
//
// Positions go in and come out unrounded, in arrange units (those of
// cursor_overlay::Host); sizes are meant in points and multiplied by the
// scale. The form of a slip never depends on where the view is scrolled to, so
// nothing flickers: only the platform layer rounds, when it draws. No REAPER
// and no platform call in here, and time is passed in, so tools/notes_test.cpp
// can run all of it.
#pragma once

#include <algorithm>
#include <cmath>
#include <functional>
#include <iterator>
#include <limits>
#include <map>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace note_slips {

constexpr int kNoteChars = 500;  // the most characters a note can have (talk.rs)

// ---------- sizes, in points ----------

constexpr double kTextSize = 11, kSmallSize = 10;  // fonts: text; name and number
constexpr double kLine = 13;                       // line height the text is drawn with
constexpr double kPadX = 8;
constexpr double kPadTop = 4, kPadBottom = 3;       // around the lines: that puts the capitals in the middle
constexpr double kWidth = 160, kWideWidth = 240;  // the second one above kWideLines lines
constexpr int kWideLines = 6, kRestLines = 3;
constexpr double kMinWidth = 60;           // narrower than that a slip becomes a flap
constexpr double kGap = 3;                 // to the next slip, when it had to get narrower
constexpr double kFlapW = 14, kFlapH = 10;
constexpr double kPile = 14;               // notes that begin closer than that share a slip
constexpr double kEnd = 24;                // the least of its item a slip hangs under
constexpr double kFootGap = 4, kCircle = 15, kFootPad = 1;  // above the circle, and below it besides kPadBottom
constexpr double kNumberGap = 6;
constexpr double kKeepClear = 46;          // of an item's top, for the slip of the row above
constexpr double kLowest = 40;             // how far below the ruler a slip still hangs from it
constexpr double kDragFrom = 4;            // movement that makes a press a drag
constexpr double kRestWithin = 3;          // the pointer still counts as resting

// ---------- times, in seconds ----------

constexpr double kOpenAfter = 0.5;  // the pointer has to rest this long
constexpr double kUntick = 2;       // a ticked note can be taken back this long
constexpr double kDoneWait = 1;     // then the tick has this long to arrive
constexpr double kPaleAfter = 1;    // a note without the host's word shows it from then on

// Differences below this are rounding noise of the scroll position. All
// comparisons with a limit leave that much room, so a distance of exactly
// 14 or 60 gives the same form at every scroll position.
constexpr double kNoise = 1.0 / 1024;

struct Rect {
  double x = 0, y = 0, w = 0, h = 0;
  bool operator==(const Rect&) const = default;
  bool has(double px, double py) const { return px >= x && px < x + w && py >= y && py < y + h; }
};

// An open note, with where its item is on screen right now. Pass all notes
// under one row, also those outside of the view: they count for its room.
struct Note {
  std::string id;
  std::string text;  // while it is edited: what is in the field
  double x = 0;      // the spot
  double left = 0, right = 0;  // its item, or
  double top = 0, bottom = 0;  // the lane it is in
  double below = std::numeric_limits<double>::infinity();  // full height of the next row; none: infinity
  double clipTop = 0;    // where the pinned tracks end, for an item that is not on one
  bool oneLine = false;  // under the last pinned track
  bool free = false;     // hangs from the ruler: only `x` counts
  bool hidden = false;   // its track or lane is not shown: only `x` counts
  bool dragged = false;  // its item is being dragged, by whomever
  bool mine = false;
  bool operator==(const Note&) const = default;
};

struct View {
  double w = 0, h = 0, scale = 1;
  bool off = false;  // notes are switched off: only opened ones show
  std::vector<Rect> buttons;  // of the items right below the ruler
  bool operator==(const View&) const = default;
};

// The size of a text wrapped at `width` (0: not wrapped, one line), in arrange
// units. `smallFont` is the size of name and number.
struct Extent {
  double w = 0;
  int lines = 1;
};
using Measure = std::function<Extent(const std::string& text, double width, bool smallFont)>;

enum class Form {
  Flap,  // paper with at most a number
  Slip,  // `lines` lines, cut off after the last
  Open,  // the whole text, name and circle
  Edit,  // paper for the text field at `textBox`
};

struct Slip {
  int note = 0;  // index in the notes passed to layout()
  std::string id;
  Form form = Form::Slip;
  Rect r;
  std::string text;  // at rest with line breaks as spaces
  Rect textBox;
  double wrap = 0;  // width the text is laid out with, that of textBox
  int lines = 0;    // ends with "..." after that many
  bool cut = false;  // and there is more of it
  std::string number;  // of a pile: how many, opened which of them ("2/3")
  Rect numberBox;
  std::string next;  // the note a click on the number opens
  Rect nameBox, circle;  // Open only
  bool filled = false;   // ticked, can still be taken back
  bool held = false;     // hangs on the pointer
};

enum class Part { Nothing, Paper, Text, Circle, Number, Field };

struct Hit {
  std::string id;
  Part part = Part::Nothing;
};

// Who gets a mouse event. Over a slip REAPER must not see it.
enum class Owner { Reaper, Slip, Field };

struct Event {
  enum Kind {
    Edit,  // open the text field on this note
    Keep,  // close the text field and keep what is in it
    Done,  // ticked off for good
    Drop,  // let go at x, y: over an item or the ruler the note goes there
  } kind = Edit;
  std::string id;
  double x = 0, y = 0;
};

// Sorts by a position and hands every run of equal ones on. Positions carry
// noise, so nearly the same is the same.
template <class It, class Key, class Next>
void sortRuns(It first, It last, Key key, Next next) {
  std::sort(first, last, [&](const auto& a, const auto& b) { return key(a) < key(b); });
  while (first != last) {
    It end = first;
    do ++end;
    while (end != last && key(*end) - key(*first) < 10 * kNoise);
    next(first, end);
    first = end;
  }
}

class Board {
 public:
  // Lays everything out anew, bottom to top. Call it when notes or view have
  // changed or dirty() says so. A note that is opened or edited has to be in
  // `notes` from then on; an edited one until the field is closed, also when
  // it was deleted meanwhile.
  const std::vector<Slip>& layout(const std::vector<Note>& notes, const View& view, const Measure& measure) {
    if (view.scale != view_.scale || sizes_.size() > 4000) sizes_.clear();
    view_ = view;
    measure_ = &measure;
    forgetMissing(notes);

    slips_.clear();
    std::map<std::string, Rest> rests;
    // Dragged items' notes neither get nor make room, so they are rows apart.
    for (const bool dragged : {false, true})
      for (const bool free : {false, true}) {
        std::vector<int> some;
        for (int n = 0; n < static_cast<int>(notes.size()); ++n) {
          const Note& o = notes[n];
          if (o.dragged == dragged && o.free == free && o.id != held_ && !sent(o.id) && (free || inRow(o))) some.push_back(n);
        }
        sortRuns(some.begin(), some.end(), [&](int n) { return free ? 0 : notes[n].bottom; },
                 [&](auto a, auto b) { layoutRow(notes, a, b, rests); });
      }
    for (int n = 0; n < static_cast<int>(notes.size()); ++n) {
      const Note& o = notes[n];
      if (o.id == held_) hold(o, n, rests);
      else if (o.id == edit_ || (o.id == open_ && !o.free && o.hidden)) {
        // Not in a row, or its row is scrolled away.
        const bool there = std::any_of(slips_.begin(), slips_.end(), [&](const Slip& s) { return s.id == o.id; });
        if (!there) grow(o, n, startOf(o), 0, "", "");
      }
    }
    rests_ = std::move(rests);
    std::stable_sort(slips_.begin(), slips_.end(), [&](const Slip& a, const Slip& b) { return level(notes, a) < level(notes, b); });

    // What scrolled away under the pointer is left, and what came to lie under
    // it does not open before the pointer moves.
    if (at(px_, py_).id != hover_) leaveSlip();
    measure_ = nullptr;
    return slips_;
  }

  const std::vector<Slip>& slips() const { return slips_; }

  // What lies at a point. Over a part of a slip the pointer is an arrow, over
  // the field a text cursor.
  Hit at(double x, double y) const {
    const double s = view_.scale;
    for (auto i = slips_.rbegin(); i != slips_.rend(); ++i) {
      if (!i->r.has(x, y)) continue;
      if (i->form == Form::Edit) return {i->id, Part::Field};
      const Rect &c = i->circle, &n = i->numberBox;
      if (c.w > 0 && x >= c.x - 4 * s && y >= c.y - 2 * s) return {i->id, Part::Circle};
      if (i->form != Form::Flap && n.w > 0 && x >= n.x - 4 * s && y < n.y + n.h) return {i->id, Part::Number};
      return {i->id, i->textBox.has(x, y) ? Part::Text : Part::Paper};
    }
    return {};
  }

  // ---------- the mouse ----------
  //
  // The press decides who gets everything up to the release. Pass every press
  // here, those of a double click and of the other buttons too; `plain` is the
  // left button without a modifier key. release() is for the left button.

  Owner press(double x, double y, bool plain) {
    if (!plain && press_.down && press_.owner == Owner::Slip) return Owner::Slip;
    px_ = x;
    py_ = y;
    const Hit h = at(x, y);
    press_ = Press();
    press_.down = true;
    if (h.part == Part::Field) return press_.owner = Owner::Field;
    // Everywhere else closes the field, and an opened note unless it is on it.
    dirty_ = true;
    if (!edit_.empty()) say(Event::Keep, std::exchange(edit_, ""));
    if (!plain || h.part == Part::Nothing) {
      open_.clear();
      leaveSlip();
      return press_.owner = Owner::Reaper;
    }
    press_.hit = h;
    press_.x = x;
    press_.y = y;
    for (const Slip& s : slips_)
      if (s.id == h.id) {
        press_.next = s.next;
        press_.dx = x - s.r.x;
        press_.dy = y - s.r.y;
      }
    press_.wasOpen = open_ == h.id;
    if (!press_.wasOpen) open_.clear();
    return press_.owner = Owner::Slip;
  }

  // `down`: whether a button is held.
  Owner move(double x, double y, bool down, double now) {
    const bool moved = x != px_ || y != py_;
    px_ = x;
    py_ = y;
    if (press_.down && !down) {  // the release went elsewhere
      if (!held_.empty()) cancel();
      press_ = Press();
    }
    if (press_.down && press_.owner != Owner::Reaper) {
      if (press_.owner == Owner::Slip && held_.empty() && !press_.hit.id.empty() &&
          std::hypot(x - press_.x, y - press_.y) >= kDragFrom * view_.scale) {
        held_ = press_.hit.id;
        open_.clear();
        leaveSlip();
      }
      dirty_ = dirty_ || !held_.empty();
      return press_.owner;
    }
    if (down) {  // REAPER is dragging
      leaveSlip();
      return Owner::Reaper;
    }
    const Hit h = at(x, y);
    const double away = std::hypot(x - restX_, y - restY_);
    if (moved && (h.id != hover_ || away > kRestWithin * view_.scale)) {
      if (h.id != hover_) leaveSlip();
      hover_ = h.id;
      hoverAt_ = now;
      restX_ = x;
      restY_ = y;
    }
    return h.part == Part::Nothing ? Owner::Reaper : h.part == Part::Field ? Owner::Field : Owner::Slip;
  }

  Owner release(double x, double y, double now) {
    px_ = x;
    py_ = y;
    const Press p = std::exchange(press_, Press());
    if (p.owner != Owner::Slip || p.hit.id.empty()) return p.owner;
    dirty_ = true;
    if (!held_.empty()) {
      say(Event::Drop, std::exchange(held_, ""), x, y);
    } else if (p.hit.part == Part::Circle) {
      if (!ticks_.erase(p.hit.id)) ticks_[p.hit.id] = {now + kUntick, false};
    } else if (p.hit.part == Part::Number) {
      open_ = p.next;
      leaveSlip();
    } else if (p.hit.part == Part::Text && p.wasOpen && mine_.count(p.hit.id) && !ticks_.count(p.hit.id)) {
      edit(p.hit.id);
      say(Event::Edit, p.hit.id);
    } else {
      open_ = p.hit.id;
    }
    return Owner::Slip;
  }

  // The pointer left the arrange.
  void leave() {
    px_ = py_ = -1;
    if (!press_.down) leaveSlip();
  }

  // Esc. Whether it put a held note back; the rest of that press does nothing.
  bool cancel() {
    if (held_.empty()) return false;
    held_.clear();
    press_.hit = Hit();
    dirty_ = true;
    return true;
  }

  // Call it often enough for the times above.
  void tick(double now) {
    if (!hover_.empty() && peek_ != hover_ && open_ != hover_ && edit_.empty() && !press_.down && now - hoverAt_ >= kOpenAfter - 1e-9) {
      peek_ = hover_;
      dirty_ = true;
    }
    for (auto i = ticks_.begin(); i != ticks_.end();) {
      auto& [id, t] = *i;
      if (!t.sent && now >= t.due - 1e-9) {
        t.sent = dirty_ = true;
        if (open_ == id) open_.clear();
        say(Event::Done, id);
      }
      // Refused, or never arrived: then the note is simply back.
      if (t.sent && now >= t.due + kDoneWait) {
        i = ticks_.erase(i);
        dirty_ = true;
      } else {
        ++i;
      }
    }
  }

  // What is ticked off can't be taken back from now on: the notes are about to
  // go away.
  void settle(double now) {
    for (auto& [id, t] : ticks_) t.due = std::min(t.due, now);
    tick(now);
  }

  // ---------- from outside ----------

  // "" closes the opened note; the text field stays.
  void open(const std::string& id) {
    if (!id.empty() && !edit_.empty() && edit_ != id) say(Event::Keep, std::exchange(edit_, ""));
    if (edit_.empty()) open_ = id;
    if (id.empty()) leaveSlip();
    dirty_ = true;
  }
  // The caller opens the field itself.
  void edit(const std::string& id) {
    if (!edit_.empty() && edit_ != id) say(Event::Keep, edit_);
    edit_ = id;
    editY_ = 0;
    open_.clear();
    leaveSlip();
    dirty_ = true;
  }
  // Closes the field or the opened note; no event.
  void close() {
    edit_.clear();
    open_.clear();
    leaveSlip();
    dirty_ = true;
  }

  const std::string& opened() const { return open_; }
  const std::string& editing() const { return edit_; }
  const std::string& held() const { return held_; }
  // Whether somebody is busy with a note: it shows then, even with notes off.
  bool inUse() const {
    return !open_.empty() || !edit_.empty() || !held_.empty() ||
           std::any_of(ticks_.begin(), ticks_.end(), [](const auto& t) { return !t.second.sent; });
  }
  // Ticked off for good, and only waiting to be taken from the notes.
  bool sent(const std::string& id) const {
    const auto i = ticks_.find(id);
    return i != ticks_.end() && i->second.sent;
  }
  bool dirty() const { return dirty_; }
  std::vector<Event> events() { return std::exchange(events_, {}); }

 private:
  // How a note looks at rest.
  struct Rest {
    bool flap = true;
    double w = 0, wrap = 0;
    int lines = 0;
  };
  struct Press {
    bool down = false;
    Owner owner = Owner::Reaper;
    Hit hit;
    std::string next;
    bool wasOpen = false;
    double x = 0, y = 0, dx = 0, dy = 0;
  };
  struct Tick {
    double due = 0;
    bool sent = false;
  };

  void say(Event::Kind kind, const std::string& id, double x = 0, double y = 0) {
    Event e;
    e.kind = kind;
    e.id = id;
    e.x = x;
    e.y = y;
    events_.push_back(e);
  }

  void leaveSlip() {
    if (!peek_.empty()) dirty_ = true;
    peek_.clear();
    hover_.clear();
  }

  bool grown(const std::string& id) const { return id == edit_ || id == peek_ || id == open_ || ticks_.count(id); }

  static bool inRow(const Note& n) { return !n.hidden && n.bottom > n.clipTop; }

  // Later in this order lies above.
  int level(const std::vector<Note>& notes, const Slip& s) const {
    if (s.held) return 6;
    if (s.form == Form::Edit) return 5;
    if (s.form == Form::Open) return s.id == peek_ ? 4 : s.id == open_ ? 3 : 2;
    return notes[s.note].dragged ? 1 : 0;
  }

  void forgetMissing(const std::vector<Note>& notes) {
    std::map<std::string, bool> here;
    for (const Note& n : notes) here[n.id] = n.mine;
    const auto gone = [&](const std::string& id) { return !id.empty() && !here.count(id); };
    if (gone(edit_)) say(Event::Keep, std::exchange(edit_, ""));
    if (gone(open_)) open_.clear();
    if (gone(held_)) cancel();
    for (auto i = ticks_.begin(); i != ticks_.end();) i = gone(i->first) ? ticks_.erase(i) : std::next(i);
    mine_.clear();
    for (const auto& [id, mine] : here)
      if (mine) mine_[id] = true;
    dirty_ = false;
  }

  Extent size(const std::string& text, double width, bool smallFont = false) {
    const auto key = std::make_tuple(text, width, smallFont);
    const auto i = sizes_.find(key);
    return i != sizes_.end() ? i->second : sizes_[key] = (*measure_)(text, width, smallFont);
  }

  double numberWidth(const std::string& number) {
    return number.empty() ? 0 : std::ceil(size(number, 0, true).w) + kNumberGap * view_.scale;
  }

  static std::string flat(std::string text) {
    std::replace(text.begin(), text.end(), '\n', ' ');
    text.erase(std::remove(text.begin(), text.end(), '\r'), text.end());
    return text;
  }

  // Where a slip begins: at the spot, but always under its own item.
  double startOf(const Note& n) const {
    return n.free || n.hidden ? n.x : std::max(n.left, std::min(n.x, n.right - kEnd * view_.scale));
  }

  double heightOf(const Rest& f) const {
    return (f.flap ? kFlapH : kPadTop + f.lines * kLine + kPadBottom) * view_.scale;
  }

  // At the lower edge of the view a slip moves up over its item, but not into
  // the part that a slip of the row above may cover.
  double restY(const Note& n, double h) const {
    if (n.free || n.hidden) return 0;
    const double highest = n.top + std::min((n.bottom - n.top) / 2, kKeepClear * view_.scale);
    return std::max(n.clipTop, std::min(n.bottom, std::max(highest, view_.h - h)));
  }

  // At the ruler a slip leaves the items' buttons free, as long as it finds a
  // place near enough to it.
  double rulerY(double x, double w, double h) const {
    double y = 0;
    for (auto b = view_.buttons.begin(); b != view_.buttons.end();) {
      if (b->x < x + w - kNoise && b->x + b->w > x + kNoise && b->y < y + h - kNoise && b->y + b->h > y + kNoise) {
        y = b->y + b->h;
        b = view_.buttons.begin();
      } else {
        ++b;
      }
    }
    return y <= kLowest * view_.scale ? y : 0;
  }

  // The form at rest with `room` to the start of the next slip.
  Rest restOf(const Note& n, const std::string& number, double room) {
    const double s = view_.scale, pads = 2 * kPadX * s;
    Rest f;
    // At most half of what is below gets covered.
    const double fits = (n.below / s / 2 - kPadTop - kPadBottom) / kLine + kNoise;
    int most = n.free || n.oneLine ? 1 : fits >= kRestLines ? kRestLines : static_cast<int>(std::max(0.0, fits));
    if (!n.free && n.right - n.left < kEnd * s - kNoise) most = 0;
    if (most > 0) {
      const double column = numberWidth(number), full = kWidth * s - pads - column;
      const std::string text = flat(n.text);
      f.flap = false;
      f.lines = 1;
      f.wrap = std::ceil(size(text, 0).w);
      if (f.wrap > full) {
        f.wrap = full;
        f.lines = std::clamp(size(text, full).lines, 1, most);
      }
      f.w = std::max(kEnd * s, f.wrap + pads + column);
      if (f.w > room + kNoise) {  // it would cover the next one
        f.w = std::floor(room - kGap * s + kNoise);
        f.lines = 1;
        f.flap = f.w < kMinWidth * s - kNoise;
      }
    }
    if (f.flap) f.w = kFlapW * s;
    return f;
  }

  Slip& add(const Note& n, int index, Form form, const Rect& r) {
    Slip s;
    s.note = index;
    s.id = n.id;
    s.form = form;
    s.r = r;
    slips_.push_back(s);
    return slips_.back();
  }

  void putNumber(Slip& s, const std::string& number, const std::string& next) {
    if (number.empty()) return;
    const double k = view_.scale, w = numberWidth(number) - kNumberGap * k;
    s.number = number;
    s.next = next;
    s.numberBox = s.form == Form::Flap ? s.r : Rect{s.r.x + s.r.w - kPadX * k - w, s.r.y + kPadTop * k, w, kLine * k};
  }

  Slip& addRest(const Note& n, int index, const Rest& f, double x, double y, const std::string& number, const std::string& next) {
    const double s = view_.scale;
    Slip& o = add(n, index, f.flap ? Form::Flap : Form::Slip, {x, y, f.w, heightOf(f)});
    putNumber(o, number, next);
    if (f.flap) return o;
    o.text = flat(n.text);
    o.wrap = std::min(f.wrap, f.w - 2 * kPadX * s - numberWidth(number));
    o.lines = f.lines;
    o.cut = size(o.text, o.wrap).lines > o.lines;
    o.textBox = {x + kPadX * s, y + kPadTop * s, o.wrap, f.lines * kLine * s};
    return o;
  }

  // The whole text from `x`, moved so that it is inside the view. An edited one
  // is there even when its place is not; its foot is left out. `top` is for a
  // note at the ruler.
  void grow(const Note& n, int index, double x, double top, const std::string& number, const std::string& next) {
    const double s = view_.scale, pads = 2 * kPadX * s;
    const bool edited = n.id == edit_;
    std::string text = n.text;
    // The field needs a line for the cursor.
    if (edited && (text.empty() || text.back() == '\n')) text += 'x';
    const double column = edited ? 0 : numberWidth(number);
    const double foot = edited ? 0 : (kFootGap + kCircle + kFootPad) * s;
    double w = kWidth * s;
    int lines = size(text, w - pads - column).lines;
    if (lines > kWideLines) {
      w = kWideWidth * s;
      lines = size(text, w - pads - column).lines;
    }
    const double rim = (kPadTop + kPadBottom) * s + foot;
    lines = std::clamp(static_cast<int>((view_.h - rim) / (kLine * s) + kNoise), 1, std::max(1, lines));
    const double h = rim + lines * kLine * s;

    // Where its item is hidden, an opened one hangs from the ruler; the field
    // stays where it was.
    double y = edited && n.hidden ? editY_ : n.free ? top : restY(n, h);
    y = std::max(0.0, std::min(y, view_.h - h));
    x = std::max(0.0, std::min(x, view_.w - w));
    if (edited) editY_ = y;

    Slip& o = add(n, index, edited ? Form::Edit : Form::Open, {x, y, w, h});
    o.text = n.text;
    o.wrap = w - pads - column;
    o.lines = lines;
    o.textBox = {x + kPadX * s, y + kPadTop * s, o.wrap, lines * kLine * s};
    if (edited) return;
    putNumber(o, number, next);
    o.filled = ticks_.count(n.id) > 0;
    const double footY = y + h - (kPadBottom + kFootPad + kCircle) * s;
    o.circle = {x + w - (kPadX + kCircle) * s, footY, kCircle * s, kCircle * s};
    o.nameBox = {x + kPadX * s, footY + (kCircle - kLine) / 2 * s, o.circle.x - x - 2 * kPadX * s, kLine * s};
  }

  // One row, its notes in any order.
  template <class It>
  void layoutRow(const std::vector<Note>& notes, It first, It last, std::map<std::string, Rest>& rests) {
    const double s = view_.scale;
    const auto start = [&](int n) { return startOf(notes[n]); };
    sortRuns(first, last, start, [&](It a, It b) {
      sortRuns(a, b, [&](int n) { return notes[n].x; }, [&](It c, It d) {
        std::sort(c, d, [&](int m, int n) { return notes[m].id < notes[n].id; });
      });
    });
    while (first != last) {
      const double x = start(*first);
      It end = first;
      do ++end;
      while (end != last && start(*end) - x < kPile * s - kNoise);
      const double room = end == last ? std::numeric_limits<double>::infinity() : start(*end) - x;

      // One of a pile shows: what is in use, else the first.
      const int count = static_cast<int>(end - first);
      It top = first;
      for (const std::string* id : {&edit_, &peek_, &open_}) {
        const It i = id->empty() ? end : std::find_if(first, end, [&](int n) { return notes[n].id == *id; });
        if (i != end) {
          top = i;
          break;
        }
      }
      if (!grown(notes[*top].id)) {
        const It i = std::find_if(first, end, [&](int n) { return ticks_.count(notes[n].id) > 0; });
        if (i != end) top = i;
      }
      const Note& n = notes[*top];
      const Note& head = notes[*first];
      const std::string next = count > 1 ? notes[*(top + 1 == end ? first : top + 1)].id : "";
      const std::string many = count > 1 ? std::to_string(std::min(count, 99)) : "";

      // While its item is dragged a slip keeps the form it had.
      const auto old = rests_.find(head.id);
      const Rest f = head.dragged && old != rests_.end() ? old->second : restOf(head, many, room);
      rests[head.id] = f;
      const double y = head.free ? rulerY(x, f.w, heightOf(f)) : restY(head, heightOf(f));
      const bool seen = x < view_.w && x + f.w > 0 && y < view_.h;
      if (n.id == edit_ || (seen && grown(n.id)))
        grow(n, *top, x, y, count > 1 ? std::to_string(top - first + 1) + "/" + std::to_string(count) : "", next);
      else if (seen && !view_.off)
        addRest(n, *top, f, x, y, many, next);
      first = end;
    }
  }

  // On the pointer, in the form it has at rest.
  void hold(const Note& n, int index, std::map<std::string, Rest>& rests) {
    const auto old = rests_.find(n.id);
    const Rest f = old != rests_.end() ? old->second : restOf(n, "", std::numeric_limits<double>::infinity());
    rests[n.id] = f;
    addRest(n, index, f, px_ - std::min(press_.dx, f.w / 2), py_ - std::min(press_.dy, heightOf(f) / 2), "", "").held = true;
  }

  View view_;
  const Measure* measure_ = nullptr;  // during layout()
  std::map<std::tuple<std::string, double, bool>, Extent> sizes_;
  std::vector<Slip> slips_;
  std::map<std::string, Rest> rests_;
  std::map<std::string, bool> mine_;

  std::string open_, edit_, peek_;  // kept open, in the field, open under the pointer
  double editY_ = 0;
  std::map<std::string, Tick> ticks_;
  std::vector<Event> events_;
  bool dirty_ = false;

  double px_ = -1, py_ = -1;  // the pointer
  std::string hover_;         // the slip it moved onto, since when, and where it rests
  double hoverAt_ = 0, restX_ = -1, restY_ = -1;
  Press press_;
  std::string held_;  // the note being dragged
};

}  // namespace note_slips
