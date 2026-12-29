// How a note stays with the sound it is about.
//
// A note is tied to an item by the item's GUID and to a spot in it by the
// position in the take's source, so moving, trimming and slipping carry it
// along by themselves, as long as REAPER doesn't count a loop's start offset
// anew. An edit can also replace the item: a split leaves the GUID with the
// left half, glue and heal make one item out of two, takes go from one item to
// another. retie() compares the items right before such a step with those right
// after it and says where the note belongs now. Stretch markers are left out:
// moving one moves the sound and leaves the note where it is.
//
// Plain data in, plain data out: no REAPER call, so tools/notes_test.cpp can
// run it against thousands of random edits.
#pragma once

#include <algorithm>
#include <cmath>
#include <map>
#include <optional>
#include <string>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

namespace note_tie {

struct Take {
  std::string guid;
  // What it plays: the file with its section and direction, so the same file
  // reversed is another source. "" without a file (MIDI kept in the project).
  std::string source;
  std::string part;  // the section and direction of `source` alone
  // Positions in the source count in seconds (D_STARTOFFS), for a MIDI take in
  // ticks: `start` is the one at the item's left edge, `rate` how many of them
  // go by per project second (D_PLAYRATE, or the tick rate at the item's end),
  // `length` the whole source (0: unknown).
  double start = 0, rate = 1, length = 0;
  bool midi = false;
  // Where the tempo changes inside a MIDI item, left to right: {seconds into
  // the item, tick there}. Between two of them ticks go by evenly.
  std::vector<std::pair<double, double>> bends;
};

struct Item {
  std::string track;  // GUID
  double pos = 0, len = 0;  // project seconds
  bool loop = true;         // B_LOOPSRC
  std::vector<Take> takes;  // none: an empty item
  int active = 0;
};

using Items = std::map<std::string, Item>;  // by item GUID

struct Place {
  double t = 0, q = 0;  // project seconds, quarter notes
  std::string item;     // "" when it hangs from the ruler
  double off = 0;       // seconds from the item's start
  std::string take;     // "" when the item has none: then `off` is the spot
  double src = 0;       // position in the take's source
  std::string track;
};

// Seconds within which two positions are the same one.
constexpr double kSame = 1e-6;
// A spot that was trimmed off counts as this far inside the edge it sits at.
constexpr double kInside = 1e-4;

inline double rateOf(const Take& k) { return k.rate > 0 ? k.rate : 1; }

// The source position `into` seconds from the item's start, and back. Both go
// on past the item's edges; a looped source is counted through, not wrapped.
inline double srcAt(const Take& k, double into) {
  double t0 = 0, s0 = k.start;
  for (const auto& [t, s] : k.bends) {
    if (into < t) return s0 + (into - t0) * (s - s0) / (t - t0);
    t0 = t;
    s0 = s;
  }
  return s0 + (into - t0) * rateOf(k);
}

inline double intoAt(const Take& k, double src) {
  double t0 = 0, s0 = k.start;
  for (const auto& [t, s] : k.bends) {
    if (src < s) return t0 + (src - s0) * (t - t0) / (s - s0);
    t0 = t;
    s0 = s;
  }
  return t0 + (src - s0) / rateOf(k);
}

inline const Item* findItem(const Items& items, const std::string& guid) {
  const auto it = items.find(guid);
  return it == items.end() ? nullptr : &it->second;
}

inline const Take* findTake(const Item& i, const std::string& guid) {
  if (guid.empty()) return nullptr;
  for (const Take& k : i.takes)
    if (k.guid == guid) return &k;
  return nullptr;
}

inline const Take* activeTake(const Item& i) {
  return i.active >= 0 && i.active < static_cast<int>(i.takes.size()) ? &i.takes[i.active] : nullptr;
}

// Where the spot is in its item, in seconds from the item's start. Outside
// 0..len when it has been trimmed off. Without its take: the stored offset.
inline double placeInto(const Item& i, const Place& p) {
  const Take* k = findTake(i, p.take);
  return k ? intoAt(*k, p.src) : p.off;
}

// Where the note is shown: its spot, at the nearest end while it is trimmed off.
inline double placeTime(const Item& i, const Place& p) {
  return std::max(0.0, i.pos + std::clamp(placeInto(i, p), 0.0, std::max(0.0, i.len)));
}

// The place at project time `t` in an item, in the given take or the active
// one. `q` is left to the caller, who has the tempo map.
inline Place placeAt(const std::string& guid, const Item& i, double t, const Take* k = nullptr) {
  Place p;
  p.item = guid;
  p.track = i.track;
  p.off = std::clamp(t - i.pos, 0.0, std::max(0.0, i.len));
  p.t = std::max(0.0, i.pos + p.off);
  if (!k) k = activeTake(i);
  if (k) {
    p.take = k->guid;
    p.src = srcAt(*k, p.off);
  }
  return p;
}

// An item holds a spot from its start up to, but not including, its end: after
// a split right at the spot, the right half has it.
inline bool holds(const Item& i, double into) { return into >= -kSame && into < i.len - kSame; }

// Whether an item came through a step as it was, apart from where it lies.
inline bool onlyMoved(const Item& a, const Item& b) {
  const auto eq = [](double x, double y) { return std::fabs(x - y) < kSame; };
  if (!eq(a.len, b.len) || a.takes.size() != b.takes.size()) return false;
  for (size_t n = 0; n < a.takes.size(); ++n) {
    const Take &x = a.takes[n], &y = b.takes[n];
    if (x.source != y.source || !eq(x.start, y.start) || !eq(x.rate, y.rate)) return false;
  }
  return true;
}

// Whether a take of the same GUID still plays what it did. The file alone may
// be another one: a copy of it in the project's folder.
inline bool playsOn(const Take& a, const Take& b) {
  const auto eq = [](double x, double y) { return std::fabs(x - y) < kSame; };
  return a.source == b.source || (!a.source.empty() && !b.source.empty() && a.part == b.part && eq(a.start, b.start) &&
                                  eq(a.rate, b.rate) && eq(a.length, b.length));
}

// How many whole source lengths a looped take's start offset fell behind when
// its left edge was dragged or its sound slipped: REAPER keeps the offset
// inside the source, so past either end it counts from the other one. 0 for
// every other edit.
inline double wrappedBy(const Item& a, const Take& ka, const Item& b, const Take& kb) {
  const double same = kSame * rateOf(kb);
  if (!b.loop || kb.length < kInside || std::fabs(rateOf(ka) - rateOf(kb)) > kSame) return 0;
  // A slip says nothing about the way it went: the shorter one.
  if (std::fabs(a.pos - b.pos) <= kSame) return std::round((ka.start - kb.start) / kb.length);
  // At an edge what plays stays where it is in time. An item that was only
  // moved can look like that too, but its start offset is the same.
  if (std::fabs(ka.start - kb.start) <= same && std::fabs(a.pos + a.len - b.pos - b.len) > kSame) return 0;
  const double n = (srcAt(ka, b.pos - a.pos) - kb.start) / kb.length, whole = std::round(n);
  return std::fabs(n - whole) * kb.length < kInside * rateOf(kb) ? whole : 0;
}

// Whether `i` can have been cut out of `whole`: all of its takes, playing the
// same sources at the same speed, and nothing from past its ends.
inline bool cutFrom(const Item& i, const Item& whole) {
  if (i.takes.size() != whole.takes.size()) return false;
  for (size_t n = 0; n < i.takes.size(); ++n) {
    const Take &k = i.takes[n], &from = whole.takes[n];
    if (k.source != from.source || std::fabs(rateOf(k) - rateOf(from)) > kSame) return false;
    double into = intoAt(from, k.start);
    const double round = whole.loop ? from.length / rateOf(from) : 0;  // the start offset may be wrapped
    if (round >= kInside) into -= std::floor(into / round + kSame) * round;
    if (into < -kInside || into + i.len > whole.len + kInside) return false;
  }
  return true;
}

// One step of editing: the items of the project right before and right after it
// (those it left as they were can be left out of both, but for the notes' own),
// with what every note looks up in them.
struct Step {
  struct Seen {
    const std::string* guid;
    const Item* now;
    const Item* was;  // null: a new item
    bool moved;       // and nothing else happened to it
  };
  using List = std::vector<Seen>;

  const Items &before, &after;
  std::unordered_map<std::string, List> bySource, byTrack;  // of `after`
  std::unordered_map<std::string, Seen> byTake;
  std::vector<std::pair<const std::string*, const Item*>> cut;  // of `before`: gone or shorter now

  Step(const Items& b, const Items& a) : before(b), after(a) {
    for (const auto& [guid, i] : after) {
      const Item* was = findItem(before, guid);
      const Seen seen{&guid, &i, was, was && onlyMoved(*was, i)};
      byTrack[i.track].push_back(seen);
      for (size_t n = 0; n < i.takes.size(); ++n) {
        byTake.emplace(i.takes[n].guid, seen);
        const auto twice = [&](const Take& k) { return k.source == i.takes[n].source; };
        if (std::none_of(i.takes.begin(), i.takes.begin() + n, twice)) bySource[i.takes[n].source].push_back(seen);
      }
    }
    for (const auto& [guid, i] : before) {
      const Item* now = findItem(after, guid);
      if (!now || now->len < i.len - kSame) cut.emplace_back(&guid, &i);
    }
  }

  static const List& in(const std::unordered_map<std::string, List>& map, const std::string& key) {
    static const List none;
    const auto it = map.find(key);
    return it == map.end() ? none : it->second;
  }
};

// Where a note belongs after a step, `p` being its place as stored. nullopt:
// nothing to change, which includes a note whose item was already missing
// before (it stays free until its own item is back). When the item goes and
// nothing takes the note over, the tie stays for an undo and only the time and
// track of the place are brought up to date. `others`: it was somebody else's
// step, who may have moved the note along already. `turns`: what wrappedBy()
// added up to for the note's take while the edit was followed bit by bit. Over
// a whole slip the shorter way need not be the one it went.
inline std::optional<Place> retie(const Step& step, const Place& p, bool others = false,
                                  std::optional<double> turns = std::nullopt) {
  const Item* a = findItem(step.before, p.item);
  if (!a) return std::nullopt;
  const Item* b = findItem(step.after, p.item);
  const Take* ka = findTake(*a, p.take);
  const Take* kb = b ? findTake(*b, p.take) : nullptr;

  // The spot just before the step. Trimmed off already: the edge where the
  // note sat; the hidden rest is added again when it goes over by its sound.
  const double into = placeInto(*a, p);
  const double held = std::clamp(into, 0.0, std::max(0.0, a->len - kInside));
  const double t = a->pos + held;
  const double spot = !ka || held == into ? p.src : srcAt(*ka, held);
  const double rest = p.src - spot;

  // Then it fits the item as it is now, but not as it was.
  const auto fits = [&](const Take& k) { return std::fabs(intoAt(k, p.src) - p.off) < kInside; };
  if (others && ka && kb && fits(*kb) && !fits(*ka)) return std::nullopt;

  if (b && !ka) {
    if (holds(*b, held)) return std::nullopt;
  } else if (kb && playsOn(*ka, *kb)) {
    const double shorter = wrappedBy(*a, *ka, *b, *kb), n = turns.value_or(shorter);
    // Also where only the shorter way would move it: others and an undo, who
    // see the slip in one piece, can tell from the place that it stayed.
    if (n != 0 || shorter != 0) {
      Place q = p;
      q.src -= n * kb->length;
      q.off = intoAt(*kb, q.src);
      q.t = placeTime(*b, q);
      return q;
    }
    if (holds(*b, intoAt(*kb, spot))) return std::nullopt;
  } else {
    // Its take is in another item now (imploded, or taken apart again).
    if (const auto at = step.byTake.find(p.take); ka && !kb && !p.take.empty() && at != step.byTake.end()) {
      const Item& i = *at->second.now;
      const Take& k = *findTake(i, p.take);
      if (const double in = intoAt(k, spot); playsOn(*ka, k) && holds(i, in)) {
        Place q = placeAt(*at->second.guid, i, i.pos + in, &k);
        q.src = p.src;
        q.off = intoAt(k, q.src);
        return q;
      }
    }
    // Same item, other sound (glued, reversed, rendered, cropped to another
    // take): what counts is the time. If that is not covered any more, the
    // item is as good as gone.
    if (b && t - b->pos >= -kSame && t - b->pos < b->len + kSame) return placeAt(p.item, *b, t, kb);
    b = nullptr;
  }

  // Otherwise it goes to an item that came to reach the spot in this step:
  // first one with the same sound, then a cut out piece of a MIDI item, then
  // one that lies there now. The nearest in time wins, then the one on the
  // same track.
  const bool noFile = !ka || ka->source.empty();
  const auto sameSound = [&](const Take& k) {
    return ka && k.source == ka->source && (!noFile || k.guid == ka->guid);
  };
  // MIDI has no file to compare, but its ticks go on across a cut: a piece
  // starts at or after the end of what is `left` of the whole item.
  const auto midiPiece = [](const Item& i, const Take& k, const Item& whole, const Item& left, const Take& o) {
    const Take* l = findTake(left, o.guid);
    return l && cutFrom(i, whole) && k.start > srcAt(*l, left.len) - kInside * rateOf(k);
  };
  // A new item can also be a piece of another item cut in the same step, with
  // the same file in it, or moved up to where time was cut out.
  const auto fromAnother = [&](const Item& i) {
    return !cutFrom(i, *a) && std::any_of(step.cut.begin(), step.cut.end(), [&](const auto& o) {
      return *o.first != p.item && cutFrom(i, *o.second);
    });
  };

  std::tuple<int, long long, bool, bool, std::string> best;
  Place found;
  const auto offer = [&](int how, const Step::Seen& o, const Take* k, double src, double at) {
    const Item& i = *o.now;
    const long long away = std::llround(std::fabs(i.pos + at - t) * 1e5);
    const bool otherSlot = !k || !ka || k - i.takes.data() != ka - a->takes.data();
    const auto key = std::make_tuple(how, away, i.track != a->track, otherSlot, *o.guid);
    if ((!found.item.empty() && !(key < best)) || (!o.was && fromAnother(i))) return;
    best = key;
    found = placeAt(*o.guid, i, i.pos + at, k);
    if (!k) return;
    found.src = src;
    found.off = intoAt(*k, src);
  };
  // While the note's item lives, only a new item can take the note over, and
  // one that was only moved never does.
  const auto out = [&](const Step::Seen& o) { return *o.guid == p.item || (o.was && (b || o.moved)); };
  // The same take of a piece, where the item still has all of them.
  const auto slotOf = [&](const Item& i) {
    return ka && i.takes.size() == a->takes.size() ? &i.takes[ka - a->takes.data()] : nullptr;
  };
  const auto pieceOf = [&](const Item& i) {
    const Take* slot = b && noFile ? slotOf(i) : nullptr;
    return slot && midiPiece(i, *slot, *a, *b, *ka);
  };

  if (ka)
    for (const Step::Seen& o : Step::in(step.bySource, ka->source)) {
      if (out(o)) continue;
      const Item& i = *o.now;
      const Take* slot = slotOf(i);
      for (const Take& k : i.takes) {
        if (slot && slot != &k && slot->source == ka->source) continue;
        // Of an item that was there before, the same take; a new one in it
        // says nothing the others didn't.
        const Take* old = o.was ? findTake(*o.was, k.guid) : nullptr;
        if (sameSound(k)) {
          // In a looped item every repetition is the same sound (single waves
          // aside: too many to look through, and too short to matter).
          const double turn = i.loop && k.length >= 0.01 ? k.length : 0;
          const double from = srcAt(k, 0), to = srcAt(k, i.len);
          double src = turn > 0 ? spot + std::ceil((from - spot) / turn - kSame) * turn : spot;
          for (; src < to; src += turn) {
            const double at = intoAt(k, src);
            bool had = false;  // reached it before the step already
            if (o.was)
              for (const Take& w : o.was->takes)
                had |= (!old || old == &w) && sameSound(w) && holds(*o.was, intoAt(w, src));
            if (holds(i, at) && !had) offer(0, o, &k, src + rest, at);
            if (turn <= 0) break;
          }
        } else if (noFile && ka->midi && k.midi && k.source.empty()) {
          const double at = intoAt(k, spot);
          if (holds(i, at) && (std::fabs(i.pos + at - t) < kInside || pieceOf(i) ||
                               (o.was && midiPiece(*a, *ka, i, *o.was, k))))  // joined again
            offer(1, o, &k, spot + rest, at);
        }
      }
    }
  // By time alone: on the same track, where it did not lie before.
  for (const Step::Seen& o : Step::in(step.byTrack, a->track)) {
    const Item& i = *o.now;
    if (!holds(i, t - i.pos) || out(o) || pieceOf(i)) continue;
    if (o.was && ((o.was->track == a->track && holds(*o.was, t - o.was->pos)) || i.len <= o.was->len + kSame)) continue;
    const Take* slot = slotOf(i);
    const Take* k = slot ? slot : activeTake(i);
    if (k && !k->source.empty()) {
      // An item that only got longer still has its own sound there.
      const Take* w = o.was ? findTake(*o.was, k->guid) : nullptr;
      if (b || (w && playsOn(*w, *k))) continue;
    } else if (!noFile) {
      continue;
    }
    offer(2, o, k, k ? srcAt(*k, t - i.pos) : 0, t - i.pos);
  }

  if (found.item.empty()) {
    if (step.after.count(p.item)) return std::nullopt;
    found = p;
    found.t = t;
    found.track = a->track;
    if (std::fabs(p.t - t) < kSame && p.track == found.track) return std::nullopt;
  }
  return found;
}

inline std::optional<Place> retie(const Items& before, const Items& after, const Place& p, bool others = false,
                                  std::optional<double> turns = std::nullopt) {
  return retie(Step(before, after), p, others, turns);
}

}  // namespace note_tie
