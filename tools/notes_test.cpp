// Unit test for the pure helpers behind the notes in the arrange:
// extension/src/note_tie.h (which item a note belongs to after an edit) and
// extension/src/note_slips.h (how the stickies are laid out and take the
// mouse) and extension/src/note_motion.h (how they get from one look to the
// next). Also extension/src/ping_lines.h (where the lines of pings and their
// name tags stand, and how long). No REAPER and no Rust library needed.
//
// Build & run:
//   clang++ -std=c++20 -Wall -Wextra -Iextension/src tools/notes_test.cpp
//     -o /tmp/notes_test && /tmp/notes_test   (one line)
//   (g++ takes the same line; MSVC: cl /std:c++20 /EHsc /utf-8 /W4
//   /I extension\src tools\notes_test.cpp /Fe:notes_test.exe && notes_test.exe)

#undef NDEBUG
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <random>
#include <set>

#include "note_slips.h"
#include "note_stage.h"
#include "note_tie.h"
#include "ping_lines.h"

static bool near(double a, double b, double eps = 1e-6) { return std::fabs(a - b) < eps; }

// The same numbers on every platform (the standard distributions differ).
struct Rng {
  std::mt19937_64 g;
  explicit Rng(uint64_t seed) : g(seed * 0x9e3779b97f4a7c15ull + 1) {}
  double unit() { return static_cast<double>(g() >> 11) * 0x1.0p-53; }
  double in(double a, double b) { return a + (b - a) * unit(); }
  int below(int n) { return static_cast<int>(g() % static_cast<uint64_t>(n)); }
};

// ---------- note_tie.h: one edit at a time ----------

using note_tie::Item;
using note_tie::Items;
using note_tie::Place;
using note_tie::Take;
using note_tie::placeAt;
using note_tie::placeTime;
using note_tie::retie;

static Take fileTake(const std::string& guid, const std::string& source, double start, double rate = 1, double length = 40) {
  Take k;
  k.guid = guid;
  k.source = source;
  k.start = start;
  k.rate = rate;
  k.length = length;
  return k;
}

static Take midiTake(const std::string& guid, double tick, double rate = 1920) {
  Take k = fileTake(guid, "", tick, rate, 0);
  k.midi = true;
  return k;
}

static Item item(const std::string& track, double pos, double len, std::vector<Take> takes, int active = 0) {
  Item i;
  i.track = track;
  i.pos = pos;
  i.len = len;
  i.takes = std::move(takes);
  i.active = active;
  return i;
}

// The step and its undo; checks that undo brings the note back to where it was.
static Place stepAndBack(const Items& before, const Items& after, const Place& p) {
  const Place q = retie(before, after, p).value_or(p);
  const Place back = retie(after, before, q).value_or(q);
  assert(back.item == p.item && back.take == p.take && near(back.src, p.src));
  return q;
}

static bool isAt(const Items& items, const Place& p, const std::string& guid, double t) {
  return p.item == guid && items.count(guid) && near(placeTime(items.at(guid), p), t);
}

static void testPlaces() {
  // A take at double speed, two seconds into its file.
  const Item i = item("T1", 10, 8, {fileTake("k1", "a.wav", 2, 2)});
  Place p = placeAt("A", i, 13);
  assert(p.item == "A" && p.take == "k1" && p.track == "T1" && near(p.src, 8) && near(p.off, 3) && near(p.t, 13));
  assert(near(placeTime(i, p), 13));
  // Trimmed on the left, slipped, played slower: it stays on the same sound.
  assert(near(placeTime(item("T1", 12, 6, {fileTake("k1", "a.wav", 6, 2)}), p), 13));
  assert(near(placeTime(item("T1", 10, 8, {fileTake("k1", "a.wav", 4, 2)}), p), 12));
  assert(near(placeTime(item("T1", 10, 16, {fileTake("k1", "a.wav", 2, 1)}), p), 16));
  // Trimmed off: the nearest end; back when the item is pulled open again.
  assert(near(placeTime(item("T1", 10, 1, {fileTake("k1", "a.wav", 2, 2)}), p), 11));
  assert(near(placeTime(item("T1", 15, 3, {fileTake("k1", "a.wav", 12, 2)}), p), 15));
  // Outside of the item: held inside. Never before the start of the project.
  assert(near(placeAt("A", i, 5).t, 10) && near(placeAt("A", i, 99).t, 18));
  assert(near(placeTime(item("T1", -3, 8, {fileTake("k1", "a.wav", 2, 2)}), placeAt("A", i, 10)), 0));
  // Its take is gone, or there is none: seconds from the item's start.
  assert(near(placeTime(item("T1", 20, 8, {fileTake("k9", "b.wav", 0)}), p), 23));
  const Item empty = item("T1", 4, 6, {});
  p = placeAt("E", empty, 7);
  assert(p.take.empty() && near(p.off, 3) && near(placeTime(empty, p), 7));
  // Of several takes the active one; another can be asked for.
  const Item two = item("T1", 10, 8, {fileTake("k1", "a.wav", 0), fileTake("k2", "b.wav", 5)}, 1);
  assert(placeAt("A", two, 12).take == "k2" && near(placeAt("A", two, 12).src, 7));
  assert(placeAt("A", two, 12, &two.takes[0]).take == "k1");
  // MIDI across tempo changes: ticks go by at another rate in each part.
  Item m = item("T1", 10, 12, {midiTake("m1", 960, 1920)});
  m.takes[0].bends = {{4, 960 + 4 * 960.0}, {8, 960 + 4 * 960.0 + 4 * 1440.0}};
  for (double t = 10; t <= 22; t += 0.25) assert(near(placeTime(m, placeAt("M", m, t)), t));
  assert(near(placeAt("M", m, 12).src, 960 + 2 * 960) && near(placeAt("M", m, 21).src, 960 + 4 * 960 + 4 * 1440 + 3 * 1920));
  assert(near(note_tie::srcAt(m.takes[0], -1), 0) && near(note_tie::intoAt(m.takes[0], 0), -1));
}

static void testPlainEdits() {
  const Items one = {{"A", item("T1", 10, 8, {fileTake("k1", "a.wav", 2)})}};
  const Items split = {{"A", item("T1", 10, 3, {fileTake("k1", "a.wav", 2)})},
                       {"B", item("T1", 13, 5, {fileTake("k2", "a.wav", 5)})}};
  // Split: the half that has the spot. Right at the cut that is the right one.
  assert(!retie(one, split, placeAt("A", one.at("A"), 12.9)));
  Place p = stepAndBack(one, split, placeAt("A", one.at("A"), 15));
  assert(isAt(split, p, "B", 15) && p.take == "k2" && near(p.src, 7) && near(p.off, 2));
  assert(isAt(split, stepAndBack(one, split, placeAt("A", one.at("A"), 13)), "B", 13));

  // Heal is that undo done by hand: the right half goes into the left one.
  p = stepAndBack(split, one, placeAt("B", split.at("B"), 15));
  assert(isAt(one, p, "A", 15));
  assert(!retie(split, one, placeAt("A", split.at("A"), 11)));

  // Glue, to a new item or to the left one: another file, the same time.
  const Items glued = {{"G", item("T1", 10, 8, {fileTake("k3", "glued.wav", 0)})}};
  const Items gluedInto = {{"A", item("T1", 10, 8, {fileTake("k1", "glued.wav", 0)})}};
  for (const double t : {11.0, 15.0}) {
    const std::string from = t < 13 ? "A" : "B";
    p = stepAndBack(split, glued, placeAt(from, split.at(from), t));
    assert(isAt(glued, p, "G", t) && near(p.src, t - 10));
    p = stepAndBack(split, gluedInto, placeAt(from, split.at(from), t));
    assert(isAt(gluedInto, p, "A", t) && near(p.src, t - 10));
  }

  // Ripple delete: the next item slides under the note, but it is another one.
  // The note keeps its tie for the undo and only learns where it was.
  const Items row = {{"A", item("T1", 0, 5, {fileTake("k1", "a.wav", 0)})},
                     {"B", item("T1", 5, 5, {fileTake("k2", "a.wav", 5)})}};
  const Items rippled = {{"B", item("T1", 0, 5, {fileTake("k2", "a.wav", 5)})}};
  p = placeAt("A", row.at("A"), 2);
  p.t = 1;
  const auto freed = retie(row, rippled, p);
  assert(freed && freed->item == "A" && near(freed->t, 2) && near(freed->src, 2) && freed->track == "T1");
  assert(!retie(row, rippled, *freed));
  assert(!retie(rippled, row, *freed));  // already free: its own item brings it back by itself

  // A shared edge pulled over the spot, and an item dragged over it that trims
  // what is behind: the neighbour was there before and never gets the note.
  Items edge = row;
  edge.at("A").len = 1;
  edge.at("B") = item("T1", 1, 9, {fileTake("k2", "a.wav", 1)});
  assert(!retie(row, edge, placeAt("A", row.at("A"), 2)) && !retie(edge, row, placeAt("A", row.at("A"), 2)));
  Items behind = row;
  behind.at("A").len = 1;
  behind.at("B").pos = 1;
  assert(!retie(row, behind, placeAt("A", row.at("A"), 2)) && !retie(behind, row, placeAt("A", row.at("A"), 2)));
  // Not even when the item is trimmed away as a whole.
  Items over = {{"A", row.at("A")}, {"B", item("T1", 5, 5, {fileTake("k2", "b.wav", 9)})}};
  assert(!retie(over, {{"B", item("T1", 0, 10, {fileTake("k2", "b.wav", 4)})}}, placeAt("A", row.at("A"), 2)));

  // Moved, to another track, trimmed, slipped, copied: nothing to do.
  Items moved = one;
  moved.at("A").pos = 30;
  moved.at("A").track = "T2";
  moved["C"] = item("T1", 10, 8, {fileTake("k7", "a.wav", 2)});
  assert(!retie(one, moved, placeAt("A", one.at("A"), 15)));

  // A spot that was trimmed off stays hidden across a split of what is left,
  // and the hidden rest goes along by sound.
  const Items shut = {{"A", item("T1", 10, 4, {fileTake("k1", "a.wav", 2)})}};
  const Items shutSplit = {{"A", item("T1", 10, 1, {fileTake("k1", "a.wav", 2)})},
                           {"B", item("T1", 11, 3, {fileTake("k2", "a.wav", 3)})}};
  p = stepAndBack(shut, shutSplit, placeAt("A", one.at("A"), 16));
  assert(p.item == "B" && near(p.src, 8) && near(placeTime(shutSplit.at("B"), p), 14, 1e-3));
}

static void testOtherSound() {
  // Reversed, rendered, another section: by the time, even if the old source
  // position happens to lie inside.
  const Items one = {{"A", item("T1", 10, 8, {fileTake("k1", "a.wav", 0), fileTake("k2", "b.wav", 3)})}};
  Items rev = one;
  rev.at("A").takes[0].source = "a.wav reversed";
  Place p = stepAndBack(one, rev, placeAt("A", one.at("A"), 12));
  assert(p.take == "k1" && near(placeTime(rev.at("A"), p), 12));
  // Its file was copied into the project: the same sound under another name,
  // which a spot that is trimmed off right now depends on.
  Items shut = one, moved = one;
  shut.at("A").len = moved.at("A").len = 4;
  moved.at("A").takes[0].source = "Media/a.wav";
  assert(!retie(shut, moved, placeAt("A", one.at("A"), 17)) && !retie(shut, moved, placeAt("A", one.at("A"), 12)));
  moved.at("A").takes[0].part = "|reversed";
  p = *retie(shut, moved, placeAt("A", one.at("A"), 17));
  assert(near(p.src, 4, 1e-3));
  // Cropped to the other take.
  const Items crop = {{"A", item("T1", 10, 8, {fileTake("k2", "b.wav", 3)})}};
  p = *retie(one, crop, placeAt("A", one.at("A"), 12));
  assert(p.take == "k2" && near(p.src, 5) && near(placeTime(crop.at("A"), p), 12));
  // The note's take is not the active one: it stays with its own.
  Items other = one;
  other.at("A").active = 1;
  assert(!retie(one, other, placeAt("A", one.at("A"), 12)));

  // Split with several takes: the same take of the right half.
  const Items split = {{"A", item("T1", 10, 3, {fileTake("k1", "a.wav", 0), fileTake("k2", "b.wav", 3)})},
                       {"B", item("T1", 13, 5, {fileTake("k3", "a.wav", 3), fileTake("k4", "b.wav", 6)})}};
  p = stepAndBack(one, split, placeAt("A", one.at("A"), 15, &one.at("A").takes[1]));
  assert(isAt(split, p, "B", 15) && p.take == "k4");
  // Two takes of one file at different speeds: healed, the other one had
  // reached that sound already.
  const Items speeds = {{"A", item("T1", 0, 4, {fileTake("k1", "a.wav", 0, 1.8), fileTake("k2", "a.wav", 0)}, 1)}};
  const Items speedsCut = {{"A", item("T1", 0, 2.7, {fileTake("k1", "a.wav", 0, 1.8), fileTake("k2", "a.wav", 0)}, 1)},
                           {"B", item("T1", 2.7, 1.3, {fileTake("k3", "a.wav", 4.86, 1.8), fileTake("k4", "a.wav", 2.7)}, 1)}};
  p = stepAndBack(speeds, speedsCut, placeAt("A", speeds.at("A"), 3.5));
  assert(isAt(speedsCut, p, "B", 3.5) && p.take == "k4");
  // Takes of one long loop recording share their file.
  const Items loops = {{"A", item("T1", 10, 4, {fileTake("k1", "rec.wav", 0), fileTake("k2", "rec.wav", 4), fileTake("k3", "rec.wav", 8)}, 1)}};
  const Items loopsCut = {{"A", item("T1", 10, 1, {fileTake("k1", "rec.wav", 0), fileTake("k2", "rec.wav", 4), fileTake("k3", "rec.wav", 8)}, 1)},
                          {"B", item("T1", 11, 3, {fileTake("k4", "rec.wav", 1), fileTake("k5", "rec.wav", 5), fileTake("k6", "rec.wav", 9)}, 1)}};
  p = stepAndBack(loops, loopsCut, placeAt("A", loops.at("A"), 12));
  assert(isAt(loopsCut, p, "B", 12) && p.take == "k5");

  // Exploded in order: the takes go to items of their own.
  const Items blown = {{"X", item("T1", 10, 8, {fileTake("k1", "a.wav", 0)})}, {"Y", item("T1", 18, 8, {fileTake("k2", "b.wav", 3)})}};
  p = *retie(one, blown, placeAt("A", one.at("A"), 12, &one.at("A").takes[1]));
  assert(isAt(blown, p, "Y", 20) && p.take == "k2");
  // And imploded: the item that already lay there takes them on.
  const Items stack = {{"X", item("T1", 10, 8, {fileTake("k1", "a.wav", 0)})}, {"Y", item("T2", 10, 8, {fileTake("k2", "b.wav", 3)})}};
  p = *retie(stack, {{"X", one.at("A")}}, placeAt("Y", stack.at("Y"), 12));
  assert(p.item == "X" && p.take == "k2" && near(p.src, 5));
  // The same with one file in both, which that item was playing already.
  const Items twice = {{"X", item("T1", 0, 4, {fileTake("k1", "l.wav", 0, 1, 4)})}, {"Y", item("T1", 4, 4, {fileTake("k2", "l.wav", 0, 1, 4)})}};
  const Items both = {{"X", item("T1", 0, 4, {fileTake("k1", "l.wav", 0, 1, 4), fileTake("k2", "l.wav", 0, 1, 4)})}};
  p = stepAndBack(twice, both, placeAt("Y", twice.at("Y"), 6));
  assert(isAt(both, p, "X", 2) && p.take == "k2" && near(p.src, 2));
}

static void testRatesAndLoops() {
  // Double speed.
  const Items fast = {{"A", item("T1", 10, 8, {fileTake("k1", "a.wav", 2, 2)})}};
  const Items cut = {{"A", item("T1", 10, 3, {fileTake("k1", "a.wav", 2, 2)})},
                     {"B", item("T1", 13, 5, {fileTake("k2", "a.wav", 8, 2)})}};
  Place p = stepAndBack(fast, cut, placeAt("A", fast.at("A"), 15));
  assert(isAt(cut, p, "B", 15) && near(p.src, 12));

  // A two second loop over ten seconds: the spot names its repetition, also
  // when REAPER counts the right half's start offset from the start again.
  const Items loop = {{"A", item("T1", 0, 10, {fileTake("k1", "l.wav", 0, 1, 2)})}};
  for (const double start : {5.0, 1.0}) {
    const Items halves = {{"A", item("T1", 0, 5, {fileTake("k1", "l.wav", 0, 1, 2)})},
                          {"B", item("T1", 5, 5, {fileTake("k2", "l.wav", start, 1, 2)})}};
    p = stepAndBack(loop, halves, placeAt("A", loop.at("A"), 7.5));
    assert(isAt(halves, p, "B", 7.5) && near(p.src, start + 2.5));
  }
  // The same for a left edge that was dragged.
  for (const double start : {5.0, 1.0}) {
    const Items shorter = {{"A", item("T1", 5, 5, {fileTake("k1", "l.wav", start, 1, 2)})}};
    p = stepAndBack(loop, shorter, placeAt("A", loop.at("A"), 7.5));
    assert(isAt(shorter, p, "A", 7.5));
    p = stepAndBack(loop, shorter, placeAt("A", loop.at("A"), 3));
    assert(isAt(shorter, p, "A", 5));  // trimmed off
  }
  // An untrimmed recording. REAPER keeps the start inside the file: slid to
  // the right it starts at the end of it, and so does a left edge pulled out,
  // also when the right one changes in the same step.
  const Items whole = {{"A", item("T1", 10, 8, {fileTake("k1", "a.wav", 0, 1, 30)})}};
  const Items slid = {{"A", item("T1", 10, 8, {fileTake("k1", "a.wav", 29, 1, 30)})}};
  const Items wider = {{"A", item("T1", 9, 10, {fileTake("k1", "a.wav", 29, 1, 30)})}};
  p = stepAndBack(whole, slid, placeAt("A", whole.at("A"), 15));
  assert(isAt(slid, p, "A", 16) && near(p.src, 35) && near(p.off, 6));
  p = stepAndBack(whole, wider, placeAt("A", whole.at("A"), 15));
  assert(isAt(wider, p, "A", 15) && near(p.src, 35));
  assert(!retie(slid, {{"A", item("T1", 10, 8, {fileTake("k1", "a.wav", 27, 1, 30)})}}, p));  // slid on, nothing to count anew
  // Somebody else's step, and the note has come along already: it stays. In an
  // own step the same numbers mean something else.
  assert(!retie(whole, wider, p, true) && retie(whole, wider, p));
  Items rev = slid;
  rev.at("A").takes[0] = fileTake("k1", "a.wav reversed", 22, 1, 30);
  p = *retie(whole, rev, placeAt("A", whole.at("A"), 12));
  assert(isAt(rev, p, "A", 12) && !retie(whole, rev, p, true));
  assert(isAt(rev, *retie(whole, rev, placeAt("A", whole.at("A"), 12), true), "A", 12));
  // Slipped by more than half the loop: what was followed on the way says
  // which way it went, and the others find the note where it was put.
  const Items slip0 = {{"A", item("T1", 2, 6, {fileTake("k1", "l.wav", 1.5, 1, 3)})}};
  const Items slip1 = {{"A", item("T1", 2, 6, {fileTake("k1", "l.wav", 0.1, 1, 3)})}};
  const Place hit = placeAt("A", slip0.at("A"), 4);
  assert(!retie(slip0, slip1, hit) && isAt(slip1, hit, "A", 5.4));  // 1.4 to the right,
  p = *retie(slip0, slip1, hit, false, 1);  // or 1.6 to the left, past the end
  assert(isAt(slip1, p, "A", 2.4) && !retie(slip0, slip1, p, true));
  const Items slip2 = {{"A", item("T1", 2, 6, {fileTake("k1", "l.wav", 1.7, 1, 3)})}};
  assert(isAt(slip2, *retie(slip1, slip2, placeAt("A", slip1.at("A"), 4)), "A", 5.4));
  p = *retie(slip1, slip2, placeAt("A", slip1.at("A"), 4), false, 0);  // 1.6 to the left without a wrap
  assert(isAt(slip2, p, "A", 2.4) && near(p.off, 0.4) && !retie(slip1, slip2, p, true));
  assert(!retie(slip0, slip0, hit, false, 0));
  // Stretched by the left edge: also a changed start, but no wrap.
  const Items stretched = {{"A", item("T1", 2, 8, {fileTake("k1", "l.wav", 0, 1.25, 2)})}};
  assert(!retie(loop, stretched, placeAt("A", loop.at("A"), 7.5)));
  // An item that does not loop is silent past the end of its file.
  Items once = loop, onceMoved = loop;
  once.at("A").loop = false;
  onceMoved = {{"B", item("T2", 20, 10, {fileTake("k2", "l.wav", 0, 1, 2)})}};
  onceMoved.at("B").loop = false;
  assert(retie(once, onceMoved, placeAt("A", loop.at("A"), 1.5))->item == "B");
}

static void testMidiAndEmpty() {
  const Items one = {{"A", item("T1", 10, 8, {midiTake("m1", 960)})}};
  const auto piece = [](const std::string& track, double pos, const std::string& guid, double from, double len) {
    return item(track, pos, len, {midiTake(guid, 960 + 1920 * from)});
  };
  // Split, glue, heal.
  const Items split = {{"A", piece("T1", 10, "m1", 0, 3)}, {"B", piece("T1", 13, "m2", 3, 5)}};
  Place p = stepAndBack(one, split, placeAt("A", one.at("A"), 15));
  assert(isAt(split, p, "B", 15) && near(p.src, 960 + 5 * 1920));
  assert(!retie(one, split, placeAt("A", one.at("A"), 12)));
  const Items glued = {{"G", item("T1", 10, 8, {midiTake("m3", 0)})}};  // counts from the start again
  for (const double t : {11.0, 15.0}) {
    const std::string from = t < 13 ? "A" : "B";
    assert(isAt(glued, stepAndBack(split, glued, placeAt(from, split.at(from), t)), "G", t));
  }
  // The right half can also count from the start again.
  const Items rebased = {{"A", piece("T1", 10, "m1", 0, 3)}, {"B", item("T1", 13, 5, {midiTake("m2", 0)})}};
  assert(isAt(rebased, *retie(one, rebased, placeAt("A", one.at("A"), 15)), "B", 15));

  // A razor edit cuts parts out and moves them in one step: the ticks tell
  // which piece is which, on another track as well as over its old place.
  Items razor = {{"A", piece("T1", 10, "m1", 0, 2)}, {"B", piece("T2", 30, "m2", 2, 2)}, {"C", piece("T1", 14, "m3", 4, 4)}};
  assert(isAt(razor, stepAndBack(one, razor, placeAt("A", one.at("A"), 13)), "B", 31));
  assert(isAt(razor, stepAndBack(one, razor, placeAt("A", one.at("A"), 15)), "C", 15));
  razor.at("B") = piece("T1", 13.5, "m2", 2, 2);  // now lies over the right rest
  assert(isAt(razor, stepAndBack(one, razor, placeAt("A", one.at("A"), 13)), "B", 14.5));
  assert(isAt(razor, stepAndBack(one, razor, placeAt("A", one.at("A"), 14.2)), "C", 14.2));
  // Two parts in one step.
  razor = {{"A", piece("T1", 10, "m1", 0, 1)}, {"B", piece("T3", 21, "m2", 1, 1)}, {"C", piece("T1", 12, "m3", 2, 1)},
           {"D", piece("T3", 23, "m4", 3, 1)}, {"E", piece("T1", 14, "m5", 4, 4)}};
  assert(isAt(razor, stepAndBack(one, razor, placeAt("A", one.at("A"), 13.5)), "D", 23.5));

  // Tempo changes inside the item do not mislead the time.
  Items slow = {{"A", item("T1", 0, 12, {midiTake("m1", 0, 480)})}};
  slow.at("A").takes[0].bends = {{4, 4 * 1920.0}};
  const Items slowCut = {{"A", item("T1", 0, 4, {midiTake("m1", 0, 1920)})}, {"B", item("T1", 4, 8, {midiTake("m2", 0, 480)})}};
  assert(isAt(slowCut, *retie(slow, slowCut, placeAt("A", slow.at("A"), 4.5)), "B", 4.5));
  assert(!retie(slow, slowCut, placeAt("A", slow.at("A"), 3.9)));

  // Empty items have nothing but their time.
  const Items blank = {{"A", item("T1", 10, 8, {})}};
  const Items blankCut = {{"A", item("T1", 10, 3, {})}, {"B", item("T1", 13, 5, {})}};
  p = placeAt("A", blank.at("A"), 15);
  assert(isAt(blankCut, *retie(blank, blankCut, p), "B", 15) && !retie(blank, blankCut, placeAt("A", blank.at("A"), 12)));

  // Time cut out: the item goes, and a piece of the next one moves up under
  // the note. Not the same sound, so the note is free.
  const Items song = {{"A", item("T1", 10, 4, {fileTake("k1", "a.wav", 0)})}, {"B", item("T1", 14, 9, {fileTake("k2", "b.wav", 0)})}};
  const Items shortened = {{"C", item("T1", 10, 7, {fileTake("k3", "b.wav", 2)})}};
  p = placeAt("A", song.at("A"), 12);
  assert(!retie(song, shortened, p));
  // The same when that item is not split but only loses its beginning.
  assert(!retie(song, {{"B", item("T1", 10, 7, {fileTake("k2", "b.wav", 2)})}}, p));
}

// ---------- note_tie.h: random edits ----------
//
// A little REAPER that knows which piece of sound the note is about and
// carries that truth through every edit; retie() only sees the items before
// and after each step.

struct World {
  struct Truth {
    std::string item, take;
    double src = 0;
  };
  Rng& r;
  const bool midi, wide;  // MIDI on a third of the tracks; several takes and other playrates
  const bool glueKeeps, wraps;
  int made = 0;
  Items items;
  std::optional<Truth> truth;
  std::vector<std::pair<Items, std::optional<Truth>>> undo;
  std::map<std::string, double> length;  // of a source
  std::string op;
  // Time was cut out and the sound with it: then the note may sit on any rest
  // of the item it was under, or on none.
  std::string lost;
  std::map<std::string, std::string> cutOff;  // item -> the one it was split off

  World(Rng& rng, bool withMidi, bool withTakes)
      : r(rng), midi(withMidi), wide(withTakes), glueKeeps(rng.unit() < .5), wraps(rng.unit() < .5) {
    std::vector<std::string> first;
    for (int tr = 0; tr < 3; ++tr) {
      const std::string file = source(40);
      double t = 0;
      for (int n = 0; n < 4; ++n) {
        const double len = r.in(3, 9);
        const bool noFile = midi && tr == 2;
        std::vector<Take> takes;
        for (int k = 0, nk = wide ? 1 + r.below(3) : 1; k < nk; ++k) {
          Take x;
          if (noFile) x = midiTake(guid(), 0, 1);
          else {
            const std::string src = r.unit() < .6 ? file : source(r.unit() < .5 ? 4 : 40);
            x = fileTake(guid(), src, r.unit() < .5 ? r.in(0, 5) : 0, wide && r.unit() < .5 ? r.in(.5, 2) : 1, length[src]);
          }
          takes.push_back(x);
        }
        const int active = r.below(static_cast<int>(takes.size()));
        const std::string g = add(item(track(tr), t, len, takes, active));
        if (tr == 0) first.push_back(g);
        t += len + (r.unit() < .6 ? 0 : 1);
      }
    }
    for (const std::string& g : first)  // a duplicated track: the same files twice
      if (r.unit() < .8) copy(items.at(g), 3, items.at(g).pos);
  }

  static std::string track(int n) { return "T" + std::to_string(n); }
  std::string guid() { return "g" + std::to_string(1000 + ++made); }
  std::string source(double len) {
    const std::string s = "f" + std::to_string(++made);
    length[s] = len;
    return s;
  }
  std::string add(const Item& i) {
    const std::string g = guid();
    items[g] = i;
    return g;
  }
  std::string copy(Item i, int tr, double pos) {
    for (Take& k : i.takes) k.guid = guid();
    i.track = track(tr);
    i.pos = pos;
    return add(i);
  }
  static bool noFile(const Item& i) { return i.takes[i.active].source.empty(); }
  double truthTime() const { return timeOf(truth->item, truth->take, truth->src); }
  double timeOf(const std::string& g, const std::string& take, double src) const {
    Place p;
    p.item = g;
    p.take = take;
    p.src = src;
    return placeTime(items.at(g), p);
  }
  // The sound is another one now: the truth is what plays at that time.
  void truthByTime(const std::string& g, double t, const Take* k = nullptr) {
    const Place p = placeAt(g, items.at(g), t, k);
    truth = Truth{g, p.take, p.src};
  }

  void split(const std::string& g, double t) {
    Item& i = items.at(g);
    if (!(i.pos + .3 < t && t < i.pos + i.len - .3)) return;
    const double d = t - i.pos;
    Item n = i;
    n.pos = t;
    n.len = i.len - d;
    const std::string ng = guid();
    cutOff[ng] = g;
    for (size_t x = 0; x < n.takes.size(); ++x) {
      Take& k = n.takes[x];
      const double at = note_tie::srcAt(k, d);
      double start = at;
      if (wraps && k.length > 0) start = std::fmod(at, k.length);
      k.start = start;
      k.guid = guid();
      if (truth && truth->item == g && truth->take == i.takes[x].guid && truth->src >= at - 1e-6)
        truth = Truth{ng, k.guid, truth->src - at + start};
    }
    i.len = d;
    items[ng] = n;
  }

  // The next item to the right on the same track.
  std::string next(const std::string& g) const {
    const Item& i = items.at(g);
    std::string best;
    for (const auto& [o, k] : items)
      if (k.track == i.track && k.pos > i.pos + 1e-6 && (best.empty() || k.pos < items.at(best).pos)) best = o;
    return best;
  }

  // An edit of the left edge or the sound: the take of item `g` starts at `at`
  // now, which REAPER counts from inside the source when it loops.
  void startAt(const std::string& g, Take& k, double at, bool wrap) {
    k.start = at;
    if (k.length <= 0 || !(wrap || at < 0)) return;
    k.start -= std::floor(at / k.length) * k.length;
    if (truth && truth->item == g && truth->take == k.guid) truth->src += k.start - at;
  }

  bool isRestOf(std::string g, const std::string& whole) const {
    while (g != whole && cutOff.count(g)) g = cutOff.at(g);
    return g == whole;
  }

  bool step() {
    if (items.empty()) return false;
    const auto before = std::make_pair(items, truth);
    std::string g = std::next(items.begin(), r.below(static_cast<int>(items.size())))->first;
    if (truth && items.count(truth->item) && r.unit() < .6) g = truth->item;
    std::vector<std::string> ops = {"split", "splitall", "glue", "heal", "move", "track", "triml", "trimr", "slip",
                                    "delete", "ripple", "dup", "edge", "behind", "undo", "undo", "razor", "cutmany"};
    if (wide) ops.insert(ops.end(), {"stretch", "newtake", "active", "crop", "reverse", "cuttime"});
    op = ops[static_cast<size_t>(r.below(static_cast<int>(ops.size())))];
    if (op == "undo") {
      if (undo.empty()) return false;
      std::tie(items, truth) = undo.back();
      undo.pop_back();
      return true;
    }
    Item& i = items.at(g);
    const std::string nx = next(g);
    const bool touches = !nx.empty() && near(items.at(nx).pos, i.pos + i.len);
    const bool about = truth && truth->item == g;
    if (op == "split") {
      split(g, r.in(i.pos, i.pos + i.len));
    } else if (op == "splitall") {
      const double t = r.in(i.pos, i.pos + i.len);
      for (const auto& [o, _] : before.first) split(o, t);
    } else if (op == "cutmany") {  // dynamic split: several cuts in one step
      double at[3];
      for (double& t : at) t = r.in(i.pos, i.pos + i.len);
      std::sort(at, at + 3);
      for (const double t : at) {
        const Items now = items;
        for (const auto& [o, k] : now)
          if (k.track == i.track) split(o, t);
      }
    } else if (op == "razor") {  // cut out a part and move it, in one step
      const auto fresh = [&](const Items& old) {
        for (const auto& [o, _] : items)
          if (!old.count(o)) return o;
        return std::string();
      };
      const double a = r.in(i.pos, i.pos + i.len), d = r.in(-3, 3);
      const int tr = r.below(4);
      split(g, a);
      const std::string m = fresh(before.first);
      if (!m.empty()) {
        split(m, a + 1.5);
        items.at(m).track = track(tr);
        items.at(m).pos = std::max(0.0, items.at(m).pos + d);
      }
    } else if (op == "heal") {
      if (!touches || noFile(i) || items.at(nx).takes.size() != i.takes.size()) return false;
      const Item n = items.at(nx);
      for (size_t x = 0; x < n.takes.size(); ++x)
        if (n.takes[x].source != i.takes[x].source || !near(n.takes[x].rate, i.takes[x].rate) ||
            !near(n.takes[x].start, note_tie::srcAt(i.takes[x], i.len)))
          return false;
      if (truth && truth->item == nx)
        for (size_t x = 0; x < n.takes.size(); ++x)
          if (n.takes[x].guid == truth->take) truth = Truth{g, i.takes[x].guid, truth->src};
      i.len += n.len;
      items.erase(nx);
    } else if (op == "glue") {
      if (!touches) return false;
      const Item n = items.at(nx);
      std::optional<double> t;
      if (truth && (truth->item == g || truth->item == nx)) t = truthTime();
      Item whole = item(i.track, i.pos, i.len + n.len, {});
      if (noFile(i) && noFile(n)) {
        // Ticks go on, or count from the start again in a new take.
        whole.takes = {i.takes[i.active]};
        if (!glueKeeps || r.unit() < .5) whole.takes = {midiTake(guid(), r.unit() < .5 ? 0 : whole.takes[0].start, 1)};
      } else {
        whole.takes = {fileTake(guid(), source(whole.len), 0, 1, whole.len)};
      }
      items.erase(nx);
      std::string to = g;
      if (glueKeeps) i = whole;
      else {
        items.erase(g);
        to = add(whole);
      }
      if (t) truthByTime(to, *t);
    } else if (op == "move") {
      i.pos = std::max(0.0, i.pos + r.in(-6, 6));
    } else if (op == "track") {
      i.track = track(r.below(4));
    } else if (op == "triml") {
      const double d = r.in(-std::min(i.pos, 2.0), i.len * .8);
      i.pos += d;
      i.len -= d;
      for (Take& k : i.takes) startAt(g, k, note_tie::srcAt(k, d), wide && wraps);
    } else if (op == "trimr") {
      i.len = std::max(.4, i.len + r.in(-i.len * .8, 2));
    } else if (op == "slip") {
      Take& k = i.takes[i.active];
      const double most = k.length > 0 ? std::min(2.0, k.length * .49) : 2;  // which way it went shows up to half a length
      startAt(g, k, k.start + r.in(-most, most), true);
    } else if (op == "delete" || op == "ripple") {
      if (about) truth.reset();
      const Item gone = i;
      items.erase(g);
      if (op == "ripple")
        for (auto& [o, k] : items)
          if (k.track == gone.track && k.pos > gone.pos) k.pos -= gone.len;
    } else if (op == "dup") {
      const Item c = i;
      copy(c, r.below(4), c.pos + (r.unit() < .5 ? 0 : c.len));
    } else if (op == "edge") {  // shared edge
      if (!touches) return false;
      Item& n = items.at(nx);
      const double d = r.in(-i.len * .7, n.len * .7);
      i.len += d;
      n.pos += d;
      n.len -= d;
      for (Take& k : n.takes) startAt(nx, k, k.start + d * k.rate, false);
    } else if (op == "behind") {  // the next one dragged over this one, which gets shorter
      if (nx.empty()) return false;
      items.at(nx).pos = i.pos + r.in(.4, i.len);
      i.len = std::min(i.len, items.at(nx).pos - i.pos);
    } else if (op == "stretch") {
      const double f = r.in(.6, 1.6);
      i.len /= f;
      for (Take& k : i.takes) k.rate *= f;
    } else if (op == "newtake") {
      if (noFile(i)) return false;
      const std::string s = source(40);
      i.takes.push_back(fileTake(guid(), s, r.in(0, 5), 1, 40));
      i.active = static_cast<int>(i.takes.size()) - 1;
    } else if (op == "active") {
      i.active = r.below(static_cast<int>(i.takes.size()));
    } else if (op == "crop") {
      const double t = about ? truthTime() : 0;
      const Take keep = i.takes[i.active];
      i.takes = {keep};
      i.active = 0;
      if (about && truth->take != keep.guid) truthByTime(g, t);
    } else if (op == "reverse") {
      if (noFile(i)) return false;
      const double t = about ? truthTime() : 0;
      Take& k = i.takes[i.active];
      const std::string s = k.source + "r";
      length[s] = k.length;
      k.source = s;
      k.part += "r";
      if (about && truth->take == k.guid) truthByTime(g, t, &k);
    } else if (op == "cuttime") {  // time cut out of all tracks, what follows moves up
      const double a = r.in(i.pos, i.pos + i.len), b = a + r.in(1, 8);
      for (const double t : {a, b}) {
        const Items now = items;
        for (const auto& [o, _] : now) split(o, t);
      }
      const double at = truth ? truthTime() : 0;
      if (truth && at >= a && at < b) lost = before.second->item;
      const Items now = items;
      for (const auto& [o, k] : now) {
        if (k.pos >= a - 1e-6 && k.pos + k.len <= b + 1e-6) items.erase(o);
        else if (k.pos >= b - .4) items.at(o).pos = std::max(a, k.pos - (b - a));
      }
    }
    undo.push_back(before);
    if (undo.size() > 6) undo.erase(undo.begin());
    return true;
  }
};

static bool same(const Item& a, const Item& b) {
  return note_tie::onlyMoved(a, b) && a.pos == b.pos && a.track == b.track;
}

// One random session with one note. "" when it was right after every step,
// else the edit that went wrong first.
static std::string randomRun(uint64_t seed, bool midi, bool wide) {
  Rng r(seed);
  World w(r, midi, wide);
  const auto at = std::next(w.items.begin(), r.below(static_cast<int>(w.items.size())));
  Place p = placeAt(at->first, at->second, at->second.pos + r.in(0, at->second.len * .98));
  w.truth = World::Truth{p.item, p.take, p.src};
  for (int n = 0; n < 14; ++n) {
    const Items before = w.items;
    if (!w.step()) continue;
    const auto q = retie(before, w.items, p);
    // Only what the step changed gives the same answer.
    Items was, is;
    for (const auto& [g, i] : before)
      if (g == p.item || !w.items.count(g) || !same(i, w.items.at(g))) was[g] = i;
    for (const auto& [g, i] : w.items)
      if (g == p.item || !before.count(g) || !same(i, before.at(g))) is[g] = i;
    const auto few = retie(was, is, p);
    assert(q.has_value() == few.has_value() && (!q || (q->item == few->item && q->take == few->take && near(q->src, few->src) && near(q->t, few->t))));
    if (q) p = *q;
    if (!w.lost.empty()) return !w.items.count(p.item) || w.isRestOf(p.item, w.lost) ? "" : w.op;
    if (!w.truth) {  // deleted: it must not hang under another item
      if (w.items.count(p.item)) return w.op;
      continue;
    }
    if (p.item != w.truth->item) return w.op;
    if (!near(placeTime(w.items.at(p.item), p), w.truthTime(), 1e-3)) return w.op + " (own item, other spot)";
  }
  return "";
}

// What still goes wrong: of two copies in the same place, cut in one step,
// nobody can tell whose piece is whose. Never one of the everyday edits.
static void randomRuns(const char* name, int runs, bool midi, bool wide, double atLeast) {
  std::map<std::string, int> wrong;
  int right = 0;
  for (int n = 0; n < runs; ++n) {
    const std::string bad = randomRun(static_cast<uint64_t>(n), midi, wide);
    if (bad.empty()) ++right;
    else ++wrong[bad];
  }
  const double share = 100.0 * right / runs;
  printf("  %-26s %5.2f %% of %d sessions right to the end; first wrong step:", name, share, runs);
  for (const auto& [op, n] : wrong) printf(" %s %d", op.c_str(), n);
  printf("\n");
  fflush(stdout);
  assert(share >= atLeast);
  for (const char* op : {"split", "heal", "ripple", "delete", "behind", "move", "track"}) assert(!wrong.count(op));
  if (!midi && !wide) assert(!wrong.count("glue") && !wrong.count("edge") && !wrong.count("razor"));
}

// ---------- note_slips.h ----------

using note_slips::Board;
using note_slips::Event;
using note_slips::Extent;
using note_slips::Form;
using note_slips::Note;
using note_slips::Owner;
using note_slips::Part;
using note_slips::Slip;
using note_slips::View;

// A font whose letters are all six points wide (five in the small size),
// wrapped at spaces and in the middle of words that are too long.
static double letter = 6;  // times the scale
static Extent measureText(const std::string& text, double width, bool small) {
  const double w = small ? letter * 5 / 6 : letter;
  const size_t most = width > 0 ? static_cast<size_t>(std::max(1.0, std::floor(width / w + 1e-9))) : text.size() + 1;
  Extent e;
  size_t col = 0, widest = 0;
  for (size_t n = 0; n < text.size();) {
    if (text[n] == '\n') {
      ++e.lines, ++n, col = 0;
      continue;
    }
    size_t end = n;
    while (end < text.size() && text[end] != ' ' && text[end] != '\n') ++end;
    const size_t word = end - n;
    if (col > 0 && col + word > most) ++e.lines, col = 0;
    for (size_t c = 0; c < word; ++c) {
      if (col == most) ++e.lines, col = 0;
      widest = std::max(widest, ++col);
    }
    n = end;
    if (n < text.size() && text[n] == ' ') ++col, ++n;
  }
  e.w = static_cast<double>(widest) * w;
  return e;
}

// A note `x` points into the view, on an item 100..500 in a lane 50..100.
static Note note(const std::string& id, double x, const std::string& text = "louder here") {
  Note n;
  n.id = id;
  n.text = text;
  n.x = x;
  n.left = 100;
  n.right = 500;
  n.top = 50;
  n.bottom = 100;
  return n;
}

static View view(double w = 800, double h = 400) {
  View v;
  v.w = w;
  v.h = h;
  return v;
}

static const Slip* slip(const Board& b, const std::string& id) {
  for (const Slip& s : b.slips())
    if (s.id == id) return &s;
  return nullptr;
}

static Slip alone(const Note& n, const View& v = view()) {
  Board b;
  b.layout({n}, v, measureText);
  assert(b.slips().size() == 1 && b.slips()[0].id == n.id && b.slips()[0].note == 0);
  return b.slips()[0];
}

static const std::string kLong = "the second chorus could come in half a bar earlier and the bass should wait for it until the snare";  // 98 letters

static void testRest() {
  // As wide as its text, one line, at the spot, at the item's lower edge.
  Slip s = alone(note("a", 200));
  assert(s.form == Form::Slip && s.lines == 1 && near(s.r.x, 200) && near(s.r.y, 100) && near(s.r.w, 11 * 6 + 16) && near(s.r.h, 20));
  assert(near(s.textBox.x, 208) && near(s.textBox.y, 104) && near(s.textBox.w, 66) && near(s.textBox.h, 13) && s.number.empty());
  // Longer: 160 wide and up to three lines, which is less with less room below.
  Note n = note("a", 200, kLong);
  s = alone(n);
  assert(s.lines == 3 && near(s.r.w, 160) && near(s.r.h, 46) && near(s.wrap, 144) && near(s.textBox.w, 144));
  for (const auto& [below, lines] : std::map<double, int>{{0, 0}, {39, 0}, {40, 1}, {65, 1}, {66, 2}, {91, 2}, {92, 3}, {300, 3}}) {
    n.below = below;
    s = alone(n);
    assert(s.lines == lines && (s.form == Form::Flap) == (lines == 0));
    assert(s.r.h <= std::max(10.0, below / 2));
  }
  assert(near(alone(n).r.w, 160));
  n.below = 20;
  s = alone(n);
  assert(near(s.r.w, 14) && near(s.r.h, 10) && s.text.empty());
  // A text of two lines takes two, and a line break is a space.
  s = alone(note("a", 200, "softer\nplease"));
  assert(s.lines == 1 && s.text == "softer please");
  assert(alone(note("a", 200, "a little softer please in here")).lines == 2);

  // Always under its own item: from its start to 24 before its end.
  assert(near(alone(note("a", 40)).r.x, 100) && near(alone(note("a", 490)).r.x, 476) && near(alone(note("a", 476)).r.x, 476));
  n = note("a", 110);
  n.right = 124;
  assert(near(alone(n).r.x, 100) && alone(n).form == Form::Slip);
  n.right = 123;
  assert(alone(n).form == Form::Flap);
  // At the ruler and under the last pinned track always one line.
  n = note("a", 200, kLong);
  n.oneLine = true;
  n.below = 10;
  assert(alone(n).lines == 1 && near(alone(n).r.y, 100));
  n = note("a", 20, kLong);
  n.free = true;
  s = alone(n);
  assert(s.lines == 1 && near(s.r.x, 20) && near(s.r.y, 0) && near(s.r.w, 160));

  // At the ruler it leaves the buttons of the items there free: it hangs below
  // them where it would lie on them, and only there.
  View top = view();
  top.buttons = {{100, 0, 80, 15}, {600, 0, 80, 15}};
  const auto y = [&](double x) {
    n.x = x;
    const Slip at = alone(n, top);
    assert(at.form == Form::Slip && near(at.r.w, 160));
    return at.r.y;
  };
  assert(near(y(20), 15) && near(y(100), 15) && near(y(179), 15) && near(y(180), 0) && near(y(440), 0) && near(y(441), 15));
  // Scrolled: where there is room above them again it is back at the ruler.
  top.buttons = {{0, -8, 80, 15}};
  assert(near(y(20), 7));
  top.buttons = {{0, 19, 80, 15}};
  assert(near(y(20), 34));
  top.buttons = {{0, 20, 80, 15}};
  assert(near(y(20), 0));
  // Rows close together: past the next buttons too, but not far from the ruler.
  top.buttons = {{0, 25, 80, 15}, {0, 0, 80, 15}};
  assert(near(y(20), 40));
  top.buttons.push_back({0, 45, 80, 15});
  assert(near(y(20), 0));

  // Everything in points times the scale.
  View v = view(1600, 800);
  v.scale = 2;
  letter = 12;
  n = note("a", 200);
  s = alone(n, v);
  assert(near(s.r.w, 164) && near(s.r.h, 40) && near(s.textBox.x, 216));
  n.below = 79;
  assert(alone(n, v).form == Form::Flap && near(alone(n, v).r.w, 28));
  letter = 6;
}

static void testRow() {
  Board b;
  // Just touching is fine; what would cover the next one gets narrower, down
  // to 60, and is a flap below that. One line.
  const auto two = [&](double dx) {
    b.layout({note("a", 200, kLong), note("b", 200 + dx)}, view(), measureText);
    assert(b.slips().size() == 2 && near(slip(b, "b")->r.w, 82));
    return *slip(b, "a");
  };
  Slip s = two(160);
  assert(near(s.r.w, 160) && s.lines == 3);
  s = two(159);
  assert(near(s.r.w, 156) && s.lines == 1 && near(s.r.h, 20) && near(s.wrap, 140) && near(s.textBox.w, 140));
  s = two(63);
  assert(s.form == Form::Slip && near(s.r.w, 60) && near(s.textBox.w, 44));
  s = two(62);
  assert(s.form == Form::Flap && s.number.empty());
  assert(two(14).form == Form::Flap);

  // Nearer than 14 to the first: one pile, with the first note and the count.
  // Counted from the first, so a chain of near ones does not grow together.
  b.layout({note("c", 220), note("b", 213), note("a", 200)}, view(), measureText);
  assert(b.slips().size() == 2 && slip(b, "a")->number == "2" && slip(b, "a")->form == Form::Flap && slip(b, "c")->number.empty());
  // In one place the id decides, also where the item's end holds them.
  b.layout({note("b", 200), note("a", 200), note("c", 200)}, view(), measureText);
  s = b.slips()[0];
  assert(b.slips().size() == 1 && s.id == "a" && s.note == 1 && s.number == "3" && s.next == "b");
  assert(near(s.r.w, 66 + 16 + 5 + 6) && near(s.numberBox.x + s.numberBox.w, s.r.x + s.r.w - 8) && s.textBox.x + s.textBox.w <= s.numberBox.x);
  b.layout({note("a", 499), note("b", 480)}, view(), measureText);
  assert(b.slips().size() == 1 && b.slips()[0].id == "b");
  std::vector<Note> many;
  for (int n = 0; n < 120; ++n) many.push_back(note("n" + std::to_string(1000 + n), 200));
  b.layout(many, view(), measureText);
  assert(b.slips().size() == 1 && b.slips()[0].number == "99");

  // Another lane is another row, and so is the ruler.
  Note low = note("b", 210), free = note("c", 205);
  low.top = 120;
  low.bottom = 170;
  free.free = true;
  b.layout({note("a", 200), low, free}, view(), measureText);
  assert(b.slips().size() == 3);
  for (const Slip& o : b.slips()) assert(near(o.r.w, 82));
  // The next one makes room necessary also when it is out of view.
  b.layout({note("a", 200, kLong), note("b", 300)}, view(290), measureText);
  assert(b.slips().size() == 1 && near(b.slips()[0].r.w, 97));
}

static void testEdges() {
  // At the lower edge it moves up over its item, but leaves the upper half
  // free, at most 46, for the row above.
  const View v = view();
  Note n = note("a", 200);
  n.top = 300, n.bottom = 390;
  assert(near(alone(n, v).r.y, 380));
  n.top = 360, n.bottom = 392;
  assert(near(alone(n, v).r.y, 380));
  n.top = 374, n.bottom = 410;
  assert(near(alone(n, v).r.y, 392));
  n.top = 100, n.bottom = 900;
  assert(near(alone(n, v).r.y, 380));
  Board b;
  n.top = 354.5, n.bottom = 900;  // nothing of it is left inside
  b.layout({n}, v, measureText);
  assert(b.slips().empty());
  // Hidden with its item, and scrolled away: above, below, left, right, under
  // the pinned tracks.
  const auto gone = [&](const Note& o) { return b.layout({o}, v, measureText).empty(); };
  n = note("a", 200);
  assert(!gone(n));
  n.hidden = true;
  assert(gone(n));
  n = note("a", 200);
  n.clipTop = 99;
  assert(!gone(n));
  n.clipTop = 100;
  assert(gone(n));
  n = note("a", 200);
  n.top = 0, n.bottom = 55, n.clipTop = 50;  // never over the pinned tracks
  assert(near(alone(n, view(800, 60)).r.y, 50));
  n = note("a", 200);
  n.top = -50, n.bottom = 0;
  assert(gone(n));
  n = note("a", 200);
  n.left -= 300, n.right -= 300, n.x -= 300;
  assert(gone(n));
  n.x += 20;
  assert(!gone(n) && near(b.slips()[0].r.x, -80));
  n = note("a", 800);
  n.right = 900;
  assert(gone(n));
  // Switched off.
  View off = v;
  off.off = true;
  assert(b.layout({note("a", 200)}, off, measureText).empty());

  // While its item is dragged it keeps its form, lies on top, and the others
  // neither make room for it nor pile up with it.
  Note a = note("a", 200, kLong), c = note("c", 300, kLong);
  a.below = c.below = 66;
  b.layout({a, c}, v, measureText);
  assert(near(slip(b, "a")->r.w, 97) && slip(b, "c")->lines == 2);
  a.dragged = true;
  a.left += 95, a.x += 95, a.right += 95;
  a.below = 20;
  b.layout({a, c}, v, measureText);
  assert(b.slips().size() == 2 && b.slips()[1].id == "a" && near(slip(b, "a")->r.w, 97) && slip(b, "a")->form == Form::Slip);
  assert(near(slip(b, "a")->r.x, 295) && slip(b, "c")->lines == 2 && slip(b, "c")->number.empty());
  a.dragged = false;
  b.layout({a, c}, v, measureText);
  assert(b.slips().size() == 1 && b.slips()[0].id == "a" && b.slips()[0].form == Form::Flap && b.slips()[0].number == "2");
}

static void testOpened() {
  Board b;
  const View v = view();
  const auto show = [&](const std::vector<Note>& notes, const View& w) -> const std::vector<Slip>& { return b.layout(notes, w, measureText); };
  // The whole text with its line breaks, a line with name and circle.
  Note n = note("a", 200, "softer\nplease");
  b.open("a");
  assert(b.dirty());
  show({n}, v);
  Slip s = b.slips()[0];
  assert(!b.dirty() && s.form == Form::Open && s.lines == 2 && s.text == n.text && near(s.r.w, 160) && near(s.r.h, 4 + 26 + 4 + 15 + 4));
  assert(near(s.circle.x + s.circle.w, s.r.x + 152) && near(s.circle.y + s.circle.h, s.r.y + s.r.h - 4) && s.nameBox.x + s.nameBox.w < s.circle.x);
  assert(s.textBox.y + s.textBox.h < s.circle.y);
  // Wider above six lines.
  n.text = kLong + " " + kLong;
  show({n}, v);
  assert(near(b.slips()[0].r.w, 240) && b.slips()[0].lines == measureText(n.text, 224, false).lines && b.slips()[0].lines > 3);
  // Whole inside the view, at the right and at the lower edge, also a flap.
  n.x = 790, n.left = 700, n.right = 900, n.top = 340, n.bottom = 390, n.below = 10;
  show({n}, v);
  s = b.slips()[0];
  assert(near(s.r.x, 560) && near(s.r.y + s.r.h, 400));
  // Longer than the view: as many lines as fit.
  show({n}, view(100, 60));
  assert(b.slips().empty());  // its place is out of view
  n = note("a", 50, kLong + " " + kLong);
  n.free = true;
  show({n}, view(100, 60));
  s = b.slips()[0];
  assert(s.lines == 2 && s.r.h <= 60 && near(s.r.x, 0) && near(s.r.y, 0));

  // On top of the others, which keep the form they have beside it at rest.
  const std::vector<Note> row = {note("a", 200, kLong), note("b", 290), note("c", 380)};
  b.open("b");
  show(row, v);
  assert(b.slips().size() == 3 && b.slips()[2].id == "b" && near(slip(b, "a")->r.w, 87) && near(slip(b, "c")->r.x, 380));
  // Also when notes are off; hanging from the ruler when its item is hidden.
  View off = v;
  off.off = true;
  assert(show(row, off).size() == 1 && b.slips()[0].id == "b" && near(b.slips()[0].r.y, 100));
  Note h = row[1];
  h.hidden = true;
  assert(show({row[0], h}, off).size() == 1 && near(b.slips()[0].r.y, 0) && near(b.slips()[0].r.x, 290));
  assert(show({row[0], h}, v).size() == 2);
  // It scrolls away like any other, and is still open when it comes back.
  Note far = row[1];
  far.x += 2000, far.left += 2000, far.right += 2000;
  assert(show({far}, v).empty() && b.opened() == "b");
  // Deleted, it is closed.
  show({row[0]}, v);
  assert(b.opened().empty() && b.events().empty());

  // In a pile the number tells which one it is.
  const std::vector<Note> pile = {note("a", 200), note("b", 200), note("c", 205)};
  b.open("b");
  show(pile, v);
  s = b.slips()[0];
  assert(b.slips().size() == 1 && s.id == "b" && s.number == "2/3" && s.next == "c" && s.textBox.x + s.textBox.w <= s.numberBox.x);
  b.open("c");
  show(pile, v);
  assert(b.slips()[0].number == "3/3" && b.slips()[0].next == "a");
  b.close();
  show(pile, v);
  assert(b.slips()[0].id == "a" && b.slips()[0].number == "3");
}

static void testEdited() {
  Board b;
  const View v = view();
  // A new note: one line for the cursor, no name, no circle, no number.
  Note n = note("a", 200, "");
  n.mine = true;
  b.edit("a");
  b.layout({n, note("b", 200)}, v, measureText);
  Slip s = b.slips()[0];
  assert(b.slips().size() == 1 && s.id == "a" && s.form == Form::Edit && s.lines == 1 && near(s.r.w, 160) && near(s.r.h, 20));
  assert(s.number.empty() && s.circle.w == 0 && b.at(210, 110).part == Part::Field);
  n.text = "softer\n";
  b.layout({n}, v, measureText);
  assert(b.slips()[0].lines == 2);
  // It never leaves the view: the nearest edge, on every side.
  const auto held = [&](double dx, double dy) {
    Note m = n;
    m.x += dx, m.left += dx, m.right += dx, m.top += dy, m.bottom += dy;
    b.layout({m}, v, measureText);
    assert(b.slips().size() == 1);
    const Slip& o = b.slips()[0];
    assert(o.r.x >= 0 && o.r.y >= 0 && o.r.x + o.r.w <= 800 && o.r.y + o.r.h <= 400);
    return o.r;
  };
  assert(near(held(-3000, 0).x, 0) && near(held(3000, 0).x, 640) && near(held(0, -900).y, 0) && near(held(0, 900).y, 400 - 33));
  // Its track gets hidden: it stays at the height it had.
  held(0, 150);
  Note m = n;
  m.hidden = true;
  b.layout({m}, v, measureText);
  assert(near(b.slips()[0].r.y, 250));
  View off = v;
  off.off = true;
  assert(b.layout({n}, off, measureText).size() == 1);
  // Gone from the notes after all: nothing typed gets lost.
  b.layout({}, v, measureText);
  const auto e = b.events();
  assert(b.editing().empty() && e.size() == 1 && e[0].kind == Event::Keep && e[0].id == "a");
}

// A board with a mouse and a clock.
struct Desk {
  Board b;
  std::vector<Note> notes;
  View v = view();
  double now = 100, x = 700, y = 350;
  explicit Desk(std::vector<Note> n) : notes(std::move(n)) { show(); }
  void show() { b.layout(notes, v, measureText); }
  void pass(double s) {
    for (double end = now + s; now < end - 1e-9;) {
      now = std::min(end, now + 0.05);
      b.tick(now);
      if (b.dirty()) show();
    }
  }
  Owner to(double px, double py, bool down = false) {
    const Owner o = b.move(x = px, y = py, down, now);
    if (b.dirty()) show();
    return o;
  }
  Owner press(bool plain = true) {
    const Owner o = b.press(x, y, plain);
    if (b.dirty()) show();
    return o;
  }
  Owner release() {
    const Owner o = b.release(x, y, now);
    if (b.dirty()) show();
    return o;
  }
  Owner click(double px, double py) {
    to(px, py);
    const Owner o = press();
    assert(release() == o);
    return o;
  }
  Form form(const std::string& id) const { return slip(b, id)->form; }
  std::string said() {  // "Drop a" and the like, in order
    static const char* const names[] = {"Edit", "Keep", "Done", "Drop"};
    std::string all;
    for (const Event& e : b.events()) all += std::string(all.empty() ? "" : ", ") + names[e.kind] + " " + e.id;
    return all;
  }
};

static void testHover() {
  Desk d({note("a", 200), note("b", 400)});
  // Half a second of rest opens it; moving on starts the time again.
  assert(d.to(210, 110) == Owner::Slip);
  d.pass(0.4);
  d.to(230, 110);
  d.pass(0.45);
  assert(d.form("a") == Form::Slip);
  d.to(231, 110);  // a trembling hand still rests
  d.pass(0.1);
  assert(d.form("a") == Form::Open && d.b.opened().empty());
  // Open as long as the pointer is on it.
  d.to(300, 130);
  d.pass(3);
  assert(d.form("a") == Form::Open);
  assert(d.to(300, 300) == Owner::Reaper && d.form("a") == Form::Slip);
  d.to(210, 110);
  d.pass(1);
  d.b.leave();
  d.show();
  assert(d.form("a") == Form::Slip);
  // Straight across, or onto the next: nothing opens on the way.
  d.to(410, 110);
  d.pass(0.3);
  d.to(210, 110);
  d.pass(0.3);
  assert(d.form("a") == Form::Slip && d.form("b") == Form::Slip);
  d.pass(0.3);
  assert(d.form("a") == Form::Open);

  // One that scrolls under the resting pointer stays shut until it moves, and
  // one that scrolls away under it closes.
  for (Note& n : d.notes) n.x -= 90, n.left -= 90, n.right -= 90;
  d.to(700, 300);
  d.to(330, 110);
  d.notes[0].x = 320;
  d.notes[1].x = 450;
  d.show();
  d.to(330, 110);
  d.pass(2);
  assert(d.form("a") == Form::Slip);
  d.to(331, 110);
  d.pass(0.6);
  assert(d.form("a") == Form::Open);
  d.notes[0].x = 100;
  d.show();
  if (d.b.dirty()) d.show();
  assert(d.form("a") == Form::Slip);

  // REAPER is dragging: no slip opens or takes the mouse.
  d.to(600, 300);
  assert(d.press() == Owner::Reaper);
  assert(d.to(110, 110, true) == Owner::Reaper);
  d.pass(2);
  assert(d.form("a") == Form::Slip && d.release() == Owner::Reaper);
}

static void testClicks() {
  Desk d({note("a", 200), note("b", 400)});
  d.notes[0].mine = true;
  d.show();
  // A click opens it at once, for as long as nobody clicks elsewhere.
  assert(d.click(210, 110) == Owner::Slip && d.form("a") == Form::Open && d.b.opened() == "a");
  d.to(700, 300);
  d.pass(5);
  assert(d.form("a") == Form::Open);
  assert(d.click(700, 300) == Owner::Reaper && d.b.opened().empty() && d.form("a") == Form::Slip);
  // Right clicks and modifier keys go to REAPER and are clicks elsewhere.
  d.click(210, 110);
  assert(d.press(false) == Owner::Reaper && d.release() == Owner::Reaper && d.form("a") == Form::Slip);
  // Another one closes the first.
  d.click(210, 110);
  d.click(410, 110);
  assert(d.b.opened() == "b" && d.form("a") == Form::Slip);
  // Only a further click on the own text writes: not one on a sticky that is
  // open under the pointer, not on its rim, not on somebody else's.
  d.click(410, 110);
  assert(d.b.opened() == "b" && d.said().empty());
  d.to(210, 110);
  d.pass(1);
  assert(d.form("a") == Form::Open && d.b.opened() == "b");
  d.click(210, 110);
  assert(d.b.opened() == "a" && d.said().empty());
  d.click(202, 101);
  assert(d.b.opened() == "a" && d.said().empty());
  d.click(210, 110);
  assert(d.said() == "Edit a" && d.b.editing() == "a" && d.form("a") == Form::Edit);
  // The field has its own mouse, whichever button. Elsewhere keeps the text.
  assert(d.click(210, 110) == Owner::Field && d.press(false) == Owner::Field && d.release() == Owner::Field && d.said().empty());
  d.pass(3);
  d.to(410, 110);
  d.pass(3);
  assert(d.form("b") == Form::Slip);  // nothing opens beside it
  assert(d.click(700, 300) == Owner::Reaper && d.said() == "Keep a" && d.b.editing().empty());
  d.click(210, 110);
  d.click(210, 110);
  assert(d.said() == "Edit a" && d.click(410, 110) == Owner::Slip && d.said() == "Keep a" && d.b.opened() == "b");
  // Enter and Esc are the field's own business.
  d.b.edit("a");
  d.b.close();
  d.show();
  assert(d.said().empty() && d.form("a") == Form::Slip);
  // Held down long, it opens with the release; and without any movement in
  // between, as from a pen, the one that was open under the pointer closes.
  d.to(210, 110);
  d.press();
  d.pass(1);
  assert(d.form("a") == Form::Slip && d.release() == Owner::Slip && d.form("a") == Form::Open);
  d.click(700, 300);
  d.to(210, 110);
  d.pass(1);
  d.x = 410;
  d.press();
  d.release();
  assert(d.form("a") == Form::Slip && d.form("b") == Form::Open);
  // Opened from outside while another is written.
  d.b.edit("a");
  d.b.open("b");
  assert(d.said() == "Keep a" && d.b.opened() == "b");

  // The number, and only that, leads through a pile, at the ruler too.
  Note a = note("a", 200), b = note("b", 203), c = note("c", 206);
  a.free = b.free = c.free = true;
  Desk p({a, b, c});
  p.click(210, 10);
  const note_slips::Rect r = p.b.slips()[0].numberBox;
  const auto number = [&] {  // stays under the pointer
    p.click(r.x + r.w / 2, r.y + r.h / 2);
    return p.b.opened();
  };
  assert(p.b.opened() == "a" && number() == "b" && number() == "c" && number() == "a" && p.said().empty());
  p.click(210, 10);
  assert(p.b.opened() == "a");
  p.click(700, 300);
  p.to(210, 10);
  p.pass(1);
  assert(p.b.slips()[0].id == "a" && number() == "b" && p.b.slips()[0].id == "b");
}

static void testTicks() {
  Desk d({note("a", 200), note("b", 400)});
  const auto circle = [&](const std::string& id) {
    const note_slips::Rect r = slip(d.b, id)->circle;
    d.click(r.x + r.w / 2, r.y + r.h / 2);
  };
  d.to(210, 110);
  d.pass(1);
  circle("a");
  assert(slip(d.b, "a")->filled && d.said().empty());
  // It waits two seconds, also when the pointer goes and clicks elsewhere.
  d.to(700, 300);
  d.pass(1);
  d.click(700, 300);
  assert(slip(d.b, "a")->form == Form::Open && slip(d.b, "a")->filled);
  circle("a");  // taken back
  d.to(700, 300);
  d.pass(3);
  assert(d.said().empty() && d.form("a") == Form::Slip);

  d.notes[0].mine = true;
  d.show();
  d.click(210, 110);
  circle("a");
  d.click(210, 110);  // on its way out: not to be written on
  d.pass(1.9);
  assert(d.said().empty() && slip(d.b, "a"));
  d.pass(0.2);
  assert(d.said() == "Done a" && !slip(d.b, "a") && slip(d.b, "b") && d.b.opened().empty());
  d.notes.erase(d.notes.begin());
  d.show();
  d.pass(3);
  assert(d.said().empty());
  // Nobody took the tick: the note is back.
  d.click(410, 110);
  circle("b");
  d.pass(2.5);
  assert(d.said() == "Done b" && d.b.slips().empty());
  d.pass(1);
  assert(d.form("b") == Form::Slip);
  // The notes go away before the time is over.
  d.click(410, 110);
  circle("b");
  d.to(700, 350);
  d.press();
  assert(d.b.opened().empty() && d.b.inUse());
  d.b.settle(d.now);
  d.show();
  assert(d.said() == "Done b" && d.b.slips().empty() && !d.b.inUse());
  // "" closes an opened one.
  d.b.settle(d.now + 9);
  d.b.open("b");
  d.b.open("");
  d.show();
  assert(d.b.opened().empty() && d.form("b") == Form::Slip);
}

static void testDrags() {
  Desk d({note("a", 200, kLong), note("b", 400)});
  // Under four points it is a click, from there on a drag, whole press long.
  d.to(210, 110);
  d.press();
  assert(d.to(213, 111, true) == Owner::Slip && d.b.held().empty());
  assert(d.to(214, 110, true) == Owner::Slip && d.b.held() == "a");
  assert(d.to(600, 300, true) == Owner::Slip);
  const Slip s = d.b.slips().back();
  assert(d.b.slips().size() == 2 && s.id == "a" && s.held && s.form == Form::Slip && s.r.has(600, 300) && s.lines == 3);
  d.pass(2);
  d.y = 310;
  assert(d.release() == Owner::Slip && d.b.held().empty());
  auto e = d.b.events();
  assert(e.size() == 1 && e[0].kind == Event::Drop && e[0].id == "a" && near(e[0].x, 600) && near(e[0].y, 310));
  assert(d.form("a") == Form::Slip && !slip(d.b, "a")->held && near(slip(d.b, "a")->r.x, 200));
  // Esc puts it back, and the rest of the press does nothing.
  d.to(210, 110);
  d.press();
  d.to(300, 200, true);
  assert(d.b.cancel() && !d.b.cancel());
  d.show();
  assert(d.to(500, 300, true) == Owner::Slip && d.b.held().empty() && d.release() == Owner::Slip && d.said().empty() && d.b.opened().empty());
  // An opened one gets small again on the pointer.
  d.click(210, 110);
  d.press();
  d.to(300, 200, true);
  assert(d.b.opened().empty() && d.b.slips().back().held && d.b.slips().back().form == Form::Slip);
  // A release nobody saw: no drop, and the mouse is REAPER's again.
  assert(d.to(700, 300) == Owner::Reaper && d.b.held().empty() && d.said().empty());
  // Another button in the middle of it is swallowed.
  d.to(210, 110);
  d.press();
  d.to(300, 200, true);
  assert(d.press(false) == Owner::Slip && d.b.held() == "a");
  // The note goes away under the hand.
  d.notes.erase(d.notes.begin());
  d.show();
  assert(d.b.held().empty() && d.release() == Owner::Slip && d.said().empty());
  d.notes[0].mine = true;
  d.show();
  d.click(410, 110);
  d.press();
  d.notes.clear();
  d.show();
  assert(d.release() == Owner::Slip && d.b.opened().empty() && d.said().empty());
}

// The form of a slip never depends on where the view is scrolled to: boards
// full of distances at exactly the limits, shifted by any fraction.
static void testScrolling() {
  Rng r(7);
  for (int round = 0; round < 60; ++round) {
    const double scale = round % 3 == 0 ? 1 : round % 3 == 1 ? 1.25 : 1.5;
    letter = 6 * scale;
    std::vector<Note> notes;
    for (int lane = 0; lane < 3; ++lane) {
      const double top = 20 + lane * 110;
      double left = r.in(-600, 0);
      for (int i = 0; i < 6; ++i) {
        const double w = scale * (r.unit() < .3 ? 24 : r.in(10, 500));
        double x = left + (r.unit() < .3 ? 0 : r.in(0, w));
        for (int n = r.below(4); n > 0; --n) {
          Note o = note("n" + std::to_string(1000 + r.below(9000)) + "." + std::to_string(notes.size()), x, r.unit() < .5 ? kLong : "ok");
          o.left = left, o.right = left + w, o.top = top, o.bottom = top + 60, o.below = scale * (r.unit() < .5 ? 66 : r.in(20, 120));
          o.free = lane == 0;
          notes.push_back(o);
          const double limits[] = {0, 14, 24, 60, 63, 160, 163};
          x += r.unit() < .7 ? scale * limits[r.below(7)] : r.in(0, 90);
        }
        left += w + (r.unit() < .5 ? 0 : r.in(0, 40));
      }
    }
    // Wide enough that nothing leaves the view.
    std::string first;
    for (int k = 0; k < 40; ++k) {
      const double shift = k == 0 ? 0 : k < 20 ? r.unit() : r.in(-3000, 3000) / 7;
      std::vector<Note> moved = notes;
      for (Note& n : moved) n.x += shift + 5000, n.left += shift + 5000, n.right += shift + 5000;
      View v = view(20000, 2000);
      v.scale = scale;
      Board b;
      std::string all;
      for (const Slip& s : b.layout(moved, v, measureText)) {
        char line[200];
        snprintf(line, sizeof line, "%s %d %.6f %d %.6f %s %s\n", s.id.c_str(), static_cast<int>(s.form), s.r.w, s.lines, s.textBox.w, s.number.c_str(), s.next.c_str());
        all += line;
      }
      if (k == 0) first = all;
      assert(!all.empty() && all == first);
    }
  }
  letter = 6;
}

// ---------- note_stage.h ----------

// What the stage asks and tells its host.
static double stageScroll = 0;
static int stageAsked = 0;
static std::vector<note_slips::Rect> stageButtons;
static std::vector<cursor_overlay::NoteEvent> stageHeard;

static void testStage() {
  using cursor_overlay::NoteEvent;
  cursor_overlay::Host host{};
  host.noteSpots = [](double, double, std::vector<Note>* notes) {
    ++stageAsked;
    for (Note& n : *notes) n.free = true, n.x = 200 - stageScroll;
  };
  host.noteButtons = [](double, double, double, double, std::vector<note_slips::Rect>* out) { *out = stageButtons; };
  host.noteEvent = [](const NoteEvent& e) { stageHeard.push_back(e); };
  const auto noDrag = [](const std::string&, note_slips::Rect*) { return false; };
  cursor_overlay::NoteStage st;
  const auto pass = [&] { return st.pass(host, 0, 1, view(), measureText, noDrag); };
  const auto feed = [&](const std::string& text, bool pending = false, bool shown = true) {
    cursor_overlay::Note n;
    n.id = "a";
    n.text = text;
    n.mine = true;
    n.pending = pending;
    st.set({n}, shown);
  };

  // The row kept for the notes at the ruler is the same whatever they do.
  feed(kLong);
  assert(pass().size() == 1 && near(st.topRow(), 20) && st.changed());
  st.board.open("a");
  assert(pass()[0].form == Form::Open && near(st.topRow(), 20));
  assert(st.edit(host, "a") && st.draft() == kLong);
  st.typed("one\ntwo\nthree");
  assert(pass()[0].lines == 3 && near(st.topRow(), 20));
  st.finish(host, false, true);
  assert(stageHeard.back().kind == NoteEvent::Cancel && pass()[0].text == kLong);
  st.board.press(210, 5, true);
  st.board.move(230, 60, true, 1);
  assert(pass()[0].held && near(st.topRow(), 20));
  st.board.cancel();
  stageScroll = 5000;
  assert(pass().empty() && near(st.topRow(), 20));
  stageScroll = 0;
  assert(pass().size() == 1);

  // It makes room for the buttons of an item, opened too.
  stageButtons = {{190, 0, 80, 15}};
  assert(near(pass()[0].r.y, 15) && st.changed());
  pass();
  assert(!st.changed());
  st.board.open("a");
  assert(near(pass()[0].r.y, 15) && pass()[0].form == Form::Open);
  st.board.close();
  stageButtons.clear();
  assert(near(pass()[0].r.y, 0) && st.changed());

  // What was written is on the paper before the notes are handed over again;
  // without words there is no paper.
  st.edit(host, "a");
  st.typed("later");
  pass();
  st.finish(host, true, true);
  assert(stageHeard.back().text == "later" && pass()[0].form == Form::Slip && pass()[0].text == "later");
  feed("");
  st.edit(host, "a");
  assert(pass()[0].form == Form::Edit);
  st.board.press(700, 300, true);
  st.deliver(host);
  assert(stageHeard.back().kind == NoteEvent::Save && st.empty() && pass().empty());

  // Unconfirmed: it shows after a second, and only then.
  feed("here", true);
  st.tick(10);
  pass();
  st.tick(10.9);
  assert(!st.pale("a") && !st.dirty());
  feed("here", true);
  st.tick(11);
  assert(st.pale("a") && st.dirty());
  feed("here");
  st.tick(12);
  assert(!st.pale("a"));

  // At rest a pass finds nothing new. Hidden, it asks for nothing.
  pass();
  assert(pass().size() == 1 && !st.changed());
  stageScroll = 1;
  assert(near(pass()[0].r.x, 199) && st.changed());
  stageScroll = 0;
  feed("here", false, false);
  assert(pass().empty() && st.changed() && near(st.topRow(), 0));
  const int asked = stageAsked;
  assert(pass().empty() && !st.changed() && stageAsked == asked);
  st.board.open("a");
  assert(pass().size() == 1 && stageAsked > asked);
}

// ---------- note_motion.h ----------

static void testMotion() {
  using cursor_overlay::NoteLook;
  static double scroll, place;
  scroll = 0, place = 200;
  cursor_overlay::Host host{};
  host.noteSpots = [](double, double, std::vector<Note>* notes) {
    for (Note& n : *notes) n.left = 0 - scroll, n.right = 700 - scroll, n.top = 50, n.bottom = 100, n.x = (n.id == "b" ? 420 : place) - scroll;
  };
  host.noteButtons = [](double, double, double, double, std::vector<note_slips::Rect>*) {};
  host.noteEvent = [](const cursor_overlay::NoteEvent&) {};
  const auto noDrag = [](const std::string&, note_slips::Rect*) { return false; };
  cursor_overlay::NoteStage st;
  double t = 100;
  bool calm = false, rides = true;
  std::set<std::string> sprung;
  const auto pass = [&]() -> const std::vector<const NoteLook*>& {
    st.tick(t);
    st.pass(host, scroll, 1, view(), measureText, noDrag);
    const auto& looks = st.looks(t, true, calm, sprung, rides);
    sprung.clear();
    return looks;
  };
  const auto look = [&](const std::string& id) -> const NoteLook* {
    for (const NoteLook* k : pass())
      if (k->slip.id == id) return k;
    return nullptr;
  };
  // Until it rests; it has to, and soon.
  const auto settle = [&] {
    const double from = t;
    do {
      pass();
      t += 1 / 60.0;
      assert(t - from < 0.5);
    } while (st.moving());
  };
  const auto there = [&](const NoteLook* k) {
    return k && near(k->r.x, k->slip.r.x) && near(k->r.y, k->slip.r.y) && near(k->r.w, k->slip.r.w) && near(k->r.h, k->slip.r.h) &&
           near(k->alpha, 1) && near(k->was, 0) && near(k->lift, 0);
  };
  const auto sticky = [](const std::string& id, const std::string& text) {
    cursor_overlay::Note n;
    n.id = id;
    n.item = "item " + id;
    n.text = text;
    n.mine = true;
    return n;
  };

  // Those a project comes with are simply there. One whose text is cut off
  // comes to rest like any other.
  st.set({sticky("a", kLong)}, true);
  assert(there(look("a")) && !st.moving() && look("a")->slip.cut);

  // A new one unrolls from its edge, and never gets larger than it will be.
  st.set({sticky("a", kLong), sticky("b", "louder")}, true);
  const NoteLook* k = look("b");
  assert(near(k->r.h, 0) && near(k->alpha, 0) && near(k->r.y, k->slip.r.y) && st.moving() && there(look("a")));
  for (double h = 0; st.moving(); t += 1 / 60.0) {
    k = look("b");
    assert(k->r.h >= h - 1e-9 && k->r.h <= k->slip.r.h + 1e-9 && k->r.w <= k->slip.r.w + 1e-9);
    h = k->r.h;
  }
  assert(there(look("b")));

  // Opened it grows from where it is, and turned back on the way it goes on
  // from there: nothing ever jumps.
  const double slim = look("b")->r.w;
  st.board.open("b");
  k = look("b");
  assert(k->slip.form == Form::Open && near(k->r.w, slim) && near(k->foot, 0));
  double w = slim;
  for (int i = 0; i < 40; ++i) {
    if (i == 5) st.board.close();
    if (i == 9) st.board.open("b");
    k = look("b");
    assert(std::fabs(k->r.w - w) < 30);
    w = k->r.w;
    t += 1 / 60.0;
  }
  settle();
  assert(there(look("b")) && near(look("b")->foot, 1) && look("b")->r.w > slim);
  // The same words in the same place don't fade; those that break anew do.
  st.board.close();
  assert(near(look("b")->was, 0));
  st.board.open("a");
  assert(near(look("a")->was, 1) && look("a")->before.cut);
  settle();
  st.board.close();
  settle();

  // Scrolling takes a slip along at once, resting or not.
  scroll = 37;
  assert(there(look("b")) && !st.moving());
  st.board.open("b");
  pass();
  t += 0.05;
  k = look("b");
  const double at = k->r.x, high = k->r.h;
  scroll = 60;
  k = look("b");
  assert(near(k->r.x, at - 23) && near(k->r.h, high));
  scroll = 0;
  st.board.close();
  settle();

  // Its item sprang somewhere else: the slip comes after it.
  const double old = look("a")->r.x;
  place = 260;
  sprung = {"item a"};
  assert(near(look("a")->r.x, old) && st.moving());
  settle();
  assert(near(look("a")->r.x, old + 60));
  place = 200;
  assert(near(look("a")->r.x, old) && !st.moving());

  // In the field: with one that is a window of its own the paper is there at
  // once, and what is typed never waits for it.
  rides = false;
  assert(st.edit(host, "b") && there(look("b")));
  rides = true;
  settle();
  st.typed("one\ntwo\nthree");
  assert(there(look("b")));
  st.typed("one");
  assert(look("b")->r.h > look("b")->slip.r.h);
  st.finish(host, true, true);
  settle();
  assert(there(look("b")) && look("b")->slip.text == "one");

  // One that was deleted rolls up, scrolls along meanwhile, and is gone.
  st.set({sticky("a", kLong)}, true);
  k = look("b");
  const double full = k->r.h, left = k->r.x;
  assert(near(k->alpha, 1));
  t += 0.05;
  scroll = 10;
  k = look("b");
  assert(k->alpha < 0.8 && k->r.h < full && near(k->r.x, left - 10) && k->slip.text == "one");
  scroll = 0;
  settle();
  assert(!look("b") && !st.moving() && !st.idle());

  // Scrolled out of view and back in there is nothing to see of it.
  scroll = 5000;
  assert(pass().empty() && !st.moving());
  scroll = 0;
  assert(there(look("a")) && !st.moving());

  // Switched off and on again; on the way back it goes on from where it was.
  st.set({sticky("a", kLong)}, false);
  pass();
  t += 0.03;
  const double dim = look("a")->alpha;
  st.set({sticky("a", kLong)}, true);
  assert(near(look("a")->alpha, dim) && dim < 1);
  settle();
  assert(there(look("a")));
  st.set({sticky("a", kLong)}, false);
  settle();
  assert(pass().empty());
  st.set({sticky("a", kLong)}, true);
  assert(near(look("a")->alpha, 0));
  settle();

  // "Reduce motion": it fades, and has its size and place at once.
  calm = true;
  st.set({sticky("a", kLong), sticky("b", "louder")}, true);
  k = look("b");
  assert(near(k->alpha, 0) && near(k->r.h, k->slip.r.h) && near(k->r.w, k->slip.r.w));
  settle();
  st.board.open("b");
  k = look("b");
  assert(near(k->r.w, k->slip.r.w) && near(k->foot, 0));
  settle();
  calm = false;

  // The last one goes: until it has, there is something to draw.
  st.set({}, true);
  assert(st.unsettled() && look("a") && st.empty() && !st.idle() && st.moving());
  settle();
  assert(pass().empty() && st.idle() && !st.unsettled());
}

// ---------- ping_lines.h ----------

static void testPings() {
  using ping_lines::Line;
  using ping_lines::Lines;
  const auto ping = [](const std::string& who, double pos) {
    cursor_overlay::Ping p;
    p.who = p.name = who;
    p.color = "#30a46c";
    p.pos = pos;
    return p;
  };
  const auto wide = [](const Line&) { return 40.0; };
  const double H = 18;
  const ping_lines::View v{10, 0.01, 1000, 0, 1};  // 10 s to 20 s
  Lines l;
  const auto of = [&](const std::string& who) {
    for (Line& x : l.all())
      if (x.ping.who == who) return &x;
    return static_cast<Line*>(nullptr);
  };
  const auto apart = [&](const Line& a, const Line& b) {
    return a.tagX + 40 <= b.tagX || b.tagX + 40 <= a.tagX || a.tagY + H <= b.tagY || b.tagY + H <= a.tagY;
  };

  // The tag sits centred on its line, and inwards at either edge.
  l.show(ping("ben", 15), 0);
  l.layout(v, H, {}, wide);
  assert(of("ben")->in && near(of("ben")->x, 500) && near(of("ben")->tagX, 480) && near(of("ben")->tagY, ping_lines::kTagInset));
  l.show(ping("ben", 10), 0);
  l.layout(v, H, {}, wide);
  assert(l.all().size() == 1 && of("ben")->in && near(of("ben")->tagX, ping_lines::kTagSide));
  l.show(ping("ben", 20), 0);
  l.layout(v, H, {}, wide);
  assert(of("ben")->in && near(of("ben")->tagX + 40, 1000 - ping_lines::kTagSide));

  // Out of view it is neither drawn nor in anybody's way, and its wave is lost
  // after a moment.
  l.show(ping("ben", 30), 0);
  l.layout(v, H, {}, wide);
  assert(!of("ben")->in && !Lines::wave(*of("ben"), 0.1));
  l.layout({25, 0.01, 1000, 0, 1}, H, {}, wide);
  assert(of("ben")->in && !Lines::wave(*of("ben"), 1));
  // Jumped to, the same line waves again, once, and stays as long again.
  const int id = of("ben")->id;
  l.show(ping("ben", 30), 5);
  assert(of("ben")->id == id);
  l.layout({25, 0.01, 1000, 0, 1}, H, {}, wide);
  assert(!Lines::wave(*of("ben"), 5) && Lines::wave(*of("ben"), 5.2) && !Lines::wave(*of("ben"), 5.2));
  l.expire(5 + ping_lines::kStay - 0.01);
  assert(!l.empty());
  // Another spot is another line.
  l.show(ping("ben", 31), 6);
  assert(l.all().size() == 1 && of("ben")->id != id);
  l.expire(6 + ping_lines::kStay);
  assert(l.empty());

  // Tags at one spot go below each other, below the notes and the follow tag.
  const ping_lines::Rect follow{940, 30, 52, H};
  const ping_lines::View low{10, 0.01, 1000, 22, 1};
  l.show(ping("a", 19.7), 0);
  l.show(ping("b", 19.7), 0);
  l.show(ping("c", 19.6), 0);
  l.show(ping("d", 12), 0);
  l.layout(low, H, follow, wide);
  for (const Line& x : l.all()) {
    assert(x.tagY >= 22 + ping_lines::kTagInset);
    for (const Line& y : l.all()) assert(&x == &y || apart(x, y));
  }
  assert(near(of("a")->tagY, 30 + H + ping_lines::kRowGap) && of("b")->tagY > of("a")->tagY && near(of("d")->tagY, 30));

  // Nonsense stays out, and there is an end to how many there are.
  l.clear();
  l.show(ping("a", -1), 0);
  l.show(ping("a", std::nan("")), 0);
  assert(l.empty());
  for (int i = 0; i < 20; ++i) l.show(ping(std::to_string(i), 11 + i * 0.1), 0);
  assert(l.all().size() == ping_lines::kMost && of("19") && !of("0"));
  // Sizes grow with the scale.
  l.clear();
  l.show(ping("a", 15), 0);
  l.layout({10, 0.01, 1000, 0, 2}, 2 * H, {}, [](const Line&) { return 80.0; });
  assert(near(of("a")->tagY, 2 * ping_lines::kTagInset) && near(of("a")->tagX, 460));
}

int main() {
  testPlaces();
  testPlainEdits();
  testOtherSound();
  testRatesAndLoops();
  testMidiAndEmpty();
  testRest();
  testRow();
  testEdges();
  testOpened();
  testEdited();
  testHover();
  testClicks();
  testTicks();
  testDrags();
  testScrolling();
  testStage();
  testMotion();
  testPings();
  randomRuns("files", 1500, false, false, 99.7);
  randomRuns("MIDI", 1500, true, false, 99.5);
  randomRuns("takes, playrates", 750, false, true, 99.2);
  randomRuns("takes, playrates and MIDI", 750, true, true, 98.5);
  printf("notes_test: all assertions passed\n");
  return 0;
}
