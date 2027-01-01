// What people do with the notes in the arrange: sticking one somewhere, typing
// on it, ticking it off, dragging it, jumping to it.
//
// Included once by reamesh.cpp. Everything here runs on REAPER's main thread.
// The stickies themselves are drawn by the arrange layer (cursor_overlay.h),
// which also has the text field; what the notes are and where they hang is
// note_data.h. Outside a session the layer is up only for a sticky.
//
// What somebody has typed is never dropped, except with Esc: the field is
// closed with its text kept before its project goes, and from there on the text
// is the core's, which shows it as not sent if it can't become a note any more.
// A session that ends or comes back closes nothing, its project stays.
#pragma once

#include "note_data.h"

#ifdef __APPLE__
#include <objc/message.h>
#include <objc/runtime.h>
#endif

// The most notes a project holds (talk.rs).
static constexpr size_t kNotesMax = 300;
// Arrange points kept free below an item for its sticky when jumping there.
static constexpr double kNoteRoom = 66;

static bool cursorAttach();

// The note whose text field is open: what it says so far and where it hangs,
// so both are still known when somebody deletes it meanwhile. `fresh`: it is
// being written for the first time and not in the table yet. `pending`: the
// session's host hasn't got it all.
struct NoteEdit {
  std::string id, text;
  note_tie::Place place;
  bool fresh = false, pending = false;
};
static NoteEdit g_noteEdit;
// What was being written when the host's version of the same project was opened
// over it, until the field is open again there.
struct NoteHeld {
  NoteEdit note;
  std::string text;
};
static std::optional<NoteHeld> g_noteHeld;
static bool g_noteHolding = false;  // the field is closed for that
// The layer has the notes as they are; false = hand them over again.
static bool g_notesFed = false;
// The table that had no sticky to show while the layer was down: those that come
// then are new, unlike the ones a project is opened with.
static std::string g_notesNoneIn;
// What the layer can do with stickies here, known once it has been up.
static cursor_overlay::NoteSupport g_noteSupport;
static bool g_noteSupportKnown = false;
// The note jumped to last.
static std::string g_noteAt;
// The item menu's entry, and the item and time it was opened on.
static int g_noteMenuCmd = 0;
static MediaItem* g_noteMenuItem = nullptr;
static double g_noteMenuTime = 0;

static bool notesDrawn() { return g_noteSupport.draw && g_noteSupport.type; }

static const NoteRow* noteRow(const std::string& id) {
  for (const NoteRow& n : noteRows())
    if (n.id == id) return &n;
  return nullptr;
}

static bool noteDraftPlace(const std::string& id, note_tie::Place* out) {
  if (id.empty() || id != g_noteEdit.id) return false;
  *out = g_noteEdit.place;
  return true;
}

// ---------- where "here" is ----------

// Where the transport stopped, for as long as the edit cursor stays where the
// stop left it.
struct NoteStop {
  ReaProject* proj = nullptr;
  bool rolling = false, stopped = false;
  double cursor = 0;
};
static NoteStop g_noteStop;

// Before anything else in a tick: with another project in front, or another one
// opened in the same tab, what was being typed still belongs to the last one.
static void noteProjectCheck() {
  NoteStop& s = g_noteStop;
  ReaProject* proj = EnumProjects(-1, nullptr, 0);
  if (proj != s.proj || notesReplaced()) {
    cursorStop();
    s = NoteStop{proj};
  }
  const bool rolling = (GetPlayState() & 7) != 0;
  if (rolling) s.stopped = false;
  else if (s.rolling) {
    s.stopped = true;
    s.cursor = GetCursorPosition();
  }
  s.rolling = rolling;
}

static double noteCursor() {
  noteProjectCheck();
  if (g_noteStop.rolling || (g_noteStop.stopped && g_noteStop.cursor == GetCursorPosition())) return GetPlayPosition();
  return GetCursorPosition();
}

// The first selected item the cursor is in, or null: the ruler.
static MediaItem* noteItemHere(double t) {
  for (int i = 0, n = CountSelectedMediaItems(nullptr); i < n; ++i) {
    MediaItem* it = GetSelectedMediaItem(nullptr, i);
    const double pos = GetMediaItemInfo_Value(it, "D_POSITION");
    if (t >= pos && t < pos + GetMediaItemInfo_Value(it, "D_LENGTH")) return it;
  }
  return nullptr;
}

// Scrolls the arrange until a sticky at `t` under `it` (null: at the ruler) is
// in view. What is in view already stays where it is.
static void showNotePlace(double t, MediaItem* it) {
  double v0 = 0, v1 = 0, t0 = 0, spp = 0, vw = 0, vh = 0;
  if (!cursorTimeAxis(&t0, &spp)) return;
  GetSet_ArrangeView2(nullptr, false, 0, 0, &v0, &v1);
  const double span = v1 - v0, s = cursor_overlay::pixelScale();
  if (t < v0 || t + (std::min)(note_slips::kWidth * s * spp, span / 2) > v1) {
    v0 = (std::max)(0.0, t - span / 4);
    v1 = v0 + span;
    GetSet_ArrangeView2(nullptr, true, 0, 0, &v0, &v1);
  }
  MediaTrack* tr = it ? GetMediaItem_Track(it) : nullptr;
  if (tr && GetMediaTrackInfo_Value(tr, "B_SHOWINTCP") != 0.0 && GetMediaTrackInfo_Value(tr, "B_TCPPIN") == 0.0 &&
      cursor_overlay::viewSize(&vw, &vh)) {
    const double y = GetMediaTrackInfo_Value(tr, "I_TCPY"), h = GetMediaTrackInfo_Value(tr, "I_TCPH");
    const double ih = GetMediaItemInfo_Value(it, "I_LASTH");
    const double top = notePinnedEnd(), room = kNoteRoom * s;
    // REAPER keeps an item's rows up to date only while its track is on screen.
    const bool drawn = ih > 0 && y + h > top && y < vh;
    const double edge = drawn ? y + GetMediaItemInfo_Value(it, "I_LASTY") + ih : y + h;
    double by = 0;
    if (edge <= top) by = edge - top - room;
    else if (edge + room > vh) by = (std::min)(edge + room - vh, edge - top - room / 2);
    if (std::abs(by) >= 1) followScrollRows(tr, by);
  }
  UpdateArrange();
}

// ---------- the layer ----------

static void feedNotes() {
  static uint64_t rev = 0;
  if (!g_cursorAttached || (g_notesFed && rev == noteRowsRev())) return;
  rev = noteRowsRev();
  g_notesFed = true;
  std::vector<cursor_overlay::Note> notes;
  const NoteRow* own = nullptr;
  for (const NoteRow& n : noteRows()) {
    if (n.mine) own = &n;
    if (n.done) continue;
    const bool held = g_noteHeld && g_noteHeld->note.id == n.id;
    notes.push_back({n.id, held ? g_noteHeld->text : n.text, n.name, n.color, n.place.item, n.mine, n.pending});
  }
  if (!g_noteEdit.id.empty() && !noteRow(g_noteEdit.id)) {
    const json self = selfPeerEntry();
    cursor_overlay::Note n{g_noteEdit.id, g_noteHeld ? g_noteHeld->text : g_noteEdit.text, jsonStr(self, "name"),
                           jsonStr(self, "color"), g_noteEdit.place.item, true};
    if (n.color.empty() && own) {
      n.name = own->name;
      n.color = own->color;
    }
    notes.push_back(std::move(n));
  }
  cursor_overlay::setNotes(notes, g_notesShown);
}

// Puts the layer up if it isn't, with the notes as they are now.
static bool noteLayer() {
  const bool up = g_cursorAttached, on = cursorAttach();
  if (on && !up && !g_notesNoneIn.empty() && g_notesNoneIn == g_notes.key) cursor_overlay::setNotes({}, true);
  g_notesNoneIn.clear();
  if (on) feedNotes();
  g_noteSupport = on ? cursor_overlay::noteSupport() : cursor_overlay::NoteSupport{};
  g_noteSupportKnown = true;
  return g_noteSupport.draw;
}

// Whether there is a sticky to draw or to write, or to tell the app whether
// there could be.
static bool noteLayerWanted() {
  if (cursor_overlay::noteInUse()) return true;
  const std::vector<NoteRow>& rows = noteRows();
  if (!g_noteSupportKnown) return !rows.empty();
  return g_notesShown && std::any_of(rows.begin(), rows.end(), [](const NoteRow& n) { return !n.done; });
}

// In REAPER's own settings: "1" or "0", with a "!" when it was switched here
// while no app was there to hear of it.
static bool g_notesShownUntold = false;

static void showNotes(bool show, bool untold) {
  if (show != g_notesShown) g_notesFed = false;
  if (show == g_notesShown && untold == g_notesShownUntold) return;
  g_notesShown = show;
  g_notesShownUntold = untold;
  SetExtState("ReaMesh", "show_notes", (std::string(show ? "1" : "0") + (untold ? "!" : "")).c_str(), true);
}

static void loadNotesShown() {
  const std::string s = GetExtState("ReaMesh", "show_notes");
  g_notesShown = s.empty() || s[0] != '0';
  g_notesShownUntold = s.size() > 1;
}

static bool tellNotesShown(bool show) {
  return ctlEvent({{"type", "action"}, {"action", "notes"}, {"show", show}}) > 0;
}

// The app keeps the setting, so it hears the new value and stores it.
static void setNotesShown(bool show) {
  if (show != g_notesShown) showNotes(show, !tellNotesShown(show));
}

// The app sends its setting on every connection. The first time after a switch
// it couldn't hear of, the newer one here goes to the app instead.
static void notesShownFromApp(bool show) {
  if (g_notesShownUntold && show != g_notesShown && tellNotesShown(g_notesShown))
    showNotes(g_notesShown, false);
  else
    showNotes(show, false);
}

// Which note is being written, and what is known of it so far.
static void seeNoteEdit() {
  const std::string edited = cursor_overlay::editedNote();
  if (edited != g_noteEdit.id) {
    g_noteEdit = NoteEdit{};
    g_noteEdit.id = edited;
    g_notesFed = false;
  }
  if (const NoteRow* n = noteRow(edited)) {
    g_noteEdit.text = n->text;
    g_noteEdit.place = n->place;
    g_noteEdit.fresh = false;
    g_noteEdit.pending = n->pending;
  }
}

static bool hasWords(const std::string& text) { return text.find_first_not_of(" \t\r\n") != std::string::npos; }

// Whether REAPER has loaded a project since the last tick.
static bool projectLoaded() { return !g_noteLoads.empty(); }

// The project the note is in was closed, or another one opened in its tab. A
// guest's note is the session's, whatever is open here.
static bool noteProjectGone() {
  return g_mode != Mode::ClientActive &&
         (!ValidatePtr2(nullptr, g_notes.proj, "ReaProject*") || g_noteLoads.count(g_notes.proj));
}

static void keepNote(const std::string& id, const std::string& text) {
  NoteEdit was;
  if (g_noteEdit.id == id) std::swap(was, g_noteEdit);
  const NoteRow* n = noteRow(id);
  if (!was.fresh && text == (n ? n->text : was.text)) return;
  json op;
  if (!hasWords(text)) {
    if (!n) return;
    op = {{"op", "del"}, {"id", id}};  // clearing one's own note
  } else if (n || (!was.fresh && !g_notes.whole)) {
    op = {{"op", "text"}, {"id", id}, {"text", text}};
  } else if (!was.id.empty()) {
    // Deleted by somebody else meanwhile: what was just written becomes a new one.
    // The session may also have ended before the host had it; then it is the same.
    const bool same = was.fresh || (was.pending && !inSession());
    op = {{"op", "add"}, {"id", same ? id : randomHexId()}, {"text", text}, {"place", notePlaceJson(was.place)}};
  } else {
    return;
  }
  if (noteProjectGone()) op["closed"] = true;
  noteCmd(op);
}

// The host's version is about to be opened over the project in front. What is
// being written there goes on in it, see resumeNote().
static void holdNote() {
  seeNoteEdit();
  g_noteHolding = true;
  cursor_overlay::endNote(true);
  g_noteHolding = false;
  std::optional<NoteHeld> held = std::exchange(g_noteHeld, std::nullopt);
  cursorStop();
  g_noteHeld = std::move(held);
}

// Keeps it as if its field had been closed.
static void keepHeldNote() {
  if (!g_noteHeld) return;
  const NoteHeld held = *std::exchange(g_noteHeld, std::nullopt);
  g_noteEdit = held.note;
  keepNote(held.note.id, held.text);
}

// In the tick that opened the project: the keys pressed meanwhile come after it,
// and would be REAPER's shortcuts without the field.
static void resumeNote() {
  if (!g_noteHeld) return;
  g_noteEdit = g_noteHeld->note;
  g_notesFed = false;
  if (g_notes.write && noteLayer() && g_noteSupport.type && cursor_overlay::editNote(g_noteEdit.id)) g_noteHeld.reset();
  else keepHeldNote();
}

// Called from the extension timer in every mode, after notesTick().
static void noteUiTick() {
  seeNoteEdit();
  resumeNote();
  if (!inSession() && !noteLayerWanted()) {
    g_notesNoneIn = g_notes.key;
    feedNotes();
    if (cursor_overlay::notesMoving()) cursor_overlay::tick();  // the last one is still going
    else cursorStop();
    return;
  }
  noteLayer();
  if (!inSession()) cursor_overlay::tick();  // cursorTick() does it in one
}

// ---------- what happens on a sticky ----------

// cursor_overlay::Host::itemAt: the topmost item at a point of the arrange.
static bool noteItemAt(double x, double y, std::string* guid) {
  double vw = 0, vh = 0, t0 = 0, spp = 0;
  if (!cursor_overlay::viewSize(&vw, &vh) || x < 0 || y < 0 || x >= vw || y >= vh || !cursorTimeAxis(&t0, &spp))
    return false;
  const double t = t0 + x * spp;
  const bool pinned = y < notePinnedEnd();
  for (int i = 0, tracks = CountTracks(nullptr); i < tracks; ++i) {
    MediaTrack* tr = GetTrack(nullptr, i);
    const double ty = y - GetMediaTrackInfo_Value(tr, "I_TCPY");
    if (ty < 0 || ty >= GetMediaTrackInfo_Value(tr, "I_TCPH") || GetMediaTrackInfo_Value(tr, "B_SHOWINTCP") == 0.0 ||
        (GetMediaTrackInfo_Value(tr, "B_TCPPIN") != 0.0) != pinned)
      continue;
    for (int k = CountTrackMediaItems(tr) - 1; k >= 0; --k) {
      MediaItem* it = GetTrackMediaItem(tr, k);
      const double pos = GetMediaItemInfo_Value(it, "D_POSITION"), iy = GetMediaItemInfo_Value(it, "I_LASTY");
      if (t < pos || t >= pos + GetMediaItemInfo_Value(it, "D_LENGTH") || ty < iy ||
          ty >= iy + GetMediaItemInfo_Value(it, "I_LASTH") || GetMediaItemInfo_Value(it, "B_FIXEDLANE_HIDDEN") != 0.0)
        continue;
      *guid = itemGuid(it);
      return true;
    }
    return false;
  }
  return false;
}

static void dropNote(const std::string& id, double x, double y) {
  double vw = 0, vh = 0, t0 = 0, spp = 0;
  if (!cursor_overlay::viewSize(&vw, &vh) || x < 0 || x >= vw || !cursorTimeAxis(&t0, &spp)) return;
  std::string guid;
  MediaItem* it = noteItemAt(x, y, &guid) ? cursorItem(guid) : nullptr;
  // The ruler, down to where a sticky at the ruler ends: it is dragged by its paper.
  const double paper = note_slips::kPadTop + note_slips::kLine + note_slips::kPadBottom;
  if (!it && y >= paper * cursor_overlay::pixelScale()) return;
  note_tie::Place place;
  if (notePlaceAt(t0 + x * spp, it, &place)) noteCmd({{"op", "move"}, {"id", id}, {"place", notePlaceJson(place)}});
}

// cursor_overlay::Host::noteEvent.
static void noteEvent(const cursor_overlay::NoteEvent& e) {
  g_notesFed = false;
  switch (e.kind) {
    case cursor_overlay::NoteEvent::Save:
      if (g_noteHolding) g_noteHeld = NoteHeld{std::exchange(g_noteEdit, NoteEdit{}), e.text};
      else keepNote(e.id, e.text);
      break;
    case cursor_overlay::NoteEvent::Cancel: g_noteEdit = NoteEdit{}; break;
    case cursor_overlay::NoteEvent::Done: noteCmd({{"op", "done"}, {"id", e.id}, {"done", true}}); break;
    case cursor_overlay::NoteEvent::Drop: dropNote(e.id, e.x, e.y); break;
  }
  if (e.back) SetCursorContext(1, nullptr);
}

// ---------- sticking one somewhere ----------

// Menus and messages are the system's on Windows and SWELL's elsewhere, whose
// functions REAPER hands out by name.
#ifndef _WIN32
static void* swellFunc(const char* name) {
#ifdef __APPLE__
  const auto send = reinterpret_cast<id (*)(id, SEL)>(objc_msgSend);
  const id app = send(reinterpret_cast<id>(objc_getClass("NSApplication")), sel_registerName("sharedApplication"));
  const id delegate = send(app, sel_registerName("delegate"));
  const SEL sel = sel_registerName("swellGetAPPAPIFunc");
  if (!delegate || !class_respondsToSelector(object_getClass(delegate), sel)) return nullptr;
  const auto get = reinterpret_cast<void* (*)(const char*)>(send(delegate, sel));
  return get ? get(name) : nullptr;
#else
  return cursor_overlay::swellFunc(name);
#endif
}
#endif

// Where one can't type on a sticky: REAPER's own dialog, of one line. It
// blocks here until it is answered, the extension timer runs on meanwhile.
static void askNote(note_tie::Place place) {
  static bool asking = false;
  if (asking) return;
  asking = true;
  std::string key = notesKey();
  std::vector<char> text(8192);
  while (GetUserInputs("ReaMesh: Stick a note here", 1, "Note (up to 500 characters):,extrawidth=240,separator=\n",
                       text.data(), static_cast<int>(text.size()))) {
    const std::string s = text.data();
    if (std::count_if(s.begin(), s.end(), [](char c) { return (c & 0xC0) != 0x80; }) > static_cast<long>(note_slips::kNoteChars))
      continue;  // too long: asks again, with the text still in it
    if (hasWords(s) && notesKey() != key) {
      // Another project came meanwhile: asks again before it goes into that one.
      key = notesKey();
      const double t = noteCursor();
      notePlaceAt(t, noteItemHere(t), &place);
      continue;
    }
    if (hasWords(s)) noteCmd({{"op", "add"}, {"id", randomHexId()}, {"text", s}, {"place", notePlaceJson(place)}});
    break;
  }
  asking = false;
}

static void stickNote(double t, MediaItem* it) {
  if (g_applyingRemote || g_openingProject || !notesWritable()) return;
  cursor_overlay::endNote(true);
  if (noteRows().size() >= kNotesMax) {
    logEvent("notes_full", json::object(), "this project has 300 notes, more don't fit");
    return;
  }
  note_tie::Place place;
  if (!notePlaceAt(t, it, &place)) return;
  setNotesShown(true);
  const bool layer = noteLayer();
  showNotePlace(t, it);
  if (layer && g_noteSupport.type) {
    g_noteEdit = NoteEdit{randomHexId(), "", place, true};
    g_notesFed = false;
    feedNotes();
    if (cursor_overlay::editNote(g_noteEdit.id)) return;
    g_noteEdit = NoteEdit{};
    g_notesFed = false;
  }
  askNote(place);
}

static void stickNoteHere() {
  const double t = noteCursor();
  stickNote(t, noteItemHere(t));
}

// From the app, whose commands come in on the extension timer. REAPER's dialog
// would hold that up, and the syncing with it: it opens from the message loop.
static void stickNoteFromApp() {
#ifndef _WIN32
  static const auto PostMessage = reinterpret_cast<BOOL (*)(HWND, UINT, WPARAM, LPARAM)>(swellFunc("PostMessage"));
  if (!PostMessage) return stickNoteHere();
#endif
  if (noteLayer() && g_noteSupport.type) stickNoteHere();
  else PostMessage(GetMainHwnd(), WM_COMMAND, g_actionCmd[static_cast<size_t>(Act::StickNote)], 0);
}

// The item menu's entry: at the item and the spot that were clicked.
static void stickNoteFromMenu() {
  MediaItem* it = std::exchange(g_noteMenuItem, nullptr);
  if (it && ValidatePtr2(nullptr, it, "MediaItem*")) stickNote(g_noteMenuTime, it);
  else stickNoteHere();
}

// Where the note that was moved last from the app was before, for its Undo.
static std::pair<std::string, note_tie::Place> g_noteBack;

static void moveNoteHere(const std::string& id) {
  const double t = noteCursor();
  const NoteRow* row = noteRow(id);
  note_tie::Place place;
  if (!row || !notePlaceAt(t, noteItemHere(t), &place)) return;
  g_noteBack = {id, row->place};
  noteCmd({{"op", "move"}, {"id", id}, {"place", notePlaceJson(place)}});
}

static void moveNoteBack(const std::string& id) {
  if (id != g_noteBack.first || !noteRow(id)) return;
  noteCmd({{"op", "move"}, {"id", id}, {"place", notePlaceJson(g_noteBack.second)}});
  g_noteBack.first.clear();
}

// ---------- jumping ----------

static void jumpToNote(const std::string& id, bool edit) {
  const NoteRow* n = noteRow(id);
  if (!n || g_applyingRemote || g_openingProject) return;
  bool free = false;
  const double t = noteTime(*n, &free);
  const bool open = !n->done, mine = n->mine;
  MediaItem* it = free ? nullptr : cursorItem(n->place.item);
  stopFollowing();
  g_noteAt = id;
  SetEditCurPos(t, false, true);
  const bool layer = noteLayer();
  showNotePlace(t, it);
  if (!layer || !open) return;
  cursor_overlay::openNote(id);
  if (edit && mine) cursor_overlay::editNote(id);
}

// To the next open note (dir 1) or the previous one (-1), in the order of the
// song. Counted from the note jumped to or opened last while the edit cursor
// is still on it, so notes at one place are all reached.
static void stepNote(int dir) {
  std::vector<std::pair<double, std::string>> open;
  bool free = false;
  for (const NoteRow& n : noteRows())
    if (!n.done) open.emplace_back(noteTime(n, &free), n.id);
  std::sort(open.begin(), open.end());
  const double cursor = GetCursorPosition();
  const std::string opened = cursor_overlay::openedNote();
  const std::string& at = opened.empty() ? g_noteAt : opened;
  const auto onCursor = [&](double t) { return std::abs(t - cursor) < 1e-6; };
  int i = static_cast<int>(
      std::find_if(open.begin(), open.end(), [&](const auto& n) { return n.second == at && onCursor(n.first); }) -
      open.begin());
  if (i < static_cast<int>(open.size())) {
    i += dir;
  } else if (dir > 0) {
    i = 0;
    while (i < static_cast<int>(open.size()) && (open[i].first < cursor || onCursor(open[i].first))) ++i;
  } else {
    --i;
    while (i >= 0 && (open[i].first > cursor || onCursor(open[i].first))) --i;
  }
  if (i >= 0 && i < static_cast<int>(open.size())) jumpToNote(open[i].second, false);
}

// The HUD has the field for messages. With two REAPERs the port says whose.
static void messageAction() {
  if (!inSession()) return;
#ifdef _WIN32
  AllowSetForegroundWindow(ASFW_ANY);  // the app's window has to take the keyboard
#endif
  ctlEvent({{"type", "action"}, {"action", "message"}, {"port", reamesh_ctl_start()}});
}

// ---------- REAPER's hooks ----------

// "Stick a note here" at the top of the item menu. REAPER keeps the menu
// between two clicks, so the entry goes out before it comes in again.
static void noteMenuHook(const char* menu, void* handle, int flag) {
  if (flag != 1 || strcmp(menu, "Media item context") != 0) return;
#ifndef _WIN32
  static const auto DeleteMenu = reinterpret_cast<bool (*)(HMENU, int, int)>(swellFunc("DeleteMenu"));
  static const auto InsertMenuItem =
      reinterpret_cast<void (*)(HMENU, int, BOOL, MENUITEMINFO*)>(swellFunc("InsertMenuItem"));
  if (!DeleteMenu || !InsertMenuItem) return;
#endif
  const HMENU m = static_cast<HMENU>(handle);
  DeleteMenu(m, g_noteMenuCmd, MF_BYCOMMAND);
  if (!notesWritable()) return;
  int x = 0, y = 0;
  double end = 0;
  GetMousePosition(&x, &y);
  g_noteMenuItem = GetItemFromPoint(x, y, true, nullptr);
  GetSet_ArrangeView2(nullptr, false, x, x + 1, &g_noteMenuTime, &end);
  char title[] = "ReaMesh: Stick a note here";
  MENUITEMINFO mi = {};
  mi.cbSize = sizeof(mi);
  mi.fMask = MIIM_TYPE | MIIM_ID;
  mi.fType = MFT_STRING;
  mi.wID = g_noteMenuCmd;
  mi.dwTypeData = title;
  InsertMenuItem(m, 0, TRUE, &mi);
}

// Keys belong to the text field while it has the keyboard, not to actions.
static int noteAccel(MSG* msg, accelerator_register_t*) { return cursor_overlay::noteKey(msg); }
static accelerator_register_t g_noteAccel = {noteAccel, true, nullptr};

static int noteHwndInfo(HWND hwnd, INT_PTR type) {
  return (type == 0 || type == 1) && cursor_overlay::isNoteField(hwnd) ? 1 : 0;
}

static void registerNoteHooks(reaper_plugin_info_t* rec) {
  g_noteMenuCmd = rec->Register("command_id", (void*)"REAMESH_STICK_NOTE_ITEM");
  rec->Register("hookcustommenu", (void*)noteMenuHook);
  rec->Register("<accelerator", &g_noteAccel);  // in front of other extensions'
  rec->Register("hwnd_info", (void*)noteHwndInfo);
  rec->Register("atexit", (void*)cursorStop);
}

static void unregisterNoteHooks(reaper_plugin_info_t* rec) {
  rec->Register("-hookcustommenu", (void*)noteMenuHook);
  rec->Register("-accelerator", &g_noteAccel);
  rec->Register("-hwnd_info", (void*)noteHwndInfo);
  rec->Register("-atexit", (void*)cursorStop);
}
