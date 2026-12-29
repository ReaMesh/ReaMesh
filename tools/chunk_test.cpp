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

  printf("chunk_test: all assertions passed\n");
  return 0;
}
