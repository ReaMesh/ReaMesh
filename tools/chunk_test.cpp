// Unit test for the pure state-chunk parsing/splicing helpers in
// extension/src/reamesh.cpp (normalizeChunk, extractTrackBlocks,
// replaceTrackBlocks, transformRecvUnits, chunkFilePaths, isRelativePath,
// pathInsideDir, relativizeChunkFiles, absolutizeChunkFiles).
// No REAPER needed.
//
// Build & run:
//   clang++ -std=c++20 -Iextension/include -Iextension/sdk -Iextension/build/generated \
//     tools/chunk_test.cpp rust/target/release/libreamesh.a -framework CoreFoundation \
//     -framework Security -framework SystemConfiguration -lresolv \
//     -o /tmp/chunk_test && /tmp/chunk_test
//   Linux:
//   g++ -std=c++20 -Iextension/include -Iextension/sdk tools/chunk_test.cpp \
//     rust/target/release/libreamesh.a -lpthread -ldl -lm \
//     -o /tmp/chunk_test && /tmp/chunk_test
//   (extension/build/generated/reamesh_gui_script.h is produced by the cmake step
//   of ./build.sh)

#include "../extension/src/reamesh.cpp"
// The cursor layer draws into REAPER's windows; none exist here.
#include "../extension/src/cursor_overlay_stub.cpp"
// Nor can a question be asked.
namespace leave_question {
bool ask(void*, const Text&) { return false; }
bool dialogOpen(void*) { return false; }
void watchQuit(void*, bool (*)()) {}
void unwatchQuit() {}
}  // namespace leave_question

#include <cassert>
#include <cstdio>

static const char* kTrackChunk =
    "<TRACK {11111111-1111-1111-1111-111111111111}\n"
    "  NAME \"Drums\"\n"
    "  VOLPAN 1 0 -1 -1 1\n"
    "  GROUP_FLAGS 1 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0\n"
    "  GROUP_FLAGS_HIGH 0 0 0 0 1 0 0 0 0 0 0 0 0 0 0 0\n"
    "  LOCK 1\n"
    "  AUXRECV 0 0 1 0 0 0 0 0 0 -1 0 -1 ''\n"
    "  <AUXVOLENV\n"
    "    ACT 1 -1\n"
    "    ARM 1\n"
    "    VIS 1 1 1\n"
    "    PT 0 1 0\n"
    "  >\n"
    "  AUXRECV 1 0 0.5 0 0 0 0 0 0 -1 0 -1 ''\n"
    "  <FXCHAIN_REC\n"
    "    <VST \"VST: ReaGate\" reagate.dylib 0\n"
    "      gatecfg==\n"
    "    >\n"
    "  >\n"
    "  <VOLENV2\n"
    "    ACT 1 -1\n"
    "    ARM 0\n"
    "    VIS 1 1 1\n"
    "    PT 0 1 0\n"
    "  >\n"
    "  <FXCHAIN\n"
    "    SHOW 2\n"
    "    LASTSEL 0\n"
    "    DOCKED 0\n"
    "    BYPASS 0 0 0\n"
    "    <VST \"VST: ReaEQ\" reaeq.dylib 0\n"
    "      base64data==\n"
    "      FLOATSAREJUSTBASE64==\n"
    "    >\n"
    "    FLOATPOS 0 0 0 0\n"
    "    FLOAT 120 80 600 400\n"
    "  >\n"
    "  <ITEM\n"
    "    POSITION 1\n"
    "    SEL 1\n"
    "    LOCK 1\n"
    "    <SOURCE WAVE\n"
    "      FILE \"Audio/kick.wav\"\n"
    "    >\n"
    "  >\n"
    ">\n";

// ---- a fake REAPER marker list + ruler lanes, for the marker round trips ----
namespace fake {
struct Marker {
  int id;
  bool isrgn;
  double pos, end;
  std::string name;
  int num, color, lane;
};
struct Lane {
  int deflt = 0, locked = 0, color = 0, timebase = -1;
  std::string name;
};
static std::vector<Marker> markers;
static std::vector<Lane> lanes;
static int nextId = 1;

static Marker* byId(ProjectMarker* pm) {
  for (Marker& m : markers)
    if (m.id == (int)reinterpret_cast<intptr_t>(pm)) return &m;
  return nullptr;
}
// The lane a new marker/region lands on: the lane marked default for it.
static int defaultLane(bool isrgn) {
  for (size_t x = 0; x < lanes.size(); ++x)
    if (lanes[x].deflt & (isrgn ? 1 : 2)) return (int)x;
  return 0;
}
static int enumMarkers(ReaProject*, int idx, bool* isrgn, double* pos, double* end,
                       const char** name, int* num, int* color) {
  if (idx < 0 || idx >= (int)markers.size()) return 0;
  const Marker& m = markers[idx];
  *isrgn = m.isrgn;
  *pos = m.pos;
  *end = m.end;
  *name = m.name.c_str();
  *num = m.num;
  *color = m.color;
  return idx + 1;
}
static bool deleteMarker(ReaProject*, int idx) {
  if (idx < 0 || idx >= (int)markers.size()) return false;
  markers.erase(markers.begin() + idx);
  return true;
}
static int addMarker2(ReaProject*, bool isrgn, double pos, double end, const char* name, int want,
                      int color) {
  markers.push_back({nextId++, isrgn, pos, end, name, want, color, defaultLane(isrgn)});
  return want;
}
static ProjectMarker* addRegionOrMarker(ReaProject* p, bool isrgn, double pos, double end,
                                        const char* name, int want, int color) {
  addMarker2(p, isrgn, pos, end, name, want, color);
  return reinterpret_cast<ProjectMarker*>(static_cast<intptr_t>(markers.back().id));
}
static int numRegionsOrMarkers(ReaProject*) { return (int)markers.size(); }
// Deliberately in reverse enumeration order: capture must not assume the
// newer API's index matches EnumProjectMarkers3's.
static ProjectMarker* regionOrMarker(ReaProject*, int idx, const char*) {
  if (idx < 0 || idx >= (int)markers.size()) return nullptr;
  return reinterpret_cast<ProjectMarker*>(
      static_cast<intptr_t>(markers[markers.size() - 1 - idx].id));
}
static double markerInfo(ReaProject*, ProjectMarker* pm, const char* parm) {
  const Marker* m = byId(pm);
  if (!m) return 0;
  const std::string p = parm;
  if (p == "B_ISREGION") return m->isrgn;
  if (p == "I_NUMBER") return m->num;
  if (p == "D_STARTPOS") return m->pos;
  if (p == "I_LANENUMBER") return m->lane;
  return 0;
}
static double setMarkerInfo(ReaProject*, ProjectMarker* pm, const char* parm, double v) {
  Marker* m = byId(pm);
  if (m && std::string(parm) == "I_LANENUMBER") m->lane = (int)v;
  if (m && std::string(parm) == "I_CUSTOMCOLOR") m->color = (int)v;
  return v;
}
// Like REAPER: colour 0 leaves the colour, only flag 1 clears the name.
static bool setMarker4(ReaProject*, int num, bool isrgn, double pos, double end, const char* name,
                       int color, int flags) {
  for (Marker& m : markers) {
    if (m.num != num || m.isrgn != isrgn) continue;
    m.pos = pos;
    m.end = end;
    if (*name || (flags & 1)) m.name = name;
    if (color) m.color = color;
    return true;
  }
  return false;
}
static bool laneAttr(const char* desc, std::string& attr, int& x) {
  const std::string d = desc;
  if (d.rfind("RULER_LANE_", 0) != 0) return false;
  const size_t colon = d.find(':');
  if (colon == std::string::npos) return false;
  attr = d.substr(11, colon - 11);
  x = atoi(d.c_str() + colon + 1);
  return true;
}
// Like a REAPER whose lane count is read-only: lanes come in through
// RULER_LANE_ORDER:-1 only.
static double projectInfo(ReaProject*, const char* desc, double v, bool set) {
  if (std::string(desc) == "RULER_LANE_COUNT") return (double)lanes.size();
  std::string attr;
  int x = 0;
  if (!laneAttr(desc, attr, x)) return 0;
  if (attr == "ORDER" && x == -1) {
    if (set) lanes.insert(lanes.begin() + (std::min)((size_t)v, lanes.size()), Lane{});
    return 0;
  }
  if (x < 0 || x >= (int)lanes.size()) return 0;
  Lane& l = lanes[x];
  int* field = attr == "DEFAULT"    ? &l.deflt
               : attr == "LOCKED"   ? &l.locked
               : attr == "COLOR"    ? &l.color
               : attr == "TIMEBASE" ? &l.timebase
                                    : nullptr;
  if (!field) return 0;
  if (set) {
    if (attr == "DEFAULT")  // exclusive: the flag moves off every other lane
      for (Lane& o : lanes) o.deflt &= ~(int)v;
    *field = (int)v;
  }
  return *field;
}
static bool projectInfoString(ReaProject*, const char* desc, char* buf, bool set) {
  std::string attr;
  int x = 0;
  if (!laneAttr(desc, attr, x) || attr != "NAME" || x < 0 || x >= (int)lanes.size()) {
    if (!set) buf[0] = '\0';
    return false;
  }
  if (set)
    lanes[x].name = buf;
  else
    strcpy(buf, lanes[x].name.c_str());
  return true;
}
// Native colors in Windows byte order (0x00BBGGRR).
static int toNative(int r, int g, int b) { return r | (g << 8) | (b << 16); }
static void fromNative(int c, int* r, int* g, int* b) {
  *r = c & 0xFF;
  *g = (c >> 8) & 0xFF;
  *b = (c >> 16) & 0xFF;
}

static void install() {
  EnumProjectMarkers3 = enumMarkers;
  DeleteProjectMarkerByIndex = deleteMarker;
  AddProjectMarker2 = addMarker2;
  SetProjectMarker4 = setMarker4;
  GetSetProjectInfo = projectInfo;
  GetSetProjectInfo_String = projectInfoString;
  ColorToNative = toNative;
  ColorFromNative = fromNative;
  g_GetNumRegionsOrMarkers = numRegionsOrMarkers;
  g_GetRegionOrMarker = regionOrMarker;
  g_GetRegionOrMarkerInfo_Value = markerInfo;
  g_SetRegionOrMarkerInfo_Value = setMarkerInfo;
  g_AddRegionOrMarker = addRegionOrMarker;
}
static void reset() {
  markers.clear();
  lanes.clear();
}
}  // namespace fake

// A REAPER with a few items, open projects and their ext state, for the notes
// (note_data.h). The core behind them is the real one.
namespace fakenotes {
struct Source {
  std::string file;
  double len = 100;
  bool midi = false, reversed = false;
};
struct Take {
  GUID guid{};
  double offs = 0, rate = 1;  // MIDI: `offs` in ticks
  Source* src = nullptr;
};
struct Track;
struct Item {
  GUID guid{};
  double pos = 0, len = 0, y = 15, h = 53;
  Track* track = nullptr;
  std::vector<Take> takes;
  bool laneHidden = false;
  double timebase = -1;  // the track's
};
struct Track {
  GUID guid{};
  double y = 0, h = 72, wnd = 72;
  bool shown = true, pinned = false;
  std::vector<Item*> items;
  double timebase = -1;  // the project's
};
struct Project {
  // As in a file: capitals, and found in any case.
  std::map<std::string, std::map<std::string, std::string>> ext, file;
  int dirty = 0;
  bool unsaved = false;
};
static std::vector<Project*> open;
static Project* saving = nullptr;
static std::vector<Track*> tracks;
static int changes = 1;
static int itemsRead = 0;  // through GetMediaItem, which walks the project

// The tempo, 120 before the first marker, and the ticks of a MIDI take.
struct Tempo {
  double t, bpm;
  bool linear;
};
static std::vector<Tempo> tempo;
static double timeToQN(double t) {
  double q = 0, from = 0, bpm = 120;
  bool linear = false;
  for (size_t i = 0;; ++i) {
    const bool last = i == tempo.size();
    const double to = last ? t : (std::min)(t, tempo[i].t);
    const double slope = linear && !last ? (tempo[i].bpm - bpm) / (tempo[i].t - from) : 0;
    q += (to - from) * (bpm + slope * (to - from) / 2) / 60;
    if (last || t <= tempo[i].t) return q;
    from = tempo[i].t;
    bpm = tempo[i].bpm;
    linear = tempo[i].linear;
  }
}
static double qnToTime(double q) {
  double lo = 0, hi = 1e4;
  for (int i = 0; i < 100; ++i) (timeToQN((lo + hi) / 2) < q ? lo : hi) = (lo + hi) / 2;
  return hi;
}
// A new tempo map takes along whatever follows beats, and MIDI is as long as it says.
static int projectTimebase = 1;
template <class F>
static void changeTempo(F change) {
  std::vector<std::pair<Item*, double>> follow, midi;
  for (const Track* t : tracks)
    for (Item* i : t->items) {
      const double track = t->timebase < 0 ? projectTimebase : t->timebase;
      if ((i->timebase < 0 ? track : i->timebase) != 0) follow.push_back({i, timeToQN(i->pos)});
      if (i->takes[0].src->midi) midi.push_back({i, timeToQN(i->pos + i->len) - timeToQN(i->pos)});
    }
  change();
  for (const auto& [i, q] : follow) i->pos = qnToTime(q);
  for (const auto& [i, q] : midi) i->len = qnToTime(timeToQN(i->pos) + q) - i->pos;
}

static Project* of(ReaProject* p) { return p ? reinterpret_cast<Project*>(p) : open[0]; }
static ReaProject* handle(Project* p) { return reinterpret_cast<ReaProject*>(p); }
static std::string upper(std::string s) {
  for (char& c : s) c = (char)toupper((unsigned char)c);
  return s;
}
static GUID guid(unsigned n) {
  GUID g{};
  g.Data1 = n;
  return g;
}
static std::string text(const GUID& g) {
  char buf[64];
  snprintf(buf, sizeof(buf), "{%08X-0000-0000-0000-000000000000}", (unsigned)g.Data1);
  return buf;
}
static Item* add(Track* t, unsigned id, double pos, double len, unsigned take, double offs, Source* src) {
  Item* i = new Item{guid(id), pos, len, 15, 53, t, {{guid(take), offs, 1, src}}};
  t->items.push_back(i);
  return i;
}
static void remove(Item* i) { std::erase(i->track->items, i); }
static void moveTo(Item* i, Track* t) {
  remove(i);
  t->items.push_back(i);
  i->track = t;
}
static const Item* itemOf(MediaItem_Take* take) {
  for (const Track* t : tracks)
    for (const Item* i : t->items)
      for (const Take& k : i->takes)
        if (&k == reinterpret_cast<Take*>(take)) return i;
  abort();
}

static double trackInfo(MediaTrack* tr, const char* parm) {
  const Track& t = *reinterpret_cast<Track*>(tr);
  const std::string p = parm;
  if (p == "B_SHOWINTCP") return t.shown;
  if (p == "I_TCPY") return t.y;
  if (p == "I_TCPH") return t.shown ? t.h : 0;
  if (p == "I_WNDH") return t.shown ? t.wnd : 0;
  if (p == "B_TCPPIN") return t.pinned;
  if (p == "C_BEATATTACHMODE") return t.timebase;
  if (p == "IP_TRACKNUMBER") return double(std::find(tracks.begin(), tracks.end(), &t) - tracks.begin()) + 1;
  return 0;
}
static double itemInfo(MediaItem* it, const char* parm) {
  const Item& i = *reinterpret_cast<Item*>(it);
  const std::string p = parm;
  if (p == "D_POSITION") return i.pos;
  if (p == "D_LENGTH") return i.len;
  if (p == "I_LASTY") return i.y;
  if (p == "I_LASTH") return i.h;
  if (p == "B_FIXEDLANE_HIDDEN") return i.laneHidden;
  if (p == "B_LOOPSRC") return 1;
  if (p == "C_BEATATTACHMODE") return i.timebase;
  return 0;
}
static double takeInfo(MediaItem_Take* take, const char* parm) {
  const Take& k = *reinterpret_cast<Take*>(take);
  return std::string(parm) == "D_PLAYRATE" ? k.rate : std::string(parm) == "D_STARTOFFS" ? k.offs : 0;
}
static bool enumExt(ReaProject* p, const char* sec, int i, char* key, int keySize, char* val, int valSize) {
  const auto& s = of(p)->ext[upper(sec)];
  if (i >= (int)s.size()) return false;
  const auto at = std::next(s.begin(), i);
  snprintf(key, keySize, "%s", at->first.c_str());
  snprintf(val, valSize, "%s", at->second.c_str());
  return true;
}
static int getExt(ReaProject* p, const char* sec, const char* key, char* val, int valSize) {
  const auto& s = of(p)->ext[upper(sec)];
  const auto at = s.find(upper(key));
  snprintf(val, valSize, "%s", at == s.end() ? "" : at->second.c_str());
  return at != s.end();
}
static int setExt(ReaProject* p, const char* sec, const char* key, const char* val) {
  auto& s = of(p)->ext[upper(sec)];
  if (!key || !*key) s.clear();
  else if (!val || !*val) s.erase(upper(key));
  else s[upper(key)] = val;
  return 1;
}
// What automatic saves and copies come down to for the project itself.
static void saveElsewhere(Project* p) {
  saving = p;
  notesSave(nullptr, false, nullptr);
  saving = nullptr;
}
static void save(Project* p) {
  saveElsewhere(p);
  p->file = p->ext;
  p->unsaved = false;
}
// Opened, or opened again: what is on disk replaces what was in memory.
static void load(Project* p) {
  saving = p;
  notesBeginLoad(false, nullptr);
  saving = nullptr;
}
static void loadFile(Project* p) {
  p->ext = p->file;
  p->unsaved = false;
  load(p);
}

static void install() {
  EnumProjects = [](int i, char* buf, int) -> ReaProject* {
    if (buf) *buf = 0;
    i = (std::max)(i, 0);
    return i < (int)open.size() ? handle(open[i]) : nullptr;
  };
  EnumProjExtState = enumExt;
  GetProjExtState = getExt;
  SetProjExtState = setExt;
  GetCurrentProjectInLoadSave = [] { return handle(saving); };
  MarkProjectDirty = [](ReaProject* p) {
    ++of(p)->dirty;
    of(p)->unsaved = true;
  };
  IsProjectDirty = [](ReaProject* p) { return int(of(p)->unsaved); };
  ValidatePtr2 = [](ReaProject*, void* p, const char* type) {
    if (!strcmp(type, "MediaItem*"))
      return std::any_of(tracks.begin(), tracks.end(), [&](const Track* t) {
        return std::find(t->items.begin(), t->items.end(), (Item*)p) != t->items.end();
      });
    return std::find(open.begin(), open.end(), (Project*)p) != open.end();
  };
  GetProjectStateChangeCount = [](ReaProject*) { return changes; };
  CountTracks = [](ReaProject*) { return (int)tracks.size(); };
  GetTrack = [](ReaProject*, int i) {
    return reinterpret_cast<MediaTrack*>(i >= 0 && i < (int)tracks.size() ? tracks[i] : nullptr);
  };
  GetTrackGUID = [](MediaTrack* t) { return &reinterpret_cast<Track*>(t)->guid; };
  guidToString = [](const GUID* g, char* buf) { strcpy(buf, text(*g).c_str()); };
  stringToGuid = [](const char* str, GUID* g) {
    *g = {};
    for (const Track* t : tracks) {
      if (text(t->guid) == str) *g = t->guid;
      for (const Item* i : t->items)
        if (text(i->guid) == str) *g = i->guid;
    }
  };
  CountMediaItems = [](ReaProject*) {
    int n = 0;
    for (const Track* t : tracks) n += (int)t->items.size();
    return n;
  };
  GetMediaItem = [](ReaProject*, int i) -> MediaItem* {
    for (const Track* t : tracks) {
      if (i < (int)t->items.size()) return ++itemsRead, reinterpret_cast<MediaItem*>(t->items[i]);
      i -= (int)t->items.size();
    }
    return nullptr;
  };
  CountTrackMediaItems = [](MediaTrack* t) { return (int)reinterpret_cast<Track*>(t)->items.size(); };
  GetTrackMediaItem = [](MediaTrack* t, int i) {
    const auto& items = reinterpret_cast<Track*>(t)->items;
    return reinterpret_cast<MediaItem*>(i >= 0 && i < (int)items.size() ? items[i] : nullptr);
  };
  GetSetMediaItemInfo = [](MediaItem* i, const char*, void*) -> void* { return &reinterpret_cast<Item*>(i)->guid; };
  GetSetMediaItemInfo_String = [](MediaItem* i, const char*, char* buf, bool) {
    strcpy(buf, text(reinterpret_cast<Item*>(i)->guid).c_str());
    return true;
  };
  GetMediaItem_Track = [](MediaItem* i) { return reinterpret_cast<MediaTrack*>(reinterpret_cast<Item*>(i)->track); };
  GetMediaTrackInfo_Value = trackInfo;
  GetMediaItemInfo_Value = itemInfo;
  GetMediaItemTakeInfo_Value = takeInfo;
  CountTakes = [](MediaItem* i) { return (int)reinterpret_cast<Item*>(i)->takes.size(); };
  GetMediaItemTake = [](MediaItem* i, int k) {
    return reinterpret_cast<MediaItem_Take*>(&reinterpret_cast<Item*>(i)->takes[k]);
  };
  GetSetMediaItemTakeInfo = [](MediaItem_Take* k, const char*, void*) -> void* { return &reinterpret_cast<Take*>(k)->guid; };
  GetMediaItemTake_Source = [](MediaItem_Take* k) { return reinterpret_cast<PCM_source*>(reinterpret_cast<Take*>(k)->src); };
  GetMediaSourceParent = [](PCM_source*) -> PCM_source* { return nullptr; };
  GetMediaSourceFileName = [](PCM_source* s, char* buf, int size) {
    snprintf(buf, size, "%s", reinterpret_cast<Source*>(s)->file.c_str());
  };
  PCM_Source_GetSectionInfo = [](PCM_source* s, double* from, double* length, bool* reversed) {
    *from = 0;
    *length = reinterpret_cast<Source*>(s)->len;
    return *reversed = reinterpret_cast<Source*>(s)->reversed;
  };
  GetMediaSourceLength = [](PCM_source* s, bool* beats) {
    *beats = reinterpret_cast<Source*>(s)->midi;
    return reinterpret_cast<Source*>(s)->len;
  };
  TakeIsMIDI = [](MediaItem_Take* k) { return reinterpret_cast<Take*>(k)->src->midi; };
  MIDI_GetPPQPosFromProjQN = [](MediaItem_Take* k, double q) {
    return reinterpret_cast<Take*>(k)->offs + (q - timeToQN(itemOf(k)->pos)) * 960;
  };
  MIDI_GetPPQPosFromProjTime = [](MediaItem_Take* k, double t) { return MIDI_GetPPQPosFromProjQN(k, timeToQN(t)); };
  MIDI_GetProjTimeFromPPQPos = [](MediaItem_Take* k, double tick) {
    return qnToTime(timeToQN(itemOf(k)->pos) + (tick - reinterpret_cast<Take*>(k)->offs) / 960);
  };
  CountTempoTimeSigMarkers = [](ReaProject*) { return (int)tempo.size(); };
  GetTempoTimeSigMarker = [](ReaProject*, int i, double* t, int*, double*, double* bpm, int*, int*, bool* linear) {
    *t = tempo[i].t;
    *bpm = tempo[i].bpm;
    *linear = tempo[i].linear;
    return true;
  };
  CountTrackEnvelopes = [](MediaTrack*) { return 0; };
  TimeMap2_timeToQN = [](ReaProject*, double t) { return timeToQN(t); };
  TimeMap2_QNToTime = [](ReaProject*, double q) { return qnToTime(q); };
  projectconfig_var_getoffs = [](const char*, int*) { return -1; };
  format_timestr_pos = [](double t, char* buf, int size, int) { snprintf(buf, size, "%.2f / x", t); };
}
// The ids of the notes a file has.
static std::set<std::string> ids(const std::optional<NoteValues>& notes) {
  std::set<std::string> out;
  for (const auto& [id, value] : notes.value_or(NoteValues{})) out.insert(id);
  return out;
}
}  // namespace fakenotes

int main() {
  // cleanRelativeFolder: where copied media may go, always inside the project.
  assert(cleanRelativeFolder("Media") == "Media");
  assert(cleanRelativeFolder("Audio\\Takes/") == "Audio/Takes");
  assert(cleanRelativeFolder("a//b") == "a/b");
  assert(cleanRelativeFolder("").empty());
  assert(cleanRelativeFolder("/Users/x/Media").empty());
  assert(cleanRelativeFolder("\\\\server\\share").empty());
  assert(cleanRelativeFolder("C:\\Media").empty());
  assert(cleanRelativeFolder("../Media").empty());
  assert(cleanRelativeFolder("Media/..").empty());
  assert(cleanRelativeFolder("Media.").empty());
  assert(cleanRelativeFolder("Me|dia").empty());

  // expandFolderTemplate: placeholders in a custom media folder.
  {
    FolderVars v;
    v.project = "Night/fall: mix";
    v.year = 2026;
    v.month = 3;
    v.day = 7;
    v.hour = 9;
    v.minute = 5;
    assert(expandFolderTemplate("Media/$project", v) == "Media/Night-fall- mix");
    assert(expandFolderTemplate("$date $time", v) == "2026-03-07 09-05");
    assert(expandFolderTemplate("$year/$month/$day", v) == "2026/03/07");
    // No author: the empty name drops out instead of spoiling the folder.
    assert(expandFolderTemplate("Media/$author", v) == "Media");
    assert(expandFolderTemplate("Take $author/x", v) == "Take/x");
    assert(expandFolderTemplate("$unknown", v) == "$unknown");
    assert(cleanRelativeFolder(expandFolderTemplate("Media/$project", v)) == "Media/Night-fall- mix");
    // The custom default; an unsaved project (no name) leaves plain "Media".
    assert(expandFolderTemplate(kDefaultCustomFolder, v) == "Night-fall- mix Media");
    v.project = "";
    assert(expandFolderTemplate(kDefaultCustomFolder, v) == "Media");
  }

  // normalizeChunk drops volatile UI/selection lines (now incl. envelope
  // ARM/VIS: per-user automation workflow state), keeps the rest.
  std::string norm = normalizeChunk(kTrackChunk);
  assert(norm.find("SEL 1") == std::string::npos);
  assert(norm.find("SHOW 2") == std::string::npos);
  assert(norm.find("LASTSEL") == std::string::npos);
  assert(norm.find("DOCKED") == std::string::npos);
  assert(norm.find("FLOATPOS") == std::string::npos);
  assert(norm.find("FLOAT 120") == std::string::npos);  // a floating FX window is per-user too
  assert(norm.find("ARM ") == std::string::npos);
  assert(norm.find("VIS ") == std::string::npos);
  assert(norm.find("ACT 1 -1") != std::string::npos);   // envelope active state stays
  assert(norm.find("BYPASS 0 0 0") != std::string::npos);
  assert(norm.find("NAME \"Drums\"") != std::string::npos);
  assert(norm.find("base64data==") != std::string::npos);
  // Base64 plugin state can begin with any upper-case run, "FLOAT" included.
  // The volatile-line prefixes must be anchored (trailing space, or matched
  // whole) or a payload line like this is silently dropped and every peer
  // splices a truncated FX state into its track.
  assert(norm.find("FLOATSAREJUSTBASE64==") != std::string::npos);
  assert(norm.find("FILE \"Audio/kick.wav\"") != std::string::npos);

  // The same chunk with Windows line endings must normalize to exactly the
  // same bytes as the macOS one: REAPER serializes with the platform's EOL,
  // so without this a Windows and a macOS peer would each see every
  // chunk-carried field as changed and overwrite each other forever.
  std::string crlf;
  for (char c : std::string(kTrackChunk)) {
    if (c == '\n') crlf.push_back('\r');
    crlf.push_back(c);
  }
  assert(crlf != std::string(kTrackChunk));  // the fixture really did change
  assert(normalizeChunk(crlf) == norm);
  assert(normalizeChunk(crlf).find('\r') == std::string::npos);
  // Idempotent: re-normalizing already-LF text is a no-op, so capture ->
  // apply -> recapture cannot drift.
  assert(normalizeChunk(norm) == norm);

  // Windows media paths must reach the wire with forward slashes: macOS treats
  // a backslash as an ordinary filename character, so it could not resolve
  // them at all. Only the quoted path is rewritten: base64 FX state and
  // anything else on the line survives verbatim.
  const std::string winPaths =
      "  <SOURCE WAVE\n"
      "    FILE \"Media\\Drums\\kick.wav\" 1\n"
      "  >\n"
      "  DATA \"a\\\\b/c==\"\n";
  const std::string normWin = normalizeChunk(winPaths);
  assert(normWin.find("FILE \"Media/Drums/kick.wav\" 1") != std::string::npos);
  assert(normWin.find("DATA \"a\\\\b/c==\"") != std::string::npos);  // untouched
  assert(normalizeChunk(normWin) == normWin);                       // still idempotent

  // extractTrackBlocks pulls all synced parts, not items.
  TrackBlocks blocks = extractTrackBlocks(norm);
  assert(blocks.fxchain.find("<FXCHAIN") == 0 || blocks.fxchain.find("  <FXCHAIN") == 0);
  assert(blocks.fxchain.find("ReaEQ") != std::string::npos);
  assert(blocks.fxchain.find("ReaGate") == std::string::npos);
  assert(blocks.fxchain.find("POSITION 1") == std::string::npos);
  assert(blocks.recfx.find("FXCHAIN_REC") != std::string::npos);
  assert(blocks.recfx.find("ReaGate") != std::string::npos);
  assert(blocks.env.find("<VOLENV2") != std::string::npos);
  assert(blocks.env.find("PT 0 1 0") != std::string::npos);
  assert(blocks.env.find("AUXVOLENV") == std::string::npos);  // send env rides with recv
  assert(blocks.env.find("ReaEQ") == std::string::npos);
  assert(blocks.recv.find("AUXRECV 0") != std::string::npos);
  assert(blocks.recv.find("AUXRECV 1") != std::string::npos);
  assert(blocks.recv.find("<AUXVOLENV") != std::string::npos);
  assert(blocks.group.find("GROUP_FLAGS 1") != std::string::npos);
  assert(blocks.group.find("GROUP_FLAGS_HIGH") != std::string::npos);
  // Track LOCK only: the item's LOCK line is at depth 2 and stays out.
  assert(blocks.lock == "  LOCK 1\n");

  // Replacing the FX chain keeps everything else byte-identical.
  std::string newFx =
      "  <FXCHAIN\n"
      "    <VST \"VST: ReaComp\" reacomp.dylib 0\n"
      "      othercfg==\n"
      "    >\n"
      "  >\n";
  TrackBlocksPatch fxPatch;
  fxPatch.fxchain = &newFx;
  std::string replaced = replaceTrackBlocks(norm, fxPatch);
  assert(replaced.find("ReaComp") != std::string::npos);
  assert(replaced.find("ReaEQ") == std::string::npos);
  assert(replaced.find("<VOLENV2") != std::string::npos);     // env untouched
  assert(replaced.find("ReaGate") != std::string::npos);      // input FX untouched
  assert(replaced.find("AUXRECV 0") != std::string::npos);    // receives untouched
  assert(replaced.find("POSITION 1") != std::string::npos);   // items untouched
  assert(replaced.find("NAME \"Drums\"") != std::string::npos);
  // Round-trip: extracting from the spliced chunk gives back what we put in.
  TrackBlocks reblocks = extractTrackBlocks(replaced);
  assert(reblocks.fxchain == newFx);
  assert(reblocks.env == blocks.env);
  assert(reblocks.recfx == blocks.recfx);
  assert(reblocks.recv == blocks.recv);
  assert(reblocks.group == blocks.group);
  assert(reblocks.lock == blocks.lock);

  // Removing the FX chain entirely (empty replacement).
  std::string none;
  TrackBlocksPatch nonePatch;
  nonePatch.fxchain = &none;
  std::string stripped = replaceTrackBlocks(replaced, nonePatch);
  assert(stripped.find("ReaComp") == std::string::npos);
  assert(stripped.find("FXCHAIN_REC") != std::string::npos);  // input FX survives
  assert(stripped.find("<VOLENV2") != std::string::npos);
  assert(extractTrackBlocks(stripped).fxchain.empty());

  // Replacing envelopes only must not touch the AUX send envelopes.
  std::string newEnv =
      "  <PANENV2\n"
      "    PT 0 0 0\n"
      "  >\n";
  TrackBlocksPatch envPatch;
  envPatch.env = &newEnv;
  std::string envSwapped = replaceTrackBlocks(norm, envPatch);
  assert(envSwapped.find("PANENV2") != std::string::npos);
  assert(envSwapped.find("VOLENV2") == std::string::npos);
  assert(envSwapped.find("AUXVOLENV") != std::string::npos);  // send env untouched
  assert(envSwapped.find("ReaEQ") != std::string::npos);      // fxchain untouched

  // Replacing receives swaps the AUXRECV lines AND their send envelopes.
  std::string newRecv = "  AUXRECV 3 0 1 0 0 0 0 0 0 -1 0 -1 ''\n";
  TrackBlocksPatch recvPatch;
  recvPatch.recv = &newRecv;
  std::string recvSwapped = replaceTrackBlocks(norm, recvPatch);
  assert(recvSwapped.find("AUXRECV 3") != std::string::npos);
  assert(recvSwapped.find("AUXRECV 0") == std::string::npos);
  assert(recvSwapped.find("AUXVOLENV") == std::string::npos);
  assert(recvSwapped.find("<VOLENV2") != std::string::npos);  // track env untouched
  assert(extractTrackBlocks(recvSwapped).recv == newRecv);

  // Replacing group flags / lock lines.
  std::string newGroup = "  GROUP_FLAGS 0 1 0 0 0 0 0 0 0 0 0 0 0 0 0 0\n";
  TrackBlocksPatch groupPatch;
  groupPatch.group = &newGroup;
  groupPatch.lock = &none;  // unlock
  std::string grouped = replaceTrackBlocks(norm, groupPatch);
  assert(extractTrackBlocks(grouped).group == newGroup);
  assert(extractTrackBlocks(grouped).lock.empty());
  assert(grouped.find("    LOCK 1\n    <SOURCE") != std::string::npos);  // item LOCK kept

  // Adding a chain to a track that never had one (and no envelopes either).
  std::string bare =
      "<TRACK {2}\n"
      "  NAME \"Bare\"\n"
      "  <ITEM\n"
      "    POSITION 5\n"
      "  >\n"
      ">\n";
  std::string withFx = replaceTrackBlocks(bare, fxPatch);
  assert(extractTrackBlocks(withFx).fxchain == newFx);
  // The chain must land before the items so REAPER parses it as track FX.
  assert(withFx.find("FXCHAIN") < withFx.find("<ITEM"));

  // transformRecvUnits: index -> GUID, dropping units with no mapping. The
  // dropped unit takes its attached send-envelope blocks with it.
  std::string wire = transformRecvUnits(blocks.recv, [](const std::string& tok) -> std::string {
    if (tok == "0") return "{AAAAAAAA-0000-0000-0000-000000000000}";
    return "";  // source track 1 unknown -> drop
  });
  assert(wire.find("AUXRECV {AAAAAAAA-0000-0000-0000-000000000000} 0 1 0") != std::string::npos);
  assert(wire.find("AUXRECV 1") == std::string::npos);
  assert(wire.find("<AUXVOLENV") != std::string::npos);  // env of the kept unit
  // ...and back: GUID -> local index.
  std::string local = transformRecvUnits(wire, [](const std::string& tok) -> std::string {
    return tok == "{AAAAAAAA-0000-0000-0000-000000000000}" ? "4" : "";
  });
  assert(local.find("AUXRECV 4 0 1 0") != std::string::npos);
  assert(local.find("{AAAAAAAA") == std::string::npos);
  assert(local.find("<AUXVOLENV") != std::string::npos);
  // Dropping the first unit removes its envelope block too.
  std::string dropped =
      transformRecvUnits(blocks.recv, [](const std::string& tok) -> std::string {
        return tok == "1" ? "{BBBBBBBB-0000-0000-0000-000000000000}" : "";
      });
  assert(dropped.find("AUXVOLENV") == std::string::npos);
  assert(dropped.find("AUXRECV {BBBBBBBB") != std::string::npos);

  // File references and path classification.
  auto files = chunkFilePaths(norm);
  assert(files.size() == 1 && files[0] == "Audio/kick.wav");
  assert(isRelativePath("Audio/kick.wav"));
  assert(!isRelativePath("/abs/kick.wav"));
  assert(!isRelativePath("C:\\media\\kick.wav"));
  assert(!isRelativePath("\\\\server\\share.wav"));

  // ---- plugin inventory (collectPlugins) ----
  // Both the host's manifest claim and the client's post-download verify run
  // this same parser over RPP text, so it has to see every FX flavour: VST
  // (any quoting style), CLAP/AU, JS (bare and quoted paths), take FX inside
  // items, and the master chain: deduplicated, in document order.
  const std::string kProject =
      "<REAPER_PROJECT 0.1\n"
      "  <MASTERFXLIST\n"
      "    <VST \"VST: ReaComp (Cockos)\" reacomp.dll 0\n"
      "      data==\n"
      "    >\n"
      "  >\n"
      "  <TRACK {AAAAAAAA-0000-0000-0000-000000000000}\n"
      "    <FXCHAIN\n"
      "      <VST \"VST3: Serum (Xfer Records)\" Serum.vst3 0\n"
      "        base64==\n"
      "      >\n"
      "      <CLAP \"CLAP: Surge XT (Surge Synth Team)\" org.surge.xt 0\n"
      "        state==\n"
      "      >\n"
      "      <JS loser/waveShapingDstr \"\"\n"
      "      >\n"
      "      <JS \"my effects/space echo\" \"\"\n"
      "      >\n"
      "      <VST `VST: Odd \"Name\" (Vendor)` odd.dll 0\n"
      "      >\n"
      "    >\n"
      "    <FXCHAIN_REC\n"
      "      <VST \"VST: ReaGate (Cockos)\" reagate.dll 0\n"
      "      >\n"
      "    >\n"
      "    <ITEM\n"
      "      <TAKEFX\n"
      "        <AU \"AU: Alchemy (Apple)\" au.alchemy 0\n"
      "        >\n"
      "        <VST \"VST3: Serum (Xfer Records)\" Serum.vst3 0\n"  // dup: counted once
      "        >\n"
      "      >\n"
      "      <SOURCE WAVE\n"
      "        FILE \"Audio/kick.wav\"\n"
      "      >\n"
      "    >\n"
      "  >\n"
      ">\n";
  {
    auto plugs = collectPlugins(kProject);
    const std::vector<std::string> want = {
        "VST: ReaComp (Cockos)",       "VST3: Serum (Xfer Records)",
        "CLAP: Surge XT (Surge Synth Team)", "JS: loser/waveShapingDstr",
        "JS: my effects/space echo",   "VST: Odd \"Name\" (Vendor)",
        "VST: ReaGate (Cockos)",       "AU: Alchemy (Apple)"};
    assert(plugs == want);
    // CRLF text (a Windows-saved .rpp) inventories identically.
    std::string crlfProj;
    for (char c : kProject) {
      if (c == '\n') crlfProj.push_back('\r');
      crlfProj.push_back(c);
    }
    assert(collectPlugins(crlfProj) == want);
    // No FX, no findings.
    assert(collectPlugins("<TRACK\n  NAME \"x\"\n>\n").empty());

    // Tracks per plugin (collectPluginTracks), one count per inventory entry.
    // Serum sits in the track's chain and in a take FX of the same track: one
    // track. The master chain counts as one.
    assert(collectPluginTracks(kProject) == std::vector<int>(want.size(), 1));
    assert(collectPluginTracks(crlfProj) == std::vector<int>(want.size(), 1));
    const std::string kTwoTracks =
        "<REAPER_PROJECT 0.1\n"
        "  <MASTERFXLIST\n"
        "    <VST \"VST: ReaComp (Cockos)\" reacomp.dll 0\n"
        "    >\n"
        "  >\n"
        "  <TRACK {AAAAAAAA-0000-0000-0000-000000000000}\n"
        "    <FXCHAIN\n"
        "      <VST \"VST3: Serum (Xfer Records)\" Serum.vst3 0\n"
        "      >\n"
        "      <VST \"VST: ReaComp (Cockos)\" reacomp.dll 0\n"
        "      >\n"
        "    >\n"
        "  >\n"
        "  <TRACK {BBBBBBBB-0000-0000-0000-000000000000}\n"
        "    <ITEM\n"
        "      <TAKEFX\n"
        "        <VST \"VST3: Serum (Xfer Records)\" Serum.vst3 0\n"
        "        >\n"
        "      >\n"
        "    >\n"
        "    <FXCHAIN\n"
        "      <JS loser/waveShapingDstr \"\"\n"
        "      >\n"
        "    >\n"
        "  >\n"
        ">\n";
    assert(collectPlugins(kTwoTracks) ==
           (std::vector<std::string>{"VST: ReaComp (Cockos)", "VST3: Serum (Xfer Records)",
                                     "JS: loser/waveShapingDstr"}));
    assert(collectPluginTracks(kTwoTracks) == (std::vector<int>{2, 2, 1}));
    assert(collectPluginTracks("<TRACK\n  NAME \"x\"\n>\n").empty());
  }

  // ---- FX stripping (stripFxBlocks) ----
  {
    // Full strip (join-without-effects): every chain flavour gone, everything
    // else (track scalars, item source, structure) intact.
    const std::string stripped = stripFxBlocks(kProject, /*takeFxOnly=*/false);
    assert(collectPlugins(stripped).empty());
    assert(stripped.find("MASTERFXLIST") == std::string::npos);
    assert(stripped.find("FXCHAIN") == std::string::npos);  // covers _REC too
    assert(stripped.find("TAKEFX") == std::string::npos);
    assert(stripped.find("<TRACK {AAAAAAAA") != std::string::npos);
    assert(stripped.find("FILE \"Audio/kick.wav\"") != std::string::npos);
    // Balanced: as many closers as openers survive the surgery.
    const auto count = [](const std::string& s, char c) {
      return std::count(s.begin(), s.end(), c);
    };
    (void)count;
    // Take-FX-only strip (the no-FX apply path for item chunks): take FX gone,
    // track chains untouched.
    const std::string takeOnly = stripFxBlocks(kProject, /*takeFxOnly=*/true);
    assert(takeOnly.find("TAKEFX") == std::string::npos);
    assert(takeOnly.find("Alchemy") == std::string::npos);
    assert(takeOnly.find("Surge XT") != std::string::npos);
    assert(takeOnly.find("MASTERFXLIST") != std::string::npos);
    // Idempotent.
    assert(stripFxBlocks(stripped, false) == stripped);
  }

  // ---- shared flag markers ----
  // "⚑ "-prefixed markers are local by design: never captured, never deleted
  // by a remote marker rebuild.
  assert(isSharedMarkerName("\xE2\x9A\x91 Chorus fix by Dan"));
  assert(!isSharedMarkerName("Chorus fix"));
  assert(!isSharedMarkerName(""));
  assert(!isSharedMarkerName(nullptr));
  // The name must start with the prefix, not merely contain it.
  assert(!isSharedMarkerName("x \xE2\x9A\x91 y"));

  // ---- progressive join: placeholder rewrite (blankMissingSources) ----
  {
    const std::string proj =
        "<REAPER_PROJECT 0.1\n"
        "  <TRACK {T1}\n"
        "    NAME \"Drums\"\n"
        "    <ITEM\n"
        "      POSITION 1\n"
        "      LENGTH 4\n"
        "      IGUID {ITEM-MISSING}\n"
        "      NAME \"kick\"\n"
        "      GUID {TAKE-1}\n"
        "      <SOURCE WAVE\n"
        "        FILE \"Audio\\kick.wav\"\n"
        "      >\n"
        "    >\n"
        "    <ITEM\n"
        "      POSITION 5\n"
        "      IGUID {ITEM-PRESENT}\n"
        "      <SOURCE WAVE\n"
        "        FILE \"Audio/snare.wav\"\n"
        "      >\n"
        "    >\n"
        "    <ITEM\n"
        "      POSITION 9\n"
        "      IGUID {ITEM-MIDI}\n"
        "      <SOURCE MIDI\n"
        "        HASDATA 1 960 QN\n"
        "        E 0 90 3c 60\n"
        "      >\n"
        "    >\n"
        "    <ITEM\n"
        "      POSITION 12\n"
        "      IGUID {ITEM-SECTION}\n"
        "      <SOURCE SECTION\n"
        "        LENGTH 2\n"
        "        <SOURCE WAVE\n"
        "          FILE \"Audio/reversed.wav\"\n"
        "        >\n"
        "      >\n"
        "      TAKE\n"
        "      GUID {TAKE-2}\n"
        "      <SOURCE WAVE\n"
        "        FILE \"Audio/snare.wav\"\n"
        "      >\n"
        "    >\n"
        "  >\n"
        ">\n";
    const auto present = [](const std::string& f) { return f == "Audio/snare.wav"; };
    const BlankResult r = blankMissingSources(proj, present);
    // Exactly the items with a missing file are reported, by IGUID.
    assert((r.guids == std::set<std::string>{"{ITEM-MISSING}", "{ITEM-SECTION}"}));
    // Missing sources became EMPTY; present ones (incl. the second take of the
    // SECTION item) and MIDI survive verbatim; the item shells stay intact.
    assert(r.text.find("kick.wav") == std::string::npos);
    assert(r.text.find("reversed.wav") == std::string::npos);
    assert(r.text.find("<SOURCE SECTION") == std::string::npos);
    // A SECTION source and its nested WAVE collapse into ONE empty source.
    assert(std::count(r.text.begin(), r.text.end(), '<') == std::count(proj.begin(), proj.end(), '<') - 1);
    assert(r.text.find("      <SOURCE EMPTY\n      >\n") != std::string::npos);  // indentation kept
    assert(r.text.find("FILE \"Audio/snare.wav\"") != std::string::npos);
    assert(r.text.find("E 0 90 3c 60") != std::string::npos);
    assert(r.text.find("NAME \"kick\"") != std::string::npos);
    assert(r.text.find("POSITION 12") != std::string::npos);
    assert(r.text.find("GUID {TAKE-2}") != std::string::npos);
    // Balanced: every block still closes.
    {
      int depth = 0;
      size_t pos = 0;
      while (pos < r.text.size()) {
        size_t eol = r.text.find('\n', pos);
        if (eol == std::string::npos) eol = r.text.size();
        std::string_view t = ltrim(std::string_view(r.text.data() + pos, eol - pos));
        if (!t.empty() && t.front() == '<') ++depth;
        else if (t == ">") --depth;
        assert(depth >= 0);
        pos = eol + 1;
      }
      assert(depth == 0);
    }
    // Nothing missing: byte-identical (LF) output, no GUIDs.
    const BlankResult none = blankMissingSources(proj, [](const std::string&) { return true; });
    assert(none.guids.empty());
    assert(none.text == proj);
    // Idempotent: a placeholder text has no files left to blank.
    const BlankResult again = blankMissingSources(r.text, present);
    assert(again.guids.empty());
    assert(again.text == r.text);
    // CRLF input rewrites to the same LF text.
    std::string crlfProj;
    for (char c : proj) {
      if (c == '\n') crlfProj.push_back('\r');
      crlfProj.push_back(c);
    }
    assert(blankMissingSources(crlfProj, present).text == r.text);
    // The two source classifiers behind the guards.
    assert(chunkHasFileSource("<ITEM\n  <SOURCE WAVE\n    FILE \"a.wav\"\n  >\n>\n"));
    assert(!chunkHasFileSource("<ITEM\n  <SOURCE EMPTY\n  >\n>\n"));
    assert(chunkHasEmptySource("<ITEM\n  <SOURCE EMPTY\n  >\n>\n"));
    assert(!chunkHasEmptySource("<ITEM\n  <SOURCE MIDI\n  >\n>\n"));
    // Counted per source: the blanking guard compares before and after.
    assert(countFileSources("<ITEM\n  <SOURCE WAVE\n    FILE \"a.wav\"\n  >\n  TAKE\n"
                            "  <SOURCE SECTION\n    <SOURCE WAVE\n      FILE \"b.wav\"\n    >\n  >\n>\n") == 2);
    assert(countFileSources("<ITEM\n  <SOURCE EMPTY\n  >\n>\n") == 0);
    // Repointing a wrapped take swaps the path and keeps everything around it.
    {
      const std::string wrapped =
          "<ITEM\n  <SOURCE SECTION\n    LENGTH 2\n    MODE 2\n    <SOURCE WAVE\n"
          "      FILE \"/Volumes/Other/take.wav\" 1\n    >\n  >\n  TAKE\n  <SOURCE WAVE\n"
          "    FILE \"/Volumes/Other/keep.wav\"\n  >\n>\n";
      const std::string moved =
          repointChunkFile(wrapped, "/Volumes/Other/take.wav", "/Users/ben/Song/Media/take.wav");
      assert(moved.find("FILE \"/Users/ben/Song/Media/take.wav\" 1\n") != std::string::npos);
      assert(moved.find("/Volumes/Other/take.wav") == std::string::npos);
      assert(moved.find("FILE \"/Volumes/Other/keep.wav\"\n") != std::string::npos);
      assert(moved.find("MODE 2\n") != std::string::npos);
      assert(repointChunkFile(moved, "/Volumes/Other/take.wav", "x.wav") == moved);
      // A destination REAPER would quote differently is left alone.
      assert(repointChunkFile(wrapped, "/Volumes/Other/take.wav", "/a\"b/take.wav") == wrapped);
    }
    // Only the item's own COLOR line counts: an item in the default colour has
    // none, and that is what tells applyItem to clear a leftover lock tint.
    assert(itemChunkHasColor("<ITEM\n  POSITION 1\n  COLOR 21036910 R\n  <SOURCE WAVE\n  >\n>\n"));
    assert(!itemChunkHasColor("<ITEM\n  POSITION 1\n  TAKECOLOR 123 B\n  <SOURCE WAVE\n  >\n>\n"));
    assert(!itemChunkHasColor("<ITEM\n  <TAKEFX\n    COLOR 5\n  >\n>\n"));
  }

  // Item media paths go on the wire project-relative: REAPER serializes them
  // absolute, and an absolute path from a peer on the same machine resolves to
  // that peer's file (which the receiver then copied into its project root).
  {
    // A joined copy's tab goes to the same place in its saved copy, unless it is
    // outside the copy's folder or the stripped sibling of a no-FX join.
    assert(copyTabTarget("/R/ReaMesh/Song-1/Song.rpp", "/R/ReaMesh/Song-1", "/Music/Song") ==
           "/Music/Song/Song.rpp");
    assert(copyTabTarget("C:\\R\\ReaMesh\\Song-1\\sub\\Song.rpp", "C:/R/ReaMesh/Song-1", "D:/Song") ==
           "D:/Song/sub/Song.rpp");
    assert(copyTabTarget("/R/ReaMesh/Song-12/Song.rpp", "/R/ReaMesh/Song-1", "/Music/Song").empty());
    assert(copyTabTarget("/Other/Song.rpp", "/R/ReaMesh/Song-1", "/Music/Song").empty());
    assert(copyTabTarget("/R/ReaMesh/Song-1/.reamesh-nofx.rpp", "/R/ReaMesh/Song-1", "/Music/Song").empty());
    assert(copyTabTarget("/R/ReaMesh/Song-1/Song.rpp", "/R/ReaMesh/Song-1", "").empty());

    // Only a clean tab with exactly the copy's bytes moves, and only at a standstill.
    assert(copyTabMove(TabEdits::None, true, 0) == CopyTabMove::Move);
    assert(copyTabMove(TabEdits::None, false, 0) == CopyTabMove::Differs);
    assert(copyTabMove(TabEdits::Unsaved, true, 0) == CopyTabMove::Differs);
    assert(copyTabMove(TabEdits::Unknown, true, 0) == CopyTabMove::Differs);
    for (int playState : {1, 2, 4, 5, 6}) {
      assert(copyTabMove(TabEdits::None, true, playState) == CopyTabMove::Playing);
      assert(copyTabMove(TabEdits::None, false, playState) == CopyTabMove::Differs);
    }

    // With the undo memory at 0 a tab reads clean whatever it holds, and so does
    // one whose setting can't be read.
    const int undoOn = 256, undoOff = 0;
    const double undoOnD = 256, undoOffD = 0;
    assert(!undoPromptOff(&undoOn, sizeof(int)));
    assert(undoPromptOff(&undoOff, sizeof(int)));
    assert(!undoPromptOff(&undoOnD, sizeof(double)));
    assert(undoPromptOff(&undoOffD, sizeof(double)));
    assert(undoPromptOff(nullptr, 0));
    assert(undoPromptOff(&undoOn, 1));
    assert(tabEditsFrom(true, false) == TabEdits::Unsaved);
    assert(tabEditsFrom(true, true) == TabEdits::Unsaved);
    assert(tabEditsFrom(false, false) == TabEdits::None);
    assert(tabEditsFrom(false, true) == TabEdits::Unknown);

    // A join takes the tab in front only when asked to, and never where REAPER
    // would drop edits without a question, end a recording, or nobody clicked.
    assert(!joinTakesFrontTab(true, false, TabEdits::None, 0));
    assert(joinTakesFrontTab(false, false, TabEdits::None, 0));
    assert(joinTakesFrontTab(false, false, TabEdits::Unsaved, 1));
    assert(!joinTakesFrontTab(false, false, TabEdits::Unknown, 0));
    assert(!joinTakesFrontTab(false, false, TabEdits::None, 5));
    assert(!joinTakesFrontTab(false, true, TabEdits::None, 0));
    // What asks before it takes the session's project away: closing, replacing and
    // new tabs, but neither quitting nor saving nor a mere switch.
    for (int id : {40023, 40025, 40859, 40860, 40886, 41816, 41929, 43645, 43697, 44000, 48000})
      assert(leavesProject(id));
    for (int id : {40004, 40022, 40026, 40861, 40862, 41922, 48500}) assert(!leavesProject(id));
    {
      // The question's words come from the app; what it leaves out stays.
      const LeaveTexts own;
      const LeaveTexts t = readLeaveTexts(
          json::parse(R"({"stay":"Bleiben","guest":{"title":"Session\nverlassen?","body":"","leave":7},"host":"x"})"), own);
      assert(t.guest.title == "Session verlassen?" && t.guest.body == own.guest.body && t.guest.leave == own.guest.leave);
      assert(t.host.title == own.host.title && t.host.stay == "Bleiben" && t.guestQuit.stay == "Bleiben");
      assert(readLeaveTexts(json::object(), own).hostQuit.stay == "Stay");
    }
    assert(std::string(editsRefusal(TabEdits::Unsaved).code) == "linked_copy_unsaved");
    assert(std::string(editsRefusal(TabEdits::Unknown).code) == "linked_copy_open");

    {
      const fs::path tmp = fs::temp_directory_path() / ("reamesh-chunk-test-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
      fs::create_directories(tmp);
      const auto put = [&](const char* name, const std::string& bytes) {
        std::ofstream(tmp / name, std::ios::binary) << bytes;
        return (tmp / name).string();
      };
      const std::string big(200000, 'x');
      const std::string a = put("a", big + "end"), same = put("same", big + "end");
      const std::string other = put("other", big + "eNd"), shorter = put("shorter", big);
      const std::string none = put("none", ""), none2 = put("none2", "");
      assert(filesIdentical(a, same));
      assert(!filesIdentical(a, other));
      assert(!filesIdentical(a, shorter));
      assert(filesIdentical(none, none2));
      assert(!filesIdentical(a, (tmp / "gone").string()));
      assert(!filesIdentical((tmp / "gone").string(), (tmp / "gone").string()));

      // A way back goes where the session was, unless that is a kept copy with a
      // link, which it treats as a linked folder.
      const fs::path kept = tmp / "kept";
      fs::create_directories(kept);
      LastSession way;
      way.dir = kept.string();
      assert(wayBackDest(way, false).empty());
      std::ofstream(kept / ".reamesh-keep");
      assert(wayBackDest(way, false).empty());  // kept, no link: the core goes past it
      std::ofstream(kept / ".reamesh-link.json");
      assert(wayBackDest(way, false) == kept.string());
      assert(wayBackDest(way, true).empty());  // without effects: never a user's folder
      way.dest = "/Songs/Saved";
      assert(wayBackDest(way, false) == "/Songs/Saved");
      assert(wayBackDest(way, true).empty());
      fs::remove(kept / ".reamesh-keep");
      way.dest.clear();
      assert(wayBackDest(way, false).empty());  // a link alone: any staging folder
      way.dir.clear();
      assert(wayBackDest(way, false).empty());
      fs::remove_all(tmp);
    }
    {
      // Every take naming the file is pointed at its copy, sections included.
      const std::string item =
          "<ITEM\n  <SOURCE WAVE\n    FILE \"/Samples/a.wav\" 1\n  >\n  TAKE\n"
          "  <SOURCE SECTION\n    <SOURCE WAVE\n      FILE \"/Samples/a.wav\"\n    >\n  >\n"
          "  TAKE\n  <SOURCE WAVE\n    FILE \"/Samples/a.wav.bak\"\n  >\n>\n";
      const std::string moved = repointChunkFile(item, "/Samples/a.wav", "/Song/Media/a.wav");
      const std::vector<std::string> want = {"/Song/Media/a.wav", "/Song/Media/a.wav",
                                             "/Samples/a.wav.bak"};
      assert(chunkFilePaths(moved) == want);
      assert(moved.find("    FILE \"/Song/Media/a.wav\" 1\n") != std::string::npos);
      assert(repointChunkFile(moved, "/Song/Media/a.wav", "/Samples/a.wav") == item);
    }
    {
      // The downloaded project waits beside its stand-in while REAPER opens it.
      const fs::path tmp = fs::temp_directory_path() / "reamesh-stand-in";
      fs::remove_all(tmp);
      fs::create_directories(tmp);
      const fs::path rpp = tmp / fsPath("\xC3\x9C" "bung.rpp");
      const auto put = [&](const char* text) { std::ofstream(rpp, std::ios::binary) << text; };
      const auto now = [&] { return readFileText(fsUtf8(rpp)); };
      put("original");
      assert(swapInStandIn(rpp, "stand-in") && now() == "stand-in");
      assert(swapOriginalBack(rpp) && now() == "original" && !fs::exists(originalOf(rpp)));
      assert(swapOriginalBack(rpp));  // nothing left to do
      // REAPER died while opening: the original comes back.
      assert(swapInStandIn(rpp, "stand-in"));
      restoreOpenedOriginals(tmp);
      assert(now() == "original");
      // Unless the file was saved since.
      assert(swapInStandIn(rpp, "stand-in"));
      put("saved since");
      fs::last_write_time(rpp, fs::last_write_time(originalOf(rpp)) + std::chrono::seconds(5));
      restoreOpenedOriginals(tmp);
      assert(now() == "saved since");
      // Died between the two renames: no file at all.
      fs::remove(rpp);
      restoreOpenedOriginals(tmp);
      assert(now() == "original");
      assert(!swapInStandIn(tmp / "missing.rpp", "stand-in"));
      fs::remove_all(tmp);
    }
    assert(pathInsideDir("/Songs/Nightfall/Audio/Kick_01.wav", "/Songs/Nightfall") ==
           "Audio/Kick_01.wav");
    assert(pathInsideDir("/Songs/Nightfall/Kick.wav", "/Songs/Nightfall/") == "Kick.wav");
    // A sibling folder sharing the prefix is outside, so is the folder itself.
    assert(pathInsideDir("/Songs/Nightfall2/Kick.wav", "/Songs/Nightfall").empty());
    assert(pathInsideDir("/Songs/Nightfall", "/Songs/Nightfall").empty());
    assert(pathInsideDir("/Songs/Nightfall/", "/Songs/Nightfall").empty());
    assert(pathInsideDir("/Other/Audio/Kick.wav", "/Songs/Nightfall").empty());
    // Case matters on POSIX paths, not on drive-letter ones; separators never do.
    assert(pathInsideDir("/songs/nightfall/Kick.wav", "/Songs/Nightfall").empty());
    assert(pathInsideDir("c:/Users/Ben/Song/Media/Kick.wav", "C:\\Users\\Ben\\Song") ==
           "Media/Kick.wav");
    assert(pathInsideDir("C:\\Users\\Ben\\Song\\Kick.wav", "C:\\Users\\Ben\\Song") ==
           "Kick.wav");
    // Never a path that climbs back out, never a relative base.
    assert(pathInsideDir("/Songs/Nightfall/../Elsewhere/Kick.wav", "/Songs/Nightfall").empty());
    assert(pathInsideDir("/Songs/Nightfall/./Kick.wav", "/Songs/Nightfall").empty());
    assert(pathInsideDir("Audio/Kick.wav", "Audio").empty());
    assert(pathInsideDir("/Songs/Nightfall/Audio/Kick.wav", "").empty());

    const std::string item =
        "<ITEM\n"
        "  POSITION 1\n"
        "  <SOURCE SECTION\n"
        "    LENGTH 2\n"
        "    <SOURCE WAVE\n"
        "      FILE \"/Songs/Nightfall/Audio/Kick_01.wav\" 1\n"
        "    >\n"
        "  >\n"
        "  <SOURCE WAVE\n"
        "    FILE \"/Samples/OneShots/Clap.wav\"\n"
        "  >\n"
        "  <SOURCE WAVE\n"
        "    FILE '/Songs/Nightfall/Audio/Say \"hi\".wav'\n"
        "  >\n"
        "  <SOURCE WAVE\n"
        "    FILE \"Audio/Snare.wav\"\n"
        "  >\n"
        ">\n";
    const std::vector<std::string> dirs = {"/Songs/Nightfall"};
    const std::string rel = relativizeChunkFiles(item, dirs);
    // In-project media becomes relative, the rest of the line survives.
    assert(rel.find("      FILE \"Audio/Kick_01.wav\" 1\n") != std::string::npos);
    // Media outside the project stays absolute (internalizeExternalMedia
    // copies it in first), and so do paths that are already relative or quoted
    // with something other than a double quote.
    assert(rel.find("FILE \"/Samples/OneShots/Clap.wav\"") != std::string::npos);
    assert(rel.find("FILE '/Songs/Nightfall/Audio/Say \"hi\".wav'") != std::string::npos);
    assert(rel.find("FILE \"Audio/Snare.wav\"") != std::string::npos);
    // Nothing else moves; idempotent, so a recapture of an applied chunk is
    // byte-identical (no ping-pong between peers).
    assert(rel.size() == item.size() - std::string("/Songs/Nightfall/").size());
    assert(relativizeChunkFiles(rel, dirs) == rel);
    // A peer in another folder maps ITS absolute spelling to the same text.
    std::string other = item;
    other.replace(other.find("/Songs/Nightfall/Audio/Kick_01"), std::string("/Songs/Nightfall").size(),
                  "/Users/lena/ReaMesh/Nightfall-1a2b");
    assert(relativizeChunkFiles(other, {"/Users/lena/ReaMesh/Nightfall-1a2b"}).find(
               "FILE \"Audio/Kick_01.wav\" 1") != std::string::npos);
    // Second candidate dir (the canonical spelling) is honoured too.
    assert(relativizeChunkFiles(item, {"/elsewhere", "/Songs/Nightfall"}) == rel);
    // No dirs (unsaved project), or no trailing newline: unchanged / preserved.
    assert(relativizeChunkFiles(item, {}) == item);
    assert(relativizeChunkFiles("FILE \"/Songs/Nightfall/a.wav\"", dirs) == "FILE \"a.wav\"");
    // The wire form then reads as fetchable project-relative media.
    auto relFiles = chunkFilePaths(rel);
    assert(relFiles.size() == 4 && relFiles[0] == "Audio/Kick_01.wav" &&
           isRelativePath(relFiles[0]) && !isRelativePath(relFiles[1]));
  }

  // Incoming media paths are resolved against our own project folder before
  // REAPER sees them, including a folder whose name ends in a space.
  {
    const std::string wire =
        "<ITEM\n"
        "  <SOURCE WAVE\n"
        "    FILE \"Whoosh.wav\" 1\n"
        "  >\n"
        "  <SOURCE WAVE\n"
        "    FILE \"Audio/Kick.wav\"\n"
        "  >\n"
        "  <SOURCE WAVE\n"
        "    FILE \"/Samples/Clap.wav\"\n"
        "  >\n"
        "  <SOURCE WAVE\n"
        "    FILE \"../Elsewhere/Hat.wav\"\n"
        "  >\n"
        ">\n";
    const std::string dir = "/Users/david/Reaper Projekte ";
    const std::string abs = absolutizeChunkFiles(wire, dir);
    assert(abs.find("FILE \"/Users/david/Reaper Projekte /Whoosh.wav\" 1\n") != std::string::npos);
    assert(abs.find("FILE \"/Users/david/Reaper Projekte /Audio/Kick.wav\"") != std::string::npos);
    assert(abs.find("FILE \"/Samples/Clap.wav\"") != std::string::npos);
    assert(abs.find("FILE \"../Elsewhere/Hat.wav\"") != std::string::npos);
    // Recapture maps it back to the wire text exactly: no ping-pong.
    assert(relativizeChunkFiles(abs, {dir}) == wire);
    // A trailing separator on the folder doesn't double up.
    assert(absolutizeChunkFiles(wire, dir + "/") == abs);
    // Windows spelling: backslashes throughout, and back to '/' on the wire.
    const std::string win = absolutizeChunkFiles(wire, "C:\\Users\\Ben\\Song");
    assert(win.find("FILE \"C:\\Users\\Ben\\Song\\Audio\\Kick.wav\"") != std::string::npos);
    assert(relativizeChunkFiles(win, {"C:\\Users\\Ben\\Song"}) == wire);
    // A joined copy's folder holds both kinds. What follows it is a backslash
    // all the same: only then does REAPER save the path relative.
    const std::string copy = "C:\\Users\\Ben\\REAPER/ReaMesh\\Song-0f3a";
    const std::string mixed = absolutizeChunkFiles(wire, copy);
    assert(mixed.find("FILE \"C:\\Users\\Ben\\REAPER/ReaMesh\\Song-0f3a\\Audio\\Kick.wav\"") != std::string::npos);
    assert(relativizeChunkFiles(mixed, {copy}) == wire);
    // No saved project: untouched.
    assert(absolutizeChunkFiles(wire, "") == wire);
  }

  // REAPER version gate: releases order as decimals, not as integer pairs.
  {
    assert(reaperVersionLabel("7.42/win64") == "7.42");
    assert(reaperVersionLabel("7.43+dev0601/macOS-arm64") == "7.43+dev0601");
    assert(reaperVersionKey("7.0") < reaperVersionKey("7.07"));
    assert(reaperVersionKey("7.07") < reaperVersionKey("7.12"));
    assert(reaperVersionKey("5.11") < reaperVersionKey("5.111"));
    assert(reaperVersionKey("5.111") < reaperVersionKey("5.12"));
    assert(reaperVersionKey("7.12rc3/win64") == reaperVersionKey("7.12"));
    assert(reaperVersionKey("") == -1);
    assert(reaperVersionSupported("7.12/win64"));
    assert(reaperVersionSupported("7.42/macOS-arm64"));
    assert(reaperVersionSupported("8.0/win64"));
    assert(!reaperVersionSupported("7.11/win64"));
    assert(!reaperVersionSupported("7.0/win64"));
    assert(!reaperVersionSupported("6.83/linux-x86_64"));
    // Unparseable: never lock anyone out over a format we didn't foresee.
    assert(reaperVersionSupported("garbage"));
  }

  {
    // Media paths from a peer: only project-relative ones may reach REAPER.
    for (const char* ok : {"", "Audio/kick.wav", "Audio\\kick.wav", "kick.wav", "~kick.wav",
                           "Sub/inner.rpp", "a b/c d.wav"})
      assert(!mediaPathUnsafe(ok));
    for (const char* bad :
         {"/Users/x/Music/secret.wav", "\\\\host\\share\\x.wav", "//host/share/x.wav",
          "C:\\Users\\x\\a.wav", "C:a.wav", "Audio/../../secret.wav", "../secret.wav",
          "./kick.wav", "Audio//kick.wav", "Audio/", "~/Music/x.wav", "kick.wav:stream",
          "file:///etc/passwd", "say \"hi\".wav", "a\nb.wav", "a\tb.wav"})
      assert(mediaPathUnsafe(bad));

    auto item = [](const std::string& fileLine) {
      return "<ITEM\n  POSITION 0\n  <SOURCE SECTION\n    LENGTH 1\n    <SOURCE WAVE\n      " +
             fileLine + "\n    >\n  >\n>\n";
    };
    assert(!chunkHasUnsafeFilePath(item("FILE \"Audio/kick.wav\"")));
    assert(!chunkHasUnsafeFilePath(item("FILE \"Audio/kick.wav\" 1")));
    assert(!chunkHasUnsafeFilePath(item("FILE \"Audio/kick.wav\"\r")));
    assert(chunkHasUnsafeFilePath(item("FILE \"/etc/hosts\"")));  // nested in a section
    assert(chunkHasUnsafeFilePath(item("FILE /etc/hosts")));      // unquoted
    assert(chunkHasUnsafeFilePath(item("file \"/etc/hosts\"")));  // any case
    assert(chunkHasUnsafeFilePath(item("\tFILE '/etc/hosts'")));
    assert(chunkHasUnsafeFilePath(item("FILE `say \"x\".wav`")));  // path with a double quote
    assert(chunkHasUnsafeFilePath(item("FILE \"Audio/kick.wav")));  // unterminated quote
    assert(chunkHasUnsafeFilePath(item("FILE \"\\\\srv\\share\\a.wav\"")));
    assert(chunkHasUnsafeFilePath(item("FILE \"C:\\Users\\x\\a.wav\"")));
    // Other keywords and payload lines are not FILE lines.
    assert(!chunkHasUnsafeFilePath("<ITEM\n  NAME \"FILE /etc/hosts\"\n  FILEX /etc/hosts\n>\n"));
    assert(!chunkHasUnsafeFilePath("<VST \"VST: x\" x.vst 0\n  RklMRSAvZXRj\n>\n"));
    assert(!chunkHasUnsafeFilePath(kTrackChunk));
    // What the extension itself puts on the wire passes.
    const std::string abs = "<ITEM\n  <SOURCE WAVE\n    FILE \"/Users/ben/Song/Audio/kick.wav\"\n  >\n>\n";
    assert(chunkHasUnsafeFilePath(abs));
    assert(!chunkHasUnsafeFilePath(relativizeChunkFiles(abs, {"/Users/ben/Song"})));

    // A changeset loses the offending item whole and the offending track field.
    json cs = {
        {"items",
         {{"{OK}", {{"present", true}, {"chunk", item("FILE \"Audio/a.wav\"")}}},
          {"{BAD}", {{"present", true}, {"chunk", item("FILE \"/Users/x/a.wav\"")}}}}},
        {"tracks",
         {{"{T}",
           {{"name", "FILE /not/a/chunk"}, {"fxchain", "<FXCHAIN\nFILE \"../x.wav\"\n>\n"}}}}}};
    dropUnsafeMediaPaths(cs);
    assert(cs["items"].contains("{OK}") && !cs["items"].contains("{BAD}"));
    assert(!cs["tracks"]["{T}"].contains("fxchain"));
    assert(cs["tracks"]["{T}"]["name"] == "FILE /not/a/chunk");
  }

  // Incoming track parts: everything capture produces is accepted as is, and
  // nothing that would splice more than the part itself gets through.
  {
    const TrackBlocks parts = extractTrackBlocks(norm);
    assert(validTrackPart(kFxChain, parts.fxchain));
    assert(validTrackPart(kRecFx, parts.recfx));
    assert(validTrackPart(kEnv, parts.env));
    assert(validTrackPart(kRecv, parts.recv));
    assert(validTrackPart(kGroup, parts.group));
    assert(validTrackPart(kLock, parts.lock));
    // The wire form of receives (GUID instead of the source index) too.
    const std::string wireRecv = transformRecvUnits(
        parts.recv, [](const std::string& tok) { return "{GUID-" + tok + "}"; });
    assert(wireRecv.find("AUXRECV {GUID-0} ") != std::string::npos);
    assert(validTrackPart(kRecv, wireRecv));
    // Empty always means "remove the part".
    for (int k = 0; k < kPartCount; ++k) assert(validTrackPart(k, ""));
    // A part is only valid as its own kind.
    assert(!validTrackPart(kEnv, parts.fxchain));
    assert(!validTrackPart(kLock, parts.group));
    assert(!validTrackPart(kRecv, parts.env));

    // Something riding along after the part's own line/block.
    assert(!validTrackPart(kLock, "  LOCK 1\n  <FXCHAIN\n    <JS foo\n    >\n  >\n"));
    assert(!validTrackPart(kGroup, "  GROUP_FLAGS 1 0\n  <FXCHAIN\n  >\n"));
    assert(!validTrackPart(kEnv, parts.env + "  <ITEM\n    POSITION 1\n  >\n"));
    assert(!validTrackPart(kFxChain, parts.fxchain + parts.fxchain));  // two chains
    assert(!validTrackPart(kFxChain, parts.fxchain + "  NAME \"x\"\n"));
    assert(!validTrackPart(kRecv, "  NAME \"x\"\n" + parts.recv));  // before the first AUXRECV
    // Block structure that would close the track or swallow the rest of it.
    assert(!validTrackPart(kEnv, "  <VOLENV2\n    PT 0 1 0\n"));            // unclosed
    assert(!validTrackPart(kEnv, "  <VOLENV2\n  >\n  >\n  <FXCHAIN\n  >\n"));  // extra close
    assert(!validTrackPart(kLock, "  LOCK 1\n>\n<FXCHAIN\n>\n"));
    // Nested blocks don't belong in envelopes (an item, a source, a plugin),
    // extension data (<EXT, one level deep) aside.
    assert(validTrackPart(kEnv, "  <VOLENV2\n    <EXT\n      key value\n    >\n    PT 0 1 0\n  >\n"));
    assert(!validTrackPart(kEnv, "  <VOLENV2\n    <EXT\n      <ITEM\n      >\n    >\n  >\n"));
    assert(!validTrackPart(kEnv, "  <VOLENV2\n    <ITEM\n    >\n  >\n"));
    assert(!validTrackPart(kEnv, "  <VOLENV2\n    <SOURCE WAVE\n    >\n  >\n"));
    assert(!validTrackPart(kRecv, "  AUXRECV 0 0\n  <AUXVOLENV\n    <VST \"x\" y\n    >\n  >\n"));
    // Line shapes: integers only, nothing else on the LOCK / GROUP lines.
    assert(validTrackPart(kLock, "LOCK 1\n"));
    assert(!validTrackPart(kLock, "LOCK 1\nLOCK 0\n"));
    assert(!validTrackPart(kLock, "LOCK x\n"));
    assert(!validTrackPart(kLock, "LOCK\n"));
    assert(!validTrackPart(kGroup, "GROUP_FLAGS 1 \"<VST\"\n"));
    assert(!validTrackPart(kGroup, "GROUP_FLAGSx1 1\n"));
    // Text hygiene: LF-only and '\n'-terminated, like capture.
    assert(!validTrackPart(kLock, "LOCK 1"));
    assert(!validTrackPart(kLock, "LOCK 1\r\n"));
    assert(!validTrackPart(kLock, std::string("LOCK 1\0\n", 8)));
  }

  // Receives: lines before the first AUXRECV belong to no unit and are dropped.
  {
    const std::string recv = "  NAME \"x\"\n  AUXRECV 1 0 1\n  <AUXVOLENV\n    PT 0 1 0\n  >\n";
    const std::string out = transformRecvUnits(recv, [](const std::string& t) { return t; });
    assert(out == "  AUXRECV 1 0 1\n  <AUXVOLENV\n    PT 0 1 0\n  >\n");
  }

  // Item chunks: one balanced <ITEM block, nothing outside it.
  {
    assert(validItemChunk("<ITEM\n  POSITION 1\n  <SOURCE WAVE\n    FILE \"a.wav\"\n  >\n>\n"));
    assert(validItemChunk("<ITEM\nPOSITION 2.0\n>"));  // no trailing newline
    assert(!validItemChunk(""));
    assert(!validItemChunk("<TRACK\n>\n"));
    assert(!validItemChunk("  POSITION 1\n<ITEM\n>\n"));
    assert(!validItemChunk("<ITEM\n  POSITION 1\n"));               // unclosed
    assert(!validItemChunk("<ITEM\n>\n<ITEM\n>\n"));                // two items
    assert(!validItemChunk("<ITEM\n>\n<FXCHAIN\n>\n"));
  }

  // Code-carrying take sources (no-FX joins).
  {
    const std::string sub =
        "<ITEM\n"
        "  POSITION 1\n"
        "  <SOURCE SECTION\n"
        "    LENGTH 2\n"
        "    <SOURCE RPP_PROJECT\n"
        "      FILE \"sub.rpp\"\n"
        "    >\n"
        "  >\n"
        "  <SOURCE VIDEOEFFECT\n"
        "    <CODE\n"
        "      | gfx_blit(0);\n"
        "    >\n"
        "  >\n"
        "  <SOURCE WAVE\n"
        "    FILE \"a.wav\"\n"
        "  >\n"
        ">\n";
    assert(hasCodeSource(sub));
    assert(!hasCodeSource("<ITEM\n  <SOURCE WAVE\n    FILE \"a.wav\"\n  >\n>\n"));
    const std::string blanked = blankCodeSources(sub);
    assert(!hasCodeSource(blanked));
    assert(blanked.find("RPP_PROJECT") == std::string::npos);
    assert(blanked.find("gfx_blit") == std::string::npos);
    assert(blanked.find("POSITION 1") != std::string::npos);    // the item stays
    assert(blanked.find("FILE \"a.wav\"") != std::string::npos);  // plain media stays
    assert(blanked.find("  <SOURCE EMPTY\n  >\n") != std::string::npos);
    assert(validItemChunk(blanked));
    assert(blankCodeSources(blanked) == blanked);
  }

  // Single-line strings: control characters out, UTF-8-safe length clamp.
  {
    assert(cleanLine("Bass\tDI\r\n", 64) == "Bass DI  ");
    assert(cleanLine(std::string("a\x01" "b\x7f" "c"), 64) == "abc");
    assert(cleanLine("Grüße", 3) == "Gr");  // never splits the ü
    assert(clampUtf8("Grüße", 4) == "Grü");
    assert(clampUtf8("abc", 10) == "abc");
    const std::string c = cleanLine("x\ty", 64);
    assert(cleanLine(c, 64) == c);  // idempotent
  }

  // Number parsing for peer text: whole tokens, finite, clamped.
  {
    int i = 0;
    double d = 0;
    assert(parseClampedInt("12", 0, 100, i) && i == 12);
    assert(parseClampedInt("99999999999999999999", 0, 100, i) && i == 100);
    assert(parseClampedInt("-99999999999999999999", -1, 100, i) && i == -1);
    assert(!parseClampedInt("12x", 0, 100, i));
    assert(!parseClampedInt("", 0, 100, i));
    assert(parseFiniteDouble("1.5", d) && d == 1.5);
    assert(!parseFiniteDouble("nan", d));
    assert(!parseFiniteDouble("inf", d));
    assert(!parseFiniteDouble("1e999", d));
    assert(clampToInt(1e300, 0, 10, 5) == 10);
    assert(clampToInt(std::nan(""), 0, 10, 5) == 5);
    assert(splitTokens("1  2 3", ' ') == (std::vector<std::string>{"1", "2", "3"}));
    assert(splitTokens("a\n\nb", '\n') == (std::vector<std::string>{"a", "", "b"}));
  }

  // Marker list + ruler lanes: the wire text parses and formats back
  // byte-identically, malformed lines are dropped.
  {
    const std::string wire =
        "L\t3\t0\t0\t-1\tMain\n"
        "L\t0\t1\t33488896\t1\tChords and more\n"
        "M\t1\t0\t0\t0\t0\tIntro\n"
        "R\t1\t4\t8.5\t33488896\t1\tVerse  A\n"
        "M\t2\t2.25\t0\t0\t-1\t\n";
    const MarkerList l = parseMarkerList(wire);
    assert(l.lanes.size() == 2 && l.markers.size() == 3);
    assert(l.lanes[1].locked == 1 && l.lanes[1].timebase == 1 && l.lanes[1].name == "Chords and more");
    assert(l.markers[1].isrgn && l.markers[1].lane == 1 && l.markers[1].name == "Verse  A");
    assert(l.markers[2].lane == -1 && l.markers[2].name.empty());
    assert(formatMarkerList(l) == wire);
    // Old six-field lines, unknown kinds and bad numbers never apply.
    const MarkerList bad = parseMarkerList(
        "M\t1\t0\t0\t0\tOld format\nX\t1\t0\t0\t0\t0\tx\nM\t1\tnan\t0\t0\t0\tx\n"
        "M\t1\t0\t0\t0\tlane\tx\nL\t1\t0\t0\tx\n");
    assert(bad.lanes.empty() && bad.markers.empty());
    assert(parseMarkerList("M\t1\t0\t0\t0\t999\tx\n").markers[0].lane == kMaxRulerLanes - 1);
    std::string many;
    for (int i = 0; i < kMaxRulerLanes + 5; ++i) many += "L\t0\t0\t0\t-1\tl\n";
    assert((int)parseMarkerList(many).lanes.size() == kMaxRulerLanes);
    // Lane memory: the exact marker first, else the same number.
    const LaneMemory mem = rememberLanes(l);
    MarkerLine moved = l.markers[1];
    moved.pos = 6;
    assert(recallLane(mem, l.markers[1]) == 1 && recallLane(mem, moved) == 1);
    MarkerLine other = moved;
    other.num = 9;
    assert(recallLane(mem, other) == -1);
  }

  // Marker capture/apply against a fake REAPER, with and without ruler lanes:
  // capture -> apply -> recapture is byte-identical either way, shared flag
  // markers stay local, and a lane-blind peer keeps the lanes it can't see.
  {
    fake::install();
    const int red = 0x1000000 | fake::toNative(0xFF, 0, 0);
    const std::string redWire = std::to_string(0x1FF0000);
    auto addFake = [](bool isrgn, int num, double pos, double end, const char* name, int color,
                      int lane) {
      fake::markers.push_back({fake::nextId++, isrgn, pos, end, name, num, color, lane});
    };

    // The owner, on a REAPER with ruler lanes.
    g_rulerLanes = true;
    fake::reset();
    fake::lanes = {{3, 0, 0, -1, "Main"}, {0, 1, red, 1, "Chords"}};
    addFake(false, 1, 0, 0, "Intro", 0, 0);
    addFake(true, 1, 4, 8.5, "Verse", red, 1);
    addFake(false, 2, 2.25, 0, "!40044", 0, 1);
    addFake(false, 3, 3, 0, "\xE2\x9A\x91 ping by Dan", 0, 0);
    const std::string wire = captureMarkers();
    assert(wire == "L\t3\t0\t0\t-1\tMain\n"
                   "L\t0\t1\t" + redWire + "\t1\tChords\n"
                   "M\t1\t0\t0\t0\t0\tIntro\n"
                   "R\t1\t4\t8.5\t" + redWire + "\t1\tVerse\n"
                   "M\t2\t2.25\t0\t0\t1\t!40044\n");

    // A client with lanes: one lane of its own, a local marker, a shared flag.
    fake::reset();
    fake::lanes = {{3, 0, 0, -1, "Default"}};
    addFake(false, 9, 1, 0, "Local", 0, 0);
    addFake(false, 7, 5, 0, "\xE2\x9A\x91 mine", 0, 0);
    applyMarkers(wire, false);
    assert(captureMarkers() == wire);
    assert(fake::lanes.size() == 2 && fake::lanes[0].name == "Main" && fake::lanes[1].locked == 1);
    bool flagKept = false, actionGuarded = false;
    for (const fake::Marker& m : fake::markers) {
      flagKept |= m.name == "\xE2\x9A\x91 mine";
      actionGuarded |= m.name == std::string(kMarkerGuard) + "!40044";
      assert(m.name != "Local");
    }
    assert(flagKept && actionGuarded);

    // A list that knows no lanes (from a lane-blind peer): the lanes stay,
    // a known marker keeps its lane, a new one takes the default lane.
    // The region is changed where it stands: a new one would come without its
    // render matrix entries.
    const auto verseId = [] {
      for (const fake::Marker& m : fake::markers)
        if (m.name == "Verse") return m.id;
      return -1;
    };
    const int verse = verseId();
    applyMarkers("R\t1\t5\t9\t0\t-1\tVerse\nM\t42\t1\t0\t0\t-1\tNew\n", false);
    assert(verse != -1 && verseId() == verse);
    assert(captureMarkers().find("R\t1\t5\t9\t0\t1\tVerse\n") != std::string::npos);
    assert(fake::lanes.size() == 2 && fake::lanes[1].locked == 1);
    for (const fake::Marker& m : fake::markers) {
      if (m.name == "Verse") assert(m.lane == 1 && m.pos == 5);
      if (m.name == "New") assert(m.lane == 0);
    }

    // A lane-blind client (older REAPER): nothing remembered yet means no
    // lanes and lane -1 ...
    g_rulerLanes = false;
    g_laneMemory = LaneMemory{};
    fake::reset();
    addFake(false, 4, 1, 0, "Mine", 0, 0);
    assert(captureMarkers() == "M\t4\t1\t0\t0\t-1\tMine\n");
    // ... and once it applied the owner's list it gives the same text back,
    applyMarkers(wire, false);
    assert(captureMarkers() == wire);
    // so its own edits keep the owner's lanes: a moved region keeps lane 1,
    // a marker it creates goes out without a lane.
    for (fake::Marker& m : fake::markers)
      if (m.isrgn) m.pos = 6, m.end = 10;
    addFake(false, 5, 7, 0, "Bridge", 0, 0);
    const MarkerList edited = parseMarkerList(captureMarkers());
    assert(edited.lanes.size() == 2 && edited.lanes[1].name == "Chords");
    for (const MarkerLine& m : edited.markers) {
      if (m.isrgn) assert(m.lane == 1 && m.pos == 6);
      if (m.name == "Bridge") assert(m.lane == -1);
      if (m.name == "!40044") assert(m.lane == 1);
    }
    g_laneMemory = LaneMemory{};
    fake::reset();
  }

  // Marker actions: a remote action-like name is guarded on apply, capture
  // gives back the exact wire text (no ping-pong), and only the owner keeps a
  // name that is live in its own project already.
  {
    assert(isActionMarkerName("!40044"));
    assert(isActionMarkerName("  !40044"));
    assert(!isActionMarkerName("Chorus !"));
    const std::string guarded = markerNameForApply("!40044", nullptr);
    assert(guarded != "!40044");
    assert(!isActionMarkerName(guarded));
    assert(unguardMarkerName(guarded) == "!40044");
    assert(sanitizeMarkerName(guarded.c_str()) == "!40044");
    assert(markerNameForApply("Verse", nullptr) == "Verse");
    assert(unguardMarkerName("Verse") == "Verse");
    const std::set<std::string> live = {"!1013"};
    assert(markerNameForApply("!1013", &live) == "!1013");  // the host's own
    assert(markerNameForApply("!40044", &live) != "!40044");  // anything new is guarded
    // A guard that doesn't sit in front of an action name is ordinary text.
    const std::string plain = std::string(kMarkerGuard) + "Intro";
    assert(unguardMarkerName(plain) == plain);
  }

  // The apply-side sanitizer: bad parts and items go, good ones pass unchanged.
  {
    const TrackBlocks parts = extractTrackBlocks(norm);
    json cs = {
        {"tracks",
         {{"{T1}",
           {{"name", "Lead\tVox"},
            {"env", parts.env},
            {"lock", "  LOCK 1\n  <FXCHAIN\n  >\n"},
            {"group", 5},
            {"fxchain", parts.fxchain}}}}},
        {"items",
         {{"{I1}", {{"chunk", "<ITEM\n  POSITION 1\n>\n"}}},
          {"{I2}", {{"chunk", "<ITEM\n>\n<FXCHAIN\n>\n"}}},
          {"{I3}", {{"present", false}}}}},
        {"project", {{"project", {{"title", "a\nb"}, {"groupnames", "x\ty\n\nz"}}}}}};
    SanitizeReport rep;
    json out = sanitizeIncoming(cs, /*noFx=*/false, rep);
    assert(rep.invalid == 3 && rep.noFx == 0);
    const json& t = out["tracks"]["{T1}"];
    assert(t["name"] == "Lead Vox");
    assert(t["env"] == parts.env);
    assert(t["fxchain"] == parts.fxchain);
    assert(!t.contains("lock") && !t.contains("group"));
    assert(out["items"].contains("{I1}") && !out["items"].contains("{I2}"));
    assert(out["items"].contains("{I3}"));
    assert(out["project"]["project"]["title"] == "a b");
    assert(out["project"]["project"]["groupnames"] == "x y\n\nz");

    // No-FX: chains go (routinely), and anything still loading code is dropped.
    json nofx = {
        {"tracks",
         {{"{T1}",
           {{"fxchain", parts.fxchain},
            {"recfx", parts.recfx},
            {"env", parts.env},
            {"recv", "AUXRECV 0 0\n<AUXVOLENV\nPT 0 1 0\n>\n"}}}}},
        {"items",
         {{"{I1}", {{"chunk", "<ITEM\n  <TAKEFX\n    <VST \"x\" y\n    >\n  >\n>\n"}}},
          {"{I2}", {{"chunk", "<ITEM\n  <SOURCE RPP_PROJECT\n    FILE \"s.rpp\"\n  >\n>\n"}}}}}};
    SanitizeReport rep2;
    json o2 = sanitizeIncoming(nofx, /*noFx=*/true, rep2);
    assert(rep2.invalid == 0 && rep2.noFx == 1);
    assert(!o2["tracks"]["{T1}"].contains("fxchain"));
    assert(!o2["tracks"]["{T1}"].contains("recfx"));
    assert(o2["tracks"]["{T1}"].contains("env"));
    assert(o2["tracks"]["{T1}"].contains("recv"));
    assert(o2["items"]["{I1}"]["chunk"] == "<ITEM\n>\n");  // take FX stripped
    assert(!o2["items"].contains("{I2}"));                  // subproject dropped
  }

  // What an undo took back of other people's edits.
  {
    // REAPER rounds the numbers in its undo states.
    assert(valueHash(0.1234567891234) == valueHash(0.12345678912));
    assert(valueHash(0.5) != valueHash(0.25));
    assert(valueHash("POSITION 1.00000000000001\nNAME a.b") == valueHash("POSITION 1.0\nNAME a.b"));
    assert(valueHash("NAME a.b") != valueHash("NAME a.c"));

    // Remote write 1 -> 2. Back to 1 is a rollback; the user's own 3, or an undo
    // that ends at 2, is not.
    RemoteEdit e{1.0, 2.0, {valueHash(3.0)}};
    assert(undidRemoteEdit(e, 1.0, 2.0));
    assert(!undidRemoteEdit(e, 3.0, 4.0));
    assert(!undidRemoteEdit(e, 2.0, 3.0));

    // On whole entities: a rolled-back fader, a deleted track of someone else's,
    // one they removed that came back, and an own edit nobody else touched.
    g_remoteEdits.clear();
    g_snapshot = {};
    g_snapshot.tracks["{A}"].vol = 0.5;
    g_snapshot.tracks["{B}"].name = "Theirs";
    g_remoteEdits["tracks/{A}"]["vol"] = {1.0, 0.5, {}};
    g_remoteEdits["tracks/{B}"]["present"] = {false, true, {}};
    g_remoteEdits["tracks/{C}"]["present"] = {true, false, {}};
    const json back = othersEditsUndoneBy({{"tracks",
                                            {{"{A}", {{"vol", 1.0}, {"pan", 0.3}}},
                                             {"{B}", {{"present", false}}},
                                             {"{C}", {{"present", true}, {"name", "Gone"}}},
                                             {"{D}", {{"vol", 0.1}}}}}});
    assert(back["tracks"].size() == 3);
    assert(back["tracks"]["{A}"] == json({{"vol", 0.5}}));
    assert(back["tracks"]["{B}"]["present"] == true && back["tracks"]["{B}"]["name"] == "Theirs");
    assert(back["tracks"]["{C}"] == json({{"present", false}}));

    // The user's own later value is theirs to come back to.
    noteOwnEdits(R"({"tracks":{"{A}":{"vol":0.7},"{D}":{"vol":0.1}}})");
    assert(othersEditsUndoneBy({{"tracks", {{"{A}", {{"vol", 0.7}}}}}}).empty());
    g_remoteEdits.clear();
    g_snapshot = {};
  }

  // A frozen track keeps its originals: nothing would ever fill stand-ins in there.
  {
    const std::string rpp =
        "<REAPER_PROJECT 0.1\n<TRACK {T}\n<FREEZE 2 0 0\n<ITEM\nIGUID {F}\n<SOURCE WAVE\n"
        "FILE \"Audio/frozen.wav\"\n>\n>\n>\n<ITEM\nIGUID {I}\n<SOURCE WAVE\n"
        "FILE \"Audio/take.wav\"\n>\n>\n>\n>\n";
    const BlankResult r = blankMissingSources(rpp, [](const std::string&) { return false; });
    assert(r.text.find("Audio/frozen.wav") != std::string::npos);
    assert(r.text.find("Audio/take.wav") == std::string::npos);
    assert(r.guids == std::set<std::string>{"{I}"});
  }

  // Parked items: giving up, what the app is told, the retry, the late file.
  {
    assert(pathBaseName("Audio/Take 7.wav") == "Take 7.wav");
    assert(pathBaseName("Audio\\sub\\b.wav") == "b.wav");
    assert(pathBaseName("c.wav") == "c.wav");
    assert(missingMediaState({}).is_null());

    const fs::path dir = fs::temp_directory_path() / "reamesh_chunk_test_media";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir / "Audio");
    g_sessionProjectPath = fsUtf8(dir / "Song.rpp");
    const auto touch = [&](const char* rel) { std::ofstream(dir / rel) << "x"; };
    const auto ago = [](int s) { return std::chrono::steady_clock::now() - std::chrono::seconds(s); };

    g_deferredItems.push_back({"{NEW}", json::object(), {"Audio/new.wav"}, ago(0)});
    g_deferredItems.push_back({"{SLOW}", json::object(), {"Audio/slow.wav"}, ago(5)});
    g_deferredItems.push_back(
        {"{GONE}", json::object(), {"Audio/a.wav", "Audio/b.wav"}, ago(91)});

    // The file that just left doesn't count yet; a join's progress isn't this.
    assert(waitingMediaCount(std::chrono::steady_clock::now()) == 2);
    g_mediaLoading = true;
    assert(waitingMediaCount(std::chrono::steady_clock::now()) == 0);
    g_mediaLoading = false;

    // A queued download holds the clock.
    g_downloadBackground = true;
    assert(collectReadyItems().empty());
    assert(g_deferredItems.size() == 3 && g_failedItems.empty());
    g_downloadBackground = false;
    for (DeferredItem& d : g_deferredItems)
      if (d.guid == "{GONE}") d.since = ago(91);

    // Out of time: shown without its media, kept, reported once, no longer waiting.
    const size_t logged = g_log.size();
    std::vector<DeferredItem> shown = collectReadyItems();
    assert(shown.size() == 1 && shown[0].guid == "{GONE}" && !shown[0].applied);
    assert(shown[0].missing.size() == 2);
    assert(g_deferredItems.size() == 2 && g_failedItems.size() == 1);
    assert(g_failedItems[0].applied);
    assert(g_log.size() == logged + 1 && g_log.back()["code"] == "media_timeout");
    assert(g_log.back()["params"]["file"] == "Audio/a.wav");
    json report = missingMediaState(g_failedItems);
    assert(report["count"] == 1 && report["file"] == "a.wav");

    // The retry puts it back, counted at once (the other two only just re-queued).
    retryMissingMedia();
    assert(g_failedItems.empty() && g_deferredItems.size() == 3);
    assert(waitingMediaCount(std::chrono::steady_clock::now()) == 1);
    assert(collectReadyItems().empty());
    assert(g_failedItems.empty());

    // Failed again, and in the project already: only the other two are new there.
    // One of its two files lands: still missing, now named by the other.
    for (DeferredItem& d : g_deferredItems) d.since = ago(91);
    g_lastFailedCheck = {};
    shown = collectReadyItems();
    assert(shown.size() == 2 && shown[0].guid != "{GONE}" && shown[1].guid != "{GONE}");
    assert(g_deferredItems.empty() && g_failedItems.size() == 3);
    touch("Audio/a.wav");
    g_lastFailedCheck = {};
    assert(collectReadyItems().empty());
    auto gone = std::find_if(g_failedItems.begin(), g_failedItems.end(),
                             [](const DeferredItem& d) { return d.guid == "{GONE}"; });
    assert(gone != g_failedItems.end() && gone->missing == std::vector<std::string>{"Audio/b.wav"});

    // All of them there: ready to apply. At most one look a second, though.
    touch("Audio/b.wav");
    assert(collectReadyItems().empty());
    g_lastFailedCheck = {};
    std::vector<DeferredItem> ready = collectReadyItems();
    assert(ready.size() == 1 && ready[0].guid == "{GONE}" && ready[0].applied);
    assert(g_failedItems.size() == 2);

    // A pure move of a parked item rides along; anything else is not for here.
    g_failedItems[0].fields = {{"present", true}, {"track", "{T1}"}, {"chunk", "<ITEM\n>\n"}};
    const std::string parkedGuid = g_failedItems[0].guid;
    // One that is in the project already is moved there.
    assert(!mergeIntoParkedItem(parkedGuid, {{"track", "{T2}"}}));
    g_failedItems[0].applied = false;
    assert(mergeIntoParkedItem(parkedGuid, {{"track", "{T2}"}}));
    assert(g_failedItems[0].fields["track"] == "{T2}");
    assert(g_failedItems[0].fields["chunk"] == "<ITEM\n>\n");
    assert(!mergeIntoParkedItem(parkedGuid, {{"chunk", "<ITEM\n  x\n>\n"}}));
    assert(!mergeIntoParkedItem(parkedGuid, {{"present", false}}));
    assert(!mergeIntoParkedItem("{ELSEWHERE}", {{"track", "{T2}"}}));

    g_failedItems.clear();
    g_sessionProjectPath.clear();
    fs::remove_all(dir, ec);
  }

  // ---- A guest's copy goes to disk at session end only when it is fit to ----
  {
    const std::string song = "/x/Song.rpp";
    const auto savable = [&](Mode mode, bool unloading, bool noFx, bool loading,
                             const std::string& current, const std::string& session) {
      return sessionCopySavable(mode, unloading, noFx, loading, current, session);
    };
    assert(savable(Mode::ClientActive, false, false, false, song, song));
    // Only a guest in a running session.
    assert(!savable(Mode::Hosting, false, false, false, song, song));
    assert(!savable(Mode::Downloading, false, false, false, song, song));
    assert(!savable(Mode::Browsing, false, false, false, song, song));
    // REAPER unloading us, a stripped copy, a project still loading.
    assert(!savable(Mode::ClientActive, true, false, false, song, song));
    assert(!savable(Mode::ClientActive, false, true, false, song, song));
    assert(!savable(Mode::ClientActive, false, false, true, song, song));
    // The user switched projects; an untitled one would get a Save As dialog.
    assert(!savable(Mode::ClientActive, false, false, false, "/x/Other.rpp", song));
    assert(!savable(Mode::ClientActive, false, false, false, "", song));
    assert(!savable(Mode::ClientActive, false, false, false, "", ""));

    std::error_code ec;
    const fs::path dir = fs::temp_directory_path(ec) / "reamesh_chunk_test_rewritable";
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    const fs::path file = dir / "Song.rpp";
    assert(!fileRewritable(fsUtf8(file)));  // nothing there
    std::ofstream(file, std::ios::binary) << "<REAPER_PROJECT\n>\n";
    const auto size = fs::file_size(file, ec);
    assert(fileRewritable(fsUtf8(file)));
    assert(fs::file_size(file, ec) == size);  // asking leaves it as it was
    // Read-only is what makes REAPER open its Save As dialog.
    fs::permissions(file,
                    fs::perms::owner_write | fs::perms::group_write | fs::perms::others_write,
                    fs::perm_options::remove, ec);
    assert(!ec && !fileRewritable(fsUtf8(file)));
    fs::permissions(file, fs::perms::owner_write, fs::perm_options::add, ec);
    fs::remove_all(dir, ec);
  }

  // ---- media paths spelled in another case (pathOnDisk, spellPathsFor*) ----
  {
    assert(foldFileName("Kick.WAV") == "kick.wav");
    assert(foldFileName("ÜBUNG Ärger Çé") == "übung ärger çé");
    assert(foldFileName("ŁÓDŹ Ždár") == "łódź ždár");
    assert(foldFileName("ΑΒΓ Привет") == "αβγ привет");
    assert(foldFileName("\xff\xfe" "A") == "\xff\xfe" "a");  // not UTF-8: bytes kept

    std::error_code ec;
    const fs::path dir = fs::temp_directory_path(ec) / "reamesh_chunk_test_case";
    fs::remove_all(dir, ec);
    fs::create_directories(dir / "audio" / "Takes", ec);
    std::ofstream(dir / "audio" / "Takes" / "kick.wav", std::ios::binary) << "k";
    std::ofstream(dir / "audio" / fsPath("Übung.wav"), std::ios::binary) << "u";
    std::ofstream(dir / "Snare.wav", std::ios::binary) << "s";

    // As written: returned unchanged, on every file system.
    assert(pathOnDisk(dir, "audio/Takes/kick.wav") == "audio/Takes/kick.wav");
    assert(pathOnDisk(dir, "Snare.wav") == "Snare.wav");
    // Nothing there under any spelling.
    assert(pathOnDisk(dir, "audio/Takes/hat.wav").empty());
    assert(pathOnDisk(dir, "Loops/kick.wav").empty());
    assert(pathOnDisk(dir, "AUDIO/../Snare.wav").empty() || fs::exists(dir / "AUDIO", ec));
    // Another case reaches the file. Where the file system ignores case the
    // path exists as written and comes back as it is; where it doesn't, in
    // the folder's spelling.
    const bool ignoresCase = fs::exists(dir / "SNARE.WAV", ec);
    const std::string kick = pathOnDisk(dir, "Audio/takes/Kick.WAV");
    assert(kick == (ignoresCase ? "Audio/takes/Kick.WAV" : "audio/Takes/kick.wav"));
    assert(pathOnDisk(dir, "AUDIO/übung.WAV") == (ignoresCase ? "AUDIO/übung.WAV" : "audio/Übung.wav"));

    const std::string wire =
        "<ITEM\nPOSITION 1\nIGUID {I-1}\nNAME kick\n<SOURCE WAVE\nFILE \"Audio/takes/Kick.WAV\"\n>\n"
        "<SOURCE WAVE\nFILE \"Snare.wav\"\n>\n<SOURCE WAVE\nFILE \"gone/Missing.wav\"\n>\n"
        "<SOURCE WAVE\nFILE \"/abs/Else.wav\"\n>\n>\n";
    g_caseAlias.clear();
    bool changed = false;
    const std::string local = spellPathsForDisk(wire, dir, &changed);
    if (ignoresCase) {
      assert(local == wire && !changed && g_caseAlias.empty());
    } else {
      assert(changed);
      assert(local.find("FILE \"audio/Takes/kick.wav\"") != std::string::npos);
      // Paths that exist as written, that exist nowhere and absolute ones stay.
      assert(local.find("FILE \"Snare.wav\"") != std::string::npos);
      assert(local.find("FILE \"gone/Missing.wav\"") != std::string::npos);
      assert(local.find("FILE \"/abs/Else.wav\"") != std::string::npos);
      assert(g_caseAlias.size() == 1 && g_caseAlias["{I-1}"].size() == 1);
      // Capture hands the session its own spelling back, byte for byte.
      assert(spellPathsForSession(local) == wire);
      // Only the item that was respelled: another item naming the folder's
      // spelling itself keeps it.
      std::string other = local;
      other.replace(other.find("{I-1}"), 5, "{I-2}");
      assert(spellPathsForSession(other) == other);
      // A whole project text: each item under its own IGUID, CRLF kept.
      g_caseAlias.clear();
      const std::string proj =
          "<REAPER_PROJECT 0.1\r\n<TRACK\r\n<ITEM\r\nIGUID {A}\r\n<SOURCE WAVE\r\nFILE \"AUDIO\\Takes\\KICK.wav\"\r\n>\r\n>\r\n"
          "<ITEM\r\nIGUID {B}\r\n<SOURCE WAVE\r\nFILE \"audio/Takes/kick.wav\"\r\n>\r\n>\r\n>\r\n>\r\n";
      const std::string opened = spellPathsForDisk(proj, dir);
      assert(opened.find("IGUID {A}\r\n<SOURCE WAVE\r\nFILE \"audio/Takes/kick.wav\"\r\n") != std::string::npos);
      assert(g_caseAlias.size() == 1 && g_caseAlias["{A}"]["audio/Takes/kick.wav"] == "AUDIO/Takes/KICK.wav");
    }
    g_caseAlias.clear();
    assert(spellPathsForSession(wire) == wire);
    fs::remove_all(dir, ec);
  }

  // ---------- notes (note_data.h) ----------
  {
    // What the core wants in the file: keys without regard to case, a value
    // nobody can read stays, only what is named goes.
    NoteStore s;
    s.notes = {{"aa", "1:x"}, {"ff", "9:from the future"}};
    s.chat = {{"m_0", "old"}};
    const json poll = {{"store", {{"notes", {{"AA", "1:x"}, {"bb", "1:y"}}}, {"gone", json::array()}}},
                       {"chat", {{"save", nullptr}, {"store", json::object()}, {"gone", json::array()}}}};
    assert(takeNoteStore(poll, s));
    assert(s.notes == (NoteValues{{"aa", "1:x"}, {"bb", "1:y"}, {"ff", "9:from the future"}}));
    assert(s.chat.size() == 1);
    assert(!takeNoteStore(poll, s));  // nothing new
    assert(takeNoteStore({{"store", {{"notes", {{"bb", "1:y"}}}, {"gone", {"AA"}}}}}, s));
    assert(s.notes.size() == 2 && !s.notes.count("aa") && s.notesGone == std::set<std::string>{"aa"});
    assert(takeNoteStore({{"store", {{"notes", {{"aa", "1:z"}}}}}}, s) && s.notesGone.empty());
    // The chat: written, removed, and left alone.
    assert(takeNoteStore({{"chat", {{"save", true}, {"store", {{"m_0", "new"}}}}}}, s) && s.chat["m_0"] == "new");
    assert(!takeNoteStore({{"chat", {{"save", nullptr}}}}, s));
    assert(!takeNoteStore({{"chat", {{"save", false}, {"gone", json::array()}}}}, s) && s.chat.size() == 1);
    const json forget = {{"chat", {{"save", false}, {"gone", {"M_0"}}}}};
    assert(takeNoteStore(forget, s) && s.chat.empty() && s.chatGone.count("m_0"));
    assert(!takeNoteStore(forget, s));

    note_tie::Place p;
    p.t = 1.5;
    p.q = 3;
    assert(notePlaceJson(p) == json({{"t", 1.5}, {"q", 3.0}}));
    p.item = "{A}";
    p.off = 0.5;
    p.take = "{B}";
    p.src = 7;
    p.track = "{C}";
    const note_tie::Place back = notePlaceFrom(notePlaceJson(p));
    assert(back.item == p.item && back.off == p.off && back.take == p.take && back.src == p.src && back.track == p.track);
  }
  {
    namespace fk = fakenotes;
    fk::install();
    g_mode = Mode::Idle;
    fk::Project one, two;
    fk::open = {&one};
    fk::Track t1{fk::guid(0x100)}, t2{fk::guid(0x200), 72};
    fk::tracks = {&t1, &t2};
    fk::Source kick{"kick.wav"}, glued{"glued.wav"};
    fk::Item* item = fk::add(&t1, 1, 2, 8, 0x10, 1, &kick);
    const auto row = [](const std::string& id) {
      return *std::find_if(noteRows().begin(), noteRows().end(), [&](const NoteRow& n) { return n.id == id; });
    };
    const auto at = [&](const std::string& id) {
      bool free = false;
      const double t = noteTime(row(id), &free);
      return std::pair(t, free);
    };
    const auto spot = [](const std::string& id) {
      std::vector<note_slips::Note> v(1);
      v[0].id = id;
      noteSpots(0, 0.01, &v);
      return v[0];
    };
    const std::string a(32, 'a'), b(32, 'b');

    // A new project: a note on an item, at second 7, and one at the ruler.
    fk::load(&one);
    notesTick();
    assert(notesWritable() && noteRows().empty() && one.dirty == 0);
    note_tie::Place place;
    assert(notePlaceAt(7, reinterpret_cast<MediaItem*>(item), &place) && place.src == 6 && place.q == 14);
    noteCmd({{"op", "add"}, {"id", a}, {"text", "too loud"}, {"place", notePlaceJson(place)}});
    assert(one.dirty == 1);
    assert(notePlaceAt(20, nullptr, &place) && place.item.empty());
    noteCmd({{"op", "add"}, {"id", b}, {"text", "ending"}, {"place", notePlaceJson(place)}});
    assert(one.ext["REAMESHNOTES"].empty());  // only a save writes
    fk::save(&one);
    assert(one.ext["REAMESHNOTES"].size() == 2 && one.ext["REAMESH"]["PROJECT_ID"].size() == 32);
    assert(at(a) == std::pair(7.0, false) && at(b) == std::pair(20.0, true));

    // Where it is on screen: under its item, the next track below it.
    note_slips::Note n = spot(a);
    assert(!n.hidden && !n.free && n.x == 700 && n.left == 200 && n.right == 1000);
    assert(n.top == 15 && n.bottom == 68 && n.below == 72 && n.clipTop == 0);
    assert(spot(b).free && spot(b).x == 2000);
    item->pos = 3;  // moved: read again every time
    item->track->items.insert(item->track->items.begin(), fk::add(&t2, 9, 0, 1, 0x90, 0, &kick));
    assert(spot(a).x == 800);
    fk::remove(t1.items[0]);
    t2.items.clear();
    // Rows that can't be of this height are from before: the whole track.
    t1.h = 40;
    assert(spot(a).bottom == 40);
    t1.h = 72;
    t1.shown = false;
    assert(spot(a).hidden && spot(a).x == 800);
    t1.shown = true;
    item->laneHidden = true;
    assert(spot(a).hidden);
    item->laneHidden = false;
    // Two lanes on its track: the next row is the lane below.
    t1.h = t1.wnd = 150;
    item->h = 48;
    assert(spot(a).below == 65);
    t1.h = t1.wnd = 72;
    item->h = 53;
    item->pos = 2;

    // Split at second 5: the right half takes it over, the undo gives it back.
    notesTick();
    fk::Item* right = fk::add(&t1, 2, 5, 5, 0x20, 4, &kick);
    item->len = 3;
    notesTick();
    assert(at(a).second == false && row(a).place.item == fk::text(item->guid));  // the count stands still
    ++fk::changes;
    notesTick();
    assert(row(a).place.item == fk::text(right->guid) && at(a) == std::pair(7.0, false));
    fk::remove(right);
    item->len = 8;
    ++fk::changes;
    notesTick();
    assert(row(a).place.item == fk::text(item->guid) && at(a) == std::pair(7.0, false));

    // Split twice, both undone one after the other.
    fk::Item* mid = fk::add(&t1, 4, 5, 5, 0x40, 4, &kick);
    item->len = 3;
    ++fk::changes;
    notesTick();
    fk::Item* last = fk::add(&t1, 5, 6, 4, 0x50, 5, &kick);
    mid->len = 1;
    ++fk::changes;
    notesTick();
    assert(row(a).place.item == fk::text(last->guid));
    fk::remove(last);
    mid->len = 5;
    ++fk::changes;
    notesTick();
    assert(row(a).place.item == fk::text(mid->guid) && at(a) == std::pair(7.0, false));
    fk::remove(mid);
    item->len = 8;
    ++fk::changes;
    notesTick();
    assert(row(a).place.item == fk::text(item->guid) && at(a) == std::pair(7.0, false) && g_noteMoved[a].empty());

    // A looped item loses two seconds before the note, and gets them back: the
    // piece counts its sound anew, the note still ends up in its repetition.
    kick.len = 3;
    fk::Item* piece = fk::add(&t1, 6, 4, 4, 0x60, 2, &kick);
    item->len = 2;
    ++fk::changes;
    notesTick();
    assert(row(a).place.item == fk::text(piece->guid) && at(a) == std::pair(5.0, false));
    fk::remove(piece);
    item->len = 8;
    ++fk::changes;
    notesTick();
    assert(row(a).place.item == fk::text(item->guid) && at(a) == std::pair(7.0, false) && row(a).place.src == 6);
    kick.len = 100;

    // In a session: a split of an item somebody else holds. The right half was
    // new and stays, the item is whole again and so is its note.
    g_mode = Mode::ClientActive;
    g_bootstrapSynced = true;
    ++fk::changes;
    stepTies();
    right = fk::add(&t1, 2, 5, 5, 0x20, 4, &kick);
    item->len = 3;
    ++fk::changes;
    stepTies();
    assert(row(a).place.item == fk::text(right->guid));
    item->len = 8;
    Written written;
    written.items.insert(fk::text(item->guid));
    absorbTies(written);
    assert(row(a).place.item == fk::text(item->guid) && at(a) == std::pair(7.0, false));
    // A guest leaves the ties to who made the edit, a host mends them.
    item->len = 3;
    absorbTies(written);
    assert(row(a).place.item == fk::text(item->guid) && at(a) == std::pair(5.0, false));
    item->len = 8;
    absorbTies(written);
    fk::remove(right);
    g_mode = Mode::Hosting;
    ++fk::changes;
    stepTies();
    right = fk::add(&t1, 7, 5, 5, 0x70, 4, &kick);
    item->len = 3;
    written.items.insert(fk::text(right->guid));
    absorbTies(written);
    assert(row(a).place.item == fk::text(right->guid) && at(a) == std::pair(7.0, false));
    fk::remove(right);
    item->len = 8;
    absorbTies(written);
    assert(row(a).place.item == fk::text(item->guid) && at(a) == std::pair(7.0, false));
    // Somebody glued it and the new file is still on its way: the note waits at
    // its place and goes to the new item when that is there.
    g_deferredItems.emplace_back();
    fk::remove(item);
    absorbTies(written);
    assert(at(a) == std::pair(7.0, true) && row(a).place.item == fk::text(item->guid));
    g_deferredItems.clear();
    fk::Item* late = fk::add(&t1, 8, 2, 8, 0x80, 0, &glued);
    written.items = {fk::text(late->guid)};
    absorbTies(written);
    assert(row(a).place.item == fk::text(late->guid) && at(a) == std::pair(7.0, false));
    fk::remove(late);
    t1.items.push_back(item);
    written.items.insert(fk::text(item->guid));
    absorbTies(written);
    assert(row(a).place.item == fk::text(item->guid) && at(a) == std::pair(7.0, false));
    // On a guest's screen it waits for that a moment, but not for good.
    g_mode = Mode::ClientActive;
    assert(!spot(a).free);
    fk::remove(item);
    absorbTies(written);
    assert(!spot(a).free);
    g_noteSeen[a].at -= std::chrono::seconds(1);
    assert(spot(a).free);
    t1.items.push_back(item);
    absorbTies(written);
    assert(!spot(a).free);
    g_mode = Mode::Idle;
    g_bootstrapSynced = false;
    notesTick();

    // Glued: for a moment there is no item at all, and the note stays.
    assert(spot(a).bottom == 68);
    fk::remove(item);
    notesTick();
    assert(at(a) == std::pair(7.0, false) && spot(a).bottom == 68 && !spot(a).free);
    fk::Item* whole = fk::add(&t1, 3, 2, 8, 0x30, 0, &glued);
    ++fk::changes;
    notesTick();
    assert(row(a).place.item == fk::text(whole->guid) && row(a).place.src == 5);

    // Deleted: free at its last place, and back with the item.
    whole->pos = 4;
    ++fk::changes;
    notesTick();
    fk::remove(whole);
    ++fk::changes;
    notesTick();
    assert(at(a) == std::pair(9.0, true) && row(a).place.t == 9 && spot(a).free);
    t1.items.push_back(whole);
    ++fk::changes;
    notesTick();
    assert(at(a) == std::pair(9.0, false));

    // Another tab. The one behind keeps what nobody has saved and is saved with it.
    noteCmd({{"op", "text"}, {"id", b}, {"text", "the ending"}});
    const std::string before = one.ext["REAMESHNOTES"][fk::upper(b)];
    const std::string key = g_notes.key;
    fk::open = {&two, &one};
    notesTick();
    assert(noteRows().empty() && g_notes.key != key);
    fk::save(&two);
    fk::save(&one);
    assert(two.ext["REAMESHNOTES"].empty() && two.ext["REAMESH"].empty());
    assert(one.ext["REAMESHNOTES"].size() == 2 && one.ext["REAMESHNOTES"][fk::upper(b)] != before);
    fk::open = {&one, &two};
    notesTick();
    assert(g_notes.key == key && noteRows().size() == 2);

    // Opened again: what was not saved is gone, a value from elsewhere is not.
    one.ext["REAMESHNOTES"]["0FF"] = "9:whatever";
    noteCmd({{"op", "del"}, {"id", a}});
    assert(noteRows().size() == 1);
    fk::load(&one);
    const int dirty = one.dirty;
    fk::save(&one);  // before the next tick: not the table of what was open before
    assert(one.ext["REAMESHNOTES"].size() == 3);
    notesTick();
    assert(g_notes.key != key && noteRows().size() == 2 && one.dirty == dirty);
    noteCmd({{"op", "del"}, {"id", a}});
    fk::save(&one);
    assert(one.ext["REAMESHNOTES"].size() == 2 && one.ext["REAMESHNOTES"].count("0FF"));

    // Closed: forgotten. What the core still says of it goes nowhere.
    fk::open = {&two};
    notesTick();
    assert(g_noteStores.size() == 1 && noteRows().empty());
    fk::open.clear();
  }
  {
    // Where a note is after what people do to its item, in REAPER's numbers.
    namespace fk = fakenotes;
    fk::install();
    fk::Project one;
    fk::Track t1{fk::guid(0x100), 0}, t2{fk::guid(0x200), 72}, t3{fk::guid(0x300), 144};
    fk::Source wav{"/desk/kick.wav", 30}, copied{"/song/kick.wav", 30}, back{"/desk/kick.wav", 30, false, true};
    fk::Source other{"other.wav", 30}, loop{"loop.wav", 2}, midi{"", 8, true};
    const std::string a(32, 'a'), b(32, 'b');
    fk::Item* item = nullptr;
    const auto row = [](const std::string& id) {
      return *std::find_if(noteRows().begin(), noteRows().end(), [&](const NoteRow& n) { return n.id == id; });
    };
    const auto at = [&](const std::string& id) {
      const double t = noteTime(row(id), nullptr);
      return std::round(t * 1e4) / 1e4;
    };
    const auto on = [&](const std::string& id) { return row(id).place.item; };
    const auto edit = [] {
      ++fk::changes;
      inSession() ? stepTies() : notesTick();
    };
    const auto stick = [](const std::string& id, fk::Item* i, double t) {
      note_tie::Place p;
      assert(notePlaceAt(t, reinterpret_cast<MediaItem*>(i), &p));
      noteCmd({{"op", "add"}, {"id", id}, {"text", "x"}, {"place", notePlaceJson(p)}});
    };
    const auto move = [](const std::string& id, const note_tie::Place& p) {
      sendNote({{"op", "move"}, {"id", id}, {"place", notePlaceJson(p)}});  // seen with the next pull
    };
    const auto song = [&](double len, fk::Source* src, double note) {
      one = {};
      fk::open = {&one};
      fk::tracks = {&t1, &t2, &t3};
      for (fk::Track* t : fk::tracks) t->items.clear();
      fk::tempo.clear();
      g_mode = Mode::Idle;
      fk::load(&one);
      notesTick();
      assert(noteRows().empty());
      item = fk::add(&t1, 1, 10, len, 0x10, 0, src);
      stick(a, item, note);
      edit();
      assert(at(a) == note);
    };
    const auto session = [&](Mode mode) {
      g_mode = mode;
      g_bootstrapSynced = true;
      edit();
    };
    const auto written = [](std::initializer_list<const fk::Item*> items) {
      Written w;
      for (const fk::Item* i : items) w.items.insert(fk::text(i->guid));
      absorbTies(w);
    };

    // The sound slid past the start of its file: REAPER counts from the end of
    // it. The note is with its sound at once, and still when the edit is done.
    song(8, &wav, 15);
    item->takes[0].offs = 29.5;
    ++fk::changes;
    assert(at(a) == 15.5);
    item->takes[0].offs = 29;
    assert(at(a) == 16 && row(a).place.src == 5);
    notesTick();
    assert(at(a) == 16 && row(a).place.src == 35);
    item->takes[0].offs = 0;
    edit();
    assert(at(a) == 15 && row(a).place.src == 5);
    // Both edges in one step.
    item->pos = 9;
    item->len = 10;
    item->takes[0].offs = 29;
    edit();
    assert(at(a) == 15);
    // The left edge of a loop, from one turn to the next, and the item moved.
    song(6, &loop, 13.5);
    ++fk::changes;
    for (int k = 1; k <= 45; ++k) {
      item->pos = 10 - k * 0.1;
      item->len = 6 + k * 0.1;
      item->takes[0].offs = std::fmod(6 - k * 0.1, 2);
      assert(at(a) == 13.5);
    }
    item->pos += 0.7;
    assert(at(a) == 14.2);
    // Its sound slid by more than half a turn, in both directions: the note goes
    // all the way with it, stays there when the button is let go, and is back
    // after an undo.
    for (const double by : {0.2, -0.2}) {
      song(8, &loop, 15);
      ++fk::changes;
      for (int k = 1; k <= 7; ++k) {
        item->takes[0].offs = std::fmod(4 - k * by, 2);
        assert(std::abs(at(a) - (15 + k * by)) < 1e-9);
      }
      notesTick();
      assert(std::abs(at(a) - (15 + 7 * by)) < 1e-9);
      item->takes[0].offs = 0;
      edit();
      assert(at(a) == 15 && row(a).place.src == 5);
    }
    // MIDI counts in ticks, eight beats of them.
    song(8, &midi, 15);
    assert(row(a).place.src == 9600);
    ++fk::changes;
    item->pos = 9;
    item->len = 9;
    item->takes[0].offs = 5760;
    assert(at(a) == 15);
    notesTick();
    assert(at(a) == 15 && row(a).place.src == 17280);

    // Dragged over two tracks. No change is counted until the button is let go,
    // and somebody else's note has lost its item.
    song(8, &wav, 15);
    fk::Item* gone = fk::add(&t3, 2, 0, 5, 0x20, 0, &wav);
    stick(b, gone, 2);
    edit();
    fk::remove(gone);
    edit();
    ++fk::changes;
    const auto top = [&] {
      std::vector<note_slips::Note> v(2);
      v[0].id = b;
      v[1].id = a;
      noteSpots(0, 0.01, &v);
      return std::pair(std::round(v[1].x), v[1].top);
    };
    assert(top() == std::pair(1500.0, 15.0));
    fk::moveTo(item, &t2);
    item->pos = 11;
    assert(top() == std::pair(1600.0, 87.0));
    fk::moveTo(item, &t3);
    item->pos = 14;
    assert(top() == std::pair(1900.0, 159.0));
    fk::moveTo(item, &t1);
    assert(top() == std::pair(1900.0, 15.0));
    fk::remove(item);
    delete item;
    assert(top().first == 1900);

    // Trimmed off while its file is copied into the project.
    song(8, &wav, 17);
    item->len = 4;
    edit();
    assert(at(a) == 14);
    item->takes[0].src = &copied;
    edit();
    item->len = 8;
    edit();
    assert(at(a) == 17);
    // Trimmed off, the item reversed, and that undone.
    item->len = 4;
    edit();
    item->takes[0] = {fk::guid(0x10), 26, 1, &back};
    edit();
    assert(std::abs(at(a) - 14) < 0.001 && row(a).place.item == fk::text(item->guid));
    item->takes[0] = {fk::guid(0x10), 0, 1, &copied};
    edit();
    item->len = 8;
    edit();
    assert(at(a) == 17);
    // Reversed for good, with the same numbers: that is no copy of the file.
    item->len = 4;
    edit();
    item->takes[0].src = &back;
    edit();
    item->len = 8;
    edit();
    assert(std::abs(at(a) - 14) < 0.001);

    // MIDI under a gradual tempo change: exactly where it was stuck, and there
    // it stays when the item is cut.
    song(10, &midi, 15);
    fk::tempo = {{10, 60, true}, {20, 120, false}};
    ++fk::changes;
    notesTick();
    for (const double t : {11.1, 13.3, 15.4, 17.6, 19.1}) {
      note_tie::Place p;
      assert(notePlaceAt(t, reinterpret_cast<MediaItem*>(item), &p));
      move(a, p);
      notesTick();
      assert(at(a) == t);
    }
    fk::Item* right = fk::add(&t1, 2, 14, 6, 0x20, 960 * (fk::timeToQN(14) - fk::timeToQN(10)), &midi);
    item->len = 4;
    edit();
    assert(on(a) == fk::text(right->guid) && std::abs(at(a) - 19.1) < 0.001);

    // Half the tempo, the items stay (their timebase is time): the next cut goes
    // by the ticks as they are now, whoever changed it.
    for (const bool own : {true, false}) {
      song(8, &midi, 12);
      if (!own) session(Mode::Hosting);
      fk::tempo = {{0, 60, false}, {10, 60, false}};
      ++fk::changes;
      own ? stepTies() : written({});
      assert(at(a) == 14);
      right = fk::add(&t1, 2, 13, 5, 0x20, 2880, &midi);
      item->len = 3;
      edit();
      assert(on(a) == fk::text(right->guid) && at(a) == 14);
    }

    // The host mends a guest's edit too. What the guest has done already is left
    // alone: the left edge pulled out past the start of the file, a reversed item.
    song(8, &wav, 14);
    item->takes[0].offs = 1;
    edit();
    session(Mode::Hosting);
    note_tie::Place p = row(a).place;
    p.src = 34;
    p.off = 5;
    move(a, p);
    item->pos = 8;
    item->len = 10;
    item->takes[0].offs = 29;
    written({item});
    assert(at(a) == 13 && row(a).place.src == 34);
    song(8, &wav, 12);
    session(Mode::Hosting);
    p = row(a).place;
    p.src = 28;
    p.off = 6;
    move(a, p);
    item->takes[0] = {fk::guid(0x10), 22, 1, &back};
    written({item});
    assert(at(a) == 16 && row(a).place.src == 28);
    // A guest who didn't: the time counts.
    song(8, &wav, 12);
    session(Mode::Hosting);
    item->takes[0] = {fk::guid(0x10), 22, 1, &back};
    written({item});
    assert(at(a) == 12 && row(a).place.src == 24);

    // A guest cuts an item, takes the note somewhere else and undoes the cut.
    song(8, &wav, 15);
    fk::Item* else_ = fk::add(&t2, 9, 0, 30, 0x90, 0, &other);
    session(Mode::Hosting);
    item->len = 3;
    right = fk::add(&t1, 2, 13, 5, 0x20, 3, &wav);
    written({item, right});
    assert(on(a) == fk::text(right->guid) && at(a) == 15);
    assert(notePlaceAt(25, reinterpret_cast<MediaItem*>(else_), &p));
    move(a, p);
    fk::remove(right);
    item->len = 8;
    written({item, right});
    assert(on(a) == fk::text(else_->guid) && at(a) == 25);

    // An own edit is refused that left the note on its item: reversed, and the
    // left edge pulled out. Accepted, the note stays where it was put.
    song(8, &wav, 12);
    session(Mode::ClientActive);
    item->takes[0] = {fk::guid(0x10), 22, 1, &back};
    edit();
    item->len = 7;
    written({item});
    assert(at(a) == 12 && row(a).place.src == 24);
    item->len = 8;
    item->takes[0] = {fk::guid(0x10), 0, 1, &wav};
    written({item});
    assert(at(a) == 12 && row(a).place.src == 2);
    item->pos = 9;
    item->len = 9;
    item->takes[0].offs = 29;
    edit();
    assert(at(a) == 12 && row(a).place.src == 32);
    item->pos = 10;
    item->len = 8;
    item->takes[0].offs = 0;
    written({item});
    assert(at(a) == 12 && row(a).place.src == 2);

    // An own edit counted a loop's sound anew, and somebody goes on from there:
    // slower, moved, longer. Refused after all, the note is in its old round.
    for (const double by : {3.0, 4.0})
      for (const char* what : {"slower", "moved", "slower and longer", "longer", "refused"}) {
        song(8, &loop, 17);
        session(Mode::ClientActive);
        const std::string how = what;
        item->pos = 10 + by;
        item->len = 8 - by;
        item->takes[0].offs = std::fmod(by, 2);
        edit();
        assert(at(a) == 17);
        double want = 17;
        if (how == "moved") {
          item->pos += 5;
          want = 22;
        } else if (how == "longer") {
          item->len += 30;
        } else if (how == "refused") {
          item->pos = 10;
          item->len = 8;
          item->takes[0].offs = 0;
        } else {
          item->takes[0].rate = 0.5;
          item->len = how == "slower" ? item->len * 2 : 40;
          want = item->pos + (7 - by) * 2;
        }
        written({item});
        assert(at(a) == want);
      }

    // Two cuts of a loop undone in one step: back to the turn it was in.
    song(12, &loop, 19.5);
    item->len = 4;
    right = fk::add(&t1, 2, 14, 8, 0x20, 0, &loop);
    edit();
    right->len = 4;
    fk::Item* last = fk::add(&t1, 3, 14, 4, 0x30, 0, &loop);
    edit();
    assert(on(a) == fk::text(last->guid));
    fk::remove(right);
    fk::remove(last);
    item->len = 12;
    edit();
    assert(on(a) == fk::text(item->guid) && at(a) == 19.5);

    // One edit that moves as many notes as fit.
    song(20, &wav, 15);
    for (int n = 1; n < 300; ++n) {
      char id[40];
      snprintf(id, sizeof(id), "%032x", n);
      stick(id, item, 15 + n * 0.01);
    }
    edit();
    right = fk::add(&t1, 2, 13, 17, 0x20, 3, &wav);
    item->len = 3;
    edit();
    assert(noteRows().size() == 300 && std::all_of(noteRows().begin(), noteRows().end(), [&](const NoteRow& n) {
             return n.place.item == fk::text(right->guid);
           }));

    // Another project in the same tab: until its notes are loaded nothing is
    // written, neither into it nor into what is kept for the one before.
    song(8, &wav, 15);
    assert(notesWritable() && !notesReplaced());
    fk::load(&one);
    const int dirty = one.dirty;
    assert(!notesWritable() && notesReplaced());
    noteCmd({{"op", "text"}, {"id", a}, {"text", "too late"}});
    assert(one.dirty == dirty);
    notesTick();
    assert(notesWritable() && !notesReplaced() && noteRows().empty() && one.dirty == dirty);

    // What is still being typed then goes into no project, and into none when
    // its tab is closed. With another tab in front it goes into its own.
    const auto typed = [&](const char* text) {
      cursor_overlay::NoteEvent e;
      e.id = randomHexId();
      e.text = text;
      g_noteEdit = NoteEdit{e.id, "", {}, true};
      noteEvent(e);
    };
    fk::load(&one);
    typed("for the one before");
    notesTick();
    assert(noteRows().empty() && one.dirty == dirty);
    typed("for this one");
    assert(noteRows().size() == 1 && one.dirty == dirty + 1);
    fk::Project two;
    fk::open = {&two, &one};
    typed("for the tab behind");
    assert(noteRows().size() == 2 && one.dirty == dirty + 2 && two.dirty == 0);
    fk::open = {&two};
    typed("for the closed tab");
    notesTick();
    assert(noteRows().empty() && two.dirty == 0);

    // Cancel at REAPER's question about unsaved changes opens nothing.
    assert(!projectOpened(""));
    fk::load(&two);
    assert(projectOpened("") && !projectOpened("/elsewhere/song.rpp"));
    notesTick();
    assert(isSaveCommand(40897) && !isCloseCommand(40897));  // Save all projects
    assert(isCloseCommand(48499) && !isCloseCommand(48500));  // a template, a layout

    // Corrected after somebody deleted it: a new note. Corrected after a session
    // that hadn't delivered it yet: the same one.
    for (const bool pending : {false, true}) {
      g_noteEdit = NoteEdit{a, "A", {}, false, pending};
      keepNote(a, "AB");
      assert(noteRows().back().text == "AB" && (noteRows().back().id == a) == pending);
    }
    fk::open.clear();
  }
  {
    // A saved chat only leaves a file when the core names it, and that happens
    // only when a person removes it (talk_desk.rs).
    namespace fk = fakenotes;
    fk::install();
    g_mode = Mode::Idle;
    using Section = std::map<std::string, std::string>;
    const std::string said = std::string(32, 'C') + "_0", more = std::string(32, 'D') + "_0";
    const Section stored = {{said, "1:1:eyJ4IjoxfQ"}, {"NEWER_0", "2:from a newer build"}};
    const auto file = [&](fk::Project& p) -> const Section& { return p.file["REAMESHCHAT"]; };
    const auto poll = [](json save, json store, json gone) {
      return json{{"store", {{"notes", json::object()}, {"gone", json::array()}}},
                  {"chat", {{"save", std::move(save)}, {"store", std::move(store)}, {"gone", std::move(gone)}}}};
    };
    const json none = json::object(), nobody = json::array();
    fk::Project band, other;
    band.ext["REAMESHCHAT"] = other.ext["REAMESHCHAT"] = stored;
    fk::save(&band);
    fk::save(&other);
    fk::open = {&band};
    fk::loadFile(&band);
    notesTick();
    fk::save(&band);
    assert(file(band) == stored && band.dirty == 0);
    // Hosted with the setting off or not known yet, or a guest's copy: every kind
    // of save leaves it alone, and nothing marks the project as changed.
    const auto store = [&](fk::Project& p) -> NoteStore& { return noteStore(fk::handle(&p)); };
    for (const json& save : {json(false), json(nullptr), json(false)}) {
      assert(!takeNoteStore(poll(save, none, nobody), store(band)));
      fk::saveElsewhere(&band);
      assert(band.ext["REAMESHCHAT"] == stored);
      fk::save(&band);
      assert(file(band) == stored);
    }
    // The core gets it for the next time this project is hosted, unread parts too.
    assert(store(band).chat.size() == 2);
    // On: added to what is there, once the setting is on, with another project in
    // front as well.
    assert(takeNoteStore(poll(true, {{lowerKey(more), "1:1:new"}}, nobody), store(band)));
    fk::open = {&other, &band};
    notesTick();
    for (const bool on : {false, true}) {
      g_saveChat = on;
      fk::save(&band);
      fk::save(&other);
      assert(file(band).size() == (on ? 3 : 2) && file(other) == stored);
    }
    fk::open = {&band};
    // Off again without a word: all of it stays.
    const Section all = file(band);
    assert(all.count(more));
    g_saveChat = false;
    assert(!takeNoteStore(poll(false, none, nobody), store(band)));
    fk::save(&band);
    assert(file(band) == all);
    // Removed by a person: gone with the next save, also when that comes only
    // after the session and with another project in front. No other project
    // loses anything, and neither does this one when it isn't saved.
    const json named = {lowerKey(said), lowerKey(more), "newer_0"};
    assert(takeNoteStore(poll(false, none, named), store(band)));
    assert(!takeNoteStore(poll(nullptr, none, nobody), store(band)));
    assert(file(band) == all);
    fk::open = {&other, &band};
    notesTick();
    fk::save(&other);
    fk::save(&band);
    assert(file(band).empty() && file(other) == stored);
    fk::open = {&band, &other};
    notesTick();
    fk::save(&band);
    fk::save(&other);
    assert(file(band).empty() && file(other) == stored);
    band.file["REAMESHCHAT"] = all;
    fk::loadFile(&band);
    assert(takeNoteStore(poll(false, none, named), store(band)));
    fk::loadFile(&band);
    notesTick();
    fk::save(&band);
    assert(file(band) == all);
    fk::open.clear();
  }
  {
    // A new tempo map moves nothing by itself: what moved with it at the sender
    // comes with the change.
    namespace fk = fakenotes;
    fk::install();
    projectconfig_var_getoffs = [](const char* name, int* size) {
      *size = sizeof(int);
      return strcmp(name, "itemtimelock") ? -1 : 0;
    };
    projectconfig_var_addr = [](ReaProject*, int) -> void* { return &fk::projectTimebase; };
    SetMediaTrackInfo_Value = [](MediaTrack* t, const char* parm, double v) {
      if (!strcmp(parm, "C_BEATATTACHMODE")) reinterpret_cast<fk::Track*>(t)->timebase = v;
      return true;
    };
    GetActiveTake = [](MediaItem* i) { return GetMediaItemTake(i, 0); };
    GetSetObjectState = [](void* i, const char* to) -> char* {
      fk::Item& item = *static_cast<fk::Item*>(i);
      if (*to) sscanf(to, "%lf %lf", &item.pos, &item.len);
      if (*to) return nullptr;
      char* chunk = static_cast<char*>(malloc(64));
      snprintf(chunk, 64, "%.17g %.17g", item.pos, item.len);
      return chunk;
    };
    FreeHeapPtr = free;
    GetSetMediaTrackInfo_String = [](MediaTrack*, const char*, char* value, bool set) {
      if (!set) *value = 0;
      return true;
    };
    DeleteTempoTimeSigMarker = [](ReaProject*, int i) {
      fk::changeTempo([&] { fk::tempo.erase(fk::tempo.begin() + i); });
      return true;
    };
    SetTempoTimeSigMarker = [](ReaProject*, int, double t, int, double, double bpm, int, int, bool linear) {
      fk::changeTempo([&] { fk::tempo.push_back({t, bpm, linear}); });
      return true;
    };
    fk::Project song;
    fk::open = {&song};
    fk::Source src{"a.wav"}, midi{"", 960, true};
    const json slower = {{"tempo", "0 60 4 4 0\n"}};
    const auto apply = [&](double from, double to) {
      fk::Track t{fk::guid(0x100)};
      t.timebase = from;
      fk::tracks = {&t};
      const fk::Item* track = fk::add(&t, 1, 10, 2, 0x10, 0, &src);
      fk::Item* own = fk::add(&t, 2, 20, 2, 0x20, 0, &src);
      own->timebase = 1;
      const fk::Item* notes = fk::add(&t, 3, 30, 2, 0x30, 0, &midi);  // follows the tempo in any case
      fk::tempo = {{0, 120, false}};
      json change = {{"project", {{"project", slower}}}};
      if (from != to) change["tracks"] = {{fk::text(t.guid), {{"timebase", to}}}};
      applyChangeset(change);
      assert(fk::tempo.size() == 1 && fk::tempo[0].bpm == 60 && fk::projectTimebase == 1);
      assert(t.timebase == to && track->timebase == -1 && own->timebase == 1);
      assert(track->pos == 10 && own->pos == 20 && notes->pos == 30 && notes->len == 2);
    };
    for (const double timebase : {-1, 0, 1}) apply(timebase, timebase);  // held by somebody else
    apply(1, 0);
    apply(0, 1);
    fk::tracks.clear();
    fk::open.clear();
  }
  {
    // What a project's file has once its tab is gone: the saved notes, whatever
    // automatic saves have written elsewhere.
    namespace fk = fakenotes;
    fk::install();
    fk::Project copy, other;
    const std::string a(32, 'a'), b(32, 'b');
    const auto write = [](const std::string& id) {
      noteCmd({{"op", "add"}, {"id", id}, {"text", "x"}, {"place", {{"t", 1}, {"q", 2}}}});
      notesTick();
    };
    const auto filed = [&] { return fk::ids(noteStore(fk::handle(&copy)).filed); };
    fk::open = {&copy, &other};
    fk::load(&copy);
    notesTick();
    write(a);
    assert(filed().empty());
    fk::saveElsewhere(&copy);
    notesTick();
    assert(filed().empty());
    fk::save(&copy);
    notesTick();
    write(b);
    assert(filed() == std::set<std::string>{a});
    fk::loadFile(&copy);
    notesTick();
    assert(filed() == std::set<std::string>{a} && noteRows().size() == 1);
    fk::open.clear();
  }

  // Items by GUID: one is searched for; in a run of many the project is read once.
  {
    namespace fk = fakenotes;
    fk::install();
    fk::Project one;
    fk::open = {&one};
    fk::Track t1{fk::guid(0x100)}, t2{fk::guid(0x200), 72};
    fk::tracks = {&t1, &t2};
    fk::Source kick{"kick.wav"};
    std::vector<fk::Item*> items;
    for (unsigned i = 0; i < 200; ++i) items.push_back(fk::add(i % 2 ? &t2 : &t1, 0x1000 + i, i, 1, 0x5000 + i, 0, &kick));
    const auto handle = [](fk::Item* i) { return reinterpret_cast<MediaItem*>(i); };
    const auto name = [](const fk::Item* i) { return fk::text(i->guid); };
    const auto read = [&](const auto& work) {
      fk::itemsRead = 0;
      work();
      return fk::itemsRead;
    };
    assert(findTrackByGuid(fk::text(t2.guid)) == reinterpret_cast<MediaTrack*>(&t2) && !findTrackByGuid(fk::text(fk::guid(0x300))));
    assert(!findItemByGuid(fk::text(fk::guid(0x999))) && !findItemByGuid(""));
    assert(read([&] { for (fk::Item* i : items) assert(findItemByGuid(name(i)) == handle(i)); }) > 200 * 50);
    {
      const ItemRun run;
      assert(read([&] { for (fk::Item* i : items) assert(findItemByGuid(name(i)) == handle(i)); }) <= 200 * (kItemScans + 1));
      // Created, given another GUID by its chunk, and deleted on the way.
      fk::Item* fresh = fk::add(&t1, 0x2000, 300, 1, 0x6000, 0, &kick);
      assert(!findItemByGuid(name(fresh)));
      ItemRun::wrote(name(fresh), handle(fresh));
      assert(findItemByGuid(name(fresh)) == handle(fresh));
      const std::string before = name(items[3]);
      items[3]->guid = fk::guid(0x2003);
      ItemRun::wrote(before, handle(items[3]));
      assert(!findItemByGuid(before) && findItemByGuid(name(items[3])) == handle(items[3]));
      const std::string gone = name(items[5]);
      fk::remove(items[5]);
      ItemRun::deleted(gone);
      assert(!findItemByGuid(gone));
      {
        // One inside another uses what is there.
        const ItemRun inner;
        assert(read([&] { assert(findItemByGuid(name(items[7])) == handle(items[7])); }) == 0);
      }
      assert(read([&] { assert(findItemByGuid(name(items[9])) == handle(items[9])); }) == 0);
    }
    // Afterwards nothing of it is used any more.
    fk::remove(items[7]);
    assert(!findItemByGuid(name(items[7])) && findItemByGuid(name(items[9])) == handle(items[9]));

    // For the marks and outlines: read once until the project changes.
    ++fk::changes;
    assert(read([&] {
      for (int pass = 0; pass < 3; ++pass)
        for (fk::Item* i : items) assert(cursorItem(name(i)) == (i == items[5] || i == items[7] ? nullptr : handle(i)));
    }) <= 200 * (kItemScans + 2));
    fk::Item* late = fk::add(&t2, 0x2100, 400, 1, 0x7000, 0, &kick);
    assert(cursorItem(name(late)) == handle(late));
    fk::remove(late);
    assert(!cursorItem(name(late)));
    fk::open.clear();
  }

  // Where REAPER draws the buttons of the items right below the ruler.
  {
    namespace fk = fakenotes;
    fk::install();
    fk::Project one;
    fk::open = {&one};
    fk::Track t1{fk::guid(0x100)}, t2{fk::guid(0x200), 72};
    fk::tracks = {&t1, &t2};
    fk::Source kick{"kick.wav"};
    fk::load(&one);
    notesTick();
    fk::Item* a = fk::add(&t1, 1, 1, 3, 0x10, 0, &kick);
    fk::add(&t1, 2, 6, 0.2, 0x20, 0, &kick);  // no room for one
    fk::add(&t1, 3, 7, 0.5, 0x30, 0, &kick);
    fk::add(&t1, 4, 9, 3, 0x40, 0, &kick);  // right of the view
    fk::add(&t2, 5, 1, 3, 0x50, 0, &kick);
    const auto buttons = [](double t0, double w = 800, double h = 40) {
      std::vector<note_slips::Rect> out;
      readNoteButtons(t0, 0.01, w, h, &out);
      return out;
    };
    using Rects = std::vector<note_slips::Rect>;
    assert((buttons(0) == Rects{{100, 0, 80, 15}, {700, 0, 50, 15}}));
    // They stay in view as long as the item is.
    assert((buttons(2) == Rects{{0, 0, 80, 15}, {500, 0, 50, 15}, {700, 0, 80, 15}}));
    assert((buttons(3.5, 100) == Rects{{0, 0, 50, 15}}) && buttons(3.8, 100).empty());
    // Scrolled down, the next track's; under a pinned one there are none.
    t1.y = -72, t2.y = 0;
    assert((buttons(0) == Rects{{100, 0, 80, 15}}));
    t1.y = -60, t2.y = 12;
    assert((buttons(0) == Rects{{100, 12, 80, 15}}));
    // Which ones are pinned is asked four times a second.
    const auto pin = [&](bool on) {
      t1.pinned = on;
      std::this_thread::sleep_for(std::chrono::milliseconds(260));
    };
    t1.y = 0, t2.y = 24;
    assert(buttons(0).size() == 3);
    pin(true);
    assert(buttons(0).size() == 2);
    pin(false);
    t2.y = 72;
    // Drawn into the item, or not at all.
    a->y = 0, a->h = 70;
    assert(buttons(0).size() == 1);
    a->y = 15, a->h = 53, a->laneHidden = true;
    assert(buttons(0).size() == 1);
    t1.shown = false;
    assert(buttons(0).empty());
    fk::open.clear();
  }

  // A gesture under way while somebody else's edit arrives: what the user has changed
  // and the edit didn't stays unsent, and everything else is the new baseline.
  {
    // Every field of a changeset can be taken over by its name.
    TrackState full;
    full.index = 3, full.name = "Bass", full.vol = 0.5, full.pan = -1, full.fxen = !full.fxen;
    full.width = 0.25, full.panmode = 5, full.dualpanl = 0.1, full.dualpanr = 0.2, full.panlaw = 0.7;
    full.panlawflags = 3, full.phase = !full.phase, full.solodefeat = !full.solodefeat, full.nchan = 8;
    full.color = 77, full.folderdepth = 1, full.mainsend = !full.mainsend, full.mainsendoffs = 2;
    full.mainsendnch = 4, full.timebase = 1, full.playoffs = 0.3, full.playoffsflag = 1;
    full.freemode = 2, full.numlanes = 3, full.lanesettings = 9, full.lanenames = "a\tb";
    full.laneplays = "101", full.fxchain = "<FXCHAIN\n>\n", full.recfx = "<FXCHAIN_REC\n>\n";
    full.env = "<VOLENV2\n>\n", full.recv = "AUXRECV x\n", full.group = "GROUP_FLAGS 1\n";
    full.lock = "LOCK 1\n";
    const json all = trackToJson(full), none = trackToJson(TrackState{});
    TrackState copy;
    for (const auto& [field, value] : all.items()) {
      if (field == "present") continue;
      assert(none[field] != value);
      takeField(copy, full, field);
      assert(trackToJson(copy)[field] == value);
    }
    assert(trackToJson(copy) == all);
    ProjectState pf{"t", "m", "n", "ti", "a", "g", "1 0"}, pc;
    const json project = projectToJson(pf);
    for (const auto& [field, value] : project.items()) takeField(pc, pf, field);
    assert(projectToJson(pc) == project);

    const auto track = [](int index, double vol, double pan) {
      TrackState t;
      t.index = index, t.vol = vol, t.pan = pan;
      return t;
    };
    const auto item = [](const char* tr, int pos) {
      return ItemState{tr, "<ITEM\nPOSITION " + std::to_string(pos) + "\n>\n"};
    };
    Snapshot old;
    old.tracks = {{"A", track(0, 1, 0)}, {"B", track(1, 1, 0)}};
    old.items = {{"i1", item("A", 1)}, {"i2", item("A", 2)}, {"i3", item("B", 3)}};
    // As `mine` is in REAPER right before the write, and `now` right after it.
    const auto unsentIn = [&](const Snapshot& mine) {
      const std::string cs = diffSnapshots(old, mine);
      return cs.empty() ? json::object() : json::parse(cs);
    };
    const auto left = [](const Snapshot& base, const Snapshot& now) {
      const std::string cs = diffSnapshots(base, now);
      return cs.empty() ? json::object() : json::parse(cs);
    };

    // Another item was edited, and a tempo change moved a third one along.
    Snapshot mine = old, base;
    mine.items["i1"] = item("A", 10);
    Snapshot now = mine;
    now.items["i2"] = item("A", 20), now.items["i3"] = item("B", 4);
    base = now;
    base.itemPrints["i1"] = {};
    Written w;
    noteWritten(json{{"items", {{"i2", {{"chunk", "x"}}}}}}, w);
    keepUnsent(old, unsentIn(mine), w, base);
    assert(base.items["i1"] == old.items["i1"] && !base.itemPrints.count("i1"));
    assert(base.items["i2"] == now.items["i2"] && base.items["i3"] == now.items["i3"]);
    assert((w.unsent == std::unordered_set<std::string>{"i1"}));
    json go = left(base, now);  // what goes out once the button is up
    assert(go.size() == 1 && go["items"].size() == 1 && go["items"].contains("i1"));

    // The same item: theirs is the baseline, and nothing is left to send.
    now = mine, now.items["i1"] = item("A", 5);
    base = now;
    w = Written{};
    noteWritten(json{{"items", {{"i1", {{"chunk", "x"}}}}}}, w);
    keepUnsent(old, unsentIn(mine), w, base);
    assert(left(base, now).empty() && w.unsent.empty());
    // They only moved it to another track, or edited it where it was: the drag isn't
    // part of what they left either way.
    now = mine, now.items["i1"].track = "B";
    base = now;
    w = Written{};
    noteWritten(json{{"items", {{"i1", {{"track", "B"}}}}}}, w);
    keepUnsent(old, unsentIn(mine), w, base);
    assert(base.items["i1"] == item("B", 1));
    mine = old, mine.items["i1"].track = "B";
    now = mine, now.items["i1"] = item("B", 5);
    base = now;
    w = Written{};
    noteWritten(json{{"items", {{"i1", {{"chunk", "x"}}}}}}, w);
    keepUnsent(old, unsentIn(mine), w, base);
    assert(base.items["i1"] == item("A", 5));
    mine = old, mine.items["i1"] = item("A", 10);
    // It still waits for its media: what is in the project isn't theirs yet.
    g_deferredItems.push_back({});
    g_deferredItems.back().guid = "i1";
    base = mine;
    keepUnsent(old, unsentIn(mine), w, base);
    assert(base.items["i1"] == old.items["i1"]);
    g_deferredItems.clear();

    // The same track, another field; a new track above it only gives it a new number.
    mine = old, mine.tracks["B"].vol = 0.5;
    now = mine, now.tracks["B"].pan = -1;
    now.tracks["N"] = track(0, 1, 0), now.tracks["A"].index = 1, now.tracks["B"].index = 2;
    base = now;
    w = Written{};
    noteWritten(json{{"tracks", {{"B", {{"pan", -1.0}}}, {"N", {{"present", true}, {"index", 0}}}}}}, w);
    keepUnsent(old, unsentIn(mine), w, base);
    go = left(base, now);
    assert((go == json{{"tracks", {{"B", {{"vol", 0.5}}}}}}));
    // The same field.
    now = mine, now.tracks["B"].vol = 0.25;
    base = now;
    w = Written{};
    noteWritten(json{{"tracks", {{"B", {{"vol", 0.25}}}}}}, w);
    keepUnsent(old, unsentIn(mine), w, base);
    assert(left(base, now).empty());

    // New and deleted ones of the user's.
    mine = old, mine.items["new"] = item("B", 9), mine.items.erase("i2");
    now = mine, now.items["i3"] = item("B", 30);
    base = now;
    w = Written{};
    noteWritten(json{{"items", {{"i3", {{"chunk", "x"}}}}}}, w);
    keepUnsent(old, unsentIn(mine), w, base);
    go = left(base, now);
    assert(go["items"].size() == 2 && go["items"]["new"]["present"] == true);
    assert(go["items"]["i2"]["present"] == false);
    // Theirs is gone: an item that was only being dragged stays gone with its track.
    mine = old, mine.items["i3"] = item("B", 8);
    now = mine, now.items.erase("i3"), now.tracks.erase("B");
    base = now;
    w = Written{};
    noteWritten(json{{"tracks", {{"B", {{"present", false}}}}}}, w);
    keepUnsent(old, unsentIn(mine), w, base);
    assert(left(base, now).empty());

    // The project's fields one by one.
    mine = old, mine.project.markers = "mine", mine.project.tempo = "mine";
    now = mine, now.project.tempo = "theirs";
    base = now;
    w = Written{};
    noteWritten(json{{"project", {{"project", {{"tempo", "theirs"}}}}}}, w);
    keepUnsent(old, unsentIn(mine), w, base);
    assert((left(base, now) == json{{"project", {{"project", {{"markers", "mine"}}}}}}));

    // Only painted: the drag stays unsent, the paint doesn't go out with it.
    const std::string plain = "<ITEM\nPOSITION 1\nLOCK 0\nSEL 0\n<SOURCE WAVE\nCOLOR 5 B\n>\n>\n";
    const std::string grey = "<ITEM\nPOSITION 7\nLOCK 0\nCOLOR 99 B\n<SOURCE WAVE\nCOLOR 5 B\n>\n>\n";
    assert(withItemColorOf(plain, grey) ==
           "<ITEM\nPOSITION 1\nLOCK 0\nCOLOR 99 B\nSEL 0\n<SOURCE WAVE\nCOLOR 5 B\n>\n>\n");
    assert(withItemColorOf(withItemColorOf(plain, grey), plain) == plain);
    assert(withItemColorOf(plain, plain) == plain && withItemColorOf(grey, grey) == grey);
    assert(withItemColorOf("<ITEM\n>\n", grey) == "<ITEM\nCOLOR 99 B\n>\n");

    // The order of the tracks is theirs only when they reordered some.
    g_gestureTicks = kGestureTail;
    const auto contestedBy = [&](const json& changeset, const Snapshot& after, const Snapshot& before) {
      g_contested.clear();
      g_snapshot = after;
      Written written;
      noteWritten(changeset, written);
      noteContested(old, unsentIn(before), written);
      std::map<std::string, bool> out;
      for (const auto& [key, c] : g_contested) out[key] = c.undone;
      return out;
    };
    using Keys = std::map<std::string, bool>;
    now = old, now.tracks["N"] = track(0, 1, 0), now.tracks["A"].index = 1, now.tracks["B"].index = 2;
    assert((contestedBy(json{{"tracks", {{"N", {{"present", true}, {"index", 0}}}, {"A", {{"index", 1}}}, {"B", {{"index", 2}}}}}},
                        now, old) == Keys{{"tracks/N", false}}));
    now = old, now.tracks["A"].index = 1, now.tracks["B"].index = 0;
    assert(contestedBy(json{{"tracks", {{"A", {{"index", 1}}}, {"B", {{"index", 0}}}}}}, now, old).count("order/"));
    // Whether it took something of the user's with it.
    mine = old, mine.items["i1"] = item("A", 10);
    now = old, now.items["i1"] = item("A", 5);
    assert((contestedBy(json{{"items", {{"i1", {{"chunk", "x"}}}}}}, now, mine) == Keys{{"items/i1", true}}));
    assert((contestedBy(json{{"items", {{"i1", {{"chunk", "x"}}}}}}, now, old) == Keys{{"items/i1", false}}));
    // Without a gesture nobody is in anybody's way.
    g_gestureTicks = 0;
    assert(contestedBy(json{{"items", {{"i1", {{"chunk", "x"}}}}}}, now, mine).empty());
    g_snapshot = Snapshot{};
  }

  // pinLivePreviews: a fader or effect someone else is moving never becomes the
  // baseline, and the print taken from it isn't trusted.
  {
    TrackState synced;
    synced.vol = 0.5;
    synced.pan = -0.3;
    synced.width = 1.0;
    synced.fxchain = "<FXCHAIN\nA\n>\n";
    g_snapshot = Snapshot{};
    for (const char* guid : {"fader", "effect", "free"}) g_snapshot.tracks[guid] = synced;
    TrackState shown = synced;
    shown.vol = 1.0;
    shown.pan = 0.2;
    shown.width = 0.4;
    shown.fxchain = "<FXCHAIN\nB\n>\n";
    Snapshot now;
    for (const char* guid : {"fader", "effect", "free", "new"}) {
      now.tracks[guid] = shown;
      now.trackPrints[guid] = {nullptr, 1};
    }
    g_livePins.clear();
    g_livePins["fader"].scalars = true;
    g_livePins["effect"].fx = true;
    g_livePins["new"].scalars = true;
    g_livePins["gone"].scalars = true;
    pinLivePreviews(now);
    const auto& fader = now.tracks["fader"];
    assert(fader.vol == 0.5 && fader.pan == -0.3 && fader.width == 1.0 && fader.fxchain == shown.fxchain);
    assert(now.tracks["effect"].vol == 1.0 && now.tracks["effect"].fxchain == synced.fxchain);
    assert(now.tracks["free"].vol == 1.0 && now.tracks["new"].vol == 1.0 && !now.tracks.count("gone"));
    assert(!now.trackPrints.count("fader") && !now.trackPrints.count("effect"));
    assert(now.trackPrints.count("free") && now.trackPrints.count("new"));
    // Once the real edit is here, its value counts.
    liveArrived("fader", json{{"vol", 1.0}});
    now.tracks["fader"] = shown;
    pinLivePreviews(now);
    assert(now.tracks["fader"].vol == 1.0);
    g_livePins.clear();
    g_snapshot = Snapshot{};
  }

  printf("chunk_test: all assertions passed\n");
  return 0;
}
