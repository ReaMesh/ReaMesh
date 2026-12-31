// The notes of every open project: loaded from its ext state, kept beside it
// while it is open, written back with every save, and tied to its items.
//
// Included once by reamesh.cpp. Everything here runs on REAPER's main thread.
// What a note says and who may change it is the core's business
// (reamesh_notes_*); this file knows where the notes are in the project.
//
// The core has one table at a time, that of the project in front (in a session
// the session's). Notes nobody has saved yet exist only in memory, so what the
// core says has to be in the file is kept here for each project that is open,
// also for a tab behind.
#pragma once

#include "note_slips.h"
#include "note_tie.h"

// A note of the open project, open or done.
struct NoteRow {
  std::string id, name, color, text;
  bool mine = false, pending = false, done = false;
  note_tie::Place place;
};

// Where a note that is not in the table yet hangs (note_ui.h).
static bool noteDraftPlace(const std::string& id, note_tie::Place* out);

static const std::vector<NoteRow>& noteRows();
// Changes whenever noteRows() may have.
static uint64_t noteRowsRev();
// The table is whole and the session's host takes notes.
static bool notesWritable();
// Names the open project for the app, "" before its table is loaded.
static std::string notesKey();
// Another project was loaded into the tab of the one the table is about (or the
// same one again). True until notesTick() has loaded the new one's: what is
// still being written now belongs to a project that is gone.
static bool notesReplaced();

// The place at project time `t` in an item, or at the ruler without one.
static bool notePlaceAt(double t, MediaItem* it, note_tie::Place* out);
// Where a note is in the song right now; `free`: it hangs from the ruler.
static double noteTime(const NoteRow& n, bool* free);
static json notePlaceJson(const note_tie::Place& p);
// One change to the notes: `{"op":"add","text","place"}`, `text`, `done`,
// `move`, `del`. Words that can't be taken any more are kept by the core.
static void noteCmd(const json& op);

// cursor_overlay::Host::noteSpots.
static void noteSpots(double t0, double spp, std::vector<note_slips::Note>* notes);
// cursor_overlay::Host::noteButtons.
static void noteButtons(double t0, double spp, double w, double h, std::vector<note_slips::Rect>* out);

// Called from the extension timer in every mode, after the capture.
static void notesTick();
// The session is about to be left: takes over what only it can still say, above
// all a host's chat, and waits for what a guest has just written.
static void notesProjectClosing();

// ---------- what belongs into the project ----------

static constexpr const char kNotesSection[] = "ReaMeshNotes";
static constexpr const char kChatSection[] = "ReaMeshChat";

using NoteValues = std::map<std::string, std::string>;  // ext state key -> value

struct NoteStore {
  std::string key;  // names the table for the core and the app, another one after every load
  std::string pid;  // the project's lasting id
  // What the file has to hold. Only what is in `gone` is ever removed from it.
  NoteValues notes, chat;
  std::set<std::string> notesGone, chatGone;
  bool fresh = false;  // just loaded: the core's first answer says nothing new
  // The notes in the project's file, unless it is older than the last session, and
  // those a save has just written, into whatever file.
  std::optional<NoteValues> filed, saving;
};
static std::map<ReaProject*, NoteStore> g_noteStores;
// "Save the chat in the project", for all of them. Otherwise only what is in
// `chatGone` is touched, and what waits for a save waits on.
static bool g_saveChat = false;
// Projects REAPER has begun to load: their ext state is there on the next tick.
static std::set<ReaProject*> g_noteLoads;

// The core's table as of the last poll.
struct NoteTable {
  uint64_t rev = 0;  // 0 is no table's
  std::string key;
  ReaProject* proj = nullptr;  // whose it is, null while the core has another key for it
  bool whole = false, write = false;
  bool waiting = false;  // for the host's answer to a change of this user's
  std::vector<NoteRow> rows;
  std::unordered_map<std::string, size_t> index;  // id -> row
};
static NoteTable g_notes;

// REAPER writes section names and keys in capitals and finds them in any case.
static std::string lowerKey(std::string s) {
  for (char& c : s)
    if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
  return s;
}

static NoteValues readExtSection(ReaProject* proj, const char* section) {
  NoteValues out;
  std::vector<char> value(8192);
  char key[256];
  for (int i = 0;; ++i) {
    key[0] = value[0] = 0;
    const auto read = [&] {
      return EnumProjExtState(proj, section, i, key, sizeof(key), value.data(), static_cast<int>(value.size()));
    };
    if (!read()) return out;
    // A value that doesn't fit is cut off without a word.
    while (strlen(value.data()) + 1 >= value.size() && value.size() < (1u << 24)) {
      value.resize(value.size() * 2);
      read();
    }
    out[lowerKey(key)] = value.data();
  }
}

static void writeExtSection(ReaProject* proj, const char* section, const NoteValues& values,
                            const std::set<std::string>& gone) {
  const NoteValues there = readExtSection(proj, section);
  for (const auto& [key, value] : values) {
    const auto at = there.find(key);
    if (at == there.end() || at->second != value) SetProjExtState(proj, section, key.c_str(), value.c_str());
  }
  for (const std::string& key : gone)
    if (there.count(key) && !values.count(key)) SetProjExtState(proj, section, key.c_str(), "");
}

// Takes over `{"store":{key:value},"gone":[key]}`. Keys it doesn't name stay:
// a value the core can't read is somebody else's.
static bool mergeNoteStore(const json& from, NoteValues& values, std::set<std::string>& gone) {
  bool changed = false;
  if (const auto store = from.find("store"); store != from.end() && store->is_object())
    for (const auto& [name, value] : store->items()) {
      if (!value.is_string()) continue;
      const std::string key = lowerKey(name);
      gone.erase(key);
      std::string& mine = values[key];
      if (mine == value.get_ref<const std::string&>()) continue;
      mine = value.get<std::string>();
      changed = true;
    }
  if (const auto list = from.find("gone"); list != from.end() && list->is_array())
    for (const json& name : *list) {
      if (!name.is_string()) continue;
      const std::string key = lowerKey(name.get<std::string>());
      gone.insert(key);
      changed |= values.erase(key) > 0;
    }
  return changed;
}

// What `reamesh_notes_poll` says about the file. True when that is something
// else than before.
static bool takeNoteStore(const json& poll, NoteStore& s) {
  bool changed = false;
  if (const auto store = poll.find("store"); store != poll.end() && store->is_object())
    changed = mergeNoteStore({{"store", store->value("notes", json::object())}, {"gone", store->value("gone", json::array())}},
                             s.notes, s.notesGone);
  const auto chat = poll.find("chat");
  if (chat == poll.end() || !chat->is_object()) return changed;
  return mergeNoteStore(*chat, s.chat, s.chatGone) || changed;
}

static std::string randomHexId() {
  std::random_device rd;
  std::string id;
  for (int i = 0; i < 16; ++i) {
    char hex[3];
    snprintf(hex, sizeof(hex), "%02x", static_cast<unsigned>(rd() & 0xff));
    id += hex;
  }
  return id;
}

// The id a project is known by to linked copies and to its notes, "" if it has none.
static std::string projectId(ReaProject* proj) {
  char buf[64] = {0};
  GetProjExtState(proj, "ReaMesh", "project_id", buf, sizeof(buf));
  const std::string id = buf;
  const bool valid = id.size() == 32 && std::all_of(id.begin(), id.end(), [](unsigned char c) {
                       return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
                     });
  return valid ? id : "";
}

// A tab is closed, or something else was opened in it. The core hears what was
// saved there, for a session that comes back; when it is the session's own version
// that was opened, what nobody has saved yet counts too.
static void forgetNotes(const NoteStore& s) {
  if (inSession()) return;
  json gone = {{"op", "gone"}, {"key", s.key}};
  if (const auto& notes = s.saving ? s.saving : s.filed) gone["notes"] = *notes;
  reamesh_talk_cmd(nullptr, dumpJson(gone).c_str());
}

// What a project holds, read again when REAPER has loaded it anew and
// forgotten with it.
static NoteStore& noteStore(ReaProject* proj) {
  const std::set<ReaProject*> loaded = std::exchange(g_noteLoads, {});
  if (const auto it = g_noteStores.find(proj);
      it != g_noteStores.end() && g_noteStores.size() == 1 && loaded.empty())
    return it->second;
  std::set<ReaProject*> open;
  for (int i = 0; ReaProject* p = EnumProjects(i, nullptr, 0); ++i) open.insert(p);
  std::erase_if(g_noteStores, [&](const auto& s) {
    const bool gone = !open.count(s.first) || loaded.count(s.first);
    if (gone) forgetNotes(s.second);
    return gone;
  });
  const auto [it, added] = g_noteStores.try_emplace(proj);
  NoteStore& s = it->second;
  if (added) {
    s.key = randomHexId();
    s.pid = projectId(proj);
    if (s.pid.empty()) s.pid = randomHexId();
    s.notes = readExtSection(proj, kNotesSection);
    s.filed = s.notes;
    s.chat = readExtSection(proj, kChatSection);
  }
  return s;
}

// ---------- the core's table ----------

// Only a session that has its project open has its notes too.
static ReameshHandle* notesHandle() { return inSession() ? g_handle : nullptr; }

static note_tie::Place notePlaceFrom(const json& j) {
  note_tie::Place p;
  p.t = jsonNum(j, "t", 0);
  p.q = jsonNum(j, "q", 0);
  p.item = jsonStr(j, "item");
  p.off = jsonNum(j, "off", 0);
  p.take = jsonStr(j, "take");
  p.src = jsonNum(j, "src", 0);
  p.track = jsonStr(j, "track");
  return p;
}

static json notePlaceJson(const note_tie::Place& p) {
  json j = {{"t", p.t}, {"q", p.q}};
  if (!p.item.empty()) {
    j["item"] = p.item;
    j["off"] = p.off;
  }
  if (!p.take.empty()) {
    j["take"] = p.take;
    j["src"] = p.src;
  }
  if (!p.track.empty()) j["track"] = p.track;
  return j;
}

static void notesPull() {
  char* raw = reamesh_notes_poll(notesHandle(), g_notes.rev);
  const std::string text = raw ? raw : "";
  reamesh_free_string(raw);
  if (text.empty()) return;
  const json p = json::parse(text, nullptr, /*allow_exceptions=*/false);
  if (!p.is_object()) return;
  g_notes.rev = p.value("rev", uint64_t{0});
  g_notes.key = jsonStr(p, "key");
  g_notes.whole = jsonBool(p, "complete", false);
  g_notes.write = jsonBool(p, "write", false);
  g_notes.waiting = jsonBool(p, "waiting", false);
  if (const auto chat = p.find("chat"); chat != p.end() && chat->is_object())
    g_saveChat = jsonBool(*chat, "save", g_saveChat);
  g_notes.rows.clear();
  g_notes.index.clear();
  if (const auto notes = p.find("notes"); notes != p.end() && notes->is_array())
    for (const json& n : *notes) {
      NoteRow r;
      r.id = jsonStr(n, "id");
      r.name = jsonStr(n, "name");
      r.color = jsonStr(n, "color");
      r.text = jsonStr(n, "text");
      r.mine = jsonBool(n, "mine", false);
      r.pending = jsonBool(n, "pending", false);
      r.done = jsonBool(n, "done", false);
      r.place = notePlaceFrom(n.value("place", json::object()));
      g_notes.index[r.id] = g_notes.rows.size();
      g_notes.rows.push_back(std::move(r));
    }
  const auto s = std::find_if(g_noteStores.begin(), g_noteStores.end(),
                              [](const auto& e) { return e.second.key == g_notes.key; });
  g_notes.proj = s == g_noteStores.end() ? nullptr : s->first;
  // A guest whose table is still on its way leaves what the file had alone, and
  // the table of what was in this tab before is not about the project now in it.
  if (!g_notes.proj || !g_notes.whole || g_noteLoads.count(g_notes.proj)) return;
  const bool fresh = std::exchange(s->second.fresh, false);
  if (!takeNoteStore(p, s->second) || fresh) return;
  if (inSession() && g_notes.proj == EnumProjects(-1, nullptr, 0)) markUnsaved();
  else if (ValidatePtr2(nullptr, g_notes.proj, "ReaProject*")) MarkProjectDirty(g_notes.proj);
}

// Hands a project's notes to the core. `h`: a session has the notes already and
// only learns which project they are for.
static void giveNotes(NoteStore& s, ReameshHandle* h) {
  const json v = {{"key", s.key}, {"pid", s.pid}, {"notes", s.notes}, {"chat", s.chat}};
  reamesh_notes_load(h, dumpJson(v).c_str());
  s.fresh = !h;
  g_notes.rev = 0;
  notesPull();
}

// Right before hosting, which takes over the table of the open project: it has
// to be the one in the core, with the chat saved earlier. Returns the project's
// lasting id.
static std::string notesBeforeHosting() {
  notesPull();
  NoteStore& s = noteStore(EnumProjects(-1, nullptr, 0));
  giveNotes(s, nullptr);
  return s.pid;
}

// What the host hasn't confirmed is not in a guest's store: the copy that is
// saved on leaving would lack it.
static void notesProjectClosing() {
  if (g_unloading) return;
  const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
  for (;;) {
    g_notes.rev = 0;  // an answer about the chat alone is no news of the table
    notesPull();
    if (!g_notes.waiting || std::chrono::steady_clock::now() >= until) return;
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
}

static const std::vector<NoteRow>& noteRows() { return g_notes.rows; }
static uint64_t noteRowsRev() { return g_notes.rev; }
static bool notesInFront() { return g_notes.proj && g_notes.proj == EnumProjects(-1, nullptr, 0); }
static bool notesReplaced() { return notesInFront() && g_noteLoads.count(g_notes.proj); }
static bool notesHere() { return notesInFront() && !g_noteLoads.count(g_notes.proj); }
static bool notesWritable() { return g_notes.whole && g_notes.write && notesHere(); }
static std::string notesKey() { return g_notes.proj ? g_notes.key : ""; }

static void sendNote(const json& op) { reamesh_talk_cmd(notesHandle(), dumpJson(op).c_str()); }

static void noteCmd(const json& op) {
  sendNote(op);
  notesPull();
}

// ---------- load and save ----------

static bool notesLine(const char*, ProjectStateContext*, bool, project_config_extension_t*) { return false; }

static void notesBeginLoad(bool isUndo, project_config_extension_t*) {
  if (!isUndo) g_noteLoads.insert(GetCurrentProjectInLoadSave());
}

// Every way a project gets into a file ends here, automatic saves, copies and
// tabs behind too, and what is written into the ext state now is in that file.
static void notesSave(ProjectStateContext*, bool isUndo, project_config_extension_t*) {
  if (isUndo) return;
  try {
    ReaProject* proj = GetCurrentProjectInLoadSave();
    if (g_noteLoads.count(proj)) return;  // not even read yet
    notesPull();
    const auto it = g_noteStores.find(proj);
    if (it == g_noteStores.end()) return;
    NoteStore& s = it->second;
    writeExtSection(proj, kNotesSection, s.notes, s.notesGone);
    s.saving = s.notes;
    if (!s.notes.empty() && projectId(proj).empty()) SetProjExtState(proj, "ReaMesh", "project_id", s.pid.c_str());
    writeExtSection(proj, kChatSection, g_saveChat ? s.chat : NoteValues{}, s.chatGone);
  } catch (...) {
  }
}

static project_config_extension_t g_notesReg = {notesLine, notesSave, notesBeginLoad, nullptr};

// ---------- the items notes hang on ----------

// An item's pointer dies with every edit that replaces it, also in the middle
// of one. So it is used only after REAPER has confirmed it, at its old place
// first: while nothing moves, nothing is searched.
struct NoteItem {
  MediaItem* it = nullptr;
  GUID guid{};
  int track = 0, index = 0;
};
static std::unordered_map<std::string, NoteItem> g_noteItems;

static bool noteItemAlive(NoteItem& n) {
  if (!n.it) return false;
  MediaTrack* tr = GetTrack(nullptr, n.track);
  if (!tr || GetTrackMediaItem(tr, n.index) != n.it) {
    const auto findOn = [&](MediaTrack* on) {
      n.index = on ? CountTrackMediaItems(on) - 1 : -1;
      while (n.index >= 0 && GetTrackMediaItem(on, n.index) != n.it) --n.index;
      return n.index >= 0;
    };
    if (!findOn(tr)) {
      // On another track: while it is dragged there no change is counted.
      if (!ValidatePtr2(nullptr, n.it, "MediaItem*")) return false;
      tr = GetMediaItem_Track(n.it);
      if (!findOn(tr)) return false;
      n.track = static_cast<int>(GetMediaTrackInfo_Value(tr, "IP_TRACKNUMBER")) - 1;
    }
  }
  const void* guid = GetSetMediaItemInfo(n.it, "GUID", nullptr);
  return guid && memcmp(guid, &n.guid, sizeof(GUID)) == 0;
}

static int g_noteSearched = -1;  // the change count of the last search

static MediaItem* noteItem(const std::string& guid) {
  const auto [at, added] = g_noteItems.try_emplace(guid);
  if (noteItemAlive(at->second)) return at->second.it;
  at->second.it = nullptr;
  const int count = GetProjectStateChangeCount(nullptr);
  if (!added && count == g_noteSearched) return nullptr;
  g_noteSearched = count;
  // One pass for all of them, those of notes nobody has asked for yet too.
  for (const NoteRow& n : g_notes.rows)
    if (!n.place.item.empty()) g_noteItems.try_emplace(n.place.item);
  for (int t = 0, tracks = CountTracks(nullptr); t < tracks; ++t) {
    MediaTrack* tr = GetTrack(nullptr, t);
    for (int i = 0, items = CountTrackMediaItems(tr); i < items; ++i) {
      MediaItem* it = GetTrackMediaItem(tr, i);
      const auto n = g_noteItems.find(itemGuidCached(it));
      if (n == g_noteItems.end()) continue;
      const void* raw = GetSetMediaItemInfo(it, "GUID", nullptr);
      if (raw) n->second = {it, *static_cast<const GUID*>(raw), t, i};
    }
  }
  return g_noteItems[guid].it;
}

// Like itemGuidCached.
static const std::string& takeGuid(MediaItem_Take* take) {
  static std::unordered_map<const void*, std::pair<GUID, std::string>> cache;
  static const std::string none;
  const GUID* g = static_cast<const GUID*>(GetSetMediaItemTakeInfo(take, "GUID", nullptr));
  if (!g) return none;
  if (cache.size() > 100000) cache.clear();
  auto& [raw, text] = cache[take];
  if (text.empty() || memcmp(&raw, g, sizeof(GUID)) != 0) {
    char buf[64] = "";
    guidToString(g, buf);
    raw = *g;
    text = buf;
  }
  return text;
}

static MediaItem_Take* itemTake(MediaItem* it, const std::string& guid) {
  if (!guid.empty())
    for (int i = 0, n = CountTakes(it); i < n; ++i)
      if (MediaItem_Take* take = GetMediaItemTake(it, i); take && takeGuid(take) == guid) return take;
  return nullptr;
}

// The length of a take's whole source, for MIDI in ticks. 0: unknown.
static double takeSourceLength(MediaItem_Take* take, bool midi) {
  PCM_source* src = GetMediaItemTake_Source(take);
  bool beats = false;
  const double length = src ? GetMediaSourceLength(src, &beats) : 0;
  if (!midi) return length;
  const double rate = GetMediaItemTakeInfo_Value(take, "D_PLAYRATE");
  const double perBeat = MIDI_GetPPQPosFromProjQN(take, 1) - MIDI_GetPPQPosFromProjQN(take, 0);
  return beats ? length * perBeat / (rate > 0 ? rate : 1) : 0;
}

// A place at the ruler: in beats where the project's items and markers are.
static double placeAtRuler(const note_tie::Place& p) {
  const int* timebase = projConfigInt("itemtimelock");
  return (std::max)(0.0, timebase && *timebase != 0 ? TimeMap2_QNToTime(nullptr, p.q) : p.t);
}

// Where a note was when its item was last there. Gluing takes the items away
// for a moment before the new one comes, and somebody else's edit and the note
// that goes with it arrive one after the other: the note waits where it is.
struct NoteSeen {
  std::string item;
  double t = 0, t0 = 0, t1 = 0;  // the spot and its item's ends, project seconds
  note_tie::Item live;           // that item, without its takes,
  note_tie::Take take;           // and the numbers of the note's take in it
  double src = 0, turned = 0;    // the note's place in the source; see seeInItem
  double from = 0;               // the start offset `turned` counts from
  note_slips::Note rows;         // its rows on screen
  double pressedPos = 0;         // the item when the mouse button went down
  MediaTrack* pressedOn = nullptr;
  int count = -1;  // the change count then
  std::chrono::steady_clock::time_point at;
};
static std::unordered_map<std::string, NoteSeen> g_noteSeen;  // by note id
static constexpr std::chrono::milliseconds kNoteWait{500};

// The ties have caught up with everything done to the items so far.
static bool tiesSettled(int count);

// Where in the song a place in this item is right now: its sound, at the
// nearest end while that is trimmed off. REAPER counts a looped source's start
// offset anew whenever the edge or the sound is dragged past an end of it,
// while the note is moved along only after the edit: until then the offset is
// followed from one look to the next.
static void seeInItem(MediaItem* it, const note_tie::Place& p, bool settled, NoteSeen& s) {
  note_tie::Item i;
  i.pos = GetMediaItemInfo_Value(it, "D_POSITION");
  i.len = GetMediaItemInfo_Value(it, "D_LENGTH");
  i.loop = GetMediaItemInfo_Value(it, "B_LOOPSRC") != 0.0;
  note_tie::Place at;  // so that placeTime() keeps it inside the item
  at.off = p.off;
  if (MediaItem_Take* take = itemTake(it, p.take)) {
    note_tie::Take k;
    k.midi = TakeIsMIDI(take);
    k.start = k.midi ? MIDI_GetPPQPosFromProjTime(take, i.pos) : GetMediaItemTakeInfo_Value(take, "D_STARTOFFS");
    k.rate = k.midi ? MIDI_GetPPQPosFromProjTime(take, i.pos + 1) - k.start
                    : GetMediaItemTakeInfo_Value(take, "D_PLAYRATE");
    if (settled || s.item != p.item || s.src != p.src) {
      s.turned = 0;
      s.from = k.start;
    } else if (i.loop && k.start != s.take.start) {
      k.length = takeSourceLength(take, k.midi);
      s.turned += note_tie::wrappedBy(s.live, s.take, i, k) * k.length;
    }
    const double src = p.src - s.turned;
    at.off = k.midi ? MIDI_GetProjTimeFromPPQPos(take, src) - i.pos : note_tie::intoAt(k, src);
    s.take = std::move(k);
  }
  s.item = p.item;
  s.src = p.src;
  s.t = note_tie::placeTime(i, at);
  s.t0 = i.pos;
  s.t1 = i.pos + (std::max)(0.0, i.len);
  s.live = std::move(i);
}

enum class NoteAt { Item, Waiting, Ruler };

static NoteAt noteNow(const std::string& id, const note_tie::Place& p, MediaItem** it, double* t) {
  *it = p.item.empty() ? nullptr : noteItem(p.item);
  const auto now = std::chrono::steady_clock::now();
  const int count = GetProjectStateChangeCount(nullptr);
  if (*it) {
    NoteSeen& s = g_noteSeen[id];
    seeInItem(*it, p, tiesSettled(count) && !cursor_overlay::mouseHeld(), s);
    s.count = count;
    s.at = now;
    *t = s.t;
    return NoteAt::Item;
  }
  if (const auto s = g_noteSeen.find(id); s != g_noteSeen.end()) {
    // Without a change of the project nothing was deleted: an edit is running.
    if (count == s->second.count && p.item == s->second.item) s->second.at = now;
    if (!p.item.empty() && now - s->second.at < kNoteWait) {
      *t = s->second.t;
      return NoteAt::Waiting;
    }
    g_noteSeen.erase(s);
  }
  *t = placeAtRuler(p);
  return NoteAt::Ruler;
}

static double noteTime(const NoteRow& n, bool* free) {
  MediaItem* it = nullptr;
  double t = 0;
  const NoteAt at = noteNow(n.id, n.place, &it, &t);
  if (free) *free = at == NoteAt::Ruler;
  return t;
}

// ---------- the rows of the arrange ----------

struct NoteTrack {
  double y = 0, h = 0;                                     // its items' rows
  double below = std::numeric_limits<double>::infinity();  // the row under them
  bool shown = false, pinned = false;
  bool last = false;  // the last one pinned, with nothing of its own below
};

// A row the panel shows. The tracks in a closed folder are slivers in which
// nothing can be read.
static bool noteTrackShown(MediaTrack* tr) {
  return GetMediaTrackInfo_Value(tr, "B_SHOWINTCP") != 0.0 &&
         GetMediaTrackInfo_Value(tr, "I_TCPH") > 5 * cursor_overlay::pixelScale();
}

// The height of an item lane: the item and the strip with its name.
static double noteLaneHeight(double itemHeight, double trackHeight) {
  const double s = cursor_overlay::pixelScale();
  return itemHeight + (trackHeight > 44 * s ? 17 : 2) * s;
}

static NoteTrack readNoteTrack(MediaTrack* tr) {
  NoteTrack r;
  r.shown = noteTrackShown(tr);
  r.pinned = GetMediaTrackInfo_Value(tr, "B_TCPPIN") != 0.0;
  if (!r.shown) return r;
  const double s = cursor_overlay::pixelScale();
  r.y = GetMediaTrackInfo_Value(tr, "I_TCPY");
  r.h = GetMediaTrackInfo_Value(tr, "I_TCPH");
  if (GetMediaTrackInfo_Value(tr, "I_WNDH") > r.h) {
    // Envelopes in lanes of their own. One drawn over the items starts inside
    // the track and takes no room.
    double first = std::numeric_limits<double>::infinity();
    for (int i = 0, n = CountTrackEnvelopes(tr); i < n; ++i) {
      TrackEnvelope* env = GetTrackEnvelope(tr, i);
      const double y = GetEnvelopeInfo_Value(env, "I_TCPY"), h = GetEnvelopeInfo_Value(env, "I_TCPH");
      if (h <= 0 || y < r.h || y >= first) continue;
      first = y;
      r.below = h;
    }
    if (std::isfinite(first)) return r;
  }
  for (int i = static_cast<int>(GetMediaTrackInfo_Value(tr, "IP_TRACKNUMBER"));; ++i) {
    MediaTrack* next = GetTrack(nullptr, i);
    if (!next) break;
    if (!noteTrackShown(next) || (GetMediaTrackInfo_Value(next, "B_TCPPIN") != 0.0) != r.pinned) continue;
    r.below = GetMediaTrackInfo_Value(next, "I_TCPH");
    const double lanes = GetMediaTrackInfo_Value(next, "I_FREEMODE") == 2.0 &&
                                 GetMediaTrackInfo_Value(next, "C_LANESCOLLAPSED") == 0.0
                             ? GetMediaTrackInfo_Value(next, "I_NUMFIXEDLANES")
                             : 1;
    if (lanes > 1) r.below = (r.below - (r.below > 44 * s ? 20 * s : 0)) / lanes;
    if (GetMediaTrackInfo_Value(next, "I_SPACER") != 0.0) r.below += 16 * s;
    return r;
  }
  r.last = r.pinned;
  return r;
}

// Where the pinned tracks end: they cover what is scrolled under them. Which
// ones are pinned is asked four times a second, their height every time.
static double notePinnedEnd() {
  static std::vector<int> pinned;
  static std::chrono::steady_clock::time_point asked;
  const auto now = std::chrono::steady_clock::now();
  if (now - asked > std::chrono::milliseconds(250)) {
    asked = now;
    pinned.clear();
    for (int i = 0, n = CountTracks(nullptr); i < n; ++i)
      if (GetMediaTrackInfo_Value(GetTrack(nullptr, i), "B_TCPPIN") != 0.0) pinned.push_back(i);
  }
  double h = 0;
  for (const int i : pinned)
    if (MediaTrack* tr = GetTrack(nullptr, i); tr && GetMediaTrackInfo_Value(tr, "B_TCPPIN") != 0.0)
      h += GetMediaTrackInfo_Value(tr, "I_WNDH");
  return h > 0 ? h + 10 * cursor_overlay::pixelScale() : 0;
}

// The rows of an item, given the track's.
static void noteItemRows(MediaItem* it, const NoteTrack& tr, double pinnedEnd, note_slips::Note* n) {
  n->hidden = !tr.shown || GetMediaItemInfo_Value(it, "B_FIXEDLANE_HIDDEN") != 0.0;
  if (n->hidden) return;
  // As REAPER last drew them, which it does only while the track is in view:
  // ones that can't be of this height, and before the first time, the whole track.
  double y = GetMediaItemInfo_Value(it, "I_LASTY"), h = GetMediaItemInfo_Value(it, "I_LASTH");
  if (h <= 0 || y + h > tr.h + 1) {
    y = 0;
    h = tr.h;
  }
  n->top = tr.y + y;
  n->bottom = n->top + h;
  n->clipTop = tr.pinned ? 0 : pinnedEnd;
  const bool lane = tr.h - y - h >= h;  // room for another one below it on its track
  n->below = lane ? noteLaneHeight(h, tr.h) : tr.below;
  n->oneLine = !lane && tr.last;
}

static void noteSpots(double t0, double spp, std::vector<note_slips::Note>* notes) {
  static std::unordered_map<MediaTrack*, NoteTrack> tracks;
  tracks.clear();
  const bool here = notesHere(), held = cursor_overlay::mouseHeld();
  const double pinnedEnd = notePinnedEnd();
  for (note_slips::Note& n : *notes) {
    note_tie::Place draft;
    const note_tie::Place* p = nullptr;
    if (const auto row = g_notes.index.find(n.id); row != g_notes.index.end()) p = &g_notes.rows[row->second].place;
    else if (noteDraftPlace(n.id, &draft)) p = &draft;
    n.hidden = true;
    if (!here || !p) continue;  // the tab was switched just now
    MediaItem* it = nullptr;
    double t = 0;
    const NoteAt at = noteNow(n.id, *p, &it, &t);
    n.x = (t - t0) / spp;
    if (at == NoteAt::Ruler) {
      n.hidden = false;
      n.free = true;
      continue;
    }
    NoteSeen& s = g_noteSeen[n.id];
    if (at == NoteAt::Item) {
      MediaTrack* tr = GetMediaItem_Track(it);
      const auto [row, added] = tracks.try_emplace(tr);
      if (added) row->second = readNoteTrack(tr);
      noteItemRows(it, row->second, pinnedEnd, &s.rows);
      if (!held) {
        s.pressedPos = s.t0;
        s.pressedOn = tr;
      }
      s.rows.dragged = held && (s.t0 != s.pressedPos || tr != s.pressedOn);
    }
    n.left = (s.t0 - t0) / spp;
    n.right = (s.t1 - t0) / spp;
    n.top = s.rows.top;
    n.bottom = s.rows.bottom;
    n.below = s.rows.below;
    n.clipTop = s.rows.clipTop;
    n.oneLine = s.rows.oneLine;
    n.hidden = s.rows.hidden;
    n.dragged = s.rows.dragged;
  }
}

static void readNoteButtons(double t0, double spp, double w, double h, std::vector<note_slips::Rect>* out) {
  // The strip above an item, and how much of it the buttons take: from the
  // item's start, or from the edge of the view when that is scrolled away. An
  // item without room for one has none.
  const double s = cursor_overlay::pixelScale(), strip = 15 * s, wide = 80 * s, least = 24 * s;
  const double pinnedEnd = notePinnedEnd();
  for (int i = 0, n = CountTracks(nullptr); i < n; ++i) {
    MediaTrack* tr = GetTrack(nullptr, i);
    const double y = GetMediaTrackInfo_Value(tr, "I_TCPY"), th = GetMediaTrackInfo_Value(tr, "I_TCPH");
    if (y >= h || y + th <= 0 || !noteTrackShown(tr)) continue;
    const double covered = GetMediaTrackInfo_Value(tr, "B_TCPPIN") != 0.0 ? 0 : pinnedEnd;
    for (int k = 0, items = CountTrackMediaItems(tr); k < items; ++k) {
      MediaItem* it = GetTrackMediaItem(tr, k);
      const double x = (GetMediaItemInfo_Value(it, "D_POSITION") - t0) / spp;
      if (x >= w) break;  // they are in order
      const double end = x + GetMediaItemInfo_Value(it, "D_LENGTH") / spp, from = std::max(x, 0.0);
      if (end - from < least || GetMediaItemInfo_Value(it, "B_FIXEDLANE_HIDDEN") != 0.0) continue;
      // On a low track, or when REAPER is set to draw them into the item, there
      // is no strip.
      const double top = GetMediaItemInfo_Value(it, "I_LASTY");
      if (top < strip - 2 * s || top + GetMediaItemInfo_Value(it, "I_LASTH") > th + 1) continue;
      if (y + top - strip >= h || y + top <= covered) continue;
      out->push_back({from, y + top - strip, std::min(wide, end - from), strip});
    }
  }
}

static void noteButtons(double t0, double spp, double w, double h, std::vector<note_slips::Rect>* out) {
  // The layer asks in every pass of its loop.
  static std::vector<note_slips::Rect> last;
  static std::array<double, 4> key;
  static unsigned long long rows = 0;
  static std::chrono::steady_clock::time_point read;
  const std::array<double, 4> now = {t0, spp, w, h};
  const unsigned long long stamp = cursorRowsStamp();
  const auto at = std::chrono::steady_clock::now();
  if (now != key || stamp != rows || at - read > std::chrono::milliseconds(100)) {
    key = now;
    rows = stamp;
    read = at;
    last.clear();
    if (notesHere()) readNoteButtons(t0, spp, w, h, &last);
  }
  *out = last;
}

// ---------- ties ----------

// The project's items as they were at the last step (see note_tie.h).
struct NoteTies {
  struct Seen {
    uint64_t print = 0;  // see tiePrint
    unsigned step = 0;
  };
  ReaProject* proj = nullptr;
  int count = -1;      // the change count `items` belong to
  uint64_t tempo = 0;  // and the tempo map, see readTempo
  note_tie::Items items;
  std::unordered_map<std::string, Seen> seen;  // by item GUID
  unsigned step = 0;
  std::set<std::string> lost;  // of `items`, gone while a file is still on its way: what lands may be the rest of the edit
};
static NoteTies g_ties;

static bool tiesSettled(int count) { return !g_ties.proj || g_ties.count == count; }

// The notes moved along with an edit, by note id, the newest move last. Undoing
// the edit brings a note back to exactly where it was: in a looped item the
// sound alone doesn't say which repetition that was.
struct NoteMoved {
  note_tie::Place was, to;
  note_tie::Item from;  // the item it was on, before the edit
  std::chrono::steady_clock::time_point at;
};
static std::unordered_map<std::string, std::vector<NoteMoved>> g_noteMoved;
static constexpr size_t kNoteMovedMax = 100;
// How long a session may take to refuse the edit.
static constexpr std::chrono::seconds kNoteRefusedIn{5};

// The tempo map as MIDI items need it: where their ticks change pace, in a
// gradual change so often that they go evenly enough in between.
struct NoteTempo {
  std::vector<double> bends;
  uint64_t print = 0;
};

static NoteTempo readTempo() {
  NoteTempo out;
  PrintHasher h;
  bool gradual = false;
  for (int i = 0, n = CountTempoTimeSigMarkers(nullptr); i < n; ++i) {
    double t = 0, beat = 0, bpm = 0;
    int measure = 0, num = 0, denom = 0;
    bool linear = false;
    if (!GetTempoTimeSigMarker(nullptr, i, &t, &measure, &beat, &bpm, &num, &denom, &linear)) continue;
    if (gradual) {
      const double from = out.bends.back(), step = (std::max)(0.25, (t - from) / 1000);
      for (int k = 1; from + k * step < t; ++k) out.bends.push_back(from + k * step);
    }
    out.bends.push_back(t);
    gradual = linear;
    for (const double v : {t, bpm, static_cast<double>(num), static_cast<double>(denom), linear ? 1.0 : 0.0}) h.num(v);
  }
  h.num(TimeMap2_timeToQN(nullptr, 1));  // the project's own tempo, without markers
  out.print = h.h;
  return out;
}

static note_tie::Take readTieTake(MediaItem_Take* take, double pos, double len, const NoteTempo& tempo) {
  note_tie::Take k;
  if (!take) return k;  // an empty take lane
  k.guid = takeGuid(take);
  k.midi = TakeIsMIDI(take);
  k.source = takeSourceFile(take);
  if (!k.source.empty())
    for (PCM_source* s = GetMediaItemTake_Source(take); s; s = GetMediaSourceParent(s)) {
      double from = 0, length = 0;
      bool back = false;
      if (!PCM_Source_GetSectionInfo(s, &from, &length, &back)) continue;
      char part[96];
      snprintf(part, sizeof(part), "|%.6f|%.6f|%d", from, length, back ? 1 : 0);
      k.part += part;
    }
  k.source += k.part;
  k.length = takeSourceLength(take, k.midi);
  if (!k.midi) {
    k.start = GetMediaItemTakeInfo_Value(take, "D_STARTOFFS");
    k.rate = GetMediaItemTakeInfo_Value(take, "D_PLAYRATE");
    return k;
  }
  k.start = MIDI_GetPPQPosFromProjTime(take, pos);
  double t = pos, tick = k.start;
  const std::vector<double>& bends = tempo.bends;
  for (auto at = std::upper_bound(bends.begin(), bends.end(), pos); at != bends.end() && *at < pos + len; ++at) {
    t = *at;
    tick = MIDI_GetPPQPosFromProjTime(take, t);
    k.bends.emplace_back(t - pos, tick);
  }
  const double end = (std::max)(pos + len, t + 0.001);
  k.rate = (MIDI_GetPPQPosFromProjTime(take, end) - tick) / (end - t);
  return k;
}

static note_tie::Item readTieItem(MediaItem* it, const std::string& track, const NoteTempo& tempo) {
  note_tie::Item i;
  i.track = track;
  i.pos = GetMediaItemInfo_Value(it, "D_POSITION");
  i.len = GetMediaItemInfo_Value(it, "D_LENGTH");
  i.loop = GetMediaItemInfo_Value(it, "B_LOOPSRC") != 0.0;
  i.active = static_cast<int>(GetMediaItemInfo_Value(it, "I_CURTAKE"));
  for (int k = 0, n = CountTakes(it); k < n; ++k)
    i.takes.push_back(readTieTake(GetMediaItemTake(it, k), i.pos, i.len, tempo));
  return i;
}

// What a tie depends on: while this stays the same, the item isn't read again.
static uint64_t tiePrint(MediaItem* it, MediaTrack* tr, const NoteTempo& tempo) {
  PrintHasher h;
  h.ptr(tr);
  for (const char* k : {"D_POSITION", "D_LENGTH", "B_LOOPSRC", "I_CURTAKE"}) h.num(GetMediaItemInfo_Value(it, k));
  for (int k = 0, n = CountTakes(it); k < n; ++k) {
    MediaItem_Take* take = GetMediaItemTake(it, k);
    h.ptr(take);
    if (!take) continue;
    h.num(GetMediaItemTakeInfo_Value(take, "D_STARTOFFS"));
    h.num(GetMediaItemTakeInfo_Value(take, "D_PLAYRATE"));
    PCM_source* src = GetMediaItemTake_Source(take);
    h.ptr(src);
    h.ptr(src ? GetMediaSourceParent(src) : nullptr);
    if (TakeIsMIDI(take)) h.u64(tempo.print);
  }
  return h.h;
}

// Brings the picture up to date for the items `want(guid, track)` names, and
// says how those that changed were before and are now.
template <class Want>
static void readTies(const NoteTempo& tempo, const Want& want, note_tie::Items* before, note_tie::Items* after) {
  g_ties.tempo = tempo.print;
  const unsigned step = ++g_ties.step;
  size_t here = 0;
  for (int t = 0, tracks = CountTracks(nullptr); t < tracks; ++t) {
    MediaTrack* tr = GetTrack(nullptr, t);
    const std::string track = trackGuid(tr);
    for (int i = 0, items = CountTrackMediaItems(tr); i < items; ++i) {
      MediaItem* it = GetTrackMediaItem(tr, i);
      const std::string guid = itemGuidCached(it);
      if (!want(guid, track)) continue;
      NoteTies::Seen& seen = g_ties.seen[guid];
      const uint64_t print = tiePrint(it, tr, tempo);
      const bool same = seen.step && seen.print == print;
      seen = {print, step};
      ++here;
      if (same) continue;
      note_tie::Item now = readTieItem(it, track, tempo);
      const auto [was, added] = g_ties.items.try_emplace(guid);
      if (!added) before->emplace(guid, std::move(was->second));
      was->second = now;
      after->emplace(guid, std::move(now));
    }
  }
  if (here == g_ties.items.size()) return;  // none is gone
  for (auto i = g_ties.items.begin(); i != g_ties.items.end();) {
    const auto seen = g_ties.seen.find(i->first);
    if ((seen != g_ties.seen.end() && seen->second.step == step) || !want(i->first, i->second.track)) {
      ++i;
      continue;
    }
    if (seen != g_ties.seen.end()) g_ties.seen.erase(seen);
    before->insert(g_ties.items.extract(i++));
  }
}

static bool notePlaceAt(double t, MediaItem* it, note_tie::Place* out) {
  if (!std::isfinite(t)) return false;
  note_tie::Place p;
  p.t = (std::max)(0.0, t);
  if (it) {
    MediaTrack* tr = GetMediaItem_Track(it);
    if (!tr) return false;
    p = note_tie::placeAt(itemGuid(it), readTieItem(it, trackGuid(tr), readTempo()), t);
    if (MediaItem_Take* take = itemTake(it, p.take); take && TakeIsMIDI(take))
      p.src = MIDI_GetPPQPosFromProjTime(take, p.t);
  }
  p.q = TimeMap2_timeToQN(nullptr, p.t);
  *out = p;
  return true;
}

// Whether this machine mends ties: it has notes on items, and its edits are
// real ones.
static bool tiesWanted() {
  if (!notesWritable()) return false;
  if (inSession() && (g_noFx || g_mediaLoading || !g_bootstrapSynced)) return false;
  return std::any_of(g_notes.rows.begin(), g_notes.rows.end(), [](const NoteRow& n) { return !n.place.item.empty(); });
}

// notesPull() follows once all of a step's moves are out: it reads the whole
// table again.
static void sendNoteMove(const std::string& id, note_tie::Place p) {
  p.q = TimeMap2_timeToQN(nullptr, p.t);
  sendNote({{"op", "move"}, {"id", id}, {"place", notePlaceJson(p)}});
}

static bool holdsPlace(const note_tie::Item* i, const note_tie::Place& p) {
  return i && (p.take.empty() || note_tie::findTake(*i, p.take)) && note_tie::holds(*i, note_tie::placeInto(*i, p));
}

static bool samePlace(const note_tie::Place& a, const note_tie::Place& b) {
  return a.item == b.item && a.take == b.take &&
         std::abs(a.take.empty() ? a.off - b.off : a.src - b.src) <= note_tie::kSame;
}

// The way back along the edits that moved a note, the last one first and only
// as far as nobody has moved it by hand since: to the first place that `back`
// says is there again. It gets the move and returns the item, as it is now.
template <class Back>
static std::optional<note_tie::Place> noteWayBack(const NoteRow& n, const Back& back) {
  const auto moved = g_noteMoved.find(n.id);
  if (moved == g_noteMoved.end()) return std::nullopt;
  std::vector<NoteMoved>& list = moved->second;
  const note_tie::Place* at = &n.place;
  for (size_t k = list.size(); k-- > 0 && samePlace(list[k].to, *at); at = &list[k].was)
    if (const note_tie::Item* i = back(list[k])) {
      note_tie::Place p = list[k].was;
      p.track = i->track;
      p.off = note_tie::placeInto(*i, p);
      p.t = note_tie::placeTime(*i, p);
      list.resize(k);
      return p;
    }
  return std::nullopt;
}

// How the start offset of a note's loop was counted anew in an edit of the
// user's own, as the screen followed it (see note_tie::retie).
static std::optional<double> turnsSeen(const NoteRow& n, const note_tie::Item& was, const note_tie::Item* is) {
  const auto seen = g_noteSeen.find(n.id);
  const note_tie::Take* a = note_tie::findTake(was, n.place.take);
  const note_tie::Take* b = is ? note_tie::findTake(*is, n.place.take) : nullptr;
  if (seen == g_noteSeen.end() || !a || !b || !is->loop || b->length < note_tie::kInside) return std::nullopt;
  const NoteSeen& s = seen->second;
  if (s.item != n.place.item || s.src != n.place.src || s.from != a->start || a->rate != b->rate) return std::nullopt;
  return std::round(s.turned / b->length) + note_tie::wrappedBy(s.live, s.take, *is, *b);
}

// Moves the notes along with one step of editing; `others`: somebody else's.
static void retieNotes(const note_tie::Items& before, const note_tie::Items& after, bool others) {
  std::optional<note_tie::Step> step;
  bool sent = false;
  const auto now = std::chrono::steady_clock::now();
  for (const NoteRow& n : g_notes.rows) {
    const note_tie::Item* was = note_tie::findItem(before, n.place.item);
    if (!was) continue;
    const note_tie::Item* is = note_tie::findItem(after, n.place.item);
    if (!is) g_noteSeen.erase(n.id);  // deleted, nothing to wait for
    // This step may have taken back the edit that brought the note here.
    const bool stays = holdsPlace(is, n.place);
    auto to = noteWayBack(n, [&](const NoteMoved& m) -> const note_tie::Item* {
      const note_tie::Item* i = note_tie::findItem(after, m.was.item);
      if (m.was.item == m.to.item) return i && note_tie::onlyMoved(m.from, *i) ? i : nullptr;
      if (stays || holdsPlace(note_tie::findItem(before, m.was.item), m.was)) return nullptr;
      return holdsPlace(i, m.was) ? i : nullptr;
    });
    if (!to) {
      if (!step) step.emplace(before, after);
      to = note_tie::retie(*step, n.place, others, others ? std::nullopt : turnsSeen(n, *was, is));
      if (!to) continue;
      if (after.count(to->item)) {
        std::vector<NoteMoved>& list = g_noteMoved[n.id];
        if (list.size() >= kNoteMovedMax) list.erase(list.begin());
        list.push_back({n.place, *to, *was, now});
      }
    }
    sendNoteMove(n.id, *to);
    sent = true;
  }
  if (sent) notesPull();
}

// Whether an item still has what an edit did to the start of one of its takes:
// then somebody took that edit and went on from there.
static bool keepsEdit(const note_tie::Item& before, const note_tie::Item* edited, const note_tie::Item& now,
                      const std::string& take) {
  const auto same = [](double a, double b) { return std::abs(a - b) <= note_tie::kSame; };
  const note_tie::Take* a = note_tie::findTake(before, take);
  const note_tie::Take* b = edited ? note_tie::findTake(*edited, take) : nullptr;
  const note_tie::Take* c = note_tie::findTake(now, take);
  if (!b || !c || b->source != c->source || !same(b->start, c->start)) return false;
  // A loop trimmed by whole rounds starts where it did: only its edge moved.
  return !a || a->source != b->source || !same(a->start, b->start) || !same(before.pos, now.pos);
}

// An edit of our own was refused and what it did to `written` is put back: the
// notes it moved go back too, on the item that is whole again, or in the one
// they never left.
static void untieRefused(const Written& written, const note_tie::Items& before, const note_tie::Items& after) {
  bool sent = false;
  const auto now = std::chrono::steady_clock::now();
  for (const NoteRow& n : g_notes.rows) {
    const auto to = noteWayBack(n, [&](const NoteMoved& m) -> const note_tie::Item* {
      const note_tie::Item* i = note_tie::findItem(after, m.was.item);
      if (!i || now - m.at > kNoteRefusedIn || !written.items.count(m.was.item)) return nullptr;
      if (m.was.item != m.to.item) return holdsPlace(i, m.was) ? i : nullptr;
      if (keepsEdit(m.from, note_tie::findItem(before, m.was.item), *i, m.to.take)) return nullptr;
      const note_tie::Items from = {{m.was.item, m.from}}, is = {{m.was.item, *i}};
      return note_tie::retie(from, is, m.was) ? nullptr : i;
    });
    if (!to) continue;
    sendNoteMove(n.id, *to);
    sent = true;
  }
  if (sent) notesPull();
}

// Items that went while files are still on their way stay in the picture until
// all have landed.
static void keepLostTies(const note_tie::Items& before) {
  g_ties.lost.clear();
  if (g_mode != Mode::Hosting || g_deferredItems.empty()) return;
  for (const NoteRow& n : g_notes.rows) {
    const auto it = before.find(n.place.item);
    if (it != before.end() && g_ties.items.emplace(*it).second) g_ties.lost.insert(it->first);
  }
}

// The user's own edits: what the project looked like at the last step against
// what it is now. Only after the change counter moved: REAPER moves it when an
// edit is finished, and halfway through one items can be missing.
static void stepTies() {
  if (!tiesWanted()) {
    g_ties = {};
    return;
  }
  const int count = GetProjectStateChangeCount(nullptr);
  const bool first = g_ties.proj != g_notes.proj;
  if (!first && g_ties.count == count) return;
  if (first) g_ties = {};
  g_ties.proj = g_notes.proj;
  g_ties.count = count;
  note_tie::Items before, after;
  readTies(readTempo(), [](const std::string&, const std::string&) { return true; }, &before, &after);
  if (first) return;
  retieNotes(before, after, /*others=*/false);
  keepLostTies(before);
}

// Somebody else's edit was written into the project (or an own one put back).
// Who made it moves the notes along. The host does it too, for guests whose
// ReaMesh doesn't know notes yet, unless a note has come along already.
static void absorbTies(const Written& written) {
  // Such a write needn't move the change counter: look for missing items again,
  // and wait no longer than usual for those that are gone.
  g_noteSearched = -1;
  for (auto& [id, seen] : g_noteSeen) seen.count = -1;
  notesPull();  // the notes that came with the edit
  if (g_ties.proj != g_notes.proj || !tiesWanted()) {
    g_ties = {};
    return;
  }
  g_ties.count = GetProjectStateChangeCount(nullptr);
  // Another tempo moves items nobody wrote, and the ticks in all MIDI items.
  const NoteTempo tempo = readTempo();
  const bool all = tempo.print != g_ties.tempo;
  if (!all && written.items.empty() && written.chunkTracks.empty()) return;
  note_tie::Items before, after;
  readTies(
      tempo,
      [&](const std::string& guid, const std::string& track) {
        if (written.unsent.count(guid)) return false;  // stepTies, when the user lets go
        return all || written.items.count(guid) || written.chunkTracks.count(track) || g_ties.lost.count(guid);
      },
      &before, &after);
  untieRefused(written, before, after);
  if (g_mode != Mode::Hosting) return;
  retieNotes(before, after, /*others=*/true);
  keepLostTies(before);
}

// ---------- the timer ----------

// The app's list: where each note is, in this REAPER's ruler format.
static void sendNotePlaces() {
  static std::chrono::steady_clock::time_point last;
  static std::string sent;
  const auto now = std::chrono::steady_clock::now();
  if (now - last < std::chrono::milliseconds(250)) return;
  last = now;
  json places = json::object();
  for (const NoteRow& n : g_notes.rows) {
    bool free = false;
    const double t = noteTime(n, &free);
    char buf[64] = "";
    format_timestr_pos(t, buf, sizeof(buf), -1);
    std::string label = buf;
    if (const size_t slash = label.find(" / "); slash != std::string::npos) label.resize(slash);
    places[n.id] = {{"pos", t}, {"label", label}, {"free", free}};
  }
  std::string text = dumpJson(places);
  if (text == sent) return;
  reamesh_notes_places(notesHandle(), text.c_str());
  sent = std::move(text);
}

static void notesTick() {
  if (GetCurrentProjectInLoadSave()) return;  // REAPER is in the middle of it
  NoteStore& s = noteStore(EnumProjects(-1, nullptr, 0));
  for (auto& [proj, store] : g_noteStores) {
    const auto written = std::exchange(store.saving, std::nullopt);
    if (inSession()) store.filed.reset();
    // An automatic save and one of a copy leave a project as unsaved as it was.
    else if (written && !IsProjectDirty(proj)) store.filed = written;
  }
  notesPull();
  if (s.key != g_notes.key) {
    g_noteItems.clear();
    g_noteSeen.clear();
    g_noteMoved.clear();
    g_ties = {};
    giveNotes(s, notesHandle());
  }
  // In a session the capture calls stepTies() once it knows what is an edit.
  if (!inSession()) {
    if (!cursor_overlay::mouseHeld()) stepTies();
  } else if (g_ties.proj != g_notes.proj || !tiesWanted()) {
    stepTies();
  }
  sendNotePlaces();
}
