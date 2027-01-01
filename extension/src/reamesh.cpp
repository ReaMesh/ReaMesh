// ReaMesh REAPER extension: thin, synchronous capture/apply layer.
//
// Everything in this file runs on REAPER's main thread, driven by the
// registered timer and action hooks. The Rust library (reamesh_ffi.h) owns
// all networking, the CRDT doc and project-file transfers on its own
// background threads; we only exchange JSON strings with it and never block
// on the network.
//
// v3 sync model (owner-authoritative):
//   tracks: index plus the shared scalar fields (name/vol/pan, FX-chain
//            enable, width/pan mode/dual pan/pan law, phase, solo defeat,
//            channel count, color, folder depth, parent send, track timebase,
//            play offset, fixed-lane config), and the track's chunk-level
//            parts (FX chain, input FX chain, automation envelopes, receives
//            with their send envelopes, group/VCA flags, control lock) as
//            normalized state-chunk strings. Solo and mute are deliberately
//            NOT synced: both are per-user monitoring, not document state
//            (their initial values still arrive with the downloaded .rpp).
//   items:  each media item as its full normalized state chunk (covers
//            position, length, splits, fades, takes, take FX, MIDI content)
//            plus the GUID of the track it sits on.
//   project: tempo map, markers/regions with their ruler lanes, project
//            notes/title/author, track
//            group names and the project timebase as whole fields.
// Media files referenced by an incoming item that are missing locally are
// fetched from the session peers in the background; the item is applied as
// soon as its files exist (deferred apply).
//
// Send status, errors, and activity to the ReaMesh app through the local
// control server instead of writing to the REAPER console. The app is the UI,
// so the extension does not depend on ReaImGui or ReaPack.

#define REAPERAPI_IMPLEMENT
#define REAPERAPI_MINIMAL
#define REAPERAPI_WANT_GetProjectStateChangeCount
#define REAPERAPI_WANT_CountTracks
#define REAPERAPI_WANT_GetTrack
#define REAPERAPI_WANT_GetTrackGUID
#define REAPERAPI_WANT_GetSelectedTrack
#define REAPERAPI_WANT_GetMediaTrackInfo_Value
#define REAPERAPI_WANT_SetMediaTrackInfo_Value
#define REAPERAPI_WANT_GetSetMediaTrackInfo_String
#define REAPERAPI_WANT_GetSetMediaTrackInfo
#define REAPERAPI_WANT_InsertTrackAtIndex
#define REAPERAPI_WANT_DeleteTrack
#define REAPERAPI_WANT_PreventUIRefresh
#define REAPERAPI_WANT_guidToString
#define REAPERAPI_WANT_stringToGuid
#define REAPERAPI_WANT_SetOnlyTrackSelected
#define REAPERAPI_WANT_SetTrackSelected
#define REAPERAPI_WANT_CountSelectedTracks
#define REAPERAPI_WANT_ReorderSelectedTracks
#define REAPERAPI_WANT_TrackList_AdjustWindows
#define REAPERAPI_WANT_UpdateArrange
#define REAPERAPI_WANT_RefreshToolbar2
#define REAPERAPI_WANT_CountSelectedMediaItems
#define REAPERAPI_WANT_GetSelectedMediaItem
#define REAPERAPI_WANT_SetMediaItemSelected
#define REAPERAPI_WANT_GetFocusedFX2
#define REAPERAPI_WANT_GetTrackMediaItem
#define REAPERAPI_WANT_GetMediaItemTake
#define REAPERAPI_WANT_TrackFX_GetFloatingWindow
#define REAPERAPI_WANT_TrackFX_Show
#define REAPERAPI_WANT_TrackFX_GetCount
#define REAPERAPI_WANT_TakeFX_GetFloatingWindow
#define REAPERAPI_WANT_TakeFX_Show
#define REAPERAPI_WANT_TakeFX_GetCount
#define REAPERAPI_WANT_Main_OnCommand
#define REAPERAPI_WANT_EnumProjects
#define REAPERAPI_WANT_Main_SaveProject
// A hosted project's lasting id, and a linked copy with unsaved edits.
#define REAPERAPI_WANT_GetProjExtState
#define REAPERAPI_WANT_SetProjExtState
#define REAPERAPI_WANT_IsProjectDirty
#define REAPERAPI_WANT_get_config_var
#define REAPERAPI_WANT_Main_openProject
#define REAPERAPI_WANT_SelectProjectInstance
#define REAPERAPI_WANT_GetResourcePath
#define REAPERAPI_WANT_GetSetObjectState
#define REAPERAPI_WANT_FreeHeapPtr
#define REAPERAPI_WANT_CountMediaItems
#define REAPERAPI_WANT_GetMediaItem
#define REAPERAPI_WANT_GetMediaItem_Track
#define REAPERAPI_WANT_GetSetMediaItemInfo_String
#define REAPERAPI_WANT_AddMediaItemToTrack
#define REAPERAPI_WANT_DeleteTrackMediaItem
#define REAPERAPI_WANT_MoveMediaItemToTrack
#define REAPERAPI_WANT_GetActiveTake
#define REAPERAPI_WANT_GetMediaItemTake_Source
#define REAPERAPI_WANT_GetMediaSourceFileName
#define REAPERAPI_WANT_PCM_Source_CreateFromFile
#define REAPERAPI_WANT_SetMediaItemTake_Source
#define REAPERAPI_WANT_PCM_Source_Destroy
#define REAPERAPI_WANT_UpdateItemInProject
#define REAPERAPI_WANT_ColorToNative
#define REAPERAPI_WANT_ColorFromNative
#define REAPERAPI_WANT_GetSetProjectNotes
#define REAPERAPI_WANT_GetSetProjectInfo_String
// Ruler-lane count and per-lane settings (RULER_LANE_*), only touched when
// rulerLanesAvailable(); the function itself is old (5.x).
#define REAPERAPI_WANT_GetSetProjectInfo
#define REAPERAPI_WANT_projectconfig_var_getoffs
#define REAPERAPI_WANT_projectconfig_var_addr
#define REAPERAPI_WANT_CountProjectMarkers
#define REAPERAPI_WANT_EnumProjectMarkers3
#define REAPERAPI_WANT_AddProjectMarker2
#define REAPERAPI_WANT_DeleteProjectMarkerByIndex
#define REAPERAPI_WANT_SetProjectMarker4
#define REAPERAPI_WANT_CountTempoTimeSigMarkers
#define REAPERAPI_WANT_GetTempoTimeSigMarker
#define REAPERAPI_WANT_SetTempoTimeSigMarker
#define REAPERAPI_WANT_DeleteTempoTimeSigMarker
// Live presence (the focused track + timeline position, for the roster and
// click-to-follow), the click-to-follow arrange scroll (GetSet_ArrangeView2),
// plus the local dark-grey item tint that marks media items another peer is
// editing (SetMediaItemInfo_Value writes I_CUSTOMCOLOR). All long-stable APIs,
// so importing them is safe on older REAPER (REAPERAPI_LoadAPI only aborts on a
// missing wanted function).
#define REAPERAPI_WANT_GetMediaItemInfo_Value
#define REAPERAPI_WANT_SetMediaItemInfo_Value
#define REAPERAPI_WANT_GetPlayState
#define REAPERAPI_WANT_GetPlayStateEx
#define REAPERAPI_WANT_GetPlayPosition
// The notes of a project and what they hang on (note_data.h).
#define REAPERAPI_WANT_EnumProjExtState
#define REAPERAPI_WANT_TimeMap2_timeToQN
#define REAPERAPI_WANT_TimeMap2_QNToTime
#define REAPERAPI_WANT_GetSetMediaItemTakeInfo
#define REAPERAPI_WANT_TakeIsMIDI
#define REAPERAPI_WANT_MIDI_GetPPQPosFromProjTime
#define REAPERAPI_WANT_MIDI_GetPPQPosFromProjQN
#define REAPERAPI_WANT_MIDI_GetProjTimeFromPPQPos
#define REAPERAPI_WANT_GetMediaSourceLength
#define REAPERAPI_WANT_GetEnvelopeInfo_Value
// Notes in the arrange (note_ui.h).
#define REAPERAPI_WANT_GetExtState
#define REAPERAPI_WANT_SetExtState
#define REAPERAPI_WANT_GetUserInputs
#define REAPERAPI_WANT_SetCursorContext
#define REAPERAPI_WANT_GetCursorPosition
#define REAPERAPI_WANT_GetSet_ArrangeView2
#define REAPERAPI_WANT_SetEditCurPos
#define REAPERAPI_WANT_format_timestr_pos
#define REAPERAPI_WANT_Undo_OnStateChange
// The minimum-version gate at plugin load, and the host-version mismatch hint.
#define REAPERAPI_WANT_GetAppVersion
// Peak building for media that lands mid-session (processPeakJobs).
#define REAPERAPI_WANT_CountTakes
#define REAPERAPI_WANT_GetMediaSourceParent
#define REAPERAPI_WANT_PCM_Source_BuildPeaks
// The persisted-tint ledger (tintLedgerSave / tintLedgerLine).
#define REAPERAPI_WANT_GetCurrentProjectInLoadSave
// Peer cursors and edit marks in the arrange (cursor_overlay.h).
#define REAPERAPI_WANT_GetMainHwnd
#define REAPERAPI_WANT_ValidatePtr2
#define REAPERAPI_WANT_TrackFX_GetFXName
#define REAPERAPI_WANT_TakeFX_GetFXName
#define REAPERAPI_WANT_GetMousePosition
#define REAPERAPI_WANT_GetItemFromPoint
#define REAPERAPI_WANT_MIDIEditor_GetActive
#define REAPERAPI_WANT_MIDIEditor_GetTake
#define REAPERAPI_WANT_GetMediaItemTake_Item
#define REAPERAPI_WANT_SnapToGrid
#define REAPERAPI_WANT_GetToggleCommandState
#define REAPERAPI_WANT_CountTrackMediaItems
// Follow mode keeping the followed person's item drag in view (followTrackDrag).
#define REAPERAPI_WANT_CSurf_OnScroll
// Live values during gestures (liveTick / liveApply).
#define REAPERAPI_WANT_GetLastTouchedFX
#define REAPERAPI_WANT_TrackFX_GetParamNormalized
#define REAPERAPI_WANT_TrackFX_SetParamNormalized
#define REAPERAPI_WANT_MarkProjectDirty
// Cheap per-object fingerprints for the incremental capture (trackPrint, itemPrint).
#define REAPERAPI_WANT_GetSetMediaItemInfo
#define REAPERAPI_WANT_GetMediaItemTakeInfo_Value
#define REAPERAPI_WANT_GetTakeName
#define REAPERAPI_WANT_MIDI_GetHash
#define REAPERAPI_WANT_PCM_Source_GetSectionInfo
#define REAPERAPI_WANT_GetTakeNumStretchMarkers
#define REAPERAPI_WANT_GetTakeStretchMarker
#define REAPERAPI_WANT_GetTakeStretchMarkerSlope
#define REAPERAPI_WANT_GetNumTakeMarkers
#define REAPERAPI_WANT_GetTakeMarker
#define REAPERAPI_WANT_CountTakeEnvelopes
#define REAPERAPI_WANT_GetTakeEnvelope
#define REAPERAPI_WANT_CountTrackEnvelopes
#define REAPERAPI_WANT_GetTrackEnvelope
#define REAPERAPI_WANT_CountEnvelopePointsEx
#define REAPERAPI_WANT_GetEnvelopePointEx
#define REAPERAPI_WANT_CountAutomationItems
#define REAPERAPI_WANT_GetSetAutomationItemInfo
#define REAPERAPI_WANT_GetSetEnvelopeInfo_String
#define REAPERAPI_WANT_TrackFX_GetRecCount
#define REAPERAPI_WANT_TrackFX_GetFXGUID
#define REAPERAPI_WANT_TrackFX_GetEnabled
#define REAPERAPI_WANT_TrackFX_GetOffline
#define REAPERAPI_WANT_TrackFX_GetOpen
#define REAPERAPI_WANT_TrackFX_GetChainVisible
#define REAPERAPI_WANT_TrackFX_GetRecChainVisible
#define REAPERAPI_WANT_TakeFX_GetFXGUID
#define REAPERAPI_WANT_TakeFX_GetEnabled
#define REAPERAPI_WANT_TakeFX_GetOffline
#define REAPERAPI_WANT_TakeFX_GetOpen
#define REAPERAPI_WANT_TakeFX_GetChainVisible
#define REAPERAPI_WANT_GetTrackNumSends
#define REAPERAPI_WANT_GetTrackSendInfo_Value
#define REAPERAPI_WANT_GetSetTrackGroupMembership
#define REAPERAPI_WANT_GetLastTouchedFX
#define REAPERAPI_WANT_GetLastTouchedTrack
#define REAPERAPI_WANT_Undo_CanUndo2
#define REAPERAPI_WANT_Undo_CanRedo2

// SWELL and windows.h both define min/max as macros. libstdc++ does not guard
// its headers against them, so they are switched off; nothing here uses them.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "reaper_plugin.h"
#include "reaper_plugin_functions.h"

#include "reamesh_ffi.h"
#include "json.hpp"
#include "cursor_overlay.h"
#include "leave_question.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <mutex>
#include <optional>
#include <random>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>
#ifdef _WIN32
#include <shellapi.h>
#else
#include <spawn.h>
#include <sys/wait.h>
extern char** environ;
#endif

using nlohmann::json;
namespace fs = std::filesystem;

// ---------- UTF-8 <-> filesystem path ----------
//
// REAPER's API speaks UTF-8 on every platform, but std::filesystem::path
// decodes a *narrow* string with the ANSI code page on Windows: a project in
// ".../Übungen/" turns into mojibake, every fs::exists() against it misses, and
// its media is "missing" forever (items defer, then get dropped). Convert
// explicitly at both boundaries. On POSIX the native encoding is already UTF-8,
// so both are the identity.

static fs::path fsPath(const std::string& utf8) {
#ifdef _WIN32
  return fs::path(std::u8string(reinterpret_cast<const char8_t*>(utf8.data()), utf8.size()));
#else
  return fs::path(utf8);
#endif
}

static std::string fsUtf8(const fs::path& p) {
#ifdef _WIN32
  const std::u8string s = p.u8string();
  return std::string(reinterpret_cast<const char*>(s.data()), s.size());
#else
  return p.string();
#endif
}

// ---------- REAPER version ----------
//
// The oldest REAPER every synced field round-trips on. Every imported function
// exists long before this; what sets the floor is the track attributes read by
// name: fixed lanes (I_NUMFIXEDLANES / C_LANEPLAYS, 7.0), P_LANENAME:n (7.07)
// and C_LANESETTINGS (7.12). An older REAPER answers 0 for an attribute it
// doesn't know and ignores the write, so those fields would silently fail to
// sync (and below 7.0 a v7 .rpp with fixed lanes or FX containers doesn't even
// load faithfully). Rather than degrade quietly, an older REAPER gets the
// extension in a stub mode that only tells the app "update REAPER".
static constexpr const char* kMinReaperVersion = "7.12";

// GetAppVersion() reads "7.42/win64", "7.43+dev0601/macOS-arm64", "7.12rc3/…".
// The part the user knows is everything before the slash.
static std::string reaperVersionLabel(const std::string& appVersion) {
  return appVersion.substr(0, appVersion.find('/'));
}

// REAPER numbers releases as a decimal: 7.0 < 7.07 < 7.12, and 5.11 < 5.111 <
// 5.12. So compare major, then the fraction digits right-padded to three
// ("12" → 120, "07" → 70, "111" → 111). Parsed by hand: strtod would read the
// fraction by the process locale, and a German REAPER has a decimal comma.
// Returns -1 when the string doesn't start with a version.
static long reaperVersionKey(const std::string& v) {
  size_t i = 0;
  long major = 0;
  if (i >= v.size() || v[i] < '0' || v[i] > '9') return -1;
  for (; i < v.size() && v[i] >= '0' && v[i] <= '9'; ++i) major = major * 10 + (v[i] - '0');
  long frac = 0;
  int digits = 0;
  if (i < v.size() && v[i] == '.')
    for (++i; i < v.size() && v[i] >= '0' && v[i] <= '9' && digits < 3; ++i, ++digits)
      frac = frac * 10 + (v[i] - '0');
  for (; digits < 3; ++digits) frac *= 10;
  return major * 1000 + frac;
}

// An unparseable version counts as supported: never lock a user out over a
// version string format we didn't foresee.
static bool reaperVersionSupported(const std::string& appVersion) {
  const long have = reaperVersionKey(appVersion);
  return have < 0 || have >= reaperVersionKey(kMinReaperVersion);
}

// This REAPER's version label ("7.42"), read once at plugin load. Published to
// the app and, while hosting, put into the session meta so a joiner can be
// warned about a mismatch before opening the host's project.
static std::string g_reaperVersion;
// Set at load when this REAPER is older than kMinReaperVersion (or lacks an
// imported function): nothing but the control server runs, and its one state
// frame carries `unsupported` so the app can ask for a REAPER update.
static bool g_unsupported = false;

// ---------- state ----------

struct TrackState {
  int index = 0;
  std::string name;
  double vol = 1.0;
  double pan = 0.0;
  // Solo and mute are deliberately absent: both are per-user *monitoring*
  // state: one peer auditioning (or silencing) a track must not change
  // everyone else's mix. Their initial values still arrive with the
  // downloaded .rpp; they just never sync afterwards.
  bool fxen = true;         // I_FXEN: FX chain enable (the TCP "FX" button)
  double width = 1.0;       // D_WIDTH
  int panmode = -1;         // I_PANMODE
  double dualpanl = -1.0;   // D_DUALPANL (meaningful when panmode == 6)
  double dualpanr = 1.0;    // D_DUALPANR
  double panlaw = -1.0;     // D_PANLAW (<0 = project default)
  int panlawflags = 0;      // I_PANLAW_FLAGS
  bool phase = false;       // B_PHASE
  bool solodefeat = false;  // B_SOLO_DEFEAT
  int nchan = 2;            // I_NCHAN
  int color = 0;            // platform-neutral 0x1RRGGBB, 0 = no custom color
  int folderdepth = 0;      // I_FOLDERDEPTH
  bool mainsend = true;     // B_MAINSEND
  int mainsendoffs = 0;     // C_MAINSEND_OFFS
  int mainsendnch = 0;      // C_MAINSEND_NCH
  int timebase = -1;        // C_BEATATTACHMODE (-1 = project default)
  double playoffs = 0.0;    // D_PLAY_OFFSET
  int playoffsflag = 0;     // I_PLAY_OFFSET_FLAG
  int freemode = 0;         // I_FREEMODE (1 = free positioning, 2 = fixed lanes)
  int numlanes = 0;         // I_NUMFIXEDLANES
  int lanesettings = 0;     // C_LANESETTINGS
  std::string lanenames;    // '\n'-joined P_LANENAME:n (fixed lanes only)
  std::string laneplays;    // ' '-joined C_LANEPLAYS:n (fixed lanes only)
  std::string fxchain;      // normalized <FXCHAIN> block, "" when no FX
  std::string recfx;        // normalized <FXCHAIN_REC> input-FX block
  std::string env;          // concatenated top-level *ENV* blocks (non-send)
  std::string recv;         // AUXRECV lines + send envelopes, source as GUID
  std::string group;        // GROUP_FLAGS / GROUP_FLAGS_HIGH lines
  std::string lock;         // LOCK line (track control lock)
  bool operator==(const TrackState&) const = default;
};

struct ItemState {
  std::string track;  // GUID of the owning track
  std::string chunk;  // normalized item state chunk
  bool operator==(const ItemState&) const = default;
};

// Project-wide state that belongs to neither a track nor an item: the tempo /
// time-signature map and the marker/region list, each serialized to a stable
// line-based string (see captureTempo / captureMarkers).
struct ProjectState {
  std::string tempo;
  std::string markers;
  std::string notes;       // project notes
  std::string title;       // PROJECT_TITLE
  std::string author;      // PROJECT_AUTHOR
  std::string groupnames;  // 64 '\n'-joined TRACK_GROUP_NAME:X entries
  std::string timebase;    // "itemtimelock tempoenvtimelock" config ints
  bool operator==(const ProjectState&) const = default;
};

// Cheap fingerprint of the REAPER state a track's chunk-derived fields (or an
// item's chunk) were read from, plus the object pointer it was read through.
// Lets the capture reuse a stored chunk while the fingerprint holds (see
// snapshotProjectReusing). A missing print means "unknown": re-read.
struct ObjectPrint {
  const void* ptr = nullptr;
  uint64_t hash = 0;
};

struct Snapshot {
  std::map<std::string, TrackState> tracks;  // track GUID -> state
  std::map<std::string, ItemState> items;    // item GUID -> state
  ProjectState project;
  std::unordered_map<std::string, ObjectPrint> trackPrints;  // track GUID -> print
  std::unordered_map<std::string, ObjectPrint> itemPrints;   // item GUID -> print
};

// An incoming item whose media files have not arrived yet. Re-checked every
// tick; the fields are applied once every file exists. Past MEDIA_GIVE_UP they
// are applied without, and the item moves to g_failedItems and waits for the
// user, or for the file to turn up.
struct DeferredItem {
  std::string guid;
  json fields;
  std::vector<std::string> missing;  // project-relative '/'-separated paths
  std::chrono::steady_clock::time_point since;
  bool applied = false;  // in the project already, with the missing takes offline
};

// An incoming track's receives whose source track doesn't exist here yet.
// AUXRECV crosses the wire with the source track as a GUID, and a unit whose
// source is missing locally has to be dropped from the splice, but the owner
// only re-sends `recv` when the field itself changes, so a dropped unit would
// stay missing for the rest of the session. Park it and retry, like the media
// items above.
struct DeferredRecv {
  std::string wire;  // AUXRECV units in their source-GUID form
  std::chrono::steady_clock::time_point since;
};

enum class Mode { Idle, Hosting, Browsing, Downloading, ClientActive };

static reaper_plugin_info_t* g_rec = nullptr;
static bool g_unloading = false;  // REAPER is unloading the extension
static ReameshHandle* g_handle = nullptr;
static Mode g_mode = Mode::Idle;
static std::string g_sessionProjectPath;  // path the session is bound to
static Snapshot g_snapshot;               // last known state, by GUID
static int g_lastChangeCount = -1;
// EMA of what one edit capture (serialize what changed + diff) costs on this
// project; drives the adaptive capture throttle so huge projects trade a
// little sync latency for a smooth REAPER UI instead of a choppy one.
static std::chrono::milliseconds g_captureCost{0};
static bool g_applyingRemote = false;  // echo-suppression / reentrancy guard
// PreventUIRefresh nesting this extension holds right now. Every freeze goes
// through freezeUI/thawUI so the timer's error recovery can hand REAPER's UI
// back balanced if a tick unwinds halfway through an apply.
static int g_uiFrozen = 0;
static void freezeUI() {
  PreventUIRefresh(1);
  ++g_uiFrozen;
}
static void thawUI() {
  if (g_uiFrozen <= 0) return;
  --g_uiFrozen;
  PreventUIRefresh(-1);
}
// JSON text for the FFI and the control server. Peer-authored and
// REAPER-sourced strings can hold invalid UTF-8, which the default dump()
// throws on; replace such bytes instead (valid text dumps unchanged).
static std::string dumpJson(const json& j) {
  return j.dump(-1, ' ', false, json::error_handler_t::replace);
}
// True only while Main_openProject runs on a finished download; published to
// the app so its download stepper can show the "opening in REAPER" phase.
static bool g_openingProject = false;
static unsigned g_lastPeerCount = 0;
// Media items locally tinted dark grey to signal "another peer is editing this"
// (their editing lock is live, per reamesh_locked_entities). Maps each tinted
// item's GUID -> the REAL native I_CUSTOMCOLOR to restore once the lock
// releases, plus when the tint was (re)applied and whether the safety cap has
// fired. The tint is a PURE LOCAL VIEW TRANSFORM: it recolors the item in
// REAPER but must never enter the sync diff (the snapshot is re-baselined to the
// tinted state after every change) and so is never captured, proposed, or
// written into anyone's .rpp. See reconcileItemTints / restoreAllItemTints.
struct ItemTint {
  int real;                                     // the real I_CUSTOMCOLOR to restore
  std::chrono::steady_clock::time_point since;  // when this tint was (re)applied
  bool expired = false;  // safety cap tripped: shown in real colour, won't re-grey
};
static std::map<std::string, ItemTint> g_itemTints;
// Safety net: a lock tint must never persist longer than this. A live edit keeps
// refreshing the record (applyItem drops it on every remote item update, so the
// next reconcile re-stamps `since`), so this only ever trips on a tint that's
// stuck with no incoming updates: at which point we restore the real colour
// locally. Well clear of a legitimate lock (LOCK_HOLD is 2s; an active editor
// pushes updates ~every second) so it never clears a tint that's genuinely live.
static constexpr std::chrono::seconds TINT_MAX_AGE{8};
// Whether to paint the local lock tint, controlled by the app's set_tint
// command. Disabling the tint leaves editing locks and local snap-back active.
static bool g_tintEnabled = true;
// The app's cursor settings (set_cursors): draw other people's cursors in the
// arrange, send ours.
static bool g_cursorsShown = true;
// The app's HUD setting, as it last told us (set_hud): only for the toggle
// action's toolbar state, the HUD itself is the app's.
static bool g_hudShown = true;
// The app's choice (set_join_tab): a joined session opens in a tab of its own, or
// in the tab in front, in place of the project there (joinTakesFrontTab).
static bool g_joinOwnTab = true;
// The app's "show notes in REAPER" setting (set_notes), remembered here for a
// REAPER that is used without the app (note_ui.h).
static bool g_notesShown = true;
static bool g_cursorShared = true;
// Last session-ending event, shown by the app as an error toast. Structured
// like a log entry ({code, params, text}); JSON null when there is none.
static json g_lastError;
static std::vector<DeferredItem> g_deferredItems;
// Items whose media never came. They are in the project with those takes offline:
// the HUD says so and offers a retry, and the takes load if their files turn up.
static std::vector<DeferredItem> g_failedItems;
static std::chrono::steady_clock::time_point g_lastFailedCheck{};
static constexpr std::chrono::seconds MEDIA_GIVE_UP{90};
// How long a parked item stays out of the app's count: a small file from the LAN
// is here before the HUD's strip has finished folding in, and each one would
// shove the roster about.
static constexpr std::chrono::seconds MEDIA_WAIT_QUIET{1};
// Track GUID -> receives waiting for their source track to show up.
static std::map<std::string, DeferredRecv> g_deferredRecv;
// ---- progressive join ----
// A client opens the downloaded project as soon as the .rpp and the small files
// are here; media keeps downloading behind it. Every item whose media is still
// missing at open time is rewritten to an EMPTY source first (blankMissingSources),
// so REAPER never sees a missing file (no "files not found" dialog, no offline
// items) and the whole arrangement is visible at once, just without waveforms.
// The owner's bootstrap state then re-delivers each such item; missing media
// parks it in g_deferredItems and the real chunk replaces the placeholder as
// soon as its file lands. Until then the placeholder is a PURE LOCAL STAND-IN:
// pinned out of the capture diff (pinPlaceholderItems), tinted grey like a
// peer-locked item, and guarded twice more (guardMediaBlanking here, and the
// Rust push/admit checks) so an empty source can never travel to the owner and
// wipe media out of an item there.
static std::set<std::string> g_placeholders;  // item GUIDs still standing in for media
// True while this client is still receiving the project it joined: the
// background download is running, or placeholders are still waiting for their
// media. Published as state.loading; local edits snap back meanwhile
// (revertWhileLoading) and editing unlocks once everything is here.
static bool g_mediaLoading = false;
// Mirror of status.background (the Rust download still streaming media).
static bool g_downloadBackground = false;
// After the download finished, placeholders get this long to resolve through
// the deferred-item path before we stop holding the editing gate for them.
// They stay pinned out of the diff either way (see pinPlaceholderItems).
static constexpr std::chrono::seconds PLACEHOLDER_GRACE{20};
static std::chrono::steady_clock::time_point g_placeholderGraceSince{};
static bool g_placeholdersGivenUp = false;
static std::chrono::steady_clock::time_point g_lastCapture{};
static std::chrono::steady_clock::time_point g_lastFullScan{};
// Client only: cumulative count of own proposals the owner overrode, as
// reported by reamesh_status ("reverts"); deltas become activity-log events.
static long g_lastReverts = 0;
// True once it is safe to propose local edits: always for the owner, and for a
// client only after the owner's first authoritative state has been applied and
// re-baselined. Until then a client must stay silent: opening the .rpp and
// REAPER's own load side effects must never be diffed against a not-yet-synced
// baseline and shipped as a burst of phantom proposals the owner rejects (the
// old "everything snapped back the moment I joined" bug).
static bool g_bootstrapSynced = false;
static std::chrono::steady_clock::time_point g_clientActiveSince{};

// "Join without effects": the user chose the trust dialog's second button, so
// this client opens a copy of the downloaded project with every FX chain
// (track, input, take, master) stripped, and stays STRICTLY read-only for the
// session: it never captures or proposes, and it drops fx fields (and take-FX
// blocks) from incoming applies. The read-only part is what makes the mode
// safe: a client that proposed anything from a stripped project would sooner
// or later push a chunk with the host's plugins missing and wipe their work.
static bool g_noFx = false;
// The stripped copy such a join opens, beside the downloaded project.
constexpr const char* kNoFxCopy = ".reamesh-nofx.rpp";
// Pre-host warning ({files,bytes,free,cloud,enough} or null): hosting would
// copy this much external media into the project folder (and/or the project
// lives in a cloud-synced folder). The app confirms before the host proceeds.
static json g_hostWarning;
// Times a host ended at a cancelled Save As. Published so the app can stop its
// spinner: the user answered the dialog, so there is no error to report.
static long g_hostAborted = 0;
// Post-download plugin verification ({extras:[...],listed} or null): the
// received .rpp loads plugins the host's manifest meta didn't list. The open
// is held until the app confirms (open_confirm), has it opened without plugins
// (open_no_fx, only while `nofx` says so) or the user leaves.
static json g_pendingVerify;
static std::string g_pendingOpenPath;  // project path held back for that answer
// Follow mode: peer id whose transport/view this REAPER mirrors ("" = none).
static std::string g_followPeer;
static std::string g_followLastFocus;   // last focus GUID acted on
static double g_followLastPlay = -1.0;  // last beacon position acted on
static double g_followV0 = 0.0, g_followV1 = 0.0;  // last adopted view span
static std::string g_followLastSel;     // last mirrored item selection (joined GUIDs)
static std::string g_followLastFx;      // last mirrored FX-window descriptor (dumped JSON)
// The FX window follow mode opened on this REAPER, so it can be closed (or
// switched) when the followed peer moves on. Only what follow mode itself
// opened is ever closed: the user's own windows are theirs.
struct FollowFx {
  std::string track;  // track GUID
  std::string item;   // item GUID for a take FX, "" for a track FX
  int take = 0;       // take index (take FX)
  int fx = 0;         // FX index (raw REAPER index: may carry the input-FX / container bits)
  bool flt = false;   // floating window (else the chain window)
  bool valid = false;
};
static FollowFx g_followFxOpen;
// The followed peer's item drag, from their cursor messages (cursorPump):
// where their pointer holds the dragged items, which follow mode keeps in view
// (followTrackDrag). `userView` is set once the local user scrolls or zooms
// during the drag: from then on the view is theirs until the drag ends, like
// every other follow mirror leaves the follower's own change standing.
struct FollowDrag {
  bool on = false;
  double t = 0;       // project seconds under their pointer
  std::string track;  // track GUID under their pointer ("" below the last track)
  bool moved = false;  // the pointer moved since the view last checked it
  bool userView = false;
  std::chrono::steady_clock::time_point at{};        // last cursor message
  std::chrono::steady_clock::time_point scrolled{};  // our last vertical scroll
};
static FollowDrag g_followDrag;
// The arrange view as follow mode left it at the end of its last tick, to tell
// the user's own scroll or zoom from follow mode's.
struct FollowView {
  bool valid = false;
  double v0 = 0, v1 = 0, rowsY = 0;
};
static FollowView g_followView;
// Presence detail this user beacons for followers: the selected item GUIDs and
// the FX window being edited in. Sampled at most every 100ms (the fast beacon
// cadence) because a selection walk isn't free on a big project and the beacon
// leaves no faster than that anyway.
static constexpr size_t kPresenceSelMax = 256;
static json g_presSel = json::array();
static json g_presFx;  // null = no FX window open
static std::chrono::steady_clock::time_point g_presSampled{};
// Last re-seek of a rolling transport (steady_clock), so drift correction
// can never turn into a stutter: re-seeks are audible, one per second at most.
static std::chrono::steady_clock::time_point g_followLastSeek{};
// Follow-mode drift tolerance (seconds) between our play position and the
// followed peer's estimated one before we re-seek. Beacons arrive every ~100ms
// while we follow and their age + half the RTT is compensated, so the estimate
// is good to well under 100ms; the tolerance stays generous because a re-seek
// is an audible glitch and the two REAPERs free-run at the same rate anyway.
static constexpr double kFollowDriftSec = 0.5;
// Hosting: mtime of the served .rpp when the session meta (track count +
// plugin list) was last computed; a mid-session save changes the served file,
// so the meta follows it.
static fs::file_time_type g_metaRppMtime{};
static std::chrono::steady_clock::time_point g_lastMetaCheck{};

// Defined in the control-server section below; used before that point.
static std::string jsonStr(const json& j, const char* key);
static bool jsonBool(const json& j, const char* key, bool dflt);
static double jsonNum(const json& j, const char* key, double dflt);
static json handleJson(char* (*fn)(ReameshHandle*), const json& fallback);
static void openDownloadedProject(std::string path);
static void finishDownload(std::string path);

// A session this client lost the connection to: what going back takes. Stays
// after a failed or cancelled auto-rejoin for the Lobby's reconnect button, until
// the user hosts, joins or leaves something else.
struct LastSession {
  std::string sessionId;
  // The peer id that hosted it: a session id is public, so one announced by anyone
  // else is not the session the user agreed to join.
  std::string owner;
  std::string sessionName;
  std::string passphrase;
  // Invite ticket the session was joined through (empty for LAN-discovered
  // sessions). A ticket host is usually NOT on this LAN, so waiting for its
  // lobby announce would wait forever: the rejoin re-dials the ticket instead.
  std::string ticket;
  // The linked folder the session was joined into ("" = a staging folder). A way
  // back never overwrites: the core refuses it when the copy has changed since,
  // and only the trust dialog can ask about that. A staging folder kept since
  // counts as one too (see wayBackDest).
  std::string dest;
  // The core refused that folder, and would again: only the dialog can go on.
  bool refused = false;
  // The folder the session's copy was in, whichever kind.
  std::string dir;
};
static std::optional<LastSession> g_lastSession;

// In-flight automatic rejoin after the host vanished without a farewell
// (network blip / crash). While set, the Browsing tick watches the lobby for
// the same session id and rejoins with the remembered passphrase.
struct Reconnect : LastSession {
  std::chrono::steady_clock::time_point deadline;
};
static std::optional<Reconnect> g_reconnect;
// The rejoin by invite that is under way: a host that isn't back yet is dialed
// again until the deadline.
static std::optional<Reconnect> g_redial;
// Passphrase the current session was joined with, kept for auto-rejoin.
static std::string g_joinPassphrase;
// Invite ticket the current session was joined with ("" = discovered on the
// LAN), kept for auto-rejoin like the passphrase.
static std::string g_joinTicket;
// Peer id of the host an announced session was joined from, kept likewise.
static std::string g_joinOwner;
// The newest "save as" this REAPER has written its open edits out for.
static double g_copyFlushed = 0;
// Linked folder the current session was joined into ("" = a staging folder),
// kept for auto-rejoin like the ticket.
static std::string g_joinDest;
// Hosting: the project's lasting id, which a guest's linked copy goes by.
static std::string g_hostProjectId;

// Parameter-free, keybindable convenience actions. The ReaMesh app is the
// real UI and drives everything (browse/join/leave) over the control server;
// these are shortcuts for what a hand on the keyboard wants mid-session. The
// toggles report their state (toggleActionState), so a toolbar button lights.
enum class Act {
  Host,
  Leave,
  Ping,          // the HUD's Ping button: the edit cursor, under your name
  FollowHost,    // toggle
  FollowPinger,  // whoever pinged last (again: stop)
  FollowNext,    // cycles through everyone, then stops; on while following anyone
  FollowStop,
  JumpPing,      // the HUD ping's "jump there"
  MarkPing,      // the HUD ping's "keep as marker"
  Hud,           // toggle, the app's HUD setting
  Cursors,       // toggle, the app's "show others' cursors" setting
  StickNote,     // the HUD's note button
  Message,       // the HUD's field for a message to everyone
  NextNote,
  PrevNote,
  Notes,  // toggle, the app's "show notes in REAPER" setting
  OpenApp,
  Count
};
static custom_action_register_t g_actions[] = {
    {0, "REAMESH_HOST", "ReaMesh: Host a session with the current project", nullptr},
    {0, "REAMESH_LEAVE", "ReaMesh: Leave session / stop hosting", nullptr},
    {0, "REAMESH_PING", "ReaMesh: Ping the edit cursor to everyone in the session", nullptr},
    {0, "REAMESH_FOLLOW_HOST", "ReaMesh: Follow the host (toggle)", nullptr},
    {0, "REAMESH_FOLLOW_PINGER", "ReaMesh: Follow whoever pinged last", nullptr},
    {0, "REAMESH_FOLLOW_NEXT", "ReaMesh: Follow the next person (cycles, then stops)", nullptr},
    {0, "REAMESH_FOLLOW_STOP", "ReaMesh: Stop following", nullptr},
    {0, "REAMESH_JUMP_PING", "ReaMesh: Jump to the latest ping", nullptr},
    {0, "REAMESH_MARK_PING", "ReaMesh: Add a marker at the latest ping", nullptr},
    {0, "REAMESH_TOGGLE_HUD", "ReaMesh: Show/hide the session HUD", nullptr},
    {0, "REAMESH_TOGGLE_CURSORS", "ReaMesh: Show/hide other people's cursors", nullptr},
    {0, "REAMESH_STICK_NOTE", "ReaMesh: Stick a note here", nullptr},
    {0, "REAMESH_MESSAGE", "ReaMesh: Write a message to everyone in the session", nullptr},
    {0, "REAMESH_NEXT_NOTE", "ReaMesh: Jump to the next open note", nullptr},
    {0, "REAMESH_PREV_NOTE", "ReaMesh: Jump to the previous open note", nullptr},
    {0, "REAMESH_TOGGLE_NOTES", "ReaMesh: Show/hide notes in the arrange", nullptr},
    {0, "REAMESH_OPEN_APP", "ReaMesh: Open the ReaMesh app", nullptr},
};
static_assert(sizeof(g_actions) / sizeof(g_actions[0]) == (size_t)Act::Count,
              "one registration per Act");
static int g_actionCmd[(size_t)Act::Count] = {};
// Last toggle state a toolbar was told about, per action (-1 = not a toggle).
static int g_actionToggleSent[(size_t)Act::Count] = {};

// Activity log streamed to the ReaMesh app (never the REAPER console).
// Entries are structured ({"code", "params", "text"}) so the app can render
// them in the user's language; `text` is the English fallback for codes the
// app doesn't know (or a raw message when `code` is empty).
static std::deque<json> g_log;

static json logEvent(const char* code, json params, const std::string& text) {
  json e = {{"code", code}, {"params", std::move(params)}, {"text", text}};
  g_log.push_back(e);
  while (g_log.size() > 80) g_log.pop_front();
  return e;
}

// Structural activity events ("a track was added", "tempo changed", …) shown as
// the overlay's short feed. Two guards keep it signal, not noise: a mute window
// swallows the burst when a session first opens (the whole project arrives as
// one changeset), and identical events de-duplicate within a few seconds (one
// drag re-emits its field repeatedly). Join/leave and override notices call
// logEvent directly: those are never muted.
static std::chrono::steady_clock::time_point g_activityMuteUntil;
static std::deque<std::pair<std::string, std::chrono::steady_clock::time_point>> g_recentActivity;

static void muteActivity(std::chrono::seconds d) {
  g_activityMuteUntil = std::chrono::steady_clock::now() + d;
}

static void activityEvent(const char* code, json params, const std::string& text) {
  const auto now = std::chrono::steady_clock::now();
  if (now < g_activityMuteUntil) return;
  // The owner's whole project lands as one big changeset right after a client
  // connects; never narrate that settle as a flurry of "a track was added"
  // notices. The time mute above covers the burst's tail; this covers a slow
  // apply that outruns it (bootstrap flips true on the first applied state).
  if (g_mode == Mode::ClientActive && !g_bootstrapSynced) return;
  const std::string key = std::string(code) + '|' + text;
  for (const auto& [k, when] : g_recentActivity)
    if (k == key && now - when < std::chrono::seconds(3)) return;
  g_recentActivity.push_back({key, now});
  while (g_recentActivity.size() > 16) g_recentActivity.pop_front();
  logEvent(code, std::move(params), text);
}

// ---------- state-chunk utilities ----------

// Full state chunk of a track or media item (RPP-syntax text).
static std::string objectStateChunk(void* obj) {
  char* raw = GetSetObjectState(obj, "");
  if (!raw) return "";
  std::string out(raw);
  FreeHeapPtr(raw);
  return out;
}

static void setObjectStateChunk(void* obj, const std::string& chunk) {
  char* ret = GetSetObjectState(obj, chunk.c_str());
  if (ret) FreeHeapPtr(ret);  // non-null only for the getter path, but be safe
}

static std::string_view ltrim(std::string_view s) {
  while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
  return s;
}

// Volatile per-user UI state inside chunks: selection, which FX window is
// open, dock state, floating window rects. Synced verbatim they would make
// peers fight over selection and pop each other's plugin windows open, and
// they bump the diff on every click. Envelope ARM and VIS lines are in the
// same bucket: which envelope is armed/visible is the local user's automation
// workflow, not document state (REAPER falls back to defaults when an applied
// envelope block carries neither).
//
// Every prefix here ends in a space (or is matched whole): chunks carry base64
// plugin-state lines, and base64's alphabet includes upper-case letters but
// never a space, so an unanchored prefix like "FLOAT" would also swallow a
// payload line that happens to begin "FLOATxxxx…", silently truncating the FX
// state that then goes on the wire. (A currently floating FX window is written
// as `FLOAT x y w h`, a closed one as `FLOATPOS x y w h`: both per-user.)
static bool isVolatileChunkLine(std::string_view trimmed) {
  return trimmed.rfind("SEL ", 0) == 0 || trimmed.rfind("SHOW ", 0) == 0 ||
         trimmed.rfind("LASTSEL ", 0) == 0 || trimmed.rfind("DOCKED ", 0) == 0 ||
         trimmed.rfind("FLOATPOS ", 0) == 0 || trimmed.rfind("FLOAT ", 0) == 0 ||
         trimmed == "FLOAT" ||
         trimmed.rfind("WNDRECT ", 0) == 0 ||
         trimmed.rfind("ARM ", 0) == 0 || trimmed.rfind("VIS ", 0) == 0;
}

// REAPER writes media paths with the platform's separator, so an item captured
// on Windows carries `FILE "Media\take.wav"`. macOS cannot resolve that at all
// on POSIX a backslash is an ordinary filename character, not a separator:
// so every item from a Windows host would land with dead media. Forward
// slashes work on both, so that is what goes on the wire. Windows REAPER
// re-serializes them back to backslashes locally, and this normalizes them
// away again on the next capture, so the round trip stays byte-stable.
//
// Only the quoted path is touched: the rest of a chunk (base64 FX state in
// particular) must survive verbatim.
static std::string normalizeFilePathLine(std::string_view line) {
  std::string out(line);
  const size_t q1 = out.find('"');
  const size_t q2 = out.rfind('"');
  if (q1 == std::string::npos || q2 <= q1) return out;
  std::replace(out.begin() + q1 + 1, out.begin() + q2, '\\', '/');
  return out;
}

static std::string normalizeChunk(const std::string& chunk) {
  std::string out;
  out.reserve(chunk.size());
  size_t pos = 0;
  while (pos < chunk.size()) {
    size_t eol = chunk.find('\n', pos);
    if (eol == std::string::npos) eol = chunk.size();
    std::string_view line(chunk.data() + pos, eol - pos);
    // REAPER serializes chunks with the platform's line ending: the very same
    // track reads back CRLF on Windows and LF on macOS. Left alone, every
    // chunk-carried field would look changed to a peer on the other platform
    // and the two would overwrite each other forever. LF-only on the wire:
    // REAPER's parser accepts either on apply, so this round-trips stably.
    if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
    const std::string_view trimmed = ltrim(line);
    if (!isVolatileChunkLine(trimmed)) {
      if (trimmed.rfind("FILE \"", 0) == 0)
        out.append(normalizeFilePathLine(line));
      else
        out.append(line);
      out.push_back('\n');
    }
    pos = eol + 1;
  }
  return out;
}

// The synced top-level parts of a track chunk:
//   <FXCHAIN>      the track FX chain
//   <FXCHAIN_REC>  the input (record) FX chain
//   *ENV* blocks   automation envelopes, except AUX*ENV send envelopes,
//                  which belong to the AUXRECV receive they follow and ride
//                  in `recv` so the pairing survives splicing
//   AUXRECV lines  receives (with their AUX*ENV send-envelope blocks)
//   GROUP_FLAGS*   grouping/VCA membership bitmasks
//   LOCK           track control lock
// Items (<ITEM>) deliberately stay out: they are synced per-item through the
// "items" section.
static bool isEnvTag(std::string_view tag) {
  return tag.find("ENV") != std::string_view::npos;
}

struct TrackBlocks {
  std::string fxchain;
  std::string recfx;
  std::string env;
  std::string recv;
  std::string group;
  std::string lock;
};

// Part kinds, in the order they are emitted when several land at the same
// insertion point (roughly REAPER's own chunk order; the parser is
// order-tolerant).
enum TrackPartKind { kLock = 0, kGroup, kRecv, kRecFx, kFxChain, kEnv, kPartCount };

static std::string_view blockTag(std::string_view trimmed) {
  if (trimmed.empty() || trimmed.front() != '<') return {};
  std::string_view tag = trimmed.substr(1);
  return tag.substr(0, tag.find_first_of(" \t"));
}

// Classify a depth-1 line of a track chunk; `tag` is the block tag when the
// line opens a block, empty otherwise. -1 for everything that isn't a synced
// part (scalar lines, <ITEM> blocks, ...).
static int trackPartKind(std::string_view trimmed, std::string_view tag) {
  if (!tag.empty()) {
    if (tag == "FXCHAIN") return kFxChain;
    if (tag == "FXCHAIN_REC") return kRecFx;
    if (isEnvTag(tag)) return tag.rfind("AUX", 0) == 0 ? kRecv : kEnv;
    return -1;
  }
  if (trimmed.rfind("AUXRECV ", 0) == 0) return kRecv;
  if (trimmed.rfind("GROUP_FLAGS", 0) == 0) return kGroup;  // + GROUP_FLAGS_HIGH
  if (trimmed.rfind("LOCK ", 0) == 0) return kLock;
  return -1;
}

// Extract the synced parts from a (normalized) track chunk, in document order
// within each part (receives keep their send envelopes interleaved).
static TrackBlocks extractTrackBlocks(const std::string& chunk) {
  TrackBlocks out;
  std::string* dest[kPartCount] = {&out.lock,  &out.group,   &out.recv,
                                   &out.recfx, &out.fxchain, &out.env};
  int depth = 0;
  int collectKind = -1;  // >= 0 while inside a collected block
  size_t pos = 0;
  while (pos < chunk.size()) {
    size_t eol = chunk.find('\n', pos);
    if (eol == std::string::npos) eol = chunk.size();
    std::string_view line(chunk.data() + pos, eol - pos);
    std::string_view t = ltrim(line);
    bool opens = !t.empty() && t.front() == '<';
    if (collectKind < 0 && depth == 1 && !t.empty()) {
      int k = trackPartKind(t, blockTag(t));
      if (k >= 0) {
        if (opens) {
          collectKind = k;  // the block, opener included, collects below
        } else {
          dest[k]->append(line);
          dest[k]->push_back('\n');
        }
      }
    }
    if (collectKind >= 0) {
      dest[collectKind]->append(line);
      dest[collectKind]->push_back('\n');
    }
    if (opens) {
      ++depth;
    } else if (t == ">") {
      --depth;
      if (collectKind >= 0 && depth == 1) collectKind = -1;
    }
    pos = eol + 1;
  }
  return out;
}

// Patch for replaceTrackBlocks: non-null members replace that part of the
// chunk (empty string = remove that part), null members are left alone.
struct TrackBlocksPatch {
  const std::string* fxchain = nullptr;
  const std::string* recfx = nullptr;
  const std::string* env = nullptr;
  const std::string* recv = nullptr;  // local (track-index) AUXRECV form
  const std::string* group = nullptr;
  const std::string* lock = nullptr;
};

// Rebuild a track chunk with the patched parts replaced. Each replacement
// lands where the first old segment of its kind was, else before the first
// item, else before the closing ">".
static std::string replaceTrackBlocks(const std::string& chunk, const TrackBlocksPatch& p) {
  const std::string* repl[kPartCount] = {p.lock, p.group, p.recv, p.recfx, p.fxchain, p.env};

  std::vector<std::string> lines;
  {
    size_t pos = 0;
    while (pos < chunk.size()) {
      size_t eol = chunk.find('\n', pos);
      if (eol == std::string::npos) eol = chunk.size();
      lines.emplace_back(chunk.substr(pos, eol - pos));
      pos = eol + 1;
    }
  }

  std::vector<std::string> out;
  out.reserve(lines.size());
  int depth = 0;
  int skipUntilDepth = -1;  // inside a block being removed
  size_t anchor[kPartCount];
  for (size_t& a : anchor) a = std::string::npos;
  size_t firstItemAt = std::string::npos;

  for (const std::string& line : lines) {
    std::string_view t = ltrim(line);
    bool opens = !t.empty() && t.front() == '<';
    bool closes = (t == ">");

    if (skipUntilDepth < 0 && depth == 1 && !t.empty()) {
      std::string_view tag = blockTag(t);
      int k = trackPartKind(t, tag);
      if (k >= 0 && repl[k]) {
        if (anchor[k] == std::string::npos) anchor[k] = out.size();
        if (opens) {
          skipUntilDepth = depth;  // skip until the block closes
          ++depth;
        }
        continue;  // line dropped / block skipped
      }
      if (opens && tag == "ITEM" && firstItemAt == std::string::npos)
        firstItemAt = out.size();
    }

    if (opens) {
      ++depth;
    } else if (closes) {
      --depth;
      if (skipUntilDepth >= 0 && depth == skipUntilDepth) {
        skipUntilDepth = -1;
        continue;
      }
    }
    if (skipUntilDepth >= 0) continue;
    out.push_back(line);
  }

  const size_t fallback =
      (firstItemAt != std::string::npos) ? firstItemAt : (out.empty() ? 0 : out.size() - 1);
  std::vector<std::vector<int>> insAt(out.size() + 1);
  for (int k = 0; k < kPartCount; ++k) {
    if (!repl[k]) continue;
    size_t a = (anchor[k] != std::string::npos) ? anchor[k] : fallback;
    if (a > out.size()) a = out.size();
    insAt[a].push_back(k);  // ascending k = canonical order at equal spots
  }

  std::string result;
  result.reserve(chunk.size() + 256);
  for (size_t i = 0; i <= out.size(); ++i) {
    for (int k : insAt[i]) {
      if (repl[k]->empty()) continue;
      result += *repl[k];  // parts end in '\n' by construction
      if (result.back() != '\n') result.push_back('\n');
    }
    if (i < out.size()) {
      result += out[i];
      result.push_back('\n');
    }
  }
  return result;
}

// Receives cross the wire with the source-track GUID in place of the AUXRECV
// line's leading track index: indices are per-peer, GUIDs are the shared
// identity, and the GUID form is stable across reorders, so a track move
// doesn't re-emit every receive as an edit. `mapEndpoint` converts the
// leading token; returning "" drops the whole unit (the AUXRECV line plus the
// AUX*ENV send-envelope blocks that follow it), used when the source track
// doesn't exist on this side. Anything before the first AUXRECV line belongs
// to no unit and is dropped too.
static std::string transformRecvUnits(
    const std::string& recv, const std::function<std::string(const std::string&)>& mapEndpoint) {
  std::string out;
  bool dropping = true;
  int depth = 0;
  size_t pos = 0;
  while (pos < recv.size()) {
    size_t eol = recv.find('\n', pos);
    if (eol == std::string::npos) eol = recv.size();
    std::string_view line(recv.data() + pos, eol - pos);
    std::string_view t = ltrim(line);
    if (depth == 0 && t.rfind("AUXRECV ", 0) == 0) {
      std::string_view rest = t.substr(8);
      size_t sp = rest.find_first_of(" \t");
      std::string tok(rest.substr(0, sp == std::string_view::npos ? rest.size() : sp));
      std::string mapped = mapEndpoint(tok);
      dropping = mapped.empty();
      if (!dropping) {
        out.append(line.substr(0, line.size() - t.size()));  // keep indentation
        out += "AUXRECV ";
        out += mapped;
        out.append(rest.substr(tok.size()));
        out.push_back('\n');
      }
    } else if (!dropping) {
      out.append(line);
      out.push_back('\n');
    }
    if (!t.empty() && t.front() == '<') {
      ++depth;
    } else if (t == ">") {
      --depth;
    }
    pos = eol + 1;
  }
  return out;
}

// All quoted FILE references in an item chunk (media sources).
static std::string rppQuotedToken(std::string_view line, size_t from);
static int colorToWire(int native);
static int colorFromWire(int wire);

static std::vector<std::string> chunkFilePaths(const std::string& chunk) {
  std::vector<std::string> out;
  size_t pos = 0;
  while (pos < chunk.size()) {
    size_t eol = chunk.find('\n', pos);
    if (eol == std::string::npos) eol = chunk.size();
    std::string_view t = ltrim(std::string_view(chunk.data() + pos, eol - pos));
    if (t.rfind("FILE ", 0) == 0) {
      // REAPER quotes a path with ", or with ' / ` when the path itself
      // contains quotes: rppQuotedToken understands all three.
      std::string path = rppQuotedToken(t, 5);
      if (!path.empty()) out.push_back(std::move(path));
    }
    pos = eol + 1;
  }
  return out;
}

// Whether a media path a peer sent could make this REAPER read a file outside
// its own project folder (or reach another host): on the wire every in-project
// path is project-relative (relativizeChunkFiles), so an absolute, UNC,
// drive-letter or URL-like path, an empty / "." / ".." component, a leading
// "~", a control character or a double quote (REAPER quotes such a path with '
// or `, and it is never relativized) all mean "not a session file". An empty
// path names no file. Mirrors media_path_unsafe in the Rust core.
static bool mediaPathUnsafe(std::string_view path) {
  if (path.empty()) return false;
  for (const char c : path)
    if (c == '"' || c == ':' || (unsigned char)c < 0x20 || c == 0x7f) return true;
  if (path.front() == '/' || path.front() == '\\') return true;
  size_t start = 0;
  for (bool first = true; start <= path.size(); first = false) {
    size_t end = path.find_first_of("/\\", start);
    if (end == std::string_view::npos) end = path.size();
    const std::string_view part = path.substr(start, end - start);
    if (part.empty() || part == "." || part == ".." || (first && part == "~")) return true;
    start = end + 1;
  }
  return false;
}

// Does `text` (an item chunk, or an FX chain / envelope / receive block) carry
// a FILE line, at any nesting depth, whose path is unsafe (mediaPathUnsafe)?
// The keyword is matched case-insensitively and the path may be quoted with
// ", ' or `, or not at all; an unterminated quote counts as unsafe. Mirrors
// chunk_has_unsafe_file_path in the Rust core. Unit-tested by chunk_test.cpp.
static bool chunkHasUnsafeFilePath(const std::string& text) {
  size_t pos = 0;
  while (pos < text.size()) {
    size_t eol = text.find('\n', pos);
    if (eol == std::string::npos) eol = text.size();
    std::string_view t = ltrim(std::string_view(text.data() + pos, eol - pos));
    pos = eol + 1;
    if (t.size() < 4) continue;
    bool kw = true;
    for (size_t i = 0; i < 4; ++i)
      if (toupper((unsigned char)t[i]) != "FILE"[i]) kw = false;
    if (!kw) continue;
    std::string_view rest = t.substr(4);
    if (!rest.empty() && rest.front() != ' ' && rest.front() != '\t') continue;  // FILEX…
    rest = ltrim(rest);
    while (!rest.empty() && (rest.back() == '\r' || rest.back() == ' ' || rest.back() == '\t'))
      rest.remove_suffix(1);
    if (rest.empty()) continue;
    std::string_view path;
    const char q = rest.front();
    if (q == '"' || q == '\'' || q == '`') {
      const size_t close = rest.find(q, 1);
      if (close == std::string_view::npos) return true;  // unterminated
      path = rest.substr(1, close - 1);
    } else {
      path = rest.substr(0, rest.find_first_of(" \t"));
    }
    if (mediaPathUnsafe(path)) return true;
  }
  return false;
}

static bool isRelativePath(const std::string& p) {
  if (p.empty() || p.front() == '/' || p.front() == '\\') return false;
  if (p.size() >= 2 && isalpha((unsigned char)p[0]) && p[1] == ':') return false;
  return true;
}

// `path` relative to `dir` ('/'-separated) when it lies strictly inside it,
// else "". Purely lexical: both come from REAPER (the project path and the
// paths it resolved against it), so they share their spelling. Separators
// compare equal either way; drive-letter paths compare case-insensitively.
static std::string pathInsideDir(std::string path, std::string dir) {
  std::replace(path.begin(), path.end(), '\\', '/');
  std::replace(dir.begin(), dir.end(), '\\', '/');
  while (dir.size() > 1 && dir.back() == '/') dir.pop_back();
  if (dir.empty() || isRelativePath(dir) || path.size() <= dir.size() + 1) return "";
  if (path[dir.size()] != '/') return "";
  const bool drive = dir.size() >= 2 && dir[1] == ':';
  for (size_t i = 0; i < dir.size(); ++i) {
    const char a = path[i], b = dir[i];
    if (a == b) continue;
    if (!drive || tolower((unsigned char)a) != tolower((unsigned char)b)) return "";
  }
  std::string rel = path.substr(dir.size() + 1);
  // A ".." component would climb back out; "." components are noise REAPER
  // never writes. Either way: not a clean in-project path, leave it alone.
  size_t start = 0;
  while (start <= rel.size()) {
    size_t end = rel.find('/', start);
    if (end == std::string::npos) end = rel.size();
    const std::string_view part(rel.data() + start, end - start);
    if (part.empty() || part == "." || part == "..") return "";
    start = end + 1;
  }
  return rel;
}

// REAPER serializes an item's media as an ABSOLUTE path (`FILE
// "/Users/ben/Song/Audio/kick.wav"`), whatever the .rpp says. Sent like that, a
// peer on the same machine (two REAPER instances, or a joined copy next to the
// original) resolves it to the OTHER peer's file, which exists there: its take
// then reads from outside its own project, internalizeExternalMedia copies the
// file into its project root and repoints, its next edit sends that absolute
// path back, and the other side does the same. Every in-project source ended
// up duplicated in the project root. On the wire media paths are therefore
// project-relative: each REAPER resolves `Audio/kick.wav` against its own
// project folder (and writes it back absolute, which this maps again, so the
// round trip stays byte-stable). Paths outside every `dirs` entry are left
// as they are. Only double-quoted FILE paths are rewritten; REAPER uses ' or `
// only for a path that itself contains a double quote, which stays absolute.
static std::string relativizeChunkFiles(const std::string& chunk,
                                        const std::vector<std::string>& dirs) {
  std::string out;
  out.reserve(chunk.size());
  size_t pos = 0;
  while (pos < chunk.size()) {
    size_t eol = chunk.find('\n', pos);
    const bool hasEol = eol != std::string::npos;
    if (!hasEol) eol = chunk.size();
    const std::string_view line(chunk.data() + pos, eol - pos);
    const std::string_view t = ltrim(line);
    std::string rel;
    size_t q1 = std::string_view::npos, q2 = std::string_view::npos;
    if (t.rfind("FILE \"", 0) == 0) {
      q1 = line.find('"');
      q2 = line.find('"', q1 + 1);
      if (q2 != std::string_view::npos) {
        const std::string path(line.substr(q1 + 1, q2 - q1 - 1));
        for (const std::string& d : dirs)
          if (!(rel = pathInsideDir(path, d)).empty()) break;
      }
    }
    if (rel.empty()) {
      out.append(line);
    } else {
      out.append(line.substr(0, q1 + 1));
      out.append(rel);
      out.append(line.substr(q2));
    }
    if (hasEol) out.push_back('\n');
    pos = eol + 1;
  }
  return out;
}

// An item chunk with every double-quoted `FILE "<from>"` path replaced by `to`.
// How a take behind a section/reverse wrapper is repointed to its in-project
// copy: swapping the take's source object would drop the wrapper. Paths with a
// double quote in them are left alone (REAPER quotes those differently).
static std::string repointChunkFile(const std::string& chunk, const std::string& from,
                                    const std::string& to) {
  if (from.empty() || to.find('"') != std::string::npos) return chunk;
  std::string out;
  out.reserve(chunk.size() + to.size());
  size_t pos = 0;
  while (pos < chunk.size()) {
    size_t eol = chunk.find('\n', pos);
    const bool hasEol = eol != std::string::npos;
    if (!hasEol) eol = chunk.size();
    const std::string_view line(chunk.data() + pos, eol - pos);
    size_t q1 = std::string_view::npos, q2 = std::string_view::npos;
    if (ltrim(line).rfind("FILE \"", 0) == 0) {
      q1 = line.find('"');
      q2 = line.find('"', q1 + 1);
    }
    if (q2 != std::string_view::npos && line.substr(q1 + 1, q2 - q1 - 1) == from) {
      out.append(line.substr(0, q1 + 1));
      out.append(to);
      out.append(line.substr(q2));
    } else {
      out.append(line);
    }
    if (hasEol) out.push_back('\n');
    pos = eol + 1;
  }
  return out;
}

// The inverse, applied to every incoming item chunk before REAPER sees it:
// each project-relative double-quoted FILE path becomes `dir`/path, in the
// separator `dir` is spelled with. Leaving the resolution to REAPER failed on
// a real project: the host's folder was "Reaper Projekte " (trailing space),
// a guest's newly added sound arrived as "Whoosh.wav", REAPER resolved it
// somewhere else, the item stayed offline and the project saved a path to a
// file that doesn't exist. The file the fetch put at projectDir()/path is
// exactly what this names. Recapture maps the absolute path back to the same
// relative text, so the round trip stays byte-stable. Paths that climb out
// ("..") or are already absolute stay as they are; so does everything when
// `dir` is empty (no saved project). On Windows the rest of the path takes
// backslashes even where the folder holds both kinds, as a joined copy's does
// (the resource path plus "/ReaMesh"): REAPER writes a path relative into the
// .rpp only when a backslash follows the project folder, and with an absolute one
// a copy of that folder would keep reading the old folder's media.
static std::string absolutizeChunkFiles(const std::string& chunk, std::string dir) {
  if (dir.empty() || isRelativePath(dir)) return chunk;
  const bool backslash = dir[0] == '\\' || (dir.size() >= 2 && dir[1] == ':');
  const char sep = backslash ? '\\' : '/';
  while (dir.size() > 1 && (dir.back() == '/' || dir.back() == '\\')) dir.pop_back();
  std::string out;
  out.reserve(chunk.size() + 256);
  size_t pos = 0;
  while (pos < chunk.size()) {
    size_t eol = chunk.find('\n', pos);
    const bool hasEol = eol != std::string::npos;
    if (!hasEol) eol = chunk.size();
    const std::string_view line(chunk.data() + pos, eol - pos);
    const std::string_view t = ltrim(line);
    std::string abs;
    size_t q1 = std::string_view::npos, q2 = std::string_view::npos;
    if (t.rfind("FILE \"", 0) == 0) {
      q1 = line.find('"');
      q2 = line.find('"', q1 + 1);
      if (q2 != std::string_view::npos) {
        std::string rel(line.substr(q1 + 1, q2 - q1 - 1));
        std::replace(rel.begin(), rel.end(), '\\', '/');
        // Same cleanliness rule as pathInsideDir: no empty, "." or ".." part.
        bool clean = isRelativePath(rel);
        for (size_t start = 0; clean && start <= rel.size();) {
          size_t end = rel.find('/', start);
          if (end == std::string::npos) end = rel.size();
          const std::string_view part(rel.data() + start, end - start);
          clean = !part.empty() && part != "." && part != "..";
          start = end + 1;
        }
        if (clean) {
          if (backslash) std::replace(rel.begin(), rel.end(), '/', '\\');
          abs = dir + sep + rel;
        }
      }
    }
    if (abs.empty()) {
      out.append(line);
    } else {
      out.append(line.substr(0, q1 + 1));
      out.append(abs);
      out.append(line.substr(q2));
    }
    if (hasEol) out.push_back('\n');
    pos = eol + 1;
  }
  return out;
}

// ---------- media paths spelled in another case ----------
//
// macOS and Windows ignore case in file names, Linux does not. A project made
// on one of the former can name `Audio/Kick.wav` while its folder holds
// `audio/kick.wav`: there both reach the file, on Linux the item's media is
// missing. The wire keeps the spelling it has (changing it would be an edit by
// whoever happens to run Linux). Instead REAPER is handed each path as this
// disk spells it, and capture maps that spelling back, so the round trip stays
// byte-stable. A path that exists as written is left alone, which on a file
// system that ignores case is every path. Unit-tested by tools/chunk_test.cpp.

// Lower case of one code point, for the scripts file names are commonly
// written in: Latin with its accented letters, Greek, Cyrillic.
static char32_t lowerCodePoint(char32_t c) {
  if (c < 0x80) return (c >= 'A' && c <= 'Z') ? c + 32 : c;
  if (c >= 0xC0 && c <= 0xDE && c != 0xD7) return c + 32;
  if ((c >= 0x100 && c <= 0x137) || (c >= 0x14A && c <= 0x177)) return c | 1;
  if ((c >= 0x139 && c <= 0x148) || (c >= 0x179 && c <= 0x17E)) return (c & 1) ? c + 1 : c;
  if (c == 0x178) return 0xFF;
  if (c >= 0x391 && c <= 0x3A9 && c != 0x3A2) return c + 32;
  if (c >= 0x400 && c <= 0x40F) return c + 80;
  if (c >= 0x410 && c <= 0x42F) return c + 32;
  return c;
}

// A file name's comparison key: UTF-8 in, lower-cased UTF-8 out. Bytes that
// are not UTF-8 pass through.
static std::string foldFileName(std::string_view s) {
  std::string out;
  out.reserve(s.size());
  for (size_t i = 0; i < s.size();) {
    const unsigned char b = (unsigned char)s[i];
    const int n = b < 0x80 ? 1 : (b >> 5) == 6 ? 2 : (b >> 4) == 14 ? 3 : (b >> 3) == 30 ? 4 : 0;
    bool ok = n > 0 && i + n <= s.size();
    char32_t c = n == 1 ? b : n == 2 ? (b & 0x1F) : n == 3 ? (b & 0x0F) : (b & 0x07);
    for (int k = 1; ok && k < n; ++k) {
      const unsigned char cb = (unsigned char)s[i + k];
      if ((cb & 0xC0) != 0x80) ok = false;
      else c = (c << 6) | (cb & 0x3F);
    }
    if (!ok) {
      out.push_back((char)b);
      ++i;
      continue;
    }
    c = lowerCodePoint(c);
    if (c < 0x80) {
      out.push_back((char)c);
    } else if (c < 0x800) {
      out.push_back((char)(0xC0 | (c >> 6)));
      out.push_back((char)(0x80 | (c & 0x3F)));
    } else if (c < 0x10000) {
      out.push_back((char)(0xE0 | (c >> 12)));
      out.push_back((char)(0x80 | ((c >> 6) & 0x3F)));
      out.push_back((char)(0x80 | (c & 0x3F)));
    } else {
      out.push_back((char)(0xF0 | (c >> 18)));
      out.push_back((char)(0x80 | ((c >> 12) & 0x3F)));
      out.push_back((char)(0x80 | ((c >> 6) & 0x3F)));
      out.push_back((char)(0x80 | (c & 0x3F)));
    }
    i += n;
  }
  return out;
}

// A folder's entries by comparison key (the smallest name where several share
// one). Listed at most once a second per folder: items waiting for their media
// ask on every tick.
static const std::map<std::string, std::string>& folderNamesFolded(const fs::path& dir) {
  struct Listing {
    std::chrono::steady_clock::time_point at;
    std::map<std::string, std::string> names;
  };
  static std::map<std::string, Listing> cache;
  const auto now = std::chrono::steady_clock::now();
  const std::string key = fsUtf8(dir);
  if (auto it = cache.find(key); it != cache.end() && now - it->second.at < std::chrono::seconds(1))
    return it->second.names;
  if (cache.size() > 64) cache.clear();
  Listing& l = cache[key];
  l.at = now;
  l.names.clear();
  std::error_code ec;
  for (fs::directory_iterator d(dir, ec), end; !ec && d != end; d.increment(ec)) {
    std::string name = fsUtf8(d->path().filename());
    auto [slot, fresh] = l.names.emplace(foldFileName(name), name);
    if (!fresh && name < slot->second) slot->second = std::move(name);
  }
  return l.names;
}

// `rel` (project-relative, '/'-separated) as the disk under `root` spells it:
// `rel` itself when it exists as written, another spelling when only that
// exists, "" when there is no such file.
static std::string pathOnDisk(const fs::path& root, const std::string& rel) {
  std::error_code ec;
  if (fs::exists(root / fsPath(rel), ec)) return rel;
  fs::path dir = root;
  std::string out;
  for (size_t start = 0; start <= rel.size();) {
    size_t end = rel.find('/', start);
    if (end == std::string::npos) end = rel.size();
    const std::string part = rel.substr(start, end - start);
    if (part.empty() || part == "." || part == "..") return "";
    std::string actual = part;
    if (!fs::exists(dir / fsPath(part), ec)) {
      const auto& names = folderNamesFolded(dir);
      const auto hit = names.find(foldFileName(part));
      if (hit == names.end()) return "";
      actual = hit->second;
    }
    if (!out.empty()) out += '/';
    out += actual;
    dir /= fsPath(actual);
    start = end + 1;
  }
  return out;
}

// Rewrites the project-relative double-quoted FILE paths of an item chunk, or
// of a whole project text, through `respell(item GUID, path)`: the path with
// '/' separators in, its replacement out ("" keeps the line as it is). The
// GUID is the IGUID of the item the line belongs to. Every other byte is kept.
static std::string respellChunkFiles(
    const std::string& text,
    const std::function<std::string(const std::string&, const std::string&)>& respell,
    bool* changed = nullptr) {
  std::string out;
  out.reserve(text.size() + 64);
  std::string guid;
  size_t pos = 0;
  while (pos < text.size()) {
    size_t eol = text.find('\n', pos);
    const bool hasEol = eol != std::string::npos;
    if (!hasEol) eol = text.size();
    const std::string_view line(text.data() + pos, eol - pos);
    const std::string_view t = ltrim(line);
    std::string to;
    size_t q1 = std::string_view::npos, q2 = std::string_view::npos;
    if (t.rfind("<ITEM", 0) == 0) {
      guid.clear();
    } else if (t.rfind("IGUID ", 0) == 0) {
      std::string_view g = t.substr(6);
      while (!g.empty() && (g.back() == '\r' || g.back() == ' ')) g.remove_suffix(1);
      guid.assign(g);
    } else if (t.rfind("FILE \"", 0) == 0) {
      q1 = line.find('"');
      q2 = line.find('"', q1 + 1);
      if (q2 != std::string_view::npos) {
        std::string rel(line.substr(q1 + 1, q2 - q1 - 1));
        std::replace(rel.begin(), rel.end(), '\\', '/');
        if (isRelativePath(rel)) to = respell(guid, rel);
        if (to == rel) to.clear();
      }
    }
    if (to.empty()) {
      out.append(line);
    } else {
      out.append(line.substr(0, q1 + 1));
      out.append(to);
      out.append(line.substr(q2));
      if (changed) *changed = true;
    }
    if (hasEol) out.push_back('\n');
    pos = eol + 1;
  }
  return out;
}

// Per item: the paths REAPER was handed in this disk's spelling, by that
// spelling, with the one the session uses. Emptied when a project is joined;
// an item's entry is replaced whenever its chunk is applied.
static std::map<std::string, std::map<std::string, std::string>> g_caseAlias;

// An incoming chunk (or the project text about to be opened) with each path in
// the spelling `root` holds, remembering what the session calls it.
static std::string spellPathsForDisk(const std::string& text, const fs::path& root,
                                     bool* changed = nullptr) {
  return respellChunkFiles(
      text,
      [&](const std::string& guid, const std::string& rel) -> std::string {
        const std::string disk = pathOnDisk(root, rel);
        if (disk.empty() || disk == rel) return "";
        g_caseAlias[guid][disk] = rel;
        return disk;
      },
      changed);
}

// A captured chunk with each path back in the session's spelling.
static std::string spellPathsForSession(const std::string& chunk) {
  if (g_caseAlias.empty()) return chunk;
  return respellChunkFiles(chunk, [](const std::string& guid, const std::string& rel) -> std::string {
    const auto item = g_caseAlias.find(guid);
    if (item == g_caseAlias.end()) return "";
    const auto alias = item->second.find(rel);
    return alias == item->second.end() ? "" : alias->second;
  });
}

// ---------- plugin inventory / FX stripping (pure text helpers) ----------
//
// Both sides of the join-preview story parse RPP text with the same helper:
// the host inventories the .rpp it serves (the manifest's "this project loads
// X, Y, Z" claim), and the client re-inventories the .rpp it actually received
// before opening it, so a dishonest host's list is caught, not trusted.
// Unit-tested by tools/chunk_test.cpp.

// The first quoted token after `from` in an RPP line. RPP quotes with ", ' or
// ` depending on what the payload itself contains.
static std::string rppQuotedToken(std::string_view line, size_t from) {
  for (size_t i = from; i < line.size(); ++i) {
    const char q = line[i];
    if (q == '"' || q == '\'' || q == '`') {
      const size_t close = line.find(q, i + 1);
      if (close == std::string_view::npos) return "";
      return std::string(line.substr(i + 1, close - i - 1));
    }
    if (line[i] != ' ' && line[i] != '\t') return "";  // unquoted payload
  }
  return "";
}

// The plugin a trimmed RPP line instantiates, "" when it opens no FX block:
// the display name of a <VST/<CLAP/<AU/<DX/<LV2 block (e.g. "VST3: Serum
// (Xfer Records)") and "JS: <path>" for a JS effect.
static std::string fxNameOfLine(std::string_view t) {
  const std::string_view tag = blockTag(t);
  if (tag == "VST" || tag == "CLAP" || tag == "AU" || tag == "DX" || tag == "LV2")
    return rppQuotedToken(t, 1 + tag.size());
  if (tag != "JS") return "";
  // JS lines carry the effect path, quoted only when it has spaces.
  std::string_view rest = ltrim(t.substr(1 + tag.size()));
  std::string name;
  if (!rest.empty() && (rest.front() == '"' || rest.front() == '\'' || rest.front() == '`')) {
    name = rppQuotedToken(rest, 0);
  } else {
    const size_t sp = rest.find_first_of(" \t");
    name = std::string(rest.substr(0, sp == std::string_view::npos ? rest.size() : sp));
  }
  return name.empty() ? "" : "JS: " + name;
}

// Every plugin an RPP-syntax text would instantiate, in document order,
// de-duplicated. Works on whole project files and on single chunks/blocks
// alike.
static std::vector<std::string> collectPlugins(const std::string& text) {
  std::vector<std::string> out;
  std::set<std::string> seen;
  size_t pos = 0;
  while (pos < text.size()) {
    size_t eol = text.find('\n', pos);
    if (eol == std::string::npos) eol = text.size();
    std::string_view line(text.data() + pos, eol - pos);
    if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
    std::string_view t = ltrim(line);
    if (!t.empty() && t.front() == '<') {
      std::string name = fxNameOfLine(t);
      if (!name.empty() && seen.insert(name).second) out.push_back(std::move(name));
    }
    pos = eol + 1;
  }
  return out;
}

// How many tracks use each plugin, one count per entry of collectPlugins(text)
// and in its order. A track counts once however often it loads the plugin
// (track FX, input FX, take FX of its items); everything outside a <TRACK>
// (the master chain) counts as one more.
static std::vector<int> collectPluginTracks(const std::string& text) {
  std::vector<std::string> order;
  std::map<std::string, std::set<int>> use;
  int depth = 0;
  int track = 0;  // 0 = outside every track
  int trackDepth = -1;
  int tracks = 0;
  size_t pos = 0;
  while (pos < text.size()) {
    size_t eol = text.find('\n', pos);
    if (eol == std::string::npos) eol = text.size();
    std::string_view line(text.data() + pos, eol - pos);
    if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
    std::string_view t = ltrim(line);
    if (!t.empty() && t.front() == '<') {
      if (trackDepth < 0 && blockTag(t) == "TRACK") {
        track = ++tracks;
        trackDepth = depth;
      } else {
        std::string name = fxNameOfLine(t);
        if (!name.empty()) {
          const auto [it, fresh] = use.try_emplace(name);
          if (fresh) order.push_back(name);
          it->second.insert(track);
        }
      }
      ++depth;
    } else if (t == ">") {
      --depth;
      if (trackDepth >= 0 && depth == trackDepth) {
        track = 0;
        trackDepth = -1;
      }
    }
    pos = eol + 1;
  }
  std::vector<int> out;
  out.reserve(order.size());
  for (const std::string& name : order) out.push_back(static_cast<int>(use[name].size()));
  return out;
}

// Remove every FX-carrying block from an RPP-syntax text, at any depth:
// <FXCHAIN> (track FX), <FXCHAIN_REC> (input FX), <TAKEFX> (per-take FX) and
// <MASTERFXLIST> (the master chain in a project file). With `takeFxOnly` only
// <TAKEFX> goes: that is the item-chunk variant used by the no-FX apply path.
// Output is LF-normalized (REAPER's parser accepts either ending).
static std::string stripFxBlocks(const std::string& text, bool takeFxOnly) {
  std::string out;
  out.reserve(text.size());
  int depth = 0;
  int skipUntilDepth = -1;
  size_t pos = 0;
  while (pos < text.size()) {
    size_t eol = text.find('\n', pos);
    if (eol == std::string::npos) eol = text.size();
    std::string_view line(text.data() + pos, eol - pos);
    if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
    std::string_view t = ltrim(line);
    const bool opens = !t.empty() && t.front() == '<';
    const bool closes = (t == ">");
    if (skipUntilDepth < 0 && opens) {
      const std::string_view tag = blockTag(t);
      const bool strip =
          tag == "TAKEFX" ||
          (!takeFxOnly && (tag == "FXCHAIN" || tag == "FXCHAIN_REC" || tag == "MASTERFXLIST"));
      if (strip) {
        skipUntilDepth = depth;
        ++depth;
        pos = eol + 1;
        continue;
      }
    }
    if (opens) {
      ++depth;
    } else if (closes) {
      --depth;
      if (skipUntilDepth >= 0 && depth == skipUntilDepth) {
        skipUntilDepth = -1;
        pos = eol + 1;
        continue;
      }
    }
    if (skipUntilDepth < 0) {
      out.append(line);
      out.push_back('\n');
    }
    pos = eol + 1;
  }
  return out;
}

// ---------- incoming-field validation (pure text helpers) ----------
//
// Everything a remote changeset carries is peer-authored text that ends up in
// REAPER: chunk parts are spliced into live track chunks, item chunks become
// items, strings land in REAPER's own fields. Capture only ever produces a
// narrow shape for each of them, so the apply side accepts exactly that shape
// and drops anything else (a part that carries a second block past its own
// would otherwise be spliced verbatim). The Rust owner repeats the cheap
// structural part of these checks before admitting a proposal.
// Unit-tested by tools/chunk_test.cpp.

// A decimal integer token ("0", "-1", "4294967295").
static bool isIntToken(std::string_view s) {
  if (!s.empty() && s.front() == '-') s.remove_prefix(1);
  if (s.empty() || s.size() > 20) return false;
  for (char c : s)
    if (c < '0' || c > '9') return false;
  return true;
}

// `KEYWORD int int ...` (at least one integer), whitespace-separated.
static bool isKeywordIntsLine(std::string_view t, std::string_view keyword) {
  std::vector<std::string_view> tok;
  size_t p = 0;
  while (p < t.size()) {
    while (p < t.size() && (t[p] == ' ' || t[p] == '\t')) ++p;
    size_t e = p;
    while (e < t.size() && t[e] != ' ' && t[e] != '\t') ++e;
    if (e > p) tok.push_back(t.substr(p, e - p));
    p = e;
  }
  if (tok.size() < 2 || tok[0] != keyword) return false;
  for (size_t i = 1; i < tok.size(); ++i)
    if (!isIntToken(tok[i])) return false;
  return true;
}

// Whether `text` is a well-formed value for the track part `kind`, exactly as
// extractTrackBlocks produces it from a track chunk:
//   - LF-only lines, '\n'-terminated, blocks balanced and closed;
//   - wrapped in a track chunk, the extraction yields `text` back for `kind`
//     byte-for-byte and nothing for any other part (so nothing rides along
//     outside the part's own lines/blocks);
//   - plus the part's own shape: one `LOCK <ints>` line; `GROUP_FLAGS[_HIGH]
//     <ints>` lines; receives that start with their AUXRECV line; envelope
//     blocks (and send envelopes) whose only nested block is extension data
//     (<EXT, one level deep: no item, source or plugin can hide in there);
//     exactly one FX chain block.
// Empty is always valid (it removes the part).
static bool validTrackPart(int kind, const std::string& text) {
  if (kind < 0 || kind >= kPartCount) return false;
  if (text.empty()) return true;
  if (text.back() != '\n' || text.find('\r') != std::string::npos ||
      text.find('\0') != std::string::npos)
    return false;
  int depth = 1;  // inside the (virtual) <TRACK
  int blocksAtTop = 0, linesAtTop = 0;
  bool nested = false;
  std::string_view firstLine;
  size_t pos = 0;
  while (pos < text.size()) {
    const size_t eol = text.find('\n', pos);
    std::string_view t = ltrim(std::string_view(text.data() + pos, eol - pos));
    if (pos == 0) firstLine = t;
    pos = eol + 1;
    if (!t.empty() && t.front() == '<') {
      // The one nested block an envelope carries: <EXT (extension key/value
      // data, P_EXT), directly inside it.
      if (depth == 1)
        ++blocksAtTop;
      else if (depth != 2 || blockTag(t) != "EXT")
        nested = true;
      ++depth;
    } else if (t == ">") {
      if (--depth < 1) return false;  // would close the track itself
    } else if (depth == 1) {
      ++linesAtTop;
    }
  }
  if (depth != 1) return false;  // an unclosed block would swallow the chunk's rest

  const TrackBlocks b = extractTrackBlocks("<TRACK\n" + text + ">\n");
  const std::string* parts[kPartCount] = {&b.lock,  &b.group,   &b.recv,
                                          &b.recfx, &b.fxchain, &b.env};
  for (int k = 0; k < kPartCount; ++k)
    if (k == kind ? *parts[k] != text : !parts[k]->empty()) return false;

  switch (kind) {
    case kLock:
      return blocksAtTop == 0 && linesAtTop == 1 && isKeywordIntsLine(firstLine, "LOCK");
    case kGroup: {
      // GROUP_FLAGS, GROUP_FLAGS_HIGH (and any later GROUP_FLAGS_* sibling):
      // integer bitmasks only.
      if (blocksAtTop != 0 || linesAtTop > 8) return false;
      size_t p = 0;
      while (p < text.size()) {
        const size_t eol = text.find('\n', p);
        std::string_view t = ltrim(std::string_view(text.data() + p, eol - p));
        const std::string_view kw = t.substr(0, t.find_first_of(" \t"));
        if (kw.rfind("GROUP_FLAGS", 0) != 0) return false;
        for (char c : kw)
          if (!((c >= 'A' && c <= 'Z') || c == '_')) return false;
        if (!isKeywordIntsLine(t, kw)) return false;
        p = eol + 1;
      }
      return true;
    }
    case kRecv:
      return !nested && firstLine.rfind("AUXRECV ", 0) == 0;
    case kEnv:
      return !nested;
    case kFxChain:
    case kRecFx:
      return blocksAtTop == 1 && linesAtTop == 0;
  }
  return false;
}

// Whether `chunk` is one balanced <ITEM block and nothing else (a trailing
// newline aside). Says nothing about the item's media: that is the FILE-path
// checks' business.
static bool validItemChunk(const std::string& chunk) {
  if (chunk.find('\0') != std::string::npos) return false;
  int depth = 0;
  bool first = true, closed = false;
  size_t pos = 0;
  while (pos < chunk.size()) {
    size_t eol = chunk.find('\n', pos);
    if (eol == std::string::npos) eol = chunk.size();
    std::string_view line(chunk.data() + pos, eol - pos);
    if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
    std::string_view t = ltrim(line);
    pos = eol + 1;
    if (closed) {
      if (!t.empty()) return false;  // something after the item's closing ">"
      continue;
    }
    if (first) {
      if (t.empty() || t.front() != '<' || blockTag(t) != "ITEM") return false;
      first = false;
      depth = 1;
      continue;
    }
    if (!t.empty() && t.front() == '<') {
      ++depth;
    } else if (t == ">") {
      if (--depth == 0) closed = true;
    }
  }
  return closed;
}

// A take source whose "media" is code: a video processor (`<SOURCE
// VIDEOEFFECT`, EEL that REAPER runs) or a subproject (`<SOURCE RPP_PROJECT`,
// which loads that project's own FX). Neither belongs in a no-FX join.
static bool isCodeSourceLine(std::string_view t) {
  if (blockTag(t) != "SOURCE") return false;
  std::string_view rest = ltrim(t.substr(7));
  const std::string_view type = rest.substr(0, rest.find_first_of(" \t"));
  return type == "VIDEOEFFECT" || type == "RPP_PROJECT";
}

static bool hasCodeSource(const std::string& text) {
  size_t pos = 0;
  while (pos < text.size()) {
    size_t eol = text.find('\n', pos);
    if (eol == std::string::npos) eol = text.size();
    if (isCodeSourceLine(ltrim(std::string_view(text.data() + pos, eol - pos)))) return true;
    pos = eol + 1;
  }
  return false;
}

// Replace every outermost <SOURCE block that contains a code source (see
// isCodeSourceLine; a SECTION source wrapping one counts) with an empty
// source, keeping the item itself: the no-FX copy of the project file.
// Output is LF-normalized.
static std::string blankCodeSources(const std::string& text) {
  std::string out;
  out.reserve(text.size());
  std::string buf, indent;
  int depth = 0, bufDepth = -1;  // depth at which the buffered source opened
  bool bufCode = false;
  size_t pos = 0;
  while (pos < text.size()) {
    size_t eol = text.find('\n', pos);
    if (eol == std::string::npos) eol = text.size();
    std::string_view line(text.data() + pos, eol - pos);
    if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
    std::string_view t = ltrim(line);
    pos = eol + 1;
    const bool opens = !t.empty() && t.front() == '<';
    if (bufDepth < 0 && opens && blockTag(t) == "SOURCE") {
      bufDepth = depth;
      bufCode = false;
      indent.assign(line.substr(0, line.size() - t.size()));
      buf.clear();
    }
    if (bufDepth >= 0) {
      buf.append(line);
      buf.push_back('\n');
      if (opens && isCodeSourceLine(t)) bufCode = true;
    } else {
      out.append(line);
      out.push_back('\n');
    }
    if (opens) {
      ++depth;
    } else if (t == ">") {
      --depth;
      if (bufDepth >= 0 && depth == bufDepth) {
        out += bufCode ? indent + "<SOURCE EMPTY\n" + indent + ">\n" : buf;
        bufDepth = -1;
        buf.clear();
      }
    }
  }
  out += buf;  // unterminated source at EOF (malformed): as it was
  return out;
}

// At most `maxBytes` of `s`, cut back to a UTF-8 character boundary.
static std::string clampUtf8(std::string s, size_t maxBytes) {
  if (s.size() <= maxBytes) return s;
  size_t n = maxBytes;
  while (n > 0 && (static_cast<unsigned char>(s[n]) & 0xC0) == 0x80) --n;
  s.resize(n);
  return s;
}

// A single-line text field (track/lane/group/marker name, title, author) as it
// may enter REAPER: tab, CR and LF become spaces (they would break the
// line-based formats some of these travel in), other C0 control characters
// and DEL go, and the result is at most `maxBytes`. Idempotent, and applied on
// capture as well, so capture -> apply -> recapture stays byte-stable.
static std::string cleanLine(std::string_view s, size_t maxBytes) {
  std::string out;
  out.reserve((std::min)(s.size(), maxBytes + 4));
  for (char c : s) {
    const unsigned char u = static_cast<unsigned char>(c);
    if (c == '\t' || c == '\n' || c == '\r')
      out.push_back(' ');
    else if (u >= 0x20 && u != 0x7F)
      out.push_back(c);
  }
  return clampUtf8(std::move(out), maxBytes);
}

// Length caps for remote strings. REAPER's string getters fill caller buffers
// without a size, so what a peer can set must stay well inside what this
// file reads back with.
static constexpr size_t kMaxNameBytes = 1024;        // track / lane / group / marker names
static constexpr size_t kMaxProjectInfoBytes = 1024;  // title, author
static constexpr size_t kProjectStringBuf = 64 * 1024;
static constexpr size_t kMaxNotesBytes = (1 << 16) - 1;  // captureProjectNotes' buffer
static constexpr int kMaxLanes = 256;
static constexpr int kMaxTrackChannels = 128;
static constexpr int kMaxMarkerLines = 10000;
static constexpr int kMaxTempoLines = 10000;

// ---------- marker actions ----------
//
// REAPER runs a marker named `!<command id>` as an action when playback passes
// it (with marker actions enabled). A synced marker name is peer-authored, so
// it must never turn into an action on somebody else's machine. The rule:
//   - The owner's Rust core refuses a proposal whose marker list brings in an
//     action-like name that isn't in the session's list already: a guest can
//     keep or move the host's action markers, never create or rename one.
//   - A client applies every action-like name from the owner guarded: with a
//     zero-width space in front, so REAPER doesn't see a leading '!'. Capture
//     strips exactly that guard again, so the wire value, the baseline and a
//     re-proposed list all keep the owner's own text: no ping-pong, and the
//     host's markers keep their names when a guest edits some other marker.
//   - The owner applies an action-like name verbatim only when a marker with
//     exactly that name is live (unguarded) in its project already: its own
//     action marker coming back through a guest's edit. Anything else is
//     guarded there too.
// Regions follow the same rule. A user's own local action markers stay theirs.
static constexpr const char kMarkerGuard[] = "\xE2\x80\x8B";  // U+200B ZERO WIDTH SPACE
static constexpr size_t kMarkerGuardLen = sizeof(kMarkerGuard) - 1;

static bool isActionMarkerName(std::string_view name) {
  while (!name.empty() && name.front() == ' ') name.remove_prefix(1);
  return !name.empty() && name.front() == '!';
}

static std::string guardMarkerName(const std::string& name) {
  return isActionMarkerName(name) ? std::string(kMarkerGuard) + name : name;
}

static std::string unguardMarkerName(const std::string& name) {
  if (name.compare(0, kMarkerGuardLen, kMarkerGuard) == 0 &&
      isActionMarkerName(std::string_view(name).substr(kMarkerGuardLen)))
    return name.substr(kMarkerGuardLen);
  return name;
}

// The name a marker from the wire gets in this project. `liveActions` is the
// owner's set of action-like names live in its project right now (null on a
// client, which guards every action-like name).
static std::string markerNameForApply(const std::string& wireName,
                                      const std::set<std::string>* liveActions) {
  std::string name = cleanLine(wireName, kMaxNameBytes);
  if (isActionMarkerName(name) && !(liveActions && liveActions->count(name)))
    return guardMarkerName(name);
  return name;
}

// ---------- progressive join: placeholder rewrite (pure text helper) ----------
//
// Rewrite every take source in an RPP-syntax text whose media is not present
// (per `present(path)`, path as written in the FILE line) to `<SOURCE EMPTY>`,
// keeping the item itself (position, length, name, fades, color, takes) intact.
// The result is a project REAPER opens without any missing file. Returns the
// GUIDs (IGUID) of the items that were rewritten. Output is LF-normalized.
// Unit-tested by tools/chunk_test.cpp.
struct BlankResult {
  std::string text;
  std::set<std::string> guids;
};

static BlankResult blankMissingSources(const std::string& text,
                                       const std::function<bool(const std::string&)>& present) {
  BlankResult r;
  r.text.reserve(text.size());
  // Block stack: depth and, for each open block, whether it is an <ITEM and
  // (for the outermost <SOURCE of a take) whether we are buffering it.
  struct Open { std::string tag; };
  std::vector<Open> stack;
  int itemDepth = -1;             // stack size at which the current item opened
  std::string itemGuid;           // IGUID of the current item
  std::vector<std::string> itemGuidStack;
  // The outermost <SOURCE block directly under an item is buffered whole, then
  // emitted verbatim or replaced.
  std::string sourceBuf;
  size_t sourceDepth = 0;         // stack size at which that source opened (0 = not buffering)
  std::string sourceIndent;
  size_t pos = 0;
  while (pos < text.size()) {
    size_t eol = text.find('\n', pos);
    if (eol == std::string::npos) eol = text.size();
    std::string_view line(text.data() + pos, eol - pos);
    if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
    std::string_view t = ltrim(line);
    const bool opens = !t.empty() && t.front() == '<';
    const bool closes = (t == ">");
    pos = eol + 1;

    if (sourceDepth) {
      sourceBuf.append(line);
      sourceBuf.push_back('\n');
      if (opens) {
        stack.push_back({std::string(blockTag(t))});
      } else if (closes) {
        stack.pop_back();
        if (stack.size() + 1 == sourceDepth) {
          // The take's whole source is buffered: keep it, or blank it.
          bool missing = false;
          for (std::string f : chunkFilePaths(sourceBuf)) {
            std::replace(f.begin(), f.end(), '\\', '/');
            if (!present(f)) { missing = true; break; }
          }
          if (missing) {
            r.text += sourceIndent + "<SOURCE EMPTY\n" + sourceIndent + ">\n";
            if (!itemGuid.empty()) r.guids.insert(itemGuid);
          } else {
            r.text += sourceBuf;
          }
          sourceBuf.clear();
          sourceDepth = 0;
        }
      }
      continue;
    }

    if (opens) {
      const std::string tag(blockTag(t));
      // The originals a frozen track keeps aside aren't items of the project: no
      // sync would ever bring their sources back.
      const bool frozen = std::any_of(stack.begin(), stack.end(),
                                      [](const Open& o) { return o.tag == "FREEZE"; });
      if (tag == "SOURCE" && !frozen && itemDepth >= 0 && (int)stack.size() == itemDepth + 1) {
        // Outermost source of a take (a SECTION source nests its inner WAVE
        // source, which the buffered walk below swallows along with it).
        sourceDepth = stack.size() + 1;
        sourceIndent.assign(line.substr(0, line.size() - t.size()));
        sourceBuf.assign(line);
        sourceBuf.push_back('\n');
        stack.push_back({tag});
        continue;
      }
      if (tag == "ITEM") {
        itemGuidStack.push_back(itemGuid);
        itemDepth = (int)stack.size();
        itemGuid.clear();
      }
      stack.push_back({tag});
    } else if (closes) {
      if (!stack.empty()) {
        const bool closingItem = stack.back().tag == "ITEM";
        stack.pop_back();
        if (closingItem) {
          itemGuid = itemGuidStack.empty() ? std::string() : itemGuidStack.back();
          if (!itemGuidStack.empty()) itemGuidStack.pop_back();
          // Back to the enclosing item, if any (items don't nest, but be safe).
          itemDepth = -1;
          for (int i = (int)stack.size() - 1; i >= 0; --i)
            if (stack[i].tag == "ITEM") { itemDepth = i; break; }
        }
      }
    } else if (itemDepth >= 0 && (int)stack.size() == itemDepth + 1 && t.rfind("IGUID ", 0) == 0) {
      std::string_view g = ltrim(t.substr(6));
      itemGuid.assign(g.substr(0, g.find_first_of(" \t")));
    }
    r.text.append(line);
    r.text.push_back('\n');
  }
  // Unterminated source at EOF (malformed text): emit what we have verbatim.
  r.text += sourceBuf;
  return r;
}

// Does an item chunk carry a file-backed source? (MIDI, empty and section-less
// items don't.) Used by the placeholder bookkeeping and the media-blanking guard.
static int countFileSources(const std::string& chunk) {
  int n = 0;
  size_t pos = 0;
  while (pos < chunk.size()) {
    size_t eol = chunk.find('\n', pos);
    if (eol == std::string::npos) eol = chunk.size();
    if (ltrim(std::string_view(chunk.data() + pos, eol - pos)).rfind("FILE ", 0) == 0) ++n;
    pos = eol + 1;
  }
  return n;
}

static bool chunkHasFileSource(const std::string& chunk) { return countFileSources(chunk) > 0; }

// Whether an item chunk sets the item's own colour: a `COLOR` line directly
// inside `<ITEM` (nested blocks are skipped). REAPER writes none for an item in
// the default colour, and applying such a chunk leaves whatever colour the item
// had, so the caller has to reset it explicitly.
static bool itemChunkHasColor(const std::string& chunk) {
  int depth = 0;
  size_t pos = 0;
  while (pos < chunk.size()) {
    size_t eol = chunk.find('\n', pos);
    if (eol == std::string::npos) eol = chunk.size();
    std::string_view t = ltrim(std::string_view(chunk.data() + pos, eol - pos));
    if (!t.empty() && t.front() == '<') {
      ++depth;
    } else if (!t.empty() && t.front() == '>') {
      --depth;
    } else if (depth == 1 && t.rfind("COLOR ", 0) == 0) {
      return true;
    }
    pos = eol + 1;
  }
  return false;
}

// `chunk` with the item colour `like` has, or with none: both are chunks of the
// same item, and everything else about it stays as it is in `chunk`.
static std::string withItemColorOf(const std::string& chunk, const std::string& like) {
  // The top-level lines, up to the first nested block: the colour is among them.
  const auto head = [](const std::string& text) {
    std::vector<std::string_view> lines;
    for (size_t pos = 0; pos < text.size();) {
      size_t eol = text.find('\n', pos);
      if (eol == std::string::npos) eol = text.size();
      const std::string_view line(text.data() + pos, eol - pos);
      if (const std::string_view t = ltrim(line);
          !lines.empty() && !t.empty() && (t.front() == '<' || t.front() == '>'))
        break;
      lines.push_back(line);
      pos = eol + 1;
    }
    return lines;
  };
  const auto isColor = [](std::string_view line) { return ltrim(line).rfind("COLOR ", 0) == 0; };
  const auto word = [](std::string_view line) {
    const std::string_view t = ltrim(line);
    return t.substr(0, t.find(' '));
  };
  const std::vector<std::string_view> mine = head(chunk), theirs = head(like);
  const auto color = std::find_if(theirs.begin(), theirs.end(), isColor);
  // Where REAPER writes it: after the same line as in `like`.
  const std::string_view after =
      color == theirs.end() || color == theirs.begin() ? std::string_view() : word(*(color - 1));
  std::string out;
  size_t used = 0;
  bool put = color == theirs.end();
  for (size_t i = 0; i < mine.size(); ++i) {
    used += mine[i].size() + 1;
    if (!isColor(mine[i])) out.append(mine[i]).push_back('\n');
    if (!put && (word(mine[i]) == after || i + 1 == mine.size())) {
      out.append(*color).push_back('\n');
      put = true;
    }
  }
  if (used < chunk.size()) out.append(chunk, used, std::string::npos);
  return out;
}

static bool chunkHasEmptySource(const std::string& chunk) {
  size_t pos = 0;
  while (pos < chunk.size()) {
    size_t eol = chunk.find('\n', pos);
    if (eol == std::string::npos) eol = chunk.size();
    if (ltrim(std::string_view(chunk.data() + pos, eol - pos)).rfind("<SOURCE EMPTY", 0) == 0)
      return true;
    pos = eol + 1;
  }
  return false;
}

// ---------- shared (non-synced) flag markers ----------
//
// A marker whose name starts with this prefix is a *shared flag*: what the
// roster bar's shared markers used to drop into every project (now pings, see
// sharePing; an older peer still inserts one when pinged). Deliberately
// outside the synced marker list: captureMarkers skips them (they never ride the wire) and applyMarkers
// leaves them standing (a remote marker rebuild deletes only synced ones), so
// every person can keep or delete their copy independently. (Renaming a
// normal marker to start with "⚑ " opts it out of sync: by design.)
static constexpr const char kSharedMarkerPrefix[] = "\xE2\x9A\x91 ";  // "⚑ "

static bool isSharedMarkerName(const char* name) {
  return name && strncmp(name, kSharedMarkerPrefix, sizeof(kSharedMarkerPrefix) - 1) == 0;
}

// ---------- snapshot & diff (capture side) ----------

static std::string trackGuid(MediaTrack* tr) {
  char buf[64] = "";
  guidToString(GetTrackGUID(tr), buf);
  return buf;
}

// A track string attribute (P_NAME, P_LANENAME:n), read through the pointer
// API: REAPER's buffer-filling getter takes no buffer size, and a name set by a
// peer (or loaded from their project file) is as long as they made it.
static std::string trackStringAttr(MediaTrack* tr, const char* parm) {
  const char* p = static_cast<const char*>(GetSetMediaTrackInfo(tr, parm, nullptr));
  return p ? std::string(p) : std::string();
}

// The searches below compare the raw GUIDs first: writing each out as text to
// compare that takes ten times as long.
static MediaTrack* findTrackByGuid(const std::string& guid) {
  GUID want{};
  stringToGuid(guid.c_str(), &want);
  const int n = CountTracks(nullptr);
  for (int i = 0; i < n; ++i) {
    MediaTrack* tr = GetTrack(nullptr, i);
    const GUID* g = GetTrackGUID(tr);
    if (g && memcmp(g, &want, sizeof(GUID)) == 0 && trackGuid(tr) == guid) return tr;
  }
  return nullptr;
}

// Human-readable name for a track GUID, or "" if it's unknown or unnamed. Used
// by the override notice and activity feed so the app can say *which* track,
// not just that something changed.
static std::string trackNameByGuid(const std::string& guid) {
  MediaTrack* tr = findTrackByGuid(guid);
  return tr ? trackStringAttr(tr, "P_NAME") : "";
}

// Display name of a peer (the editing-lock holder), resolved from the roster by
// peer id. Empty when the id is unknown or the peer never sent a name beacon.
static std::string peerNameById(const json& peers, const std::string& id) {
  if (id.empty() || !peers.is_array()) return "";
  for (const auto& p : peers)
    if (p.is_object() && jsonStr(p, "id") == id)
      return jsonStr(p, "name");
  return "";
}

static std::string itemGuid(MediaItem* item) {
  char buf[64] = "";
  GetSetMediaItemInfo_String(item, "GUID", buf, false);
  return buf;
}

// itemGuid() formats with sprintf on every call, which adds up over thousands
// of items per capture. Cached per item pointer and validated against the
// item's raw GUID bytes on every use, so a recycled pointer or a changed GUID
// misses; a miss goes through itemGuid() itself, so the string is identical.
static std::string itemGuidCached(MediaItem* item) {
  struct Entry {
    GUID raw;
    std::string str;
  };
  static std::unordered_map<const void*, Entry> cache;
  const GUID* g = static_cast<const GUID*>(GetSetMediaItemInfo(item, "GUID", nullptr));
  if (!g) return itemGuid(item);
  auto it = cache.find(item);
  if (it != cache.end() && memcmp(&it->second.raw, g, sizeof(GUID)) == 0) return it->second.str;
  if (cache.size() > 100000) cache.clear();  // deleted items leave entries behind
  Entry& e = cache[item];
  e.raw = *g;
  e.str = itemGuid(item);
  return e.str;
}

using ItemsByGuid = std::unordered_map<std::string, MediaItem*>;

static MediaItem* scanForItem(const std::string& guid) {
  GUID want{};
  stringToGuid(guid.c_str(), &want);
  const int n = CountMediaItems(nullptr);
  for (int i = 0; i < n; ++i) {
    MediaItem* item = GetMediaItem(nullptr, i);
    const auto* g = static_cast<const GUID*>(GetSetMediaItemInfo(item, "GUID", nullptr));
    if (g && memcmp(g, &want, sizeof(GUID)) == 0 && itemGuid(item) == guid) return item;
  }
  return nullptr;
}

// As in the search, the first of two with the same GUID.
static void addAllItems(ItemsByGuid& out) {
  const int n = CountMediaItems(nullptr);
  out.reserve(static_cast<size_t>(n));
  for (int i = 0; i < n; ++i) {
    MediaItem* item = GetMediaItem(nullptr, i);
    out.emplace(itemGuidCached(item), item);
  }
}

// After this many searches in a row, reading all items at once is cheaper.
static constexpr int kItemScans = 4;

// While one of these is around, items are found without searching the project
// for each: for writing many in a row. Only around code that creates and deletes
// items through applyItem and replaces no track: whatever else rebuilds items
// leaves the pointers in here dead.
class ItemRun {
 public:
  ItemRun() : outer_(open_) {
    if (!outer_) open_ = this;
  }
  ~ItemRun() {
    if (!outer_) open_ = nullptr;
  }
  ItemRun(const ItemRun&) = delete;
  ItemRun& operator=(const ItemRun&) = delete;

  static MediaItem* find(const std::string& guid) {
    if (!open_ || !open_->ready()) return scanForItem(guid);
    const auto it = open_->items_.find(guid);
    return it == open_->items_.end() ? nullptr : it->second;
  }
  // An item was created, or got a chunk, which carries its GUID.
  static void wrote(const std::string& guid, MediaItem* item) {
    if (!open_ || !open_->all_) return;
    const std::string now = itemGuid(item);
    if (now != guid) open_->items_.erase(guid);
    open_->items_[now] = item;
  }
  static void deleted(const std::string& guid) {
    if (open_) open_->items_.erase(guid);
  }

 private:
  bool ready() {
    if (!all_ && ++scans_ > kItemScans) {
      addAllItems(items_);
      all_ = true;
    }
    return all_;
  }

  static inline ItemRun* open_ = nullptr;
  ItemRun* const outer_;
  ItemsByGuid items_;
  int scans_ = 0;
  bool all_ = false;
};

static MediaItem* findItemByGuid(const std::string& guid) { return ItemRun::find(guid); }

static fs::path projectDir() {
  return fsPath(g_sessionProjectPath).parent_path();
}

// ---------- project-wide state: tempo map + markers/regions ----------

// One line per tempo/time-signature marker: "timepos bpm num denom linear".
// Position is absolute seconds so it reproduces without depending on the rest
// of the map; points are re-added in order.
static std::string captureTempo() {
  std::string out;
  const int n = CountTempoTimeSigMarkers(nullptr);
  for (int i = 0; i < n; ++i) {
    double timepos = 0, beatpos = 0, bpm = 0;
    int measurepos = 0, num = 0, den = 0;
    bool linear = false;
    if (!GetTempoTimeSigMarker(nullptr, i, &timepos, &measurepos, &beatpos, &bpm, &num, &den,
                               &linear))
      continue;
    char line[160];
    // Full double precision so capture->apply->recapture round-trips exactly
    // and a re-applied map never re-emits as a phantom edit.
    snprintf(line, sizeof(line), "%.17g %.17g %d %d %d\n", timepos, bpm, num, den, linear ? 1 : 0);
    out += line;
  }
  return out;
}

// Number parsing for peer-authored text fields: a whole token, finite (doubles)
// and clamped (ints) before it reaches REAPER, never through an unchecked
// sscanf/atoi (whose overflow is undefined) or a raw double-to-int cast.
static bool parseFiniteDouble(const std::string& tok, double& out) {
  if (tok.empty()) return false;
  char* end = nullptr;
  const double v = strtod(tok.c_str(), &end);
  if (end != tok.c_str() + tok.size() || !std::isfinite(v)) return false;
  out = v;
  return true;
}

static bool parseClampedInt(const std::string& tok, long lo, long hi, int& out) {
  if (tok.empty()) return false;
  char* end = nullptr;
  errno = 0;
  long v = strtol(tok.c_str(), &end, 10);
  if (end != tok.c_str() + tok.size()) return false;
  if (errno == ERANGE) v = tok.front() == '-' ? lo : hi;
  out = static_cast<int>(std::clamp(v, lo, hi));
  return true;
}

// A double from JSON as an int in [lo, hi] (non-finite -> `dflt`).
static int clampToInt(double v, int lo, int hi, int dflt) {
  if (!std::isfinite(v)) return dflt;
  return static_cast<int>(std::clamp(v, static_cast<double>(lo), static_cast<double>(hi)));
}

static std::vector<std::string> splitTokens(const std::string& line, char sep) {
  std::vector<std::string> out;
  size_t p = 0;
  while (p <= line.size()) {
    size_t e = line.find(sep, p);
    if (e == std::string::npos) e = line.size();
    if (sep != ' ' || e > p) out.emplace_back(line.substr(p, e - p));
    p = e + 1;
  }
  return out;
}

static void applyTempo(const std::string& s) {
  for (int i = CountTempoTimeSigMarkers(nullptr) - 1; i >= 0; --i)
    DeleteTempoTimeSigMarker(nullptr, i);
  size_t pos = 0;
  int lines = 0;
  while (pos < s.size() && lines < kMaxTempoLines) {
    size_t eol = s.find('\n', pos);
    if (eol == std::string::npos) eol = s.size();
    const std::vector<std::string> f = splitTokens(s.substr(pos, eol - pos), ' ');
    pos = eol + 1;
    double timepos = 0, bpm = 0;
    int num = 0, den = 0, linear = 0;
    if (f.size() != 5 || !parseFiniteDouble(f[0], timepos) || !parseFiniteDouble(f[1], bpm) ||
        !parseClampedInt(f[2], -1, 1024, num) || !parseClampedInt(f[3], -1, 1024, den) ||
        !parseClampedInt(f[4], 0, 1, linear))
      continue;
    if (bpm <= 0 || bpm > 1e4 || std::fabs(timepos) > 1e9) continue;
    ++lines;
    SetTempoTimeSigMarker(nullptr, -1, timepos, -1, -1, bpm, num, den, linear != 0);
  }
}

// ---------- markers/regions + ruler lanes ----------
//
// The `markers` field holds the project's ruler lanes, then its markers and
// regions, one line each:
//   "L \t default \t locked \t color \t timebase \t name"          (lane order)
//   "M|R \t number \t pos \t rgnend \t color \t lane \t name"      (enumeration order)
// Numbers are %d / %.17g, so capture->apply->recapture is byte-identical and a
// re-applied list never comes back as a phantom edit. Names are last so they
// may contain spaces; tabs/newlines become spaces and other control characters
// go (cleanLine). A guarded action name (see the marker actions note) is
// captured without its guard. Colors are platform-neutral (colorToWire).
// `lane` is the marker's ruler lane (I_LANENUMBER), or -1 when the sender
// can't see lanes and has no record of this marker's: the receiver keeps the
// lane the marker has locally (a new one gets the default lane). No L lines
// means the sender knows no lanes, and the receiver leaves its own as they are.
//
// Ruler lanes need a newer REAPER than the extension's floor
// (kMinReaperVersion), so their functions are never imported through
// REAPERAPI_LoadAPI (one missing import puts the whole extension in stub
// mode): loadRulerLaneApi fetches them one by one at load, and the feature is
// off when any is missing or REAPER is older than kMinRulerLaneVersion. The
// RULER_LANE_* attributes of the old GetSetProjectInfo(_String) are only
// touched while it is on. A lane-blind peer must still not wipe the lanes it
// can't see: it remembers the lanes of the last list it applied
// (g_laneMemory) and writes them back into its own captures, so its marker
// edits keep the owner's lanes intact; a marker it creates goes out with lane
// -1. Lane visibility (RULER_LANE_HIDDEN) is per-user view state, like a
// track's TCP/MCP visibility, and never synced.
static constexpr int kMaxRulerLanes = 256;
static constexpr const char* kMinRulerLaneVersion = "7.72";

static int (*g_GetNumRegionsOrMarkers)(ReaProject*) = nullptr;
static ProjectMarker* (*g_GetRegionOrMarker)(ReaProject*, int, const char*) = nullptr;
static double (*g_GetRegionOrMarkerInfo_Value)(ReaProject*, ProjectMarker*, const char*) = nullptr;
static double (*g_SetRegionOrMarkerInfo_Value)(ReaProject*, ProjectMarker*, const char*,
                                               double) = nullptr;
static ProjectMarker* (*g_AddRegionOrMarker)(ReaProject*, bool, double, double, const char*, int,
                                             int) = nullptr;
static bool g_rulerLanes = false;

static void loadRulerLaneApi(void* (*getFunc)(const char*), const std::string& appVersion) {
  g_GetNumRegionsOrMarkers =
      reinterpret_cast<decltype(g_GetNumRegionsOrMarkers)>(getFunc("GetNumRegionsOrMarkers"));
  g_GetRegionOrMarker = reinterpret_cast<decltype(g_GetRegionOrMarker)>(getFunc("GetRegionOrMarker"));
  g_GetRegionOrMarkerInfo_Value = reinterpret_cast<decltype(g_GetRegionOrMarkerInfo_Value)>(
      getFunc("GetRegionOrMarkerInfo_Value"));
  g_SetRegionOrMarkerInfo_Value = reinterpret_cast<decltype(g_SetRegionOrMarkerInfo_Value)>(
      getFunc("SetRegionOrMarkerInfo_Value"));
  g_AddRegionOrMarker = reinterpret_cast<decltype(g_AddRegionOrMarker)>(getFunc("AddRegionOrMarker"));
  const long have = reaperVersionKey(appVersion);
  g_rulerLanes = g_GetNumRegionsOrMarkers && g_GetRegionOrMarker && g_GetRegionOrMarkerInfo_Value &&
                 g_SetRegionOrMarkerInfo_Value && g_AddRegionOrMarker &&
                 (have < 0 || have >= reaperVersionKey(kMinRulerLaneVersion));
}

static bool rulerLanesAvailable() { return g_rulerLanes; }

struct RulerLane {
  int deflt = 0;      // RULER_LANE_DEFAULT: &1 new regions, &2 new markers
  int locked = 0;     // RULER_LANE_LOCKED
  int color = 0;      // RULER_LANE_COLOR, wire form
  int timebase = -1;  // RULER_LANE_TIMEBASE: -1 project, 0 time, 1/2 beats
  std::string name;   // RULER_LANE_NAME
};

struct MarkerLine {
  bool isrgn = false;
  int num = 0;
  double pos = 0, rgnend = 0;
  int color = 0;     // wire form
  int lane = -1;     // ruler lane, -1 = unknown
  std::string name;  // wire text (unguarded)
};

struct MarkerList {
  std::vector<RulerLane> lanes;  // empty: the sender knows no lanes
  std::vector<MarkerLine> markers;
};

static std::string sanitizeMarkerName(const char* name) {
  return cleanLine(unguardMarkerName(name ? name : ""), kMaxNameBytes);
}

// A marker line up to (not including) its name; without the lane field it is
// the marker's identity for the lane memory.
static void appendMarkerHead(std::string& out, const MarkerLine& m, bool withLane) {
  char buf[200];
  if (withLane)
    snprintf(buf, sizeof(buf), "%s\t%d\t%.17g\t%.17g\t%d\t%d\t", m.isrgn ? "R" : "M", m.num, m.pos,
             m.rgnend, m.color, m.lane);
  else
    snprintf(buf, sizeof(buf), "%s\t%d\t%.17g\t%.17g\t%d\t", m.isrgn ? "R" : "M", m.num, m.pos,
             m.rgnend, m.color);
  out += buf;
}

static std::string formatMarkerList(const MarkerList& l) {
  std::string out;
  for (const RulerLane& r : l.lanes) {
    char buf[96];
    snprintf(buf, sizeof(buf), "L\t%d\t%d\t%d\t%d\t", r.deflt, r.locked, r.color, r.timebase);
    out += buf;
    out += r.name;
    out += '\n';
  }
  for (const MarkerLine& m : l.markers) {
    appendMarkerHead(out, m, true);
    out += m.name;
    out += '\n';
  }
  return out;
}

// Splits `n` leading tab fields off `line`; whatever remains (the name) goes
// to `rest`.
static bool splitLeadingFields(const std::string& line, int n, std::vector<std::string>& f,
                               std::string& rest) {
  f.clear();
  size_t p = 0;
  for (int k = 0; k < n; ++k) {
    const size_t tab = line.find('\t', p);
    if (tab == std::string::npos) return false;
    f.push_back(line.substr(p, tab - p));
    p = tab + 1;
  }
  rest = line.substr(p);
  return true;
}

// Peer-authored text: malformed lines are dropped, numbers range-checked,
// lanes and markers capped.
static MarkerList parseMarkerList(const std::string& s) {
  MarkerList out;
  std::vector<std::string> f;
  std::string rest;
  size_t pos = 0;
  while (pos < s.size()) {
    size_t eol = s.find('\n', pos);
    if (eol == std::string::npos) eol = s.size();
    const std::string line = s.substr(pos, eol - pos);
    pos = eol + 1;
    if (line.compare(0, 2, "L\t") == 0) {
      if ((int)out.lanes.size() >= kMaxRulerLanes || !splitLeadingFields(line, 5, f, rest)) continue;
      RulerLane r;
      if (!parseClampedInt(f[1], 0, 3, r.deflt) || !parseClampedInt(f[2], 0, 1, r.locked) ||
          !parseClampedInt(f[3], 0, 0x1FFFFFF, r.color) || !parseClampedInt(f[4], -1, 2, r.timebase))
        continue;
      r.name = std::move(rest);
      out.lanes.push_back(std::move(r));
    } else if (line.compare(0, 2, "M\t") == 0 || line.compare(0, 2, "R\t") == 0) {
      if ((int)out.markers.size() >= kMaxMarkerLines || !splitLeadingFields(line, 6, f, rest))
        continue;
      MarkerLine m;
      m.isrgn = f[0] == "R";
      if (!parseClampedInt(f[1], -1, 1 << 30, m.num) || !parseFiniteDouble(f[2], m.pos) ||
          !parseFiniteDouble(f[3], m.rgnend) || !parseClampedInt(f[4], 0, 0x1FFFFFF, m.color) ||
          !parseClampedInt(f[5], -1, kMaxRulerLanes - 1, m.lane))
        continue;
      m.name = std::move(rest);
      out.markers.push_back(std::move(m));
    }
  }
  return out;
}

// Which lane each marker of a list sits on: exactly this marker first (two
// markers may share a number), else the same marker/region number (it was
// moved, renamed or recolored since).
struct LaneMemory {
  std::vector<RulerLane> lanes;
  std::map<std::string, int> exact;
  std::map<std::pair<bool, int>, int> byNumber;
};

static std::string markerIdentity(const MarkerLine& m) {
  std::string key;
  appendMarkerHead(key, m, false);
  key += m.name;
  return key;
}

static LaneMemory rememberLanes(const MarkerList& l) {
  LaneMemory mem;
  mem.lanes = l.lanes;
  for (const MarkerLine& m : l.markers) {
    if (m.lane < 0) continue;
    mem.exact[markerIdentity(m)] = m.lane;
    mem.byNumber[{m.isrgn, m.num}] = m.lane;
  }
  return mem;
}

static int recallLane(const LaneMemory& mem, const MarkerLine& m) {
  if (auto it = mem.exact.find(markerIdentity(m)); it != mem.exact.end()) return it->second;
  if (auto it = mem.byNumber.find({m.isrgn, m.num}); it != mem.byNumber.end()) return it->second;
  return -1;
}

// A lane-blind peer's record of the lanes it last applied (see above).
static LaneMemory g_laneMemory;

static std::string captureProjectString(const char* desc);
static void applyProjectString(const char* desc, const std::string& value);

static int rulerLaneCount() {
  return clampToInt(GetSetProjectInfo(nullptr, "RULER_LANE_COUNT", 0, false), 0, kMaxRulerLanes, 0);
}

static std::string rulerLaneKey(const char* attr, int lane) {
  return std::string("RULER_LANE_") + attr + ":" + std::to_string(lane);
}

static double rulerLaneValue(const char* attr, int lane) {
  return GetSetProjectInfo(nullptr, rulerLaneKey(attr, lane).c_str(), 0, false);
}

static void setRulerLaneValue(const char* attr, int lane, double v) {
  GetSetProjectInfo(nullptr, rulerLaneKey(attr, lane).c_str(), v, true);
}

static RulerLane captureRulerLane(int x) {
  RulerLane r;
  r.deflt = clampToInt(rulerLaneValue("DEFAULT", x), 0, 3, 0);
  r.locked = rulerLaneValue("LOCKED", x) != 0 ? 1 : 0;
  r.color = colorToWire(clampToInt(rulerLaneValue("COLOR", x), 0, 0x1FFFFFF, 0));
  r.timebase = clampToInt(rulerLaneValue("TIMEBASE", x), -1, 2, -1);
  r.name = captureProjectString(rulerLaneKey("NAME", x).c_str());
  return r;
}

// Brings this project's lanes to `want` (count, then each lane's settings).
// Locks are left to setRulerLaneLocks, after the markers are back.
static void applyRulerLanes(const std::vector<RulerLane>& want) {
  const int n = (std::min)((int)want.size(), kMaxRulerLanes);
  int have = rulerLaneCount();
  if (have != n) {
    GetSetProjectInfo(nullptr, "RULER_LANE_COUNT", n, true);
    have = rulerLaneCount();
  }
  // Where the count isn't settable, insert lanes at the end one at a time.
  for (int guard = 0; have < n && guard < kMaxRulerLanes; ++guard) {
    GetSetProjectInfo(nullptr, "RULER_LANE_ORDER:-1", have, true);
    int now = rulerLaneCount();
    if (now <= have) {
      setRulerLaneValue("ORDER", have, -1);
      now = rulerLaneCount();
    }
    if (now <= have) break;
    have = now;
  }
  for (int x = 0; x < (std::min)(have, n); ++x) {
    const RulerLane& w = want[x];
    const RulerLane cur = captureRulerLane(x);
    if (cur.name != cleanLine(w.name, kMaxProjectInfoBytes))
      applyProjectString(rulerLaneKey("NAME", x).c_str(), w.name);
    if (cur.color != w.color) setRulerLaneValue("COLOR", x, colorFromWire(w.color));
    if (cur.timebase != w.timebase) setRulerLaneValue("TIMEBASE", x, w.timebase);
    // Default-for-new is exclusive: setting it on one lane takes it off the
    // others, so only the lanes that should carry it are written.
    if (w.deflt != 0 && cur.deflt != w.deflt) setRulerLaneValue("DEFAULT", x, w.deflt);
  }
}

static std::vector<int> rulerLaneLocks() {
  std::vector<int> out;
  const int n = rulerLaneCount();
  for (int x = 0; x < n; ++x) out.push_back(rulerLaneValue("LOCKED", x) != 0 ? 1 : 0);
  return out;
}

static void setRulerLaneLocks(const std::vector<int>& locks) {
  const int n = rulerLaneCount();
  for (int x = 0; x < n; ++x) {
    const int want = x < (int)locks.size() ? locks[x] : 0;
    if ((rulerLaneValue("LOCKED", x) != 0 ? 1 : 0) != want) setRulerLaneValue("LOCKED", x, want);
  }
}

static MarkerList captureMarkerList() {
  MarkerList out;
  const bool lanes = rulerLanesAvailable();
  // Lane of every marker/region, by what EnumProjectMarkers3 reports of it
  // (the newer API's own index is not assumed to match the enumeration's).
  std::map<std::tuple<bool, int, double>, int> laneOf;
  if (lanes) {
    const int nl = rulerLaneCount();
    for (int x = 0; x < nl; ++x) out.lanes.push_back(captureRulerLane(x));
    const int n = (std::min)(g_GetNumRegionsOrMarkers(nullptr), 4 * kMaxMarkerLines);
    for (int i = 0; i < n; ++i) {
      ProjectMarker* pm = g_GetRegionOrMarker(nullptr, i, "");
      if (!pm) continue;
      laneOf.emplace(
          std::make_tuple(g_GetRegionOrMarkerInfo_Value(nullptr, pm, "B_ISREGION") != 0,
                          clampToInt(g_GetRegionOrMarkerInfo_Value(nullptr, pm, "I_NUMBER"), -1,
                                     1 << 30, -1),
                          g_GetRegionOrMarkerInfo_Value(nullptr, pm, "D_STARTPOS")),
          clampToInt(g_GetRegionOrMarkerInfo_Value(nullptr, pm, "I_LANENUMBER"), -1,
                     kMaxRulerLanes - 1, -1));
    }
  }
  int idx = 0, next;
  bool isrgn = false;
  double pos = 0, rgnend = 0;
  const char* name = nullptr;
  int num = 0, color = 0;
  while ((next = EnumProjectMarkers3(nullptr, idx, &isrgn, &pos, &rgnend, &name, &num, &color)) !=
         0) {
    idx = next;
    // Shared flag markers are local by design: never on the wire.
    if (isSharedMarkerName(name)) continue;
    MarkerLine m;
    m.isrgn = isrgn;
    m.num = num;
    m.pos = pos;
    m.rgnend = rgnend;
    m.color = colorToWire(color);
    m.name = sanitizeMarkerName(name);
    if (lanes) {
      if (auto it = laneOf.find(std::make_tuple(isrgn, num, pos)); it != laneOf.end())
        m.lane = it->second;
    } else {
      m.lane = recallLane(g_laneMemory, m);
    }
    out.markers.push_back(std::move(m));
  }
  if (!lanes) out.lanes = g_laneMemory.lanes;
  return out;
}

static std::string captureMarkers() { return formatMarkerList(captureMarkerList()); }

// `owner`: this peer hosts the session (see the marker actions note for what
// that changes about action-like names).
static void applyMarkers(const std::string& s, bool owner) {
  const MarkerList want = parseMarkerList(s);
  const bool lanes = rulerLanesAvailable();
  // With lanes: where each marker sits here now, for the lines that don't
  // know their lane. Without: remember the sender's lanes for our captures.
  LaneMemory local;
  std::vector<int> locks;
  if (lanes) {
    local = rememberLanes(captureMarkerList());
    // A locked lane must not get in the way of the rebuild; locks go back on
    // (the sender's, or ours when it sent no lanes) once the markers are in.
    locks = rulerLaneLocks();
    setRulerLaneLocks({});
  } else {
    g_laneMemory = rememberLanes(want);
  }

  // Only the *synced* markers: shared flag markers stay standing: each person
  // keeps or deletes their own copy (capture filters them out, so the wire list
  // never contains one to re-add either).
  // One whose number is unique on both sides is changed in place: deleting a
  // region also drops its render matrix entries, which no peer could send back.
  // The others are deleted and added again.
  using MarkerKey = std::pair<bool, int>;  // region?, number
  struct LiveMarker {
    int idx, color;
    double pos, rgnend;
    std::string name;
    bool shared;
  };
  std::multimap<MarkerKey, LiveMarker> live;
  std::map<MarkerKey, int> wanted;
  for (const MarkerLine& m : want.markers) ++wanted[{m.isrgn, m.num}];
  std::vector<int> doomed;
  std::set<std::string> liveActions;  // owner: action names live here right now
  {
    int idx = 0, next;
    bool isrgn = false;
    double pos = 0, rgnend = 0;
    const char* name = nullptr;
    int num = 0, color = 0;
    while ((next = EnumProjectMarkers3(nullptr, idx, &isrgn, &pos, &rgnend, &name, &num,
                                       &color)) != 0) {
      const bool shared = isSharedMarkerName(name);
      live.insert({{isrgn, num}, {idx, color, pos, rgnend, name ? name : "", shared}});
      if (!shared && owner && name && isActionMarkerName(name)) liveActions.insert(name);
      idx = next;
    }
  }
  const auto inPlace = [&](const MarkerKey& key) {
    const auto w = wanted.find(key);
    return w != wanted.end() && w->second == 1 && live.count(key) == 1 &&
           !live.find(key)->second.shared;
  };
  for (const auto& [key, m] : live)
    if (!m.shared && !inPlace(key)) doomed.push_back(m.idx);
  std::sort(doomed.begin(), doomed.end());
  for (auto it = doomed.rbegin(); it != doomed.rend(); ++it)
    DeleteProjectMarkerByIndex(nullptr, *it);

  if (lanes && !want.lanes.empty()) {
    applyRulerLanes(want.lanes);
    locks.clear();
    for (const RulerLane& r : want.lanes) locks.push_back(r.locked);
  }
  const int laneCount = lanes ? rulerLaneCount() : 0;
  std::map<MarkerKey, ProjectMarker*> handles;
  for (int i = 0, n = lanes ? g_GetNumRegionsOrMarkers(nullptr) : 0; i < n; ++i)
    if (ProjectMarker* pm = g_GetRegionOrMarker(nullptr, i, ""))
      handles[{g_GetRegionOrMarkerInfo_Value(nullptr, pm, "B_ISREGION") != 0,
               clampToInt(g_GetRegionOrMarkerInfo_Value(nullptr, pm, "I_NUMBER"), -1, 1 << 30,
                          -1)}] = pm;
  for (const MarkerLine& m : want.markers) {
    const std::string name = markerNameForApply(m.name, owner ? &liveActions : nullptr);
    const int color = colorFromWire(m.color);
    if (const MarkerKey key{m.isrgn, m.num}; inPlace(key)) {
      const LiveMarker& cur = live.find(key)->second;
      const auto handle = handles.find(key);
      ProjectMarker* pm = handle == handles.end() ? nullptr : handle->second;
      // Colour 0 means "leave it" to SetProjectMarker4.
      const bool uncolor = color == 0 && colorToWire(cur.color) != 0;
      if (uncolor && pm) g_SetRegionOrMarkerInfo_Value(nullptr, pm, "I_CUSTOMCOLOR", 0);
      const int lane = m.lane >= 0 ? m.lane : recallLane(local, m);
      if (pm && lane >= 0 && lane < laneCount &&
          g_GetRegionOrMarkerInfo_Value(nullptr, pm, "I_LANENUMBER") != lane)
        g_SetRegionOrMarkerInfo_Value(nullptr, pm, "I_LANENUMBER", lane);
      if (cur.pos != m.pos || (m.isrgn && cur.rgnend != m.rgnend) || cur.name != name ||
          colorToWire(cur.color) != m.color)
        SetProjectMarker4(nullptr, m.num, m.isrgn, m.pos, m.rgnend, name.c_str(), color,
                          name.empty() ? 1 : 0);
      continue;
    }
    if (!lanes) {
      AddProjectMarker2(nullptr, m.isrgn, m.pos, m.rgnend, name.c_str(), m.num, color);
      continue;
    }
    ProjectMarker* pm =
        g_AddRegionOrMarker(nullptr, m.isrgn, m.pos, m.rgnend, name.c_str(), m.num, color);
    const int lane = m.lane >= 0 ? m.lane : recallLane(local, m);
    if (pm && lane >= 0 && lane < laneCount)
      g_SetRegionOrMarkerInfo_Value(nullptr, pm, "I_LANENUMBER", lane);
  }
  if (lanes) setRulerLaneLocks(locks);
}

// Track colors cross the wire as platform-neutral 0x1RRGGBB (the 0x1000000
// "custom color in use" flag plus RGB); macOS and Windows pack native colors
// with opposite byte order, so the native int must never be shared.
static int colorToWire(int native) {
  if (!(native & 0x1000000)) return 0;
  int r = 0, g = 0, b = 0;
  ColorFromNative(native & 0xFFFFFF, &r, &g, &b);
  return 0x1000000 | (r << 16) | (g << 8) | b;
}

static int colorFromWire(int wire) {
  if (!(wire & 0x1000000)) return 0;
  return 0x1000000 | ColorToNative((wire >> 16) & 0xFF, (wire >> 8) & 0xFF, wire & 0xFF);
}

// Pointer to a 4-byte project config var, or null when REAPER doesn't know
// it. Used for the project timebase, which has no setter API
// (GetSetProjectInfo's PROJECT_TIMEBASE is read-only).
static int* projConfigInt(const char* name) {
  int sz = 0;
  const int offs = projectconfig_var_getoffs(name, &sz);
  if (offs < 0 || sz != (int)sizeof(int)) return nullptr;
  return (int*)projectconfig_var_addr(nullptr, offs);
}

// "itemtimelock tempoenvtimelock": project timebase for items/envelopes/
// markers and for the tempo map. Synced because tempo edits ARE synced: with
// diverging timebases the same tempo change moves items differently per peer.
static std::string captureProjectTimebase() {
  int* item = projConfigInt("itemtimelock");
  int* tempo = projConfigInt("tempoenvtimelock");
  if (!item || !tempo) return "";
  return std::to_string(*item) + " " + std::to_string(*tempo);
}

static void applyProjectTimebase(const std::string& s) {
  int it = 0, te = 0;
  if (sscanf(s.c_str(), "%d %d", &it, &te) != 2) return;
  if (int* item = projConfigInt("itemtimelock")) *item = it;
  if (int* tempo = projConfigInt("tempoenvtimelock")) *tempo = te;
}

// Title, author, group names: single-line, at most kMaxProjectInfoBytes (the
// same cleanLine the apply side uses, so the round trip stays byte-stable).
// GetSetProjectInfo_String's getter takes no buffer size; what a peer can set
// is capped far below this buffer.
static std::string captureProjectString(const char* desc) {
  static std::vector<char> buf(kProjectStringBuf);
  buf[0] = '\0';
  GetSetProjectInfo_String(nullptr, desc, buf.data(), false);
  buf.back() = '\0';
  return cleanLine(buf.data(), kMaxProjectInfoBytes);
}

static void applyProjectString(const char* desc, const std::string& value) {
  const std::string clean = cleanLine(value, kMaxProjectInfoBytes);
  std::vector<char> buf(clean.begin(), clean.end());
  buf.push_back('\0');
  GetSetProjectInfo_String(nullptr, desc, buf.data(), true);
}

static std::string captureProjectNotes() {
  std::vector<char> buf(kMaxNotesBytes + 1, '\0');
  GetSetProjectNotes(nullptr, false, buf.data(), (int)buf.size());
  buf.back() = '\0';
  // LF-only on the wire, for the same reason as normalizeChunk: notes come
  // back CRLF on Windows and LF on macOS, and the raw difference alone would
  // read as an edit every tick between peers on different platforms.
  std::string notes = buf.data();
  notes.erase(std::remove(notes.begin(), notes.end(), '\r'), notes.end());
  return notes;
}

static void applyProjectNotes(const std::string& notes) {
  // Never longer than captureProjectNotes reads back.
  const std::string clamped = clampUtf8(notes, kMaxNotesBytes);
  std::vector<char> buf(clamped.begin(), clamped.end());
  buf.push_back('\0');
  GetSetProjectNotes(nullptr, true, buf.data(), 0);
}

// All 64 track-group names as one '\n'-joined field (names can't contain
// newlines; the Project Settings field is single-line).
//
// Reading them is 64 GetSetProjectInfo_String round trips, and
// snapshotProject() runs several times a second (capture, remote apply, tint
// reconcile, deferred flush): far too often for a field that changes maybe
// once a session. Cache it against the project change counter (an undoable
// edit invalidates it) AND let it age out on the rescan cadence: the counter
// is only ever a latency optimization here (see captureLocalChanges: the 2s
// rescan exists precisely for edits that don't bump it), so a rename made
// through a path that adds no undo point must still be picked up within the
// same window it always was. applyGroupNames invalidates explicitly for the
// remote-apply path.
static std::string g_groupNamesCache;
static int g_groupNamesAt = -1;
static std::chrono::steady_clock::time_point g_groupNamesWhen{};
static constexpr std::chrono::seconds GROUP_NAMES_MAX_AGE{2};

static std::string captureGroupNames() {
  const int cc = GetProjectStateChangeCount(nullptr);
  const auto now = std::chrono::steady_clock::now();
  if (cc == g_groupNamesAt && now - g_groupNamesWhen < GROUP_NAMES_MAX_AGE)
    return g_groupNamesCache;
  std::string out;
  for (int i = 1; i <= 64; ++i) {
    char desc[32];
    snprintf(desc, sizeof(desc), "TRACK_GROUP_NAME:%d", i);
    if (i > 1) out += '\n';
    out += captureProjectString(desc);
  }
  g_groupNamesAt = cc;
  g_groupNamesWhen = now;
  g_groupNamesCache = out;
  return out;
}

static void applyGroupNames(const std::string& s) {
  // Writing project info does not reliably bump the change counter, so drop
  // the cache by hand or the next capture would re-read the stale value.
  g_groupNamesAt = -1;
  size_t pos = 0;
  for (int i = 1; i <= 64 && pos <= s.size(); ++i) {
    size_t eol = s.find('\n', pos);
    if (eol == std::string::npos) eol = s.size();
    char desc[32];
    snprintf(desc, sizeof(desc), "TRACK_GROUP_NAME:%d", i);
    applyProjectString(desc, s.substr(pos, eol - pos));
    pos = eol + 1;
  }
}

// The folder(s) an item's media paths are made relative to on capture (see
// relativizeChunkFiles): the active project's folder as REAPER spells it, plus
// its canonical form when that differs (a project opened through a symlink).
// Taken from the project being snapshotted, not g_sessionProjectPath: a client
// takes its baseline snapshot before that is set. Cached per project path.
static const std::vector<std::string>& mediaPathDirs() {
  static std::string forPath;
  static std::vector<std::string> dirs;
  char fn[4096] = "";
  EnumProjects(-1, fn, sizeof(fn));
  if (forPath != fn) {
    forPath = fn;
    dirs.clear();
    if (fn[0]) {
      const fs::path dir = fsPath(fn).parent_path();
      dirs.push_back(fsUtf8(dir));
      std::error_code ec;
      const fs::path canon = fs::weakly_canonical(dir, ec);
      if (!ec && !canon.empty() && fsUtf8(canon) != dirs.front()) dirs.push_back(fsUtf8(canon));
    }
  }
  return dirs;
}

static void captureProjectFields(ProjectState& p) {
  p.tempo = captureTempo();
  p.markers = captureMarkers();
  p.notes = captureProjectNotes();
  p.title = captureProjectString("PROJECT_TITLE");
  p.author = captureProjectString("PROJECT_AUTHOR");
  p.groupnames = captureGroupNames();
  p.timebase = captureProjectTimebase();
}

// Every TrackState field that comes from a plain API read (cheap): everything
// except the chunk-derived blocks, which readTrackChunkFields fills.
static TrackState trackScalars(MediaTrack* tr, int index) {
  TrackState ts;
  ts.index = index;
  ts.name = cleanLine(trackStringAttr(tr, "P_NAME"), kMaxNameBytes);
  ts.vol = GetMediaTrackInfo_Value(tr, "D_VOL");
  ts.pan = GetMediaTrackInfo_Value(tr, "D_PAN");
  ts.fxen = GetMediaTrackInfo_Value(tr, "I_FXEN") != 0.0;
  ts.width = GetMediaTrackInfo_Value(tr, "D_WIDTH");
  ts.panmode = (int)GetMediaTrackInfo_Value(tr, "I_PANMODE");
  ts.dualpanl = GetMediaTrackInfo_Value(tr, "D_DUALPANL");
  ts.dualpanr = GetMediaTrackInfo_Value(tr, "D_DUALPANR");
  ts.panlaw = GetMediaTrackInfo_Value(tr, "D_PANLAW");
  ts.panlawflags = (int)GetMediaTrackInfo_Value(tr, "I_PANLAW_FLAGS");
  ts.phase = GetMediaTrackInfo_Value(tr, "B_PHASE") != 0.0;
  ts.solodefeat = GetMediaTrackInfo_Value(tr, "B_SOLO_DEFEAT") != 0.0;
  ts.nchan = (int)GetMediaTrackInfo_Value(tr, "I_NCHAN");
  ts.color = colorToWire((int)GetMediaTrackInfo_Value(tr, "I_CUSTOMCOLOR"));
  ts.folderdepth = (int)GetMediaTrackInfo_Value(tr, "I_FOLDERDEPTH");
  ts.mainsend = GetMediaTrackInfo_Value(tr, "B_MAINSEND") != 0.0;
  ts.mainsendoffs = (int)GetMediaTrackInfo_Value(tr, "C_MAINSEND_OFFS");
  ts.mainsendnch = (int)GetMediaTrackInfo_Value(tr, "C_MAINSEND_NCH");
  ts.timebase = (int)GetMediaTrackInfo_Value(tr, "C_BEATATTACHMODE");
  ts.playoffs = GetMediaTrackInfo_Value(tr, "D_PLAY_OFFSET");
  ts.playoffsflag = (int)GetMediaTrackInfo_Value(tr, "I_PLAY_OFFSET_FLAG");
  ts.freemode = (int)GetMediaTrackInfo_Value(tr, "I_FREEMODE");
  ts.numlanes = (int)GetMediaTrackInfo_Value(tr, "I_NUMFIXEDLANES");
  ts.lanesettings = (int)GetMediaTrackInfo_Value(tr, "C_LANESETTINGS");
  if (ts.freemode == 2 && ts.numlanes > 0) {
    for (int lane = 0; lane < (std::min)(ts.numlanes, kMaxLanes); ++lane) {
      char key[32];
      snprintf(key, sizeof(key), "P_LANENAME:%d", lane);
      if (lane) ts.lanenames += '\n';
      ts.lanenames += cleanLine(trackStringAttr(tr, key), kMaxNameBytes);
      snprintf(key, sizeof(key), "C_LANEPLAYS:%d", lane);
      if (lane) ts.laneplays += ' ';
      ts.laneplays += std::to_string((int)GetMediaTrackInfo_Value(tr, key));
    }
  }
  return ts;
}

// The chunk-derived TrackState fields. The expensive part: REAPER serializes
// the whole track, every item on it included, to produce them.
static void readTrackChunkFields(MediaTrack* tr, TrackState& ts) {
  TrackBlocks blocks = extractTrackBlocks(normalizeChunk(objectStateChunk(tr)));
  ts.fxchain = std::move(blocks.fxchain);
  ts.recfx = std::move(blocks.recfx);
  ts.env = std::move(blocks.env);
  ts.group = std::move(blocks.group);
  ts.lock = std::move(blocks.lock);
  ts.recv = transformRecvUnits(blocks.recv, [](const std::string& tok) -> std::string {
    char* end = nullptr;
    const long idx = strtol(tok.c_str(), &end, 10);
    if (end == tok.c_str() || idx < 0) return "";
    MediaTrack* src = GetTrack(nullptr, (int)idx);
    return src ? trackGuid(src) : "";
  });
}

static void reuseTrackChunkFields(const TrackState& from, TrackState& ts) {
  ts.fxchain = from.fxchain;
  ts.recfx = from.recfx;
  ts.env = from.env;
  ts.group = from.group;
  ts.lock = from.lock;
  ts.recv = from.recv;
}

static ItemState readItem(MediaItem* item, const std::string& track,
                          const std::vector<std::string>& mediaDirs) {
  ItemState is;
  is.track = track;
  is.chunk = spellPathsForSession(
      relativizeChunkFiles(normalizeChunk(objectStateChunk(item)), mediaDirs));
  return is;
}

// ---------- object fingerprints (incremental capture) ----------
//
// A print folds cheap API reads covering what the chunk-derived fields hold:
// for a track its FX chains (per FX: identity, name, bypass, offline),
// envelopes (points, automation items, active state), receives (every send
// attribute, their envelopes) and membership in groups 1-32; for an item
// every item and take attribute, take names and sources, MIDI content
// (MIDI_GetHash), take FX, take envelopes, stretch and take markers.
// Not covered (no cheap read): FX parameter values and plugin state, groups
// 33-64, the track control lock, a few rarer chunk lines. Those are caught by
// the edit hints (an FX being tweaked has its window open or is the
// last-touched FX), by the rotating re-read and the post-edit sweep (see
// captureLocalChanges), and for groups and the lock also by the rescan. A
// print is only ever used to skip a re-read: an unchanged print reuses the
// baseline's own chunk, which diffs as "no change", so a print can delay a
// local edit, never fabricate or revert one.

struct PrintHasher {
  uint64_t h = 0x84222325cbf29ce4ull;
  static uint64_t mix(uint64_t z) {
    z += 0x9e3779b97f4a7c15ull;
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
    return z ^ (z >> 31);
  }
  void u64(uint64_t v) { h = mix(h ^ v); }
  void num(double d) {
    uint64_t b;
    memcpy(&b, &d, sizeof(b));
    u64(b);
  }
  void ptr(const void* p) { u64(static_cast<uint64_t>(reinterpret_cast<uintptr_t>(p))); }
  void bytes(const void* data, size_t n) {
    const unsigned char* s = static_cast<const unsigned char*>(data);
    u64(n);
    for (; n >= 8; s += 8, n -= 8) {
      uint64_t v;
      memcpy(&v, s, 8);
      u64(v);
    }
    uint64_t tail = 0;
    if (n) memcpy(&tail, s, n);
    u64(tail);
  }
  void str(const char* s) {
    if (!s) return u64(0x5a5a5a5aull);
    bytes(s, strlen(s));
  }
};

static void printEnvelope(PrintHasher& h, TrackEnvelope* env) {
  h.ptr(env);
  if (!env) return;
  char active[64] = "";
  GetSetEnvelopeInfo_String(env, "ACTIVE", active, false);
  h.str(active);
  auto points = [&](int autoitem) {
    const int n = CountEnvelopePointsEx(env, autoitem);
    h.u64(static_cast<uint64_t>(n));
    for (int p = 0; p < n; ++p) {
      double t = 0, v = 0, tension = 0;
      int shape = 0;
      bool sel = false;  // selection is per-user, not synced
      GetEnvelopePointEx(env, autoitem, p, &t, &v, &shape, &tension, &sel);
      h.num(t);
      h.num(v);
      h.u64(static_cast<uint64_t>(shape));
      h.num(tension);
    }
  };
  points(-1);
  static const char* const kAutoItemParms[] = {"D_POOL_ID",  "D_POSITION",  "D_LENGTH",
                                               "D_STARTOFFS", "D_PLAYRATE", "D_BASELINE",
                                               "D_AMPLITUDE", "D_LOOPSRC",  "D_POOL_QNLEN"};
  const int nai = CountAutomationItems(env);
  h.u64(static_cast<uint64_t>(nai));
  for (int a = 0; a < nai; ++a) {
    for (const char* k : kAutoItemParms) h.num(GetSetAutomationItemInfo(env, a, k, 0, false));
    points(a);
  }
}

static void printFxGuid(PrintHasher& h, const GUID* g) {
  if (g)
    h.bytes(g, sizeof(GUID));
  else
    h.u64(0);
}

// `hinted` is set when the track is likely being edited through a path the
// print cannot see (an FX window or the FX chain is open).
static uint64_t trackPrint(MediaTrack* tr, bool& hinted) {
  PrintHasher h;
  auto chain = [&](int count, int base) {
    h.u64(static_cast<uint64_t>(count));
    for (int i = 0; i < count; ++i) {
      const int fx = base + i;
      printFxGuid(h, TrackFX_GetFXGUID(tr, fx));
      char name[512];
      name[0] = '\0';
      TrackFX_GetFXName(tr, fx, name, sizeof(name));
      h.str(name);
      h.u64(TrackFX_GetEnabled(tr, fx) ? 1 : 0);
      h.u64(TrackFX_GetOffline(tr, fx) ? 1 : 0);
      if (TrackFX_GetOpen(tr, fx)) hinted = true;
    }
  };
  chain(TrackFX_GetCount(tr), 0);
  chain(TrackFX_GetRecCount(tr), 0x1000000);
  if (TrackFX_GetChainVisible(tr) != -1 || TrackFX_GetRecChainVisible(tr) != -1) hinted = true;

  const int nenv = CountTrackEnvelopes(tr);
  h.u64(static_cast<uint64_t>(nenv));
  for (int e = 0; e < nenv; ++e) printEnvelope(h, GetTrackEnvelope(tr, e));

  static const char* const kRecvParms[] = {"B_MUTE",     "B_PHASE",    "B_MONO",     "D_VOL",
                                           "D_PAN",      "D_PANLAW",   "I_SENDMODE", "I_AUTOMODE",
                                           "I_SRCCHAN",  "I_DSTCHAN",  "I_MIDIFLAGS", "P_SRCTRACK"};
  static const char* const kRecvEnvs[] = {"P_ENV:<VOLENV", "P_ENV:<PANENV", "P_ENV:<MUTEENV"};
  const int nrecv = GetTrackNumSends(tr, -1);
  h.u64(static_cast<uint64_t>(nrecv));
  for (int r = 0; r < nrecv; ++r) {
    for (const char* k : kRecvParms) h.num(GetTrackSendInfo_Value(tr, -1, r, k));
    for (const char* k : kRecvEnvs)
      printEnvelope(h, reinterpret_cast<TrackEnvelope*>(
                           static_cast<uintptr_t>(GetTrackSendInfo_Value(tr, -1, r, k))));
  }

  static const char* const kGroups[] = {
      "MEDIA_EDIT_LEAD", "MEDIA_EDIT_FOLLOW",  "VOLUME_LEAD",         "VOLUME_FOLLOW",
      "VOLUME_VCA_LEAD", "VOLUME_VCA_FOLLOW",  "PAN_LEAD",            "PAN_FOLLOW",
      "WIDTH_LEAD",      "WIDTH_FOLLOW",       "MUTE_LEAD",           "MUTE_FOLLOW",
      "SOLO_LEAD",       "SOLO_FOLLOW",        "RECARM_LEAD",         "RECARM_FOLLOW",
      "POLARITY_LEAD",   "POLARITY_FOLLOW",    "AUTOMODE_LEAD",       "AUTOMODE_FOLLOW",
      "VOLUME_REVERSE",  "PAN_REVERSE",        "WIDTH_REVERSE",       "NO_LEAD_WHEN_FOLLOW",
      "VOLUME_VCA_FOLLOW_ISPREFX"};
  // Groups 1-32 only: each lookup is a string compare chain inside REAPER,
  // and the high groups are rare enough for the sweep and the rescan.
  for (const char* g : kGroups) h.u64(GetSetTrackGroupMembership(tr, g, 0, 0));
  return h.h;
}

// `hinted` as for trackPrint (a take FX window or chain is open).
static uint64_t itemPrint(MediaItem* item, bool& hinted) {
  static const char* const kItemParms[] = {
      "B_MUTE",       "B_MUTE_ACTUAL",    "C_MUTE_SOLO",       "B_LOOPSRC",     "B_ALLTAKESPLAY",
      "C_BEATATTACHMODE", "C_AUTOSTRETCH", "C_LOCK",           "D_VOL",         "D_POSITION",
      "D_LENGTH",     "D_SNAPOFFSET",     "D_FADEINLEN",       "D_FADEOUTLEN",  "D_FADEINDIR",
      "D_FADEOUTDIR", "D_FADEINLEN_AUTO", "D_FADEOUTLEN_AUTO", "C_FADEINSHAPE", "C_FADEOUTSHAPE",
      "I_FADELPF",    "I_GROUPID",        "I_CUSTOMCOLOR",     "I_CURTAKE",     "F_FREEMODE_Y",
      "F_FREEMODE_H", "I_FIXEDLANE",      "C_LANEPLAYS"};
  static const char* const kTakeParms[] = {
      "D_STARTOFFS",  "D_VOL",          "D_PAN",       "D_PANLAW",     "D_PLAYRATE",
      "D_PITCH",      "B_PPITCH",       "I_CHANMODE",  "I_PITCHMODE",  "I_STRETCHFLAGS",
      "F_STRETCHFADESIZE", "I_RECPASSID", "I_TAKEFX_NCH", "I_CUSTOMCOLOR", "IP_SPECEDIT:CNT"};
  PrintHasher h;
  for (const char* k : kItemParms) h.num(GetMediaItemInfo_Value(item, k));
  h.str(static_cast<const char*>(GetSetMediaItemInfo(item, "P_NOTES", nullptr)));
  const int ntakes = CountTakes(item);
  h.u64(static_cast<uint64_t>(ntakes));
  for (int t = 0; t < ntakes; ++t) {
    MediaItem_Take* take = GetMediaItemTake(item, t);
    h.ptr(take);
    if (!take) continue;
    for (const char* k : kTakeParms) h.num(GetMediaItemTakeInfo_Value(take, k));
    h.str(GetTakeName(take));
    PCM_source* src = GetMediaItemTake_Source(take);
    h.ptr(src);
    if (src) {
      char fn[4096];
      fn[0] = '\0';
      GetMediaSourceFileName(src, fn, sizeof(fn));
      h.str(fn);
      h.ptr(GetMediaSourceParent(src));
      double offs = 0, len = 0;
      bool rev = false;
      if (PCM_Source_GetSectionInfo(src, &offs, &len, &rev)) {
        h.num(offs);
        h.num(len);
        h.u64(rev ? 1 : 0);
      }
    }
    char midi[128];
    midi[0] = '\0';
    if (MIDI_GetHash(take, false, midi, sizeof(midi))) h.str(midi);

    const int nfx = TakeFX_GetCount(take);
    h.u64(static_cast<uint64_t>(nfx));
    for (int fx = 0; fx < nfx; ++fx) {
      printFxGuid(h, TakeFX_GetFXGUID(take, fx));
      char name[512];
      name[0] = '\0';
      TakeFX_GetFXName(take, fx, name, sizeof(name));
      h.str(name);
      h.u64(TakeFX_GetEnabled(take, fx) ? 1 : 0);
      h.u64(TakeFX_GetOffline(take, fx) ? 1 : 0);
      if (TakeFX_GetOpen(take, fx)) hinted = true;
    }
    if (nfx > 0 && TakeFX_GetChainVisible(take) != -1) hinted = true;

    const int nenv = CountTakeEnvelopes(take);
    h.u64(static_cast<uint64_t>(nenv));
    for (int e = 0; e < nenv; ++e) printEnvelope(h, GetTakeEnvelope(take, e));

    const int nstretch = GetTakeNumStretchMarkers(take);
    h.u64(static_cast<uint64_t>(nstretch));
    for (int m = 0; m < nstretch; ++m) {
      double pos = 0, srcpos = 0;
      GetTakeStretchMarker(take, m, &pos, &srcpos);
      h.num(pos);
      h.num(srcpos);
      h.num(GetTakeStretchMarkerSlope(take, m));
    }
    const int nmarkers = GetNumTakeMarkers(take);
    h.u64(static_cast<uint64_t>(nmarkers));
    for (int m = 0; m < nmarkers; ++m) {
      char name[512];
      name[0] = '\0';
      int color = 0;
      h.num(GetTakeMarker(take, m, name, sizeof(name), &color));
      h.str(name);
      h.u64(static_cast<uint64_t>(color));
    }
  }
  return h.h;
}

// Below this many tracks + items a full capture is cheap enough (a few ms) to
// run on every edit; prints and the incremental path only pay off above it.
static constexpr int kIncrementalMinObjects = 200;
// The incremental capture re-reads one of this many GUID buckets in full on
// every capture, whatever the prints say, so every object is re-serialized at
// least once every kSweepBuckets captures.
static constexpr unsigned kSweepBuckets = 16;
// At most this many selected items are always re-read (an item properties
// dialog edits the selection, and some of its fields have no cheap read).
static constexpr int kMaxSelectedItemHints = 64;
// At most one sweep step this often (a full lap: kSweepBuckets of them).
static constexpr std::chrono::milliseconds kSweepStepGap{150};

static bool projectWantsPrints() {
  return CountTracks(nullptr) + CountMediaItems(nullptr) >= kIncrementalMinObjects;
}

static unsigned sweepBucketOf(const std::string& guid) {
  uint64_t h = 0xcbf29ce484222325ull;
  for (unsigned char c : guid) h = (h ^ c) * 0x100000001b3ull;
  return static_cast<unsigned>(h % kSweepBuckets);
}

static Snapshot snapshotProject(bool withPrints = true) {
  Snapshot snap;
  captureProjectFields(snap.project);
  // Prints taken here too, alongside the chunk reads, so every baseline
  // (including the re-baseline after a remote apply) can seed the next
  // incremental capture.
  const bool prints = withPrints && projectWantsPrints();
  bool hint = false;  // unused on a full read
  const std::vector<std::string>& mediaDirs = mediaPathDirs();
  const int n = CountTracks(nullptr);
  for (int i = 0; i < n; ++i) {
    MediaTrack* tr = GetTrack(nullptr, i);
    TrackState ts = trackScalars(tr, i);
    readTrackChunkFields(tr, ts);
    const std::string guid = trackGuid(tr);
    if (prints) snap.trackPrints[guid] = {tr, trackPrint(tr, hint)};
    snap.tracks[guid] = std::move(ts);
    // Items track by track, the same set CountMediaItems/GetMediaItem walk
    // (GetMediaItem(proj, i) re-walks the tracks from the start on every
    // call, quadratic on a big project).
    for (int j = 0, ni = CountTrackMediaItems(tr); j < ni; ++j) {
      MediaItem* item = GetTrackMediaItem(tr, j);
      if (!item) continue;
      const std::string ig = itemGuidCached(item);
      snap.items[ig] = readItem(item, guid, mediaDirs);
      if (prints) snap.itemPrints[ig] = {item, itemPrint(item, hint)};
    }
  }
  return snap;
}

// Objects the user is probably editing right now through a path the prints
// cannot see: always re-read. Selected items (when few), the MIDI editor's
// take, the focused and the last-touched FX's track/item, the last-touched
// track.
static void collectEditHints(std::unordered_set<const void*>& out) {
  const int nsel = CountSelectedMediaItems(nullptr);
  if (nsel <= kMaxSelectedItemHints)
    for (int i = 0; i < nsel; ++i) out.insert(GetSelectedMediaItem(nullptr, i));
  if (HWND me = MIDIEditor_GetActive())
    if (MediaItem_Take* take = MIDIEditor_GetTake(me)) out.insert(GetMediaItemTake_Item(take));
  if (MediaTrack* tr = GetLastTouchedTrack()) out.insert(tr);
  auto fxOwner = [&](int trackNumber, int itemIndex) {
    MediaTrack* tr = trackNumber > 0 ? GetTrack(nullptr, trackNumber - 1) : nullptr;
    if (!tr) return;  // the master track is not synced
    out.insert(tr);
    if (itemIndex >= 0)
      if (MediaItem* item = GetTrackMediaItem(tr, itemIndex)) out.insert(item);
  };
  int trackNumber = 0, itemIndex = -1, fxNumber = 0;
  const int focused = GetFocusedFX2(&trackNumber, &itemIndex, &fxNumber);
  if (focused & 3) fxOwner(trackNumber, (focused & 2) ? itemIndex : -1);
  int touchedTrack = 0, touchedFx = 0, touchedParam = 0;
  if (GetLastTouchedFX(&touchedTrack, &touchedFx, &touchedParam))
    fxOwner(touchedTrack & 0xFFFF, ((touchedTrack >> 16) & 0xFFFF) - 1);
}

struct CaptureCounts {
  long read = 0, reused = 0;
  double printMs = 0;
  std::unordered_set<std::string> reusedItems;  // verbatim baseline copies
  std::vector<std::string> reusedTracks;        // for REAMESH_DEBUG_CAPTURE_VERIFY
};

// What a remote write (an applied changeset, a parked item or receive landing,
// a lock-tint repaint) wrote into the project, for the re-baseline after it
// (rebaseline). Collected from what was applied, not from REAPER.
struct Written {
  std::unordered_set<std::string> tracks;       // any field written
  std::unordered_set<std::string> chunkTracks;  // the track chunk rewritten (its items too)
  std::unordered_set<std::string> items;
  // What came from somebody else: "tracks/<guid>", "items/<guid>" or
  // "project/project" -> the fields.
  std::map<std::string, std::set<std::string>> fields;
  bool tint = false;  // nothing but the colour of `items`, on this screen only
  // Items with a change of the user's own that is still to be sent (keepUnsent).
  std::unordered_set<std::string> unsent;
};

// Besides a changed pointer, print, owning track or track index, what makes
// snapshotProjectReusing re-read an object instead of reusing the baseline's.
struct ReuseRules {
  unsigned bucket = kSweepBuckets;  // every object in this GUID bucket (kSweepBuckets: none)
  const std::unordered_set<const void*>* hints = nullptr;  // these objects
  bool printHints = false;  // an object whose FX window or chain is open
  const Written* written = nullptr;  // what a remote write touched
};

// The same snapshot snapshotProject() would take, except that a track's
// chunk-derived fields and an item's chunk are copied from `base` instead of
// re-serialized when nothing says they could have changed: same object
// pointer, same print, same owning track / track index, and no rule (see
// ReuseRules) names it. Everything else (project fields, every track scalar,
// which tracks and items exist and where) is read fresh, so structural
// changes are always seen whole. A reused value is the baseline's own, so it
// diffs as "unchanged": reuse can only ever delay a change, never propose a
// stale one.
static Snapshot snapshotProjectReusing(const Snapshot& base, const ReuseRules& rules,
                                       CaptureCounts& counts) {
  Snapshot snap;
  captureProjectFields(snap.project);
  static const std::unordered_set<const void*> kNoHints;
  const std::unordered_set<const void*>& hints = rules.hints ? *rules.hints : kNoHints;
  const std::vector<std::string>& mediaDirs = mediaPathDirs();
  double printMs = 0;
  auto timedPrint = [&](auto&& fn) {
    const auto t0 = std::chrono::steady_clock::now();
    const uint64_t v = fn();
    printMs += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0)
                   .count();
    return v;
  };
  const int n = CountTracks(nullptr);
  for (int i = 0; i < n; ++i) {
    MediaTrack* tr = GetTrack(nullptr, i);
    const std::string guid = trackGuid(tr);
    TrackState ts = trackScalars(tr, i);
    auto b = base.tracks.find(guid);
    auto bp = base.trackPrints.find(guid);
    const bool known = b != base.tracks.end() && bp != base.trackPrints.end() &&
                       bp->second.ptr == tr && b->second.index == i;
    const bool inBucket = sweepBucketOf(guid) == rules.bucket;
    const bool written = rules.written && rules.written->tracks.count(guid);
    const bool chunkWritten = rules.written && rules.written->chunkTracks.count(guid);
    bool printHint = false;
    const uint64_t print = timedPrint([&] { return trackPrint(tr, printHint); });
    const bool hinted = hints.count(tr) > 0 || (rules.printHints && printHint);
    if (known && !inBucket && !hinted && !written && bp->second.hash == print) {
      reuseTrackChunkFields(b->second, ts);
      counts.reusedTracks.push_back(guid);
      ++counts.reused;
    } else {
      readTrackChunkFields(tr, ts);
      ++counts.read;
    }
    snap.trackPrints[guid] = {tr, print};

    const int ni = CountTrackMediaItems(tr);
    for (int j = 0; j < ni; ++j) {
      MediaItem* item = GetTrackMediaItem(tr, j);
      if (!item) continue;
      const std::string ig = itemGuidCached(item);
      auto bi = base.items.find(ig);
      auto bip = base.itemPrints.find(ig);
      const bool itemKnown = bi != base.items.end() && bip != base.itemPrints.end() &&
                             bip->second.ptr == item && bi->second.track == guid;
      const bool itemInBucket = sweepBucketOf(ig) == rules.bucket;
      const bool itemWritten =
          chunkWritten || (rules.written && rules.written->items.count(ig));
      bool itemPrintHint = false;
      const uint64_t ip = timedPrint([&] { return itemPrint(item, itemPrintHint); });
      const bool itemHinted = hints.count(item) > 0 || (rules.printHints && itemPrintHint);
      if (itemKnown && !itemInBucket && !itemHinted && !itemWritten && bip->second.hash == ip) {
        snap.items[ig] = bi->second;
        counts.reusedItems.insert(ig);
        ++counts.reused;
      } else {
        snap.items[ig] = readItem(item, guid, mediaDirs);
        ++counts.read;
      }
      snap.itemPrints[ig] = {item, ip};
    }
    snap.tracks[guid] = std::move(ts);
  }
  counts.printMs = printMs;
  return snap;
}

static json trackToJson(const TrackState& ts) {
  return json{{"present", true},
              {"index", ts.index},
              {"name", ts.name},
              {"vol", ts.vol},
              {"pan", ts.pan},
              {"fxen", ts.fxen},
              {"width", ts.width},
              {"panmode", ts.panmode},
              {"dualpanl", ts.dualpanl},
              {"dualpanr", ts.dualpanr},
              {"panlaw", ts.panlaw},
              {"panlawflags", ts.panlawflags},
              {"phase", ts.phase},
              {"solodefeat", ts.solodefeat},
              {"nchan", ts.nchan},
              {"color", ts.color},
              {"folderdepth", ts.folderdepth},
              {"mainsend", ts.mainsend},
              {"mainsendoffs", ts.mainsendoffs},
              {"mainsendnch", ts.mainsendnch},
              {"timebase", ts.timebase},
              {"playoffs", ts.playoffs},
              {"playoffsflag", ts.playoffsflag},
              {"freemode", ts.freemode},
              {"numlanes", ts.numlanes},
              {"lanesettings", ts.lanesettings},
              {"lanenames", ts.lanenames},
              {"laneplays", ts.laneplays},
              {"fxchain", ts.fxchain},
              {"recfx", ts.recfx},
              {"env", ts.env},
              {"recv", ts.recv},
              {"group", ts.group},
              {"lock", ts.lock}};
}

// Take over one field, by its name in a changeset.
static void takeField(TrackState& to, const TrackState& from, std::string_view field) {
  const auto take = [&](std::string_view name, auto TrackState::*member) {
    if (field == name) to.*member = from.*member;
  };
  take("index", &TrackState::index);
  take("name", &TrackState::name);
  take("vol", &TrackState::vol);
  take("pan", &TrackState::pan);
  take("fxen", &TrackState::fxen);
  take("width", &TrackState::width);
  take("panmode", &TrackState::panmode);
  take("dualpanl", &TrackState::dualpanl);
  take("dualpanr", &TrackState::dualpanr);
  take("panlaw", &TrackState::panlaw);
  take("panlawflags", &TrackState::panlawflags);
  take("phase", &TrackState::phase);
  take("solodefeat", &TrackState::solodefeat);
  take("nchan", &TrackState::nchan);
  take("color", &TrackState::color);
  take("folderdepth", &TrackState::folderdepth);
  take("mainsend", &TrackState::mainsend);
  take("mainsendoffs", &TrackState::mainsendoffs);
  take("mainsendnch", &TrackState::mainsendnch);
  take("timebase", &TrackState::timebase);
  take("playoffs", &TrackState::playoffs);
  take("playoffsflag", &TrackState::playoffsflag);
  take("freemode", &TrackState::freemode);
  take("numlanes", &TrackState::numlanes);
  take("lanesettings", &TrackState::lanesettings);
  take("lanenames", &TrackState::lanenames);
  take("laneplays", &TrackState::laneplays);
  take("fxchain", &TrackState::fxchain);
  take("recfx", &TrackState::recfx);
  take("env", &TrackState::env);
  take("recv", &TrackState::recv);
  take("group", &TrackState::group);
  take("lock", &TrackState::lock);
}

static void takeField(ProjectState& to, const ProjectState& from, std::string_view field) {
  const auto take = [&](std::string_view name, auto ProjectState::*member) {
    if (field == name) to.*member = from.*member;
  };
  take("tempo", &ProjectState::tempo);
  take("markers", &ProjectState::markers);
  take("notes", &ProjectState::notes);
  take("title", &ProjectState::title);
  take("author", &ProjectState::author);
  take("groupnames", &ProjectState::groupnames);
  take("timebase", &ProjectState::timebase);
}

static json projectToJson(const ProjectState& p) {
  return json{{"tempo", p.tempo},   {"markers", p.markers},       {"notes", p.notes},
              {"title", p.title},   {"author", p.author},         {"groupnames", p.groupnames},
              {"timebase", p.timebase}};
}

// Minimal changeset: full field set for new entities, changed fields only for
// known ones, a present:false tombstone for removed ones. Empty string when
// nothing relevant changed.
// `unchangedItems` (optional) names items whose state in `now` is a verbatim
// copy of `prev` (the incremental capture's reused items): their chunks need
// no comparing.
static std::string diffSnapshots(const Snapshot& prev, const Snapshot& now,
                                 const std::unordered_set<std::string>* unchangedItems = nullptr) {
  json tracks = json::object();
  for (const auto& [guid, ts] : now.tracks) {
    auto it = prev.tracks.find(guid);
    if (it == prev.tracks.end()) {
      tracks[guid] = trackToJson(ts);
      continue;
    }
    const TrackState& old = it->second;
    if (old == ts) continue;
    json delta = json::object();
    if (old.index != ts.index) delta["index"] = ts.index;
    if (old.name != ts.name) delta["name"] = ts.name;
    if (old.vol != ts.vol) delta["vol"] = ts.vol;
    if (old.pan != ts.pan) delta["pan"] = ts.pan;
    if (old.fxen != ts.fxen) delta["fxen"] = ts.fxen;
    if (old.width != ts.width) delta["width"] = ts.width;
    if (old.panmode != ts.panmode) delta["panmode"] = ts.panmode;
    if (old.dualpanl != ts.dualpanl) delta["dualpanl"] = ts.dualpanl;
    if (old.dualpanr != ts.dualpanr) delta["dualpanr"] = ts.dualpanr;
    if (old.panlaw != ts.panlaw) delta["panlaw"] = ts.panlaw;
    if (old.panlawflags != ts.panlawflags) delta["panlawflags"] = ts.panlawflags;
    if (old.phase != ts.phase) delta["phase"] = ts.phase;
    if (old.solodefeat != ts.solodefeat) delta["solodefeat"] = ts.solodefeat;
    if (old.nchan != ts.nchan) delta["nchan"] = ts.nchan;
    if (old.color != ts.color) delta["color"] = ts.color;
    if (old.folderdepth != ts.folderdepth) delta["folderdepth"] = ts.folderdepth;
    if (old.mainsend != ts.mainsend) delta["mainsend"] = ts.mainsend;
    if (old.mainsendoffs != ts.mainsendoffs) delta["mainsendoffs"] = ts.mainsendoffs;
    if (old.mainsendnch != ts.mainsendnch) delta["mainsendnch"] = ts.mainsendnch;
    if (old.timebase != ts.timebase) delta["timebase"] = ts.timebase;
    if (old.playoffs != ts.playoffs) delta["playoffs"] = ts.playoffs;
    if (old.playoffsflag != ts.playoffsflag) delta["playoffsflag"] = ts.playoffsflag;
    if (old.freemode != ts.freemode) delta["freemode"] = ts.freemode;
    if (old.numlanes != ts.numlanes) delta["numlanes"] = ts.numlanes;
    if (old.lanesettings != ts.lanesettings) delta["lanesettings"] = ts.lanesettings;
    if (old.lanenames != ts.lanenames) delta["lanenames"] = ts.lanenames;
    if (old.laneplays != ts.laneplays) delta["laneplays"] = ts.laneplays;
    if (old.fxchain != ts.fxchain) delta["fxchain"] = ts.fxchain;
    if (old.recfx != ts.recfx) delta["recfx"] = ts.recfx;
    if (old.env != ts.env) delta["env"] = ts.env;
    if (old.recv != ts.recv) delta["recv"] = ts.recv;
    if (old.group != ts.group) delta["group"] = ts.group;
    if (old.lock != ts.lock) delta["lock"] = ts.lock;
    if (!delta.empty()) tracks[guid] = delta;
  }
  for (const auto& [guid, ts] : prev.tracks) {
    if (!now.tracks.count(guid)) tracks[guid] = json{{"present", false}};
  }

  // Both maps are sorted by GUID: walk them in step (thousands of items on a
  // big project; a lookup per item each way added up).
  json items = json::object();
  auto p = prev.items.begin();
  for (const auto& [guid, is] : now.items) {
    for (; p != prev.items.end() && p->first < guid; ++p)
      items[p->first] = json{{"present", false}};
    if (p == prev.items.end() || p->first != guid) {
      items[guid] = json{{"present", true}, {"track", is.track}, {"chunk", is.chunk}};
      continue;
    }
    const ItemState& old = (p++)->second;
    if (unchangedItems && unchangedItems->count(guid)) continue;
    if (old == is) continue;
    json delta = json::object();
    if (old.track != is.track) delta["track"] = is.track;
    if (old.chunk != is.chunk) delta["chunk"] = is.chunk;
    items[guid] = delta;
  }
  for (; p != prev.items.end(); ++p) items[p->first] = json{{"present", false}};

  // Project-wide state lives under section "project", single id "project".
  json project = json::object();
  {
    json delta = json::object();
    if (prev.project.tempo != now.project.tempo) delta["tempo"] = now.project.tempo;
    if (prev.project.markers != now.project.markers) delta["markers"] = now.project.markers;
    if (prev.project.notes != now.project.notes) delta["notes"] = now.project.notes;
    if (prev.project.title != now.project.title) delta["title"] = now.project.title;
    if (prev.project.author != now.project.author) delta["author"] = now.project.author;
    if (prev.project.groupnames != now.project.groupnames)
      delta["groupnames"] = now.project.groupnames;
    if (prev.project.timebase != now.project.timebase) delta["timebase"] = now.project.timebase;
    if (!delta.empty()) project["project"] = delta;
  }

  json changeset = json::object();
  if (!tracks.empty()) changeset["tracks"] = tracks;
  if (!items.empty()) changeset["items"] = items;
  if (!project.empty()) changeset["project"] = project;
  if (changeset.empty()) return "";
  return dumpJson(changeset);
}

// Media imported from outside the project folder cannot be served to peers
// (only project-relative paths cross the wire). Copy such sources into the
// project folder and repoint the take, like REAPER's own "copy media into
// project" option. Runs during capture, so the path change is published.
// Background media-internalization plumbing. Copying an out-of-project source
// (a 500 MB WAV from another disk) used to run synchronously in the capture,
// freezing REAPER's main thread for the whole copy. Copies now run on detached
// worker threads writing to a hidden ".reamesh-copy-*" temp (dotfiles are
// excluded from the transfer manifest, so a half-copied file is never served)
// renamed into place when whole; results are drained, and takes repointed:
// on the next capture, on the main thread. While a source is still copying,
// its items are pinned out of the capture diff (see captureLocalChanges), so
// an absolute external path never reaches the wire.
// ---------- where copied-in media goes ----------

// Hosting copies media from outside the project folder into it (see
// internalizeExternalMedia). Where inside it is the user's choice in the app:
//   reaper  (default) the project's own "Path to save media files" when that
//           is a folder inside the project, else kDefaultMediaFolder
//   beside  next to the .rpp
//   custom  a folder the user named, relative to the project, by default
//           kDefaultCustomFolder ("Nightfall Media" next to Nightfall.rpp)
// Never outside the project folder: only files in it can be served, and an
// absolute path never goes on the wire. A project saved straight onto the
// desktop no longer spreads its media all over it.
enum class MediaFolderMode { Reaper, Beside, Custom };
static MediaFolderMode g_mediaFolderMode = MediaFolderMode::Reaper;
static std::string g_mediaFolderCustom;
static const char* const kDefaultMediaFolder = "Media";
static const char* const kDefaultCustomFolder = "$project Media";

// A folder relative to the project, '/'-joined, or "" when `s` isn't one: no
// root or drive, no empty, "." or ".." part, nothing Windows can't name.
// Accepts '/' and '\' alike, so a RECORD_PATH written on either platform reads.
static std::string cleanRelativeFolder(const std::string& s) {
  if (s.empty() || s.size() > 240 || s[0] == '/' || s[0] == '\\') return "";
  std::string out, part;
  auto flush = [&]() -> bool {
    if (part.empty()) return true;  // "a//b" and a trailing slash are harmless
    if (part == "." || part == ".." || part.back() == '.' || part.back() == ' ') return false;
    if (!out.empty()) out += '/';
    out += part;
    part.clear();
    return true;
  };
  for (unsigned char c : s) {
    if (c == '/' || c == '\\') {
      if (!flush()) return "";
      continue;
    }
    if (c < 0x20 || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' ||
        c == '|')
      return "";
    part += (char)c;
  }
  if (!flush()) return "";
  return out;
}

// Placeholders a custom folder may use, in the style of REAPER's render
// wildcards: $project, $author, $date (YYYY-MM-DD), $year, $month, $day and
// $time (HH-MM). Mirrored by expandFolderTemplate in the app's
// lib/mediaFolder.ts, which only previews; this one decides.
struct FolderVars {
  std::string project, author;
  int year = 0, month = 0, day = 0, hour = 0, minute = 0;
};

// What hosting started with: the folder must not move to a new date at
// midnight, or follow a Save As, while the session runs. Unset outside hosting.
static std::optional<FolderVars> g_hostFolderVars;

// A placeholder's value as part of one folder name: separators and what
// Windows can't name become '-'.
static std::string folderNamePart(const std::string& v) {
  std::string out;
  for (unsigned char c : v) {
    const bool bad = c < 0x20 || c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' ||
                     c == '"' || c == '<' || c == '>' || c == '|';
    out += bad ? '-' : (char)c;
  }
  return out;
}

static std::string expandFolderTemplate(const std::string& tpl, const FolderVars& v) {
  auto two = [](int n) {
    char buf[8];
    std::snprintf(buf, sizeof buf, "%02d", n);
    return std::string(buf);
  };
  const std::string date = std::to_string(v.year) + "-" + two(v.month) + "-" + two(v.day);
  const std::pair<std::string_view, std::string> vars[] = {
      {"$project", folderNamePart(v.project)},
      {"$author", folderNamePart(v.author)},
      {"$date", date},
      {"$year", std::to_string(v.year)},
      {"$month", two(v.month)},
      {"$day", two(v.day)},
      {"$time", two(v.hour) + "-" + two(v.minute)},
  };
  std::string out;
  size_t i = 0;
  while (i < tpl.size()) {
    bool hit = false;
    if (tpl[i] == '$') {
      for (const auto& [key, value] : vars) {
        if (tpl.compare(i, key.size(), key) == 0) {
          out += value;
          i += key.size();
          hit = true;
          break;
        }
      }
    }
    if (!hit) out += tpl[i++];
  }
  // An empty value ("$author" with no author set) must not leave a name
  // ending in a space or dot, which cleanRelativeFolder would refuse whole.
  std::string tidy, part;
  auto flush = [&]() {
    size_t a = part.find_first_not_of(' ');
    size_t b = part.find_last_not_of(". ");
    if (a != std::string::npos && b != std::string::npos && b >= a) {
      if (!tidy.empty()) tidy += '/';
      tidy += part.substr(a, b - a + 1);
    }
    part.clear();
  };
  for (char c : out) {
    if (c == '/' || c == '\\') flush();
    else part += c;
  }
  flush();
  return tidy;
}

static std::tm localTime(std::time_t t) {
  std::tm out{};
#ifdef _WIN32
  localtime_s(&out, &t);
#else
  localtime_r(&t, &out);
#endif
  return out;
}

static std::string currentProjectPath();
static std::string fileStem(const std::string& path);

static FolderVars folderVarsNow() {
  const std::tm lt = localTime(std::time(nullptr));
  FolderVars v;
  v.project = fileStem(currentProjectPath());
  v.author = captureProjectString("PROJECT_AUTHOR");
  v.year = lt.tm_year + 1900;
  v.month = lt.tm_mon + 1;
  v.day = lt.tm_mday;
  v.hour = lt.tm_hour;
  v.minute = lt.tm_min;
  return v;
}

// The folder copies go into, for the project in `projDir`.
static fs::path mediaCopyDir(const fs::path& projDir) {
  if (g_mediaFolderMode == MediaFolderMode::Beside) return projDir;
  if (g_mediaFolderMode == MediaFolderMode::Custom) {
    const FolderVars vars = g_hostFolderVars ? *g_hostFolderVars : folderVarsNow();
    std::string rel = cleanRelativeFolder(expandFolderTemplate(g_mediaFolderCustom, vars));
    if (rel.empty()) rel = cleanRelativeFolder(expandFolderTemplate(kDefaultCustomFolder, vars));
    return projDir / fsPath(rel.empty() ? kDefaultMediaFolder : rel);
  }
  // RECORD_PATH may be blank, relative or absolute. Blank means "next to the
  // project file" to REAPER, which is exactly what this setting avoids.
  char buf[4096] = "";
  GetSetProjectInfo_String(nullptr, "RECORD_PATH", buf, false);
  std::string rec = buf;
  if (!rec.empty()) {
    const fs::path p = fsPath(rec);
    if (p.is_absolute()) {
      std::error_code ec;
      const fs::path rel = fs::relative(p, projDir, ec);
      if (!ec && !rel.empty() && *rel.begin() != fs::path("..")) rec = fsUtf8(rel);
      else rec.clear();
    }
    const std::string rel = cleanRelativeFolder(rec);
    if (!rel.empty()) return projDir / fsPath(rel);
  }
  return projDir / fsPath(kDefaultMediaFolder);
}

// The copy folder as the app shows it: project-relative, "" = next to the .rpp.
static std::string mediaCopyFolderLabel(const fs::path& projDir) {
  std::error_code ec;
  const fs::path rel = fs::relative(mediaCopyDir(projDir), projDir, ec);
  if (ec || rel.empty() || rel == fs::path(".")) return "";
  return cleanRelativeFolder(fsUtf8(rel));
}

struct CopyResult {
  std::string src, dest, err;
  bool ok = false;
  bool reused = false;  // an identical file was already there: nothing copied
};
static std::mutex g_copyMx;
// Destinations a running copy has claimed (guarded by g_copyMx), so two
// sources with the same file name never pick the same target.
static std::set<std::string> g_copyReserved;
static std::vector<CopyResult> g_copyDone;      // filled by worker threads
static std::set<std::string> g_copyInFlight;    // source paths, main thread only
static std::set<std::string> g_copyFailed;      // gave up (logged once)
// item GUID -> external source path, rebuilt each capture: which items must
// stay out of the diff because their media is still on its way in.
static std::map<std::string, std::string> g_itemsAwaitingCopy;

// Defined below, with processPeakJobs.
static void queuePeakBuild(const std::string& guid);

static PCM_source* rootSource(PCM_source* src) {
  // Section/reverse wrappers build through the file source they wrap.
  for (int guard = 0; src && guard < 8; ++guard) {
    PCM_source* parent = GetMediaSourceParent(src);
    if (!parent) break;
    src = parent;
  }
  return src;
}

// The file a take reads, looked up through section/reverse wrappers (a wrapper
// itself reports no file name). "" for in-project MIDI and empty takes.
static std::string takeSourceFile(MediaItem_Take* take) {
  PCM_source* src = take ? rootSource(GetMediaItemTake_Source(take)) : nullptr;
  if (!src) return "";
  char fn[4096] = "";
  GetMediaSourceFileName(src, fn, sizeof(fn));
  return fn;
}

// Repoint every take still reading `srcPath` to the in-project copy at `dest`:
// every take of every item, not only the active one. Peaks are keyed by source
// path, so a repointed take starts without them: each one goes to the same
// sliced peak builder fetched media uses. REAPER's own "build any missing
// peaks" ran on the main thread right as the sound was added, and the arrange
// didn't repaint when it finished.
static bool repointTakes(const std::string& srcPath, const std::string& dest) {
  bool repointed = false;
  const int n = CountMediaItems(nullptr);
  for (int i = 0; i < n; ++i) {
    MediaItem* item = GetMediaItem(nullptr, i);
    bool changed = false, wrapped = false;
    for (int t = 0, nt = CountTakes(item); t < nt; ++t) {
      MediaItem_Take* take = GetMediaItemTake(item, t);
      PCM_source* src = take ? GetMediaItemTake_Source(take) : nullptr;
      if (!src || srcPath != takeSourceFile(take)) continue;
      if (rootSource(src) != src) {  // behind a section/reverse wrapper
        wrapped = true;
        continue;
      }
      PCM_source* ns = PCM_Source_CreateFromFile(dest.c_str());
      if (!ns) continue;
      SetMediaItemTake_Source(take, ns);
      PCM_Source_Destroy(src);
      changed = true;
    }
    if (wrapped) {
      // A new source object would replace the wrapper and lose the section or
      // the reverse, so the path is swapped in the item's chunk instead.
      const std::string cur = objectStateChunk(item);
      const std::string next = repointChunkFile(cur, srcPath, dest);
      if (next != cur) {
        setObjectStateChunk(item, next);
        changed = true;
      } else {
        g_copyFailed.insert(srcPath);  // not repointable: don't copy it again every capture
      }
    }
    if (!changed) continue;
    UpdateItemInProject(item);
    queuePeakBuild(itemGuid(item));
    repointed = true;
  }
  return repointed;
}

// Source files this REAPER got from the session rather than from its user:
// every take source of the project a join opened, and of every item a remote
// edit applied. internalizeExternalMedia never copies one of these into the
// project folder, where it would be served to the session: only media the
// local user brought in is internalized. (Remote chunks naming a file outside
// the project are refused before they apply, see dropUnsafeMediaPaths; a
// downloaded .rpp can still name one, and REAPER loads it locally.)
static std::set<std::string> g_foreignSources;

static void noteForeignSources(MediaItem* item) {
  for (int t = 0, n = CountTakes(item); t < n; ++t) {
    const std::string fn = takeSourceFile(GetMediaItemTake(item, t));
    if (!fn.empty()) g_foreignSources.insert(fn);
  }
}

static void noteAllSourcesForeign() {
  for (int i = 0, n = CountMediaItems(nullptr); i < n; ++i)
    if (MediaItem* item = GetMediaItem(nullptr, i)) noteForeignSources(item);
}

// Byte for byte. Runs on a copy worker, never on the main thread.
static bool sameFileContent(const fs::path& a, const fs::path& b) {
  std::error_code ea, eb;
  const auto sa = fs::file_size(a, ea);
  const auto sb = fs::file_size(b, eb);
  if (ea || eb || sa != sb) return false;
  std::ifstream fa(a, std::ios::binary), fb(b, std::ios::binary);
  if (!fa || !fb) return false;
  std::vector<char> ba(1 << 20), bb(1 << 20);
  for (;;) {
    fa.read(ba.data(), (std::streamsize)ba.size());
    fb.read(bb.data(), (std::streamsize)bb.size());
    const auto na = fa.gcount(), nb = fb.gcount();
    if (na != nb || std::memcmp(ba.data(), bb.data(), (size_t)na) != 0) return false;
    if (na == 0 || !fa || !fb) return na == nb && fa.eof() == fb.eof();
  }
}

// Copy `srcPath` into `dirPath` (created if needed) on a worker thread. A file
// of that name already there is reused only when its content is the same (a
// previous run copied it); anything else gets the next free "name (2).ext".
static CopyResult copyIntoProject(const std::string& srcPath, const std::string& dirPath) {
  CopyResult r;
  r.src = srcPath;
  std::error_code ec;
  const fs::path source = fsPath(srcPath), dir = fsPath(dirPath);
  fs::create_directories(dir, ec);
  if (ec) {
    r.err = ec.message();
    return r;
  }
  const std::string stem = fsUtf8(source.stem()), ext = fsUtf8(source.extension());
  fs::path dest;
  for (int k = 1; k < 1000 && dest.empty(); ++k) {
    const fs::path cand =
        k == 1 ? dir / source.filename()
               : dir / fsPath(stem + " (" + std::to_string(k) + ")" + ext);
    const std::string key = fsUtf8(cand);
    {
      std::lock_guard<std::mutex> lk(g_copyMx);
      if (g_copyReserved.count(key)) continue;
      std::error_code xec;
      if (!fs::exists(cand, xec)) {
        g_copyReserved.insert(key);
        dest = cand;
        break;
      }
    }
    if (sameFileContent(source, cand)) {
      r.dest = key;
      r.ok = r.reused = true;
      return r;
    }
  }
  if (dest.empty()) {
    r.err = "no free file name";
    return r;
  }
  const fs::path tmp = dir / fsPath(".reamesh-copy-" + fsUtf8(dest.filename()));
  fs::copy_file(source, tmp, fs::copy_options::overwrite_existing, ec);
  if (!ec) fs::rename(tmp, dest, ec);
  if (ec) {
    r.err = ec.message();
    std::error_code rec;
    fs::remove(tmp, rec);
  } else {
    r.ok = true;
    r.dest = fsUtf8(dest);
  }
  std::lock_guard<std::mutex> lk(g_copyMx);
  g_copyReserved.erase(fsUtf8(dest));
  return r;
}

static void internalizeExternalMedia() {
  const fs::path projDir = projectDir();
  if (projDir.empty()) return;
  bool repointed = false;

  // Drain finished background copies first: repoint their takes so this very
  // capture picks the in-project path up as a normal local edit.
  std::vector<CopyResult> done;
  {
    std::lock_guard<std::mutex> lk(g_copyMx);
    done.swap(g_copyDone);
  }
  for (const CopyResult& r : done) {
    g_copyInFlight.erase(r.src);
    const std::string name = fsUtf8(fsPath(r.src).filename());
    if (!r.ok) {
      g_copyFailed.insert(r.src);  // don't retry (and re-log) every capture
      logEvent("media_copy_failed", {{"file", name}},
               "could not copy " + name + " into the project: " + r.err);
      continue;
    }
    repointed |= repointTakes(r.src, r.dest);
    if (!r.reused)
      logEvent("media_copied", {{"file", name}},
               "copied " + name + " into the project folder so peers get it");
  }

  // Scan for external sources and kick off copies for new ones. Track by
  // track: GetMediaItem(proj, i) walks the tracks from the start on every
  // call, which on a big project makes this loop quadratic. Sources already
  // known to sit inside the project folder are remembered (per folder), so
  // the per-item filesystem lookup runs once per file, not on every capture.
  static fs::path insideFor;
  static std::unordered_set<std::string> insideProject;
  if (insideFor != projDir) {
    insideFor = projDir;
    insideProject.clear();
  }
  g_itemsAwaitingCopy.clear();
  fs::path destDir;  // looked up once, and only when something needs copying
  std::vector<MediaItem*> allItems;
  allItems.reserve(static_cast<size_t>(CountMediaItems(nullptr)));
  for (int t = 0, nt = CountTracks(nullptr); t < nt; ++t) {
    MediaTrack* tr = GetTrack(nullptr, t);
    for (int j = 0, ni = CountTrackMediaItems(tr); j < ni; ++j)
      if (MediaItem* item = GetTrackMediaItem(tr, j)) allItems.push_back(item);
  }
  // Every take, and through section/reverse wrappers: a take that isn't the
  // active one is in the item's chunk all the same.
  for (MediaItem* item : allItems) {
    for (int k = 0, nk = CountTakes(item); k < nk; ++k) {
      const std::string fn = takeSourceFile(GetMediaItemTake(item, k));
      if (fn.empty()) continue;  // in-project MIDI etc.
      if (insideProject.count(fn)) continue;
      std::error_code ec;
      fs::path source = fsPath(fn);
      fs::path rel = fs::relative(source, projDir, ec);
      // A leading ".." component means the source lives outside the project
      // folder. Compare the first *component* rather than a string prefix:
      // path::native() is wide on Windows, and a directory literally named
      // "..something" must not read as "outside".
      const bool outside = !rel.empty() && *rel.begin() == fs::path("..");
      if (!ec && !rel.empty() && !outside) {  // already inside
        insideProject.insert(fn);
        continue;
      }
      if (g_copyFailed.count(fn)) continue;
      // Only what the local user brought in, and only a regular file (never a
      // device, pipe or folder REAPER happens to report as a source).
      if (g_foreignSources.count(fn)) continue;
      if (!g_copyInFlight.count(fn) && !fs::is_regular_file(fs::status(source, ec))) continue;
      if (g_copyInFlight.count(fn)) {
        g_itemsAwaitingCopy[itemGuid(item)] = fn;  // still copying: keep it off the wire
        continue;
      }

      if (destDir.empty()) destDir = mediaCopyDir(projDir);
      g_copyInFlight.insert(fn);
      g_itemsAwaitingCopy[itemGuid(item)] = fn;
      // Paths stay UTF-8: they are compared against REAPER's own take filenames
      // and reported back to the app. Only the fs calls get converted.
      std::thread([srcPath = fsUtf8(source), dirPath = fsUtf8(destDir)] {
        CopyResult r = copyIntoProject(srcPath, dirPath);
        std::lock_guard<std::mutex> lk(g_copyMx);
        g_copyDone.push_back(std::move(r));
      }).detach();
    }
  }

  if (repointed) UpdateArrange();
}

// Defined below, near the tint helpers (needs applyItem / lockedItemsByOthers).
static void revertLockedItemEdits(Snapshot& snap);
static void pinLivePreviews(Snapshot& snap);
static void liveArrived(const std::string& trackGuid, const json& fields);
static std::set<std::string> lockedItemsByOthers();
static void restoreItem(const std::string& guid, const ItemState& base);
// Defined below, after applyChangeset.
static void revertContested(Snapshot& snap);
static void revertWhileLoading(const json& changeset, const Snapshot& base);
static void writeBack(const json& changeset);
// Notes that are on an item stay with it through an edit (note_data.h).
static void stepTies();
static void absorbTies(const Written& written);
// Hosting takes over the open project's notes; returns its lasting id.
static std::string notesBeforeHosting();
static void notesProjectClosing();
static void notesPull();
static bool projectLoaded();

// ---------- undo and other people's edits ----------
//
// REAPER's undo puts a snapshot of the whole project back, and remote edits have
// no undo point of their own: undoing your last action also takes back what
// others changed since the one before it. So the last remote write to every field
// is remembered, and what an undo or redo took back of it is written again before
// the rest goes out as the user's own edit (see captureLocalChanges).
struct RemoteEdit {
  json before, value;       // the field around the remote write
  std::vector<size_t> own;  // hashes of the user's own values since
};
// "tracks/<guid>", "items/<guid>" or "project/project" -> field -> its last remote write.
static std::map<std::string, std::map<std::string, RemoteEdit>> g_remoteEdits;

// What others changed while the user was in the middle of a drag, a fader move or
// the like (see "a gesture and other people's edits"). Keyed like g_remoteEdits,
// plus "order/" for the order of the tracks.
struct Contested {
  std::set<std::string> fields;
  std::string by;       // who, as far as known
  int asks = 30;        // how often to look for that name again
  bool undone = false;  // the user's own change to it is gone
  bool told = false;
};
static std::map<std::string, Contested> g_contested;
static long g_contestedReverts = 0;  // how often the user was told

static bool g_undoPressed = false;  // Undo or Redo ran since the last capture
static bool g_captureAll = false;   // the next capture reads everything

// An entity of the baseline in changeset shape.
static json snapshotEntity(const std::string& section, const std::string& id) {
  if (section == "tracks") {
    auto t = g_snapshot.tracks.find(id);
    return t == g_snapshot.tracks.end() ? json{{"present", false}} : trackToJson(t->second);
  }
  if (section == "items") {
    auto i = g_snapshot.items.find(id);
    return i == g_snapshot.items.end()
               ? json{{"present", false}}
               : json{{"present", true}, {"track", i->second.track}, {"chunk", i->second.chunk}};
  }
  return projectToJson(g_snapshot.project);
}

static json snapshotOf(const Written& w) {
  json out = json::object();
  for (const std::string& guid : w.tracks) out["tracks/" + guid] = snapshotEntity("tracks", guid);
  for (const std::string& guid : w.items) out["items/" + guid] = snapshotEntity("items", guid);
  out["project/project"] = snapshotEntity("project", "project");
  return out;
}

static std::string roundedNumber(double d) {
  char buf[400];
  snprintf(buf, sizeof(buf), "%.9f", d);
  return buf;
}

// A value the way an undo gives it back: REAPER keeps its undo states as text and
// rounds the numbers in them.
static size_t valueHash(const json& v) {
  std::string text;
  if (v.is_number_float()) {
    text = roundedNumber(v.get<double>());
  } else if (!v.is_string()) {
    text = dumpJson(v);
  } else {
    std::string word;
    const auto flush = [&] {
      double d = 0;
      const bool fraction = word.find('.') != std::string::npos && parseFiniteDouble(word, d);
      text += fraction ? roundedNumber(d) : word;
      word.clear();
    };
    for (const char c : v.get_ref<const std::string&>()) {
      if (c != ' ' && c != '\t' && c != '\n') {
        word += c;
        continue;
      }
      flush();
      text += c;
    }
    flush();
  }
  return std::hash<std::string>{}(text);
}

// Compare the baseline around a remote write (`before`: snapshotOf from before it).
static void noteRemoteEdits(const json& before, const Written& w) {
  const json after = snapshotOf(w);
  for (const auto& [key, now] : after.items()) {
    const json& was = before.at(key);
    auto& edits = g_remoteEdits[key];
    if (!jsonBool(now, "present", true)) edits.clear();
    for (const auto& [field, value] : now.items()) {
      const auto b = was.find(field);
      if (b == was.end())
        edits[field] = {json(), value, {}};
      else if (*b != value)
        edits[field] = {*b, value, {}};
    }
    if (edits.empty()) g_remoteEdits.erase(key);
  }
}

static void noteOwnEdits(const std::string& changeset) {
  if (g_remoteEdits.empty()) return;
  const json cs = json::parse(changeset, nullptr, false);
  if (!cs.is_object()) return;
  for (const auto& [section, entities] : cs.items())
    for (const auto& [id, fields] : entities.items()) {
      const auto e = g_remoteEdits.find(section + "/" + id);
      if (e == g_remoteEdits.end()) continue;
      for (const auto& [field, value] : fields.items())
        if (auto f = e->second.find(field); f != e->second.end())
          f->second.own.push_back(valueHash(value));
    }
}

// How many lines only one of the two texts has.
static size_t lineDistance(const std::string& a, const std::string& b) {
  std::unordered_map<std::string, int> lines;
  for (const std::string& l : splitTokens(a, '\n')) ++lines[l];
  for (const std::string& l : splitTokens(b, '\n')) --lines[l];
  size_t n = 0;
  for (const auto& [line, count] : lines) n += (size_t)std::abs(count);
  return n;
}

// Whether an undo that left `undone` in a field went back past its last remote
// write. `current` is the field right before the undo. Plugin state can read back
// differently every time, so text holding some goes by what it is closest to.
static bool undidRemoteEdit(const RemoteEdit& e, const json& undone, const json& current) {
  if (undone == e.value ||
      std::find(e.own.begin(), e.own.end(), valueHash(undone)) != e.own.end())
    return false;
  const auto text = [](const json& v) { return v.is_string() ? v.get<std::string>() : ""; };
  const std::string now = text(undone), remote = text(e.value);
  if (collectPlugins(now).empty() && collectPlugins(remote).empty()) return true;
  return lineDistance(now, text(e.before)) <
         (std::min)(lineDistance(now, remote), lineDistance(now, text(current)));
}

// What an undo that made this difference to the baseline took back from others,
// as a changeset that restores it.
static json othersEditsUndoneBy(const json& cs) {
  json back = json::object();
  for (const auto& [section, entities] : cs.items())
    for (const auto& [id, fields] : entities.items()) {
      const auto e = g_remoteEdits.find(section + "/" + id);
      if (e == g_remoteEdits.end()) continue;
      const json current = snapshotEntity(section, id);
      const auto undone = [&](const std::string& field, const json& value) {
        const auto f = e->second.find(field);
        return f != e->second.end() &&
               undidRemoteEdit(f->second, value, current.value(field, json()));
      };
      json want = json::object();
      if (!jsonBool(fields, "present", true)) {
        if (!undone("present", false)) continue;  // the user's own, or already gone
        want = current;  // someone else added it: back as they left it
        for (const auto& [field, edit] : e->second) want[field] = edit.value;
      } else if (fields.contains("present") && undone("present", true)) {
        want["present"] = false;  // someone else removed it
      } else {
        for (const auto& [field, value] : fields.items())
          if (undone(field, value)) want[field] = e->second.at(field).value;
      }
      if (!want.empty()) back[section][id] = std::move(want);
    }
  return back;
}

// Progressive-join placeholders never enter the diff, in either direction: a
// standing placeholder is pinned to its baseline (no chunk/track delta, and no
// tombstone if the user deleted it locally), and one the baseline doesn't know
// is dropped from the snapshot (never proposed as a creation).
static void pinPlaceholderItems(Snapshot& snap) {
  for (const std::string& guid : g_placeholders) {
    auto base = g_snapshot.items.find(guid);
    if (base == g_snapshot.items.end()) {
      snap.items.erase(guid);
      continue;
    }
    snap.items[guid] = base->second;
  }
}

// Last local line of defence before a changeset leaves this REAPER: no item
// chunk may replace a file-backed source with an empty one (that is exactly
// what a leaked placeholder looks like, and no REAPER editing gesture produces
// it; counted per source, so one blanked take of several is caught too), and
// nothing about a standing placeholder is proposed at all. Judged
// against `base`, the pre-capture baseline. Returns the filtered changeset
// ("" when nothing is left). The Rust side repeats the check on both ends.
static std::string guardMediaBlanking(const std::string& changeset, const Snapshot& base) {
  json cs = json::parse(changeset, nullptr, false);
  if (!cs.is_object() || !cs.contains("items") || !cs["items"].is_object()) return changeset;
  json& items = cs["items"];
  bool blocked = false;
  for (auto it = items.begin(); it != items.end();) {
    const std::string& guid = it.key();
    json& fields = it.value();
    bool drop = g_placeholders.count(guid) > 0;
    if (!drop && fields.is_object() && fields.contains("chunk") && fields["chunk"].is_string()) {
      const std::string& chunk = fields["chunk"].get_ref<const std::string&>();
      auto b = base.items.find(guid);
      const int hadFiles = b != base.items.end() ? countFileSources(b->second.chunk) : 0;
      if (hadFiles > 0 && chunkHasEmptySource(chunk) && countFileSources(chunk) < hadFiles) {
        fields.erase("chunk");
        blocked = true;
        drop = fields.empty();
      }
    }
    if (drop) {
      blocked = true;
      it = items.erase(it);
    } else {
      ++it;
    }
  }
  if (!blocked) return changeset;
  activityEvent("placeholder_blocked", json::object(),
                "kept an item that is still waiting for its media out of the sync");
  if (items.empty()) cs.erase("items");
  return cs.empty() ? std::string() : dumpJson(cs);
}

// Opt-in diagnostic (launch REAPER with REAMESH_DEBUG_CAPTURE_TIMING=1): what
// captures cost, split into edit captures (incremental, the change counter
// moved), sweep steps and full captures, and how many tracks/items they
// serialized afresh versus reused from the baseline. Aggregated, printed to
// stderr at most once a second.
enum class CaptureKind { Edit = 0, Sweep, Full };
struct CaptureTimingWindow {
  std::chrono::steady_clock::time_point since{};
  int count[3] = {0, 0, 0};
  double totalMs[3] = {0, 0, 0}, maxMs[3] = {0, 0, 0};
  double printMs = 0;
  long read = 0, reused = 0;
};
static CaptureTimingWindow g_captureTiming;

static void noteCaptureTiming(CaptureKind kind, double ms, double printMs, long read,
                              long reused) {
  static const bool enabled = getenv("REAMESH_DEBUG_CAPTURE_TIMING") != nullptr;
  if (!enabled) return;
  CaptureTimingWindow& w = g_captureTiming;
  const auto now = std::chrono::steady_clock::now();
  if (w.count[0] + w.count[1] + w.count[2] == 0) w.since = now;
  const int k = static_cast<int>(kind);
  ++w.count[k];
  w.totalMs[k] += ms;
  w.maxMs[k] = (std::max)(w.maxMs[k], ms);
  if (kind == CaptureKind::Edit) w.printMs += printMs;
  w.read += read;
  w.reused += reused;
  if (now - w.since < std::chrono::seconds(1)) return;
  auto avg = [&](int i) { return w.count[i] ? w.totalMs[i] / w.count[i] : 0.0; };
  fprintf(stderr,
          "[reamesh] capture timing: edit %dx avg %.1f max %.1f ms (prints %.1f ms avg) | "
          "sweep %dx avg %.1f max %.1f ms | full %dx avg %.1f max %.1f ms | "
          "serialized %ld reused %ld\n",
          w.count[0], avg(0), w.maxMs[0], w.count[0] ? w.printMs / w.count[0] : 0.0, w.count[1],
          avg(1), w.maxMs[1], w.count[2], avg(2), w.maxMs[2], w.read, w.reused);
  w = CaptureTimingWindow{};
}

// Incremental-capture bookkeeping (see captureLocalChanges).
static unsigned g_sweepBucket = 0;  // the bucket the next incremental capture re-reads
// Buckets still to re-read since the last incremental edit capture; while
// any are owed, every timer tick may run a sweep step.
static unsigned g_sweepLeft = 0;
static std::string g_captureUndoDesc, g_captureRedoDesc;
static const void* g_captureProj = nullptr;
static std::string g_captureProjPath;
// EMA of what a full capture costs (g_captureCost tracks the fast path).
static std::chrono::milliseconds g_fullCaptureCost{0};

// True when an undo or redo ran since the last capture (judged by REAPER's
// undo/redo descriptions). Undo restores state in place, through paths no
// print sees (FX parameters, plugin state), so that capture reads everything.
static bool undoOrRedoRan() {
  const char* u = Undo_CanUndo2(nullptr);
  const char* r = Undo_CanRedo2(nullptr);
  const std::string undo = u ? u : "", redo = r ? r : "";
  const bool ran = r ? (redo != g_captureRedoDesc || undo != g_captureUndoDesc)
                     : !g_captureRedoDesc.empty();
  g_captureUndoDesc = undo;
  g_captureRedoDesc = redo;
  return ran;
}

// Opt-in diagnostic (REAMESH_DEBUG_CAPTURE_VERIFY=1, expensive): after every
// incremental edit capture take a full one too and name each reused track/item
// whose fresh chunk differs, i.e. a change the prints did not see this time
// (the sweep or the rescan picks it up later). Reports only, changes nothing.
static void verifyIncrementalCapture(const Snapshot& snap, const CaptureCounts& counts) {
  static const bool enabled = getenv("REAMESH_DEBUG_CAPTURE_VERIFY") != nullptr;
  if (!enabled) return;
  const Snapshot full = snapshotProject(/*withPrints=*/false);
  std::string missed;
  int n = 0;
  for (const std::string& guid : counts.reusedTracks) {
    auto a = snap.tracks.find(guid);
    auto f = full.tracks.find(guid);
    if (a == snap.tracks.end() || f == full.tracks.end()) continue;
    const TrackState &x = a->second, &y = f->second;
    std::string fields;
    if (x.fxchain != y.fxchain) fields += "fxchain,";
    if (x.recfx != y.recfx) fields += "recfx,";
    if (x.env != y.env) fields += "env,";
    if (x.recv != y.recv) fields += "recv,";
    if (x.group != y.group) fields += "group,";
    if (x.lock != y.lock) fields += "lock,";
    if (!fields.empty()) {
      ++n;
      missed += " tracks/" + guid.substr(0, 8) + "[" + fields + "]";
    }
  }
  for (const std::string& guid : counts.reusedItems) {
    auto a = snap.items.find(guid);
    auto f = full.items.find(guid);
    if (a == snap.items.end() || f == full.items.end()) continue;
    if (a->second.chunk != f->second.chunk) {
      ++n;
      missed += " items/" + guid.substr(0, 8);
    }
  }
  fprintf(stderr, "[reamesh] capture verify: %d reused object(s) stale%s\n", n, missed.c_str());
}

static bool contested(const char* section, const std::string& id) {
  return !g_contested.empty() && g_contested.count(std::string(section) + "/" + id) > 0;
}

// A sweep step (see captureLocalChanges): the change counter has not moved
// since the last capture, so all that is owed is the re-read of one bucket.
// A whole incremental snapshot would cost more in per-object bookkeeping than
// the bucket's reads, so only that bucket's known tracks and items are read,
// plus every item a lock or tint pins right now (revertLockedItemEdits must
// see all of those, or it would take a missing one for deleted), and they are
// diffed against their own baseline entries; the baseline is updated in
// place. A sweep step never adds or removes anything: a structural change
// without an undo point is the rescan's. Returns nullopt when the project is
// still loading and the step was reverted instead (nothing to push, baseline
// unchanged), like the capture's own loading path.
static std::optional<std::string> captureSweepStep(unsigned bucket, CaptureCounts& counts) {
  std::set<std::string> lockPinned = lockedItemsByOthers();
  for (const auto& [guid, tint] : g_itemTints) lockPinned.insert(guid);
  const std::vector<std::string>& mediaDirs = mediaPathDirs();
  bool unusedHint = false;
  Snapshot fresh;
  const int n = CountTracks(nullptr);
  for (int i = 0; i < n; ++i) {
    MediaTrack* tr = GetTrack(nullptr, i);
    const std::string guid = trackGuid(tr);
    if (sweepBucketOf(guid) == bucket && !contested("tracks", guid)) {
      auto b = g_snapshot.tracks.find(guid);
      if (b != g_snapshot.tracks.end() && b->second.index == i) {
        TrackState ts = trackScalars(tr, i);
        readTrackChunkFields(tr, ts);
        fresh.trackPrints[guid] = {tr, trackPrint(tr, unusedHint)};
        fresh.tracks[guid] = std::move(ts);
        ++counts.read;
      }
    }
    for (int j = 0, ni = CountTrackMediaItems(tr); j < ni; ++j) {
      MediaItem* item = GetTrackMediaItem(tr, j);
      if (!item) continue;
      const std::string ig = itemGuidCached(item);
      const bool pinned = lockPinned.count(ig) > 0;
      if (!pinned && (sweepBucketOf(ig) != bucket || g_placeholders.count(ig))) continue;
      const auto base = g_snapshot.items.find(ig);
      if (base == g_snapshot.items.end()) continue;  // not baselined: not a sweep's business
      if (contested("items", ig)) {  // the end of the gesture settles these
        if (pinned) fresh.items[ig] = base->second;  // it is there, not deleted
        continue;
      }
      fresh.items[ig] = readItem(item, guid, mediaDirs);
      fresh.itemPrints[ig] = {item, itemPrint(item, unusedHint)};
      ++counts.read;
    }
  }
  counts.reused = static_cast<long>(g_snapshot.tracks.size() + g_snapshot.items.size()) -
                  counts.read;

  // The same pinning as a capture (see captureLocalChanges).
  for (const auto& [guid, srcPath] : g_itemsAwaitingCopy) {
    auto it = fresh.items.find(guid);
    if (it != fresh.items.end()) it->second.chunk = g_snapshot.items.at(guid).chunk;
  }
  revertLockedItemEdits(fresh);
  pinLivePreviews(fresh);

  // Diff against exactly the same entries of the baseline: no creations, no
  // tombstones. (revertLockedItemEdits only ever adds baseline entries.)
  Snapshot base;
  for (const auto& [guid, ts] : fresh.tracks) base.tracks[guid] = g_snapshot.tracks.at(guid);
  for (auto it = fresh.items.begin(); it != fresh.items.end();) {
    auto b = g_snapshot.items.find(it->first);
    if (b == g_snapshot.items.end()) {
      it = fresh.items.erase(it);
      continue;
    }
    base.items[it->first] = b->second;
    ++it;
  }
  std::string changeset = diffSnapshots(base, fresh);
  if (!changeset.empty()) changeset = guardMediaBlanking(changeset, g_snapshot);
  if (!changeset.empty() && g_mode == Mode::ClientActive && g_mediaLoading) {
    json cs = json::parse(changeset, nullptr, false);
    if (cs.is_object()) revertWhileLoading(cs, g_snapshot);
    g_lastChangeCount = GetProjectStateChangeCount(nullptr);
    activityEvent("loading_readonly", json::object(),
                  "the project is still loading. Editing unlocks once everything is here");
    return std::nullopt;
  }

  for (auto& [guid, ts] : fresh.tracks) {
    g_snapshot.tracks[guid] = std::move(ts);
    if (const auto p = fresh.trackPrints.find(guid); p != fresh.trackPrints.end())
      g_snapshot.trackPrints[guid] = p->second;
    else
      g_snapshot.trackPrints.erase(guid);
  }
  for (auto& [guid, is] : fresh.items) {
    g_snapshot.items[guid] = std::move(is);
    auto p = fresh.itemPrints.find(guid);
    const bool trusted = p != fresh.itemPrints.end() && !lockPinned.count(guid) &&
                         !g_itemsAwaitingCopy.count(guid) && !g_placeholders.count(guid);
    if (trusted)
      g_snapshot.itemPrints[guid] = p->second;
    else
      g_snapshot.itemPrints.erase(guid);
  }
  return changeset;
}

static void captureLocalChanges(bool force) {
  // Client: stay silent until the owner's first authoritative state has landed
  // and re-baselined us (see g_bootstrapSynced). A short grace opens the gate
  // even if that state never arrives (the download already equalled the doc),
  // so a client is never muted forever.
  if (g_mode == Mode::ClientActive && !g_bootstrapSynced) {
    if (std::chrono::steady_clock::now() - g_clientActiveSince < std::chrono::seconds(3)) return;
    g_bootstrapSynced = true;
  }

  const int cc = GetProjectStateChangeCount(nullptr);
  const auto now = std::chrono::steady_clock::now();
  // Fast path: the project change counter moved (any undoable edit). Safety
  // net: some edits reach the chunks without promptly bumping the counter
  // (FX-parameter gestures get batched undo points, some toggles defer
  // theirs), so a full re-diff also runs unconditionally on a rescan cadence:
  // the gate is a latency optimization, never a correctness dependency.
  const bool counterMoved = cc != g_lastChangeCount;
  if (!counterMoved) g_undoPressed = false;  // there was nothing to undo
  // The rest of the bucket sweep an incremental edit capture started.
  const bool sweepOwed = g_sweepLeft > 0;
  // An edit is captured on the next timer tick. Only an expensive capture
  // (EMA of the measured edit-capture cost) brakes the rate, so a huge project
  // keeps capture a bounded share (~1/5th at most) of main-thread time
  // instead of making REAPER's UI choppy. The rescan cadence (2-10 s) adapts
  // to what a full capture costs. Latency degrades gracefully; correctness
  // never depends on either. ((std::min)) defeats SWELL's max/min macros.
  const auto minGap = (std::min)(g_captureCost * 4, std::chrono::milliseconds(500));
  const auto rescanGap = (std::clamp)(g_fullCaptureCost * 20, std::chrono::milliseconds(2000),
                                      std::chrono::milliseconds(10000));
  const bool rescanDue = now - g_lastFullScan >= rescanGap;
  if (!counterMoved && !sweepOwed && !rescanDue) return;
  // Mid-gesture (an item drag, a fader) REAPER may already have moved things
  // it only commits when the button is let go: a rescan (or a sweep step) now
  // would send a half-finished state. The release bumps the counter anyway.
  if (!counterMoved && cursor_overlay::mouseHeld()) return;
  if (!force && !rescanDue && now - g_lastCapture < minGap) return;
  // Sweep steps are paced: each one costs about 1/kSweepBuckets of a full
  // capture, and a lap of them per edit must stay well below what full
  // captures used to cost.
  if (!counterMoved && sweepOwed && !rescanDue && now - g_lastCapture < kSweepStepGap) return;
  g_lastCapture = now;
  g_lastFullScan = now;
  g_lastChangeCount = cc;
  // An edit capture, or a sweep step completing one: nothing is pinned to the
  // baseline (only the bare rescan pins, see below).
  const bool fastPath = counterMoved || sweepOwed;
  const auto captureStart = std::chrono::steady_clock::now();

  internalizeExternalMedia();

  // Full or incremental. A full capture serializes every track and item; on a
  // big project that is tens to hundreds of ms. The incremental one re-reads
  // only what its prints, the edit hints and this capture's sweep bucket
  // name, and reuses the baseline's chunk for the rest (see
  // snapshotProjectReusing). Safety net for what a print misses:
  //  - every incremental capture re-reads one of kSweepBuckets GUID buckets in
  //    full, and after an edit the bucket sweep keeps going on the following
  //    ticks (sweep steps, captureSweepStep) until every bucket was re-read
  //    since that edit, so an edit a print cannot see still goes out within
  //    one lap (kSweepBuckets steps, kSweepStepGap apart: ~2.5 s);
  //  - the periodic rescan, an undo/redo, a project switch and small projects
  //    read everything.
  // flushLocalEdits (force) captures incrementally too: it runs every tick
  // from the tint reconcile, and a full read there would undo the gain.
  char projPath[4096] = "";
  const void* proj = EnumProjects(-1, projPath, sizeof(projPath));
  const bool projectSwitched = proj != g_captureProj || g_captureProjPath != projPath;
  g_captureProj = proj;
  g_captureProjPath = projPath;
  if (projectSwitched) g_fullCaptureCost = {};
  const bool again = std::exchange(g_captureAll, false);
  const bool undoPressed = std::exchange(g_undoPressed, false);
  bool undoRan = undoOrRedoRan();
  // Whether that was an undo or redo for sure: a new edit after an undo changes the
  // descriptions too, but leaves nothing to redo.
  const bool wentBack = !again && (undoPressed || (undoRan && Undo_CanRedo2(nullptr)));
  undoRan = undoRan || undoPressed || again;
  const bool incremental = fastPath && !undoRan && !projectSwitched &&
                           !g_snapshot.tracks.empty() && projectWantsPrints();
  CaptureCounts counts;
  std::string changeset;
  if (incremental && !counterMoved) {
    std::optional<std::string> swept = captureSweepStep(g_sweepBucket, counts);
    if (!swept) return;  // still loading: reverted, baseline kept
    changeset = std::move(*swept);
  } else {
    Snapshot snap;
    if (incremental) {
      std::unordered_set<const void*> hints;
      collectEditHints(hints);
      ReuseRules rules;
      rules.bucket = g_sweepBucket;
      rules.hints = &hints;
      rules.printHints = true;
      snap = snapshotProjectReusing(g_snapshot, rules, counts);
    } else {
      snap = snapshotProject(/*withPrints=*/fastPath);
    }
    if (incremental) verifyIncrementalCapture(snap, counts);

    // Opaque chunk fields (FX chains, input FX, envelope blocks, receives) carry
    // plugin state that re-serializes differently on every read even when nobody
    // touched it: a meter or analyzer plugin bakes its live display buffer into
    // its state chunk. On the bare 2s rescan (the change counter did NOT move, so
    // REAPER itself considers nothing undoable to have happened) we therefore pin
    // those fields back to the baseline, so that churn never becomes a phantom
    // edit that the owner rejects ("change overridden") or admits (re-broadcast
    // noise). A real FX edit bumps the counter and rides the fast path below,
    // where the fresh value is kept. This is the core of the spurious-override
    // fix; only scalar/structural changes (which can defer their undo point) need
    // the rescan, and they are never pinned. A pinned value keeps the baseline's
    // print with it: the pair still describes the same read.
    if (!fastPath) {
      for (auto& [guid, ts] : snap.tracks) {
        auto b = g_snapshot.tracks.find(guid);
        if (b == g_snapshot.tracks.end()) continue;  // a brand-new track: keep it whole
        ts.fxchain = b->second.fxchain;
        ts.recfx = b->second.recfx;
        ts.env = b->second.env;
        ts.recv = b->second.recv;
        auto bp = g_snapshot.trackPrints.find(guid);
        if (bp != g_snapshot.trackPrints.end()) snap.trackPrints.insert(*bp);
      }
      for (auto& [guid, is] : snap.items) {
        auto b = g_snapshot.items.find(guid);
        if (b == g_snapshot.items.end()) continue;
        is.chunk = b->second.chunk;
        auto bp = g_snapshot.itemPrints.find(guid);
        if (bp != g_snapshot.itemPrints.end()) snap.itemPrints.insert(*bp);
      }
    }

    // Items whose media is still being copied into the project folder stay off
    // the wire: their chunk still references the external ABSOLUTE path, which
    // no peer could ever fetch. An already-known item keeps its baseline chunk
    // (no phantom edit), a brand-new one stays invisible until the copy lands
    // and its take is repointed: never a tombstone, since it was never synced.
    for (const auto& [guid, srcPath] : g_itemsAwaitingCopy) {
      auto it = snap.items.find(guid);
      if (it == snap.items.end()) continue;
      auto b = g_snapshot.items.find(guid);
      if (b != g_snapshot.items.end())
        it->second.chunk = b->second.chunk;
      else
        snap.items.erase(it);
    }

    pinLivePreviews(snap);
    // Then what others changed while the user was still dragging: theirs stays.
    revertContested(snap);
    // Items locked by another peer are read-only locally. Restore their synced
    // state without proposing the edit. Keeping the authoritative baseline
    // also prevents the local lock tint from entering the diff.
    revertLockedItemEdits(snap);
    pinPlaceholderItems(snap);
    // Whatever was just pinned to (or reverted to) the baseline no longer
    // matches the print taken from REAPER: drop those prints, so the next
    // capture re-reads these few items instead of trusting them.
    for (const auto& [guid, srcPath] : g_itemsAwaitingCopy) snap.itemPrints.erase(guid);
    for (const std::string& guid : g_placeholders) snap.itemPrints.erase(guid);
    for (const auto& [guid, tint] : g_itemTints) snap.itemPrints.erase(guid);
    for (const std::string& guid : lockedItemsByOthers()) snap.itemPrints.erase(guid);
    for (const auto& [key, c] : g_contested) {
      const std::string id = key.substr(key.find('/') + 1);
      snap.itemPrints.erase(id);
      snap.trackPrints.erase(id);
    }

    // Reused items are copies of g_snapshot's own entries; the pinning above
    // only ever sets an item back to its g_snapshot entry, so they still are.
    changeset = diffSnapshots(g_snapshot, snap, incremental ? &counts.reusedItems : nullptr);
    if (wentBack && !changeset.empty() && !g_mediaLoading && !g_remoteEdits.empty()) {
      const json cs = json::parse(changeset, nullptr, false);
      const json back = cs.is_object() ? othersEditsUndoneBy(cs) : json::object();
      if (!back.empty()) {
        writeBack(back);
        // What still differs from the baseline now is the user's own undo.
        g_captureAll = true;
        g_lastChangeCount = GetProjectStateChangeCount(nullptr) - 1;
        captureLocalChanges(/*force=*/true);
        return;
      }
    }
    if (!changeset.empty()) changeset = guardMediaBlanking(changeset, g_snapshot);
    // Progressive join, still loading: the project is view-only until every
    // media file is here. Snap the edit back to the baseline right away (the
    // same move a rejected lock makes) instead of proposing it, and keep the
    // baseline as it was: it IS the authoritative state.
    if (!changeset.empty() && g_mode == Mode::ClientActive && g_mediaLoading) {
      json cs = json::parse(changeset, nullptr, false);
      if (cs.is_object()) revertWhileLoading(cs, g_snapshot);
      g_lastChangeCount = GetProjectStateChangeCount(nullptr);
      activityEvent("loading_readonly", json::object(),
                    "the project is still loading. Editing unlocks once everything is here");
      return;
    }
    g_snapshot = std::move(snap);
  }

  // Sweep bookkeeping: an edit captured incrementally owes a re-read of every
  // bucket from here on; each incremental capture pays one off.
  if (incremental) {
    g_sweepBucket = (g_sweepBucket + 1) % kSweepBuckets;
    if (counterMoved)
      g_sweepLeft = kSweepBuckets - 1;
    else if (g_sweepLeft > 0)
      --g_sweepLeft;
  } else if (fastPath) {
    g_sweepLeft = 0;  // a full read owes nothing
  }

  // Feed the adaptive throttles (EMA, 30% weight on the fresh sample) with
  // what this capture actually cost: an edit capture's for the capture rate,
  // a full capture's for the rescan cadence.
  const auto spentExact = std::chrono::steady_clock::now() - captureStart;
  const auto spent = std::chrono::duration_cast<std::chrono::milliseconds>(spentExact);
  auto ema = [&](std::chrono::milliseconds& v) {
    v = (v.count() == 0) ? spent : (v * 7 + spent * 3) / 10;
  };
  if (counterMoved) ema(g_captureCost);
  if (!incremental) ema(g_fullCaptureCost);
  noteCaptureTiming(!incremental ? CaptureKind::Full
                                 : (counterMoved ? CaptureKind::Edit : CaptureKind::Sweep),
                    std::chrono::duration<double, std::milli>(spentExact).count(), counts.printMs,
                    incremental ? counts.read
                                : (long)(g_snapshot.tracks.size() + g_snapshot.items.size()),
                    counts.reused);
  if (changeset.empty()) {  // change count moved for something we don't sync
    if (counterMoved) stepTies();
    return;
  }

  // Opt-in diagnostic (launch REAPER with REAMESH_DEBUG_CAPTURE=1): name every
  // (section / id / field) a capture is about to propose and whether the change
  // counter moved. A field that streams here forever on RESCAN with no user
  // action is a frame-instability leak to strip.
  if (getenv("REAMESH_DEBUG_CAPTURE")) {
    json cs = json::parse(changeset, nullptr, false);
    std::string summary;
    if (cs.is_object())
      for (auto& sec : cs.items())
        if (sec.value().is_object())
          for (auto& ent : sec.value().items()) {
            summary += sec.key() + "/" + ent.key().substr(0, 8) + "[";
            if (ent.value().is_object())
              for (auto& f : ent.value().items()) summary += f.key() + ",";
            summary += "] ";
          }
    fprintf(stderr, "[reamesh] capture %s -> %s\n",
            counterMoved ? "COUNTER" : (sweepOwed ? "SWEEP" : "RESCAN"), summary.c_str());
  }

  noteOwnEdits(changeset);
  reamesh_push_local(g_handle, changeset.c_str());
  // Everything that isn't the user's own edit has been put back, and the edit is on
  // its way before the notes that move with it.
  if (counterMoved) stepTies();
}

// ---------- apply (remote side) ----------

static void applyTrackFields(MediaTrack* tr, const json& fields) {
  liveArrived(trackGuid(tr), fields);
  if (fields.contains("name") && fields["name"].is_string()) {
    const std::string name = cleanLine(fields["name"].get<std::string>(), kMaxNameBytes);
    std::vector<char> buf(name.begin(), name.end());
    buf.push_back('\0');
    GetSetMediaTrackInfo_String(tr, "P_NAME", buf.data(), true);
  }
  // Every number from the wire is finite and inside the attribute's range
  // before REAPER sees it (it casts to int/char internally): a value capture
  // can produce passes unchanged, anything else is clamped or skipped.
  auto setNum = [&](const char* key, const char* parm, double lo, double hi) {
    auto it = fields.find(key);
    if (it == fields.end() || !it->is_number()) return;
    const double v = it->get<double>();
    if (std::isfinite(v)) SetMediaTrackInfo_Value(tr, parm, std::clamp(v, lo, hi));
  };
  auto setInt = [&](const char* key, const char* parm, int lo, int hi) {
    auto it = fields.find(key);
    if (it == fields.end() || !it->is_number()) return;
    const double v = it->get<double>();
    if (std::isfinite(v)) SetMediaTrackInfo_Value(tr, parm, clampToInt(std::round(v), lo, hi, 0));
  };
  auto setBool = [&](const char* key, const char* parm) {
    auto it = fields.find(key);
    if (it != fields.end() && it->is_boolean())
      SetMediaTrackInfo_Value(tr, parm, it->get<bool>() ? 1.0 : 0.0);
  };
  setNum("vol", "D_VOL", 0.0, 1e6);
  setNum("pan", "D_PAN", -1.0, 1.0);
  // "mute" is intentionally not applied (nor captured): per-user monitoring,
  // like solo. An older peer may still send it; ignoring it here keeps the
  // local mix the user's own.
  setBool("fxen", "I_FXEN");
  setNum("width", "D_WIDTH", -1.0, 1.0);
  setInt("panmode", "I_PANMODE", -1, 16);
  setNum("dualpanl", "D_DUALPANL", -1.0, 1.0);
  setNum("dualpanr", "D_DUALPANR", -1.0, 1.0);
  setNum("panlaw", "D_PANLAW", -1.0, 1e3);
  setInt("panlawflags", "I_PANLAW_FLAGS", -1, 255);
  setBool("phase", "B_PHASE");
  setBool("solodefeat", "B_SOLO_DEFEAT");
  if (auto it = fields.find("nchan"); it != fields.end() && it->is_number()) {
    int n = clampToInt(it->get<double>(), 2, kMaxTrackChannels, 2);
    n += n & 1;  // track channel counts are even
    SetMediaTrackInfo_Value(tr, "I_NCHAN", (std::min)(n, kMaxTrackChannels));
  }
  if (auto it = fields.find("color"); it != fields.end() && it->is_number())
    SetMediaTrackInfo_Value(tr, "I_CUSTOMCOLOR",
                            colorFromWire(clampToInt(it->get<double>(), 0, 0x1FFFFFF, 0)));
  setInt("folderdepth", "I_FOLDERDEPTH", -128, 1);
  setBool("mainsend", "B_MAINSEND");
  setInt("mainsendoffs", "C_MAINSEND_OFFS", 0, 127);
  setInt("mainsendnch", "C_MAINSEND_NCH", 0, 127);
  setInt("timebase", "C_BEATATTACHMODE", -128, 127);
  // Flag before value: it decides whether the offset is seconds or samples.
  setInt("playoffsflag", "I_PLAY_OFFSET_FLAG", 0, 255);
  setNum("playoffs", "D_PLAY_OFFSET", -1e9, 1e9);
  // Lane layout before the per-lane fields below, so the lanes exist.
  setInt("freemode", "I_FREEMODE", 0, 2);
  setInt("numlanes", "I_NUMFIXEDLANES", 0, kMaxLanes);
  setInt("lanesettings", "C_LANESETTINGS", 0, 255);
  if (fields.contains("lanenames") && fields["lanenames"].is_string()) {
    // Mirror capture exactly: it fills this only on a fixed-lane track, one
    // entry per lane, so a lone lane whose name was just cleared legitimately
    // arrives as "" and must still be applied. Gate on the same condition
    // (freemode/lane count as just applied above) rather than on the string
    // being non-empty, and clamp to the lane count: unclamped, an ordinary
    // track's empty field wiped the receiving user's P_LANENAME:0, and a shrunk
    // lane set left the dropped lanes' names standing.
    const int freemode = (int)GetMediaTrackInfo_Value(tr, "I_FREEMODE");
    const int lanes = (int)GetMediaTrackInfo_Value(tr, "I_NUMFIXEDLANES");
    if (freemode == 2 && lanes > 0) {
      const std::string names = fields["lanenames"].get<std::string>();
      size_t pos = 0;
      for (int lane = 0; lane < (std::min)(lanes, kMaxLanes) && pos <= names.size(); ++lane) {
        size_t eol = names.find('\n', pos);
        if (eol == std::string::npos) eol = names.size();
        const std::string n = cleanLine(std::string_view(names).substr(pos, eol - pos), kMaxNameBytes);
        char key[32];
        snprintf(key, sizeof(key), "P_LANENAME:%d", lane);
        std::vector<char> buf(n.begin(), n.end());
        buf.push_back('\0');
        GetSetMediaTrackInfo_String(tr, key, buf.data(), true);
        pos = eol + 1;
      }
    }
  }
  if (fields.contains("laneplays") && fields["laneplays"].is_string()) {
    const std::string plays = fields["laneplays"].get<std::string>();
    const int lanes = (std::min)((int)GetMediaTrackInfo_Value(tr, "I_NUMFIXEDLANES"), kMaxLanes);
    int lane = 0;
    for (const std::string& tok : splitTokens(plays, ' ')) {
      if (lane >= lanes) break;
      int v = 0;
      char key[32];
      snprintf(key, sizeof(key), "C_LANEPLAYS:%d", lane++);
      if (parseClampedInt(tok, 0, 127, v)) SetMediaTrackInfo_Value(tr, key, v);
    }
  }

  // Chunk-level parts arrive as normalized blocks/lines; splice them into the
  // track's current chunk (after the scalar setters above, so their values
  // survive the chunk round-trip). Receives ("recv") are deliberately NOT
  // handled here: applyChangeset splices them in a second pass once every
  // track in the changeset exists, because their wire form references source
  // tracks by GUID.
  TrackBlocksPatch patch;
  std::string fx, recfx, env, group, lock;
  // Only a part in exactly the shape capture produces is spliced (see
  // validTrackPart); sanitizeIncoming already dropped and counted the rest,
  // this keeps every other apply path to the same rule.
  auto strField = [&](const char* key, int kind, std::string& store, const std::string*& slot) {
    auto it = fields.find(key);
    if (it != fields.end() && it->is_string() &&
        validTrackPart(kind, it->get_ref<const std::string&>())) {
      store = it->get<std::string>();
      slot = &store;
    }
  };
  strField("fxchain", kFxChain, fx, patch.fxchain);
  strField("recfx", kRecFx, recfx, patch.recfx);
  strField("env", kEnv, env, patch.env);
  strField("group", kGroup, group, patch.group);
  strField("lock", kLock, lock, patch.lock);
  if (patch.fxchain || patch.recfx || patch.env || patch.group || patch.lock) {
    std::string cur = objectStateChunk(tr);
    if (!cur.empty()) {
      std::string next = replaceTrackBlocks(cur, patch);
      if (next != cur) setObjectStateChunk(tr, next);
    }
  }
}

// Reorder current tracks toward the index hints in the changeset: current
// order, overridden by the hinted indices, stable-sorted. O(n^2) track moves
// in the worst case, fine at project scale.
static void applyReorder(const std::map<std::string, double>& desiredIndex) {
  struct Entry {
    std::string guid;
    double index;
  };
  std::vector<Entry> order;
  const int n = CountTracks(nullptr);
  for (int i = 0; i < n; ++i) {
    std::string guid = trackGuid(GetTrack(nullptr, i));
    auto it = desiredIndex.find(guid);
    order.push_back({guid, it != desiredIndex.end() ? it->second : (double)i});
  }
  std::stable_sort(order.begin(), order.end(), [](const Entry& a, const Entry& b) {
    if (a.index != b.index) return a.index < b.index;
    return a.guid < b.guid;  // deterministic tie-break on all peers
  });
  // ReorderSelectedTracks works on the selection, which is per-user state
  // (and what the presence beacon reports as this user's focus): remember it
  // and put it back once the tracks are in place.
  std::vector<std::string> selected;
  for (int i = 0, n = CountSelectedTracks(nullptr); i < n; ++i)
    selected.push_back(trackGuid(GetSelectedTrack(nullptr, i)));
  bool moved = false;
  for (int i = 0; i < (int)order.size(); ++i) {
    if (trackGuid(GetTrack(nullptr, i)) == order[i].guid) continue;
    MediaTrack* want = findTrackByGuid(order[i].guid);
    if (!want) continue;
    SetOnlyTrackSelected(want);
    ReorderSelectedTracks(i, 0);
    moved = true;
  }
  if (!moved) return;
  for (int i = 0, n = CountTracks(nullptr); i < n; ++i) SetTrackSelected(GetTrack(nullptr, i), false);
  for (const std::string& guid : selected)
    if (MediaTrack* tr = findTrackByGuid(guid)) SetTrackSelected(tr, true);
}

// ---- peak building for media that arrived mid-session ----
//
// REAPER doesn't reliably redraw an item whose source file appeared after the
// item was drawn: the background peak build ("build missing peaks") finished,
// but the waveform only showed up once the item was clicked. So peaks for
// freshly fetched media are built here through PCM_Source_BuildPeaks, in small
// time slices on the main thread, and the arrange redraws when each finishes.
// Jobs are keyed by item GUID and re-resolve their sources every tick (a track
// chunk set rebuilds the items and their sources); a source is only ever
// advanced right after being resolved from the live item.
struct PeakJob {
  std::set<PCM_source*> begun;  // sources whose build we started
  std::set<PCM_source*> done;   // sources with finished (or already valid) peaks
  std::chrono::steady_clock::time_point since;
};
static std::map<std::string, PeakJob> g_peakJobs;
static constexpr std::chrono::seconds PEAK_JOB_MAX_AGE{180};
static constexpr std::chrono::milliseconds PEAK_TICK_BUDGET{8};

static void queuePeakBuild(const std::string& guid) {
  // A new chunk may have brought new sources: (re)start the job.
  g_peakJobs[guid] = PeakJob{{}, {}, std::chrono::steady_clock::now()};
}

static void processPeakJobs() {
  if (g_peakJobs.empty()) return;
  const auto now = std::chrono::steady_clock::now();
  const auto deadline = now + PEAK_TICK_BUDGET;
  bool redraw = false;
  for (auto job = g_peakJobs.begin(); job != g_peakJobs.end();) {
    MediaItem* item = findItemByGuid(job->first);
    if (!item || now - job->second.since > PEAK_JOB_MAX_AGE) {
      job = g_peakJobs.erase(job);
      continue;
    }
    bool pending = false;
    for (int t = 0, n = CountTakes(item); t < n; ++t) {
      MediaItem_Take* take = GetMediaItemTake(item, t);
      PCM_source* src = take ? rootSource(GetMediaItemTake_Source(take)) : nullptr;
      if (!src || job->second.done.count(src)) continue;
      if (!job->second.begun.count(src)) {
        if (PCM_Source_BuildPeaks(src, 0) == 0) {  // peaks already valid
          job->second.done.insert(src);
          redraw = true;
          continue;
        }
        job->second.begun.insert(src);
      }
      bool finished = false;
      while (std::chrono::steady_clock::now() < deadline) {
        if (PCM_Source_BuildPeaks(src, 1) == 0) {
          PCM_Source_BuildPeaks(src, 2);
          finished = true;
          break;
        }
      }
      if (finished) {
        job->second.done.insert(src);
        redraw = true;
      } else {
        pending = true;
      }
    }
    if (!pending) {
      UpdateItemInProject(item);
      job = g_peakJobs.erase(job);
    } else {
      ++job;
    }
    if (std::chrono::steady_clock::now() >= deadline) break;
  }
  if (redraw) UpdateArrange();
}

// Media files this item needs that are missing from the project folder.
static std::vector<std::string> missingMediaIn(const json& fields) {
  std::vector<std::string> missing;
  if (!fields.contains("chunk") || !fields["chunk"].is_string()) return missing;
  const fs::path projDir = projectDir();
  for (std::string p : chunkFilePaths(fields["chunk"].get<std::string>())) {
    if (!isRelativePath(p)) continue;  // absolute: nothing we can fetch
    std::replace(p.begin(), p.end(), '\\', '/');
    if (pathOnDisk(projDir, p).empty()) missing.push_back(p);
  }
  return missing;
}

// Apply one item's fields (creation, move across tracks, content update,
// deletion). Caller has verified the referenced media exists.
static std::set<std::string> lockedItemsByOthers();

// Hand a synced item chunk to REAPER: media paths as this disk spells them and
// absolute, and the default colour set by hand, since applying a chunk without
// a COLOR line leaves whatever colour the item has.
static void writeItemChunk(MediaItem* item, const std::string& guid, const std::string& chunk) {
  const std::vector<std::string>& dirs = mediaPathDirs();
  g_caseAlias.erase(guid);
  const std::string local = dirs.empty() ? chunk : spellPathsForDisk(chunk, fsPath(dirs.front()));
  setObjectStateChunk(item, absolutizeChunkFiles(local, dirs.empty() ? "" : dirs.front()));
  if (!itemChunkHasColor(chunk)) SetMediaItemInfo_Value(item, "I_CUSTOMCOLOR", 0.0);
  ItemRun::wrote(guid, item);
}

static void applyItem(const std::string& guid, const json& fields, bool freshMedia = false) {
  // Any remote change to this item restores its real (synced) color, so drop a
  // tint record we hold for it: reconcileItemTints will re-stash the FRESH real
  // color and re-tint if the item is still locked. This is what keeps a tinted
  // item's restore color current when its real color changes mid-lock. The
  // grey has to actually leave the item here, though: a change without a
  // chunk (a move to another track) or a chunk without a COLOR line (an item in
  // the default colour) would otherwise keep it, the next reconcile would stash
  // that grey as the "real" colour, and the item would stay grey for good.
  int tintedReal = -1;
  if (auto rec = g_itemTints.find(guid); rec != g_itemTints.end()) {
    if (!rec->second.expired) tintedReal = rec->second.real;
    g_itemTints.erase(rec);
  }
  MediaItem* item = findItemByGuid(guid);
  if (!jsonBool(fields, "present", true)) {
    if (item) DeleteTrackMediaItem(GetMediaItem_Track(item), item);
    ItemRun::deleted(guid);
    g_placeholders.erase(guid);  // the owner removed it: nothing left to stand in for
    g_peakJobs.erase(guid);
    return;
  }
  MediaTrack* tr = nullptr;
  if (fields.contains("track") && fields["track"].is_string())
    tr = findTrackByGuid(fields["track"].get<std::string>());
  bool created = false;
  if (!item) {
    if (!tr) return;  // no destination track (yet); the full-sync will retry
    // Without its chunk it would come up empty, under a GUID of its own.
    if (!fields.contains("chunk") || !fields["chunk"].is_string()) return;
    item = AddMediaItemToTrack(tr);
    if (!item) return;
    created = true;
  } else if (tr && GetMediaItem_Track(item) != tr) {
    MoveMediaItemToTrack(item, tr);
  }
  bool resolvedPlaceholder = false;
  bool fileBacked = false;
  if (fields.contains("chunk") && fields["chunk"].is_string()) {
    // The chunk carries the originator's item GUID, so identity is stamped
    // onto newly created items as a side effect.
    const std::string& chunk = fields["chunk"].get_ref<const std::string&>();
    writeItemChunk(item, guid, chunk);
    fileBacked = chunkHasFileSource(chunk);
    // A file-backed chunk landing on a progressive-join placeholder is its
    // media arriving: the stand-in is resolved. (A chunk without a FILE line
    // may be the placeholder itself being re-applied by a local snap-back.)
    if (fileBacked && g_placeholders.erase(guid)) resolvedPlaceholder = true;
  } else if (tintedReal >= 0) {
    SetMediaItemInfo_Value(item, "I_CUSTOMCOLOR", static_cast<double>(tintedReal));
  }
  UpdateItemInProject(item);
  noteForeignSources(item);  // never internalized and re-served by us
  // Media that only just reached this machine has no peaks yet: build them
  // and redraw once done, or the waveform only appears after a click.
  if (fileBacked && (freshMedia || created || resolvedPlaceholder)) queuePeakBuild(guid);
}

// Names the peer currently holding the editing lock on `(section, id)`: the
// best available answer to "who made this change" (authoritative updates carry
// no author; the active editor holds the lock while their edit lands).
//
// The lock table and the roster are the same for every entity in a changeset,
// and each is an FFI call plus a full JSON parse, so one instance of this is
// kept per applyChangeset and loaded lazily: a bootstrap apply touches
// hundreds of entities but almost never needs a holder name for any of them.
struct LockHolders {
  std::unordered_map<std::string, std::string> holders;  // "section/id" -> peer id
  json peers;
  bool loaded = false;

  std::string name(const char* section, const std::string& id) {
    if (!g_handle) return "";
    if (!loaded) {
      loaded = true;
      const json locks = handleJson(reamesh_locked_entities, json::array());
      if (locks.is_array())
        for (const auto& e : locks)
          if (e.is_object())
            holders.emplace(jsonStr(e, "section") + "/" + jsonStr(e, "id"), jsonStr(e, "holder"));
      peers = handleJson(reamesh_peers, json::array());
    }
    const auto holder = holders.find(std::string(section) + "/" + id);
    return holder == holders.end() ? "" : peerNameById(peers, holder->second);
  }
};

// Report plugins introduced by remote changes, for example "Dan added Pro-Q 3
// to Drums". This keeps later plugin loads as visible as the initial join. One
// event per plugin, collapsed to a single summary when a whole chain lands at
// once (pasting a track with 15 plugins is one notice, not fifteen).
//
// `byFn` resolves the lock holder's name and is only called once there is
// something to narrate: it is by far the most expensive thing here, and the
// common case (a changeset that adds no plugins) must not pay for it.
static void notePluginAdds(const std::string& trackName,
                           const std::function<std::string()>& byFn,
                           const std::vector<std::string>& oldPlugs,
                           const std::vector<std::string>& newPlugs) {
  std::set<std::string> oldSet(oldPlugs.begin(), oldPlugs.end());
  std::vector<std::string> added;
  for (const std::string& p : newPlugs)
    if (!oldSet.count(p)) added.push_back(p);
  if (added.empty()) return;
  const std::string by = byFn();
  if (added.size() > 5) {
    json params = {{"count", added.size()}};
    if (!trackName.empty()) params["track"] = trackName;
    if (!by.empty()) params["by"] = by;
    activityEvent("plugins_added", params,
                  std::to_string(added.size()) + " plugins were added" +
                      (trackName.empty() ? "" : " to " + trackName));
    return;
  }
  for (const std::string& p : added) {
    json params = {{"plugin", p}};
    if (!trackName.empty()) params["track"] = trackName;
    if (!by.empty()) params["by"] = by;
    std::string text = by.empty() ? p + " was added" : by + " added " + p;
    if (!trackName.empty()) text += " to " + trackName;
    activityEvent("plugin_added", params, text);
  }
}

// Splice a track's receives into its live chunk. The wire form carries the
// source track as a GUID (indices are per-peer and move on every reorder), so
// each unit is resolved to a local track index here; a unit whose source track
// doesn't exist locally is dropped from the splice, and `false` comes back so
// the caller can park the field for a retry. Dropping it outright would lose
// the routing for good: the owner's doc still holds the identical `recv`
// string, so no later diff would ever re-send it.
// `wrote` (optional) reports whether the track's chunk actually changed, so a
// retry that resolved nothing new costs no re-baseline.
static bool applyRecvField(const std::string& guid, const std::string& wire,
                           bool* wrote = nullptr) {
  // A malformed value is never spliced, and nothing would ever make it
  // well-formed: report it as done so it isn't parked for retries either.
  if (!validTrackPart(kRecv, wire)) return true;
  MediaTrack* tr = findTrackByGuid(guid);
  if (!tr) return false;
  bool complete = true;
  std::string local = transformRecvUnits(wire, [&complete](const std::string& tok) -> std::string {
    MediaTrack* src = findTrackByGuid(tok);
    if (!src) {
      complete = false;
      return "";
    }
    const int n = (int)GetMediaTrackInfo_Value(src, "IP_TRACKNUMBER");
    if (n <= 0) {
      complete = false;
      return "";
    }
    return std::to_string(n - 1);
  });
  std::string cur = objectStateChunk(tr);
  if (cur.empty()) return false;
  // Already spliced (a processDeferredRecv retry, or the same value sent again)?
  // Decide in NORMALIZED form: `local` came off the wire LF-only with the send
  // envelopes' ARM/VIS lines stripped, while REAPER re-serializes the track with
  // the platform's line ending and puts those lines back. A raw byte compare of
  // the re-spliced chunk against the live one therefore never matches (always
  // on Windows, and on every platform once a receive carries a send envelope),
  // and each retry would rebuild the whole track: every tick, for up to 90s.
  if (extractTrackBlocks(normalizeChunk(cur)).recv == local) return complete;
  TrackBlocksPatch patch;
  patch.recv = &local;
  std::string next = replaceTrackBlocks(cur, patch);
  if (next != cur) {
    setObjectStateChunk(tr, next);
    if (wrote) *wrote = true;
  }
  return complete;
}

// What sanitizeIncoming dropped from the changesets of one apply (for the log).
struct SanitizeReport {
  int invalid = 0;  // fields/items not in the shape capture produces
  int noFx = 0;     // no-FX join: fields/items that would load code anyway
};

// Bring a peer-authored changeset into the shape capture produces before any
// of it reaches REAPER (see the incoming-field validation notes): chunk parts
// and item chunks that aren't well-formed are dropped (a bad item chunk drops
// the whole item: applied without its chunk it would turn up as an empty item
// under a fresh GUID), single-line strings are cleaned and clamped. Numbers
// are clamped where they are applied, tempo/marker lists where they are
// parsed.
//
// No-FX mode (a view-only client never instantiates third-party code): FX
// chain fields go, take-FX blocks are stripped from item chunks, and any other
// track part or item that would still load a plugin, a video processor or a
// subproject is dropped.
static json sanitizeIncoming(json cs, bool noFx, SanitizeReport& rep) {
  if (!cs.is_object()) {
    ++rep.invalid;
    return json::object();
  }
  static const std::pair<const char*, int> kParts[] = {
      {"fxchain", kFxChain}, {"recfx", kRecFx}, {"env", kEnv},
      {"recv", kRecv},       {"group", kGroup}, {"lock", kLock}};
  if (auto t = cs.find("tracks"); t != cs.end() && t->is_object()) {
    for (auto& [guid, fields] : t->items()) {
      (void)guid;
      if (!fields.is_object()) continue;  // applyChangeset skips those
      for (const auto& [key, kind] : kParts) {
        auto f = fields.find(key);
        if (f == fields.end()) continue;
        if (!f->is_string() || !validTrackPart(kind, f->get_ref<const std::string&>())) {
          fields.erase(f);
          ++rep.invalid;
        }
      }
      if (noFx) {
        fields.erase("fxchain");  // routine in this mode: not counted
        fields.erase("recfx");
        for (const char* key : {"env", "recv", "group", "lock"}) {
          auto f = fields.find(key);
          if (f != fields.end() && !collectPlugins(f->get_ref<const std::string&>()).empty()) {
            fields.erase(f);
            ++rep.noFx;
          }
        }
      }
      if (auto f = fields.find("name"); f != fields.end() && f->is_string())
        *f = cleanLine(f->get_ref<const std::string&>(), kMaxNameBytes);
      if (auto f = fields.find("lanenames"); f != fields.end() && f->is_string()) {
        const std::vector<std::string> names = splitTokens(f->get_ref<const std::string&>(), '\n');
        std::string out;
        for (size_t i = 0; i < names.size() && i < (size_t)kMaxLanes; ++i) {
          if (i) out += '\n';
          out += cleanLine(names[i], kMaxNameBytes);
        }
        *f = out;
      }
      if (auto f = fields.find("laneplays"); f != fields.end() && f->is_string())
        *f = clampUtf8(f->get<std::string>(), (size_t)kMaxLanes * 4);
    }
  }
  if (auto it = cs.find("items"); it != cs.end() && it->is_object()) {
    std::vector<std::string> doomed;
    for (auto& [guid, fields] : it->items()) {
      if (!fields.is_object()) continue;
      auto f = fields.find("chunk");
      if (f == fields.end()) continue;
      if (!f->is_string() || !validItemChunk(f->get_ref<const std::string&>())) {
        doomed.push_back(guid);
        ++rep.invalid;
        continue;
      }
      if (noFx) {
        *f = stripFxBlocks(f->get_ref<const std::string&>(), /*takeFxOnly=*/true);
        const std::string& chunk = f->get_ref<const std::string&>();
        if (!collectPlugins(chunk).empty() || hasCodeSource(chunk)) {
          doomed.push_back(guid);
          ++rep.noFx;
        }
      }
    }
    for (const std::string& guid : doomed) it->erase(guid);
  }
  if (auto p = cs.find("project"); p != cs.end() && p->is_object()) {
    if (auto f = p->find("project"); f != p->end() && f->is_object()) {
      json& pf = *f;
      for (const char* key : {"title", "author"})
        if (auto s = pf.find(key); s != pf.end() && s->is_string())
          *s = cleanLine(s->get_ref<const std::string&>(), kMaxProjectInfoBytes);
      if (auto s = pf.find("notes"); s != pf.end() && s->is_string())
        *s = clampUtf8(s->get<std::string>(), kMaxNotesBytes);
      if (auto s = pf.find("groupnames"); s != pf.end() && s->is_string()) {
        const std::vector<std::string> names = splitTokens(s->get_ref<const std::string&>(), '\n');
        std::string out;
        for (size_t i = 0; i < names.size() && i < 64; ++i) {
          if (i) out += '\n';
          out += cleanLine(names[i], kMaxProjectInfoBytes);
        }
        *s = out;
      }
    }
  }
  return cs;
}

// An incoming changeset must never point REAPER at a file outside this
// project: drop every item whose chunk names one (an item without its chunk
// would still be created, empty) and every track chunk field that does
// (chunkHasUnsafeFilePath). The owner refuses such proposals already; this
// covers whatever the owner itself sends. Logged once per changeset.
static void dropUnsafeMediaPaths(json& cs) {
  if (!cs.is_object()) return;
  size_t dropped = 0;
  if (cs.contains("items") && cs["items"].is_object()) {
    json& items = cs["items"];
    for (auto it = items.begin(); it != items.end();) {
      const json& f = it.value();
      if (f.is_object() && f.contains("chunk") && f["chunk"].is_string() &&
          chunkHasUnsafeFilePath(f["chunk"].get_ref<const std::string&>())) {
        it = items.erase(it);
        ++dropped;
      } else {
        ++it;
      }
    }
  }
  if (cs.contains("tracks") && cs["tracks"].is_object()) {
    for (auto& [guid, fields] : cs["tracks"].items()) {
      (void)guid;
      if (!fields.is_object()) continue;
      for (const char* key : {"fxchain", "recfx", "env", "recv", "group", "lock"}) {
        if (fields.contains(key) && fields[key].is_string() &&
            chunkHasUnsafeFilePath(fields[key].get_ref<const std::string&>())) {
          fields.erase(key);
          ++dropped;
        }
      }
    }
  }
  if (dropped)
    logEvent("unsafe_media_path", {{"count", dropped}},
             "ignored an incoming edit that points to a file outside the project");
}

// A log line at most once per `every` per code: a misbehaving peer can resend
// the same bad field every tick.
static void throttledLog(const char* code, json params, const std::string& text,
                         std::chrono::seconds every) {
  static std::map<std::string, std::chrono::steady_clock::time_point> last;
  const auto now = std::chrono::steady_clock::now();
  auto it = last.find(code);
  if (it != last.end() && now - it->second < every) return;
  last[code] = now;
  logEvent(code, std::move(params), text);
}

// A change with no chunk (a pure move to another track) to an item still parked
// must not replace the parked copy: the chunk is what it is waiting to apply, and
// the item would come up empty. The change rides along instead. (One already in
// the project, its media given up on, just moves.)
static bool mergeIntoParkedItem(const std::string& guid, const json& fields) {
  if (fields.contains("chunk") || !jsonBool(fields, "present", true)) return false;
  bool merged = false;
  for (std::vector<DeferredItem>* list : {&g_deferredItems, &g_failedItems})
    for (DeferredItem& d : *list)
      if (d.guid == guid && !d.applied) {
        d.fields.update(fields);
        merged = true;
      }
  return merged;
}

// Everything that moved with the tempo at the sender is in the change as well, and
// what isn't stayed as it was: somebody else holds it, or it was set to time in the
// same moment. So here nothing goes along by itself. Tracks, their envelopes and the
// markers are on time meanwhile; the items for which that isn't enough (a timebase of
// their own, MIDI) get their old state back.
static void applyTempoInPlace(const std::string& s, const json& changeset) {
  static const json none = json::object();
  const auto sent = changeset.find("items");
  const json& coming = sent != changeset.end() && sent->is_object() ? *sent : none;
  std::vector<std::pair<MediaTrack*, double>> tracks;
  std::vector<std::pair<MediaItem*, std::string>> items;
  for (int i = 0, n = CountTracks(nullptr); i < n; ++i) {
    MediaTrack* tr = GetTrack(nullptr, i);
    if (const double mode = GetMediaTrackInfo_Value(tr, "C_BEATATTACHMODE"); mode != 0) tracks.emplace_back(tr, mode);
    for (int k = 0, m = CountTrackMediaItems(tr); k < m; ++k) {
      MediaItem* it = GetTrackMediaItem(tr, k);
      MediaItem_Take* take = GetActiveTake(it);
      if ((GetMediaItemInfo_Value(it, "C_BEATATTACHMODE") > 0 || (take && TakeIsMIDI(take))) &&
          !coming.contains(itemGuidCached(it)))
        items.emplace_back(it, objectStateChunk(it));
    }
  }
  int* markers = projConfigInt("itemtimelock");
  const int before = markers ? std::exchange(*markers, 0) : 0;
  for (const auto& [tr, mode] : tracks) SetMediaTrackInfo_Value(tr, "C_BEATATTACHMODE", 0);
  applyTempo(s);
  for (const auto& [tr, mode] : tracks) SetMediaTrackInfo_Value(tr, "C_BEATATTACHMODE", mode);
  if (markers) *markers = before;
  for (const auto& [it, chunk] : items)
    if (objectStateChunk(it) != chunk) setObjectStateChunk(it, chunk);
}

static void applyChangeset(const json& changeset) {
  // One lazily-loaded lock table + roster for the whole changeset (see
  // LockHolders); resolving a holder per entity was an FFI call and a full
  // JSON parse each time.
  LockHolders holders;
  // The tempo map comes first: what comes with it is placed in the new one.
  if (const auto p = changeset.find("project"); p != changeset.end() && p->is_object()) {
    const auto f = p->find("project");
    if (f != p->end() && f->is_object() && f->contains("tempo") && (*f)["tempo"].is_string()) {
      applyTempoInPlace((*f)["tempo"].get<std::string>(), changeset);
      activityEvent("peer_tempo_changed", json::object(), "the tempo map changed");
    }
  }
  if (changeset.contains("tracks") && changeset["tracks"].is_object()) {
    const json& tracks = changeset["tracks"];

    // Deletions first so insertion indices below land in a settled list.
    for (auto it = tracks.begin(); it != tracks.end(); ++it) {
      const json& fields = it.value();
      if (fields.is_object() && !jsonBool(fields, "present", true)) {
        if (MediaTrack* tr = findTrackByGuid(it.key())) {
          std::string nm = trackNameByGuid(it.key());  // name before it's gone
          DeleteTrack(tr);
          if (nm.empty())
            activityEvent("peer_track_removed", json::object(), "a track was removed");
          else
            activityEvent("peer_track_removed", {{"name", nm}}, "removed track " + nm);
        }
      }
    }

    std::map<std::string, double> desiredIndex;
    std::vector<std::pair<std::string, std::string>> pendingRecv;  // guid -> wire recv
    for (auto it = tracks.begin(); it != tracks.end(); ++it) {
      const std::string& guid = it.key();
      const json& fields = it.value();
      if (!fields.is_object() || !jsonBool(fields, "present", true)) continue;

      MediaTrack* tr = findTrackByGuid(guid);
      bool created = false;
      if (!tr) {
        const int count = CountTracks(nullptr);
        const int idx = clampToInt(jsonNum(fields, "index", (double)count), 0, count, count);
        InsertTrackAtIndex(idx, false);
        tr = GetTrack(nullptr, idx);
        if (!tr) continue;
        // Stamp the originator's GUID onto the new track so identity is
        // shared across all peers (indices are never used as identity).
        std::vector<char> gbuf(guid.begin(), guid.end());
        gbuf.push_back('\0');
        GetSetMediaTrackInfo_String(tr, "GUID", gbuf.data(), true);
        created = true;
      }
      // Narrate plugins this change introduces BEFORE the splice (the diff
      // needs the pre-apply baseline). The baseline is the last synced state
      // of this track; a brand-new track counts everything it carries.
      if (fields.contains("fxchain") || fields.contains("recfx")) {
        auto base = g_snapshot.tracks.find(guid);
        std::string oldTxt, newTxt;
        if (base != g_snapshot.tracks.end()) oldTxt = base->second.fxchain + base->second.recfx;
        newTxt += (fields.contains("fxchain") && fields["fxchain"].is_string())
                      ? fields["fxchain"].get<std::string>()
                      : (base != g_snapshot.tracks.end() ? base->second.fxchain : "");
        newTxt += (fields.contains("recfx") && fields["recfx"].is_string())
                      ? fields["recfx"].get<std::string>()
                      : (base != g_snapshot.tracks.end() ? base->second.recfx : "");
        std::string nm = jsonStr(fields, "name");
        if (nm.empty()) nm = trackNameByGuid(guid);
        notePluginAdds(nm, [&] { return holders.name("tracks", guid); },
                       collectPlugins(oldTxt), collectPlugins(newTxt));
      }
      applyTrackFields(tr, fields);
      if (created) {
        std::string nm = jsonStr(fields, "name");
        if (nm.empty())
          activityEvent("peer_track_added", json::object(), "a track was added");
        else
          activityEvent("peer_track_added", {{"name", nm}}, "added track " + nm);
      }
      if (fields.contains("recv") && fields["recv"].is_string())
        pendingRecv.emplace_back(guid, fields["recv"].get<std::string>());
      // Finite only: a NaN would break the reorder's sort ordering.
      if (fields.contains("index") && fields["index"].is_number() &&
          std::isfinite(fields["index"].get<double>()))
        desiredIndex[guid] = std::clamp(fields["index"].get<double>(), -1e9, 1e9);
    }
    if (!desiredIndex.empty()) applyReorder(desiredIndex);

    // Receives last, after every track in the changeset exists and the order
    // is settled: the wire form carries source-track GUIDs, resolved to local
    // indices here. A receive whose source track isn't here yet is parked and
    // retried by processDeferredRecv: nothing would ever re-send it otherwise.
    for (const auto& [guid, wire] : pendingRecv) {
      if (applyRecvField(guid, wire))
        g_deferredRecv.erase(guid);
      else
        g_deferredRecv[guid] = {wire, std::chrono::steady_clock::now()};
    }
  }

  if (changeset.contains("items") && changeset["items"].is_object()) {
    const json& items = changeset["items"];
    const ItemRun run;
    for (auto it = items.begin(); it != items.end(); ++it) {
      const std::string& guid = it.key();
      json fields = it.value();
      if (!fields.is_object()) continue;

      // Take-FX plugins arriving inside an item chunk get the same narration
      // as track-chain arrivals.
      if (fields.contains("chunk") && fields["chunk"].is_string() &&
          jsonBool(fields, "present", true)) {
        auto base = g_snapshot.items.find(guid);
        const std::string oldTxt =
            base != g_snapshot.items.end() ? base->second.chunk : std::string();
        std::string trGuid = jsonStr(fields, "track");
        if (trGuid.empty() && base != g_snapshot.items.end()) trGuid = base->second.track;
        notePluginAdds(trackNameByGuid(trGuid), [&] { return holders.name("items", guid); },
                       collectPlugins(oldTxt),
                       collectPlugins(fields["chunk"].get<std::string>()));
      }

      if (mergeIntoParkedItem(guid, fields)) continue;
      const bool moveOnly = !fields.contains("chunk") && jsonBool(fields, "present", true);
      // An item that leaves a track deleted above went down with it (or the user is
      // about to delete it), and an edit names only what it changed: bring it back
      // from the last synced state.
      if (jsonBool(fields, "present", true) && !findItemByGuid(guid))
        if (auto base = g_snapshot.items.find(guid); base != g_snapshot.items.end()) {
          if (moveOnly) fields["chunk"] = base->second.chunk;
          if (!fields.contains("track")) fields["track"] = base->second.track;
        }
      std::vector<std::string> missing = missingMediaIn(fields);
      // One already in the project without these very files (collectReadyItems gave
      // up on them) takes its next versions at once.
      bool shown = false;
      for (std::vector<DeferredItem>* list : {&g_deferredItems, &g_failedItems})
        for (DeferredItem& d : *list)
          if (d.guid == guid && d.applied && !missing.empty() &&
              std::all_of(missing.begin(), missing.end(), [&](const std::string& f) {
                return std::find(d.missing.begin(), d.missing.end(), f) != d.missing.end();
              })) {
            d.missing = missing;
            shown = true;
          }
      // A tombstone or retarget to available media supersedes a parked copy;
      // otherwise old fields could reappear when the media arrives.
      if (!shown && !moveOnly) {
        const auto parked = [&](const DeferredItem& d) { return d.guid == guid; };
        std::erase_if(g_deferredItems, parked);
        std::erase_if(g_failedItems, parked);
      }
      if (!missing.empty() && !shown) {
        // Media hasn't arrived yet: fetch it from the peers and apply the
        // item once it exists. Latest fields win for the same item.
        for (const std::string& rel : missing) reamesh_fetch_file(g_handle, rel.c_str());
        g_deferredItems.push_back(
            {guid, fields, std::move(missing), std::chrono::steady_clock::now()});
        // A progressive-join placeholder waiting for its media is the expected
        // case (hundreds at once on a big project): the overlay's progress
        // strip narrates that; only a genuinely new item gets a log line.
        if (!g_placeholders.count(guid))
          logEvent("waiting_media", json::object(), "waiting for media of an incoming item...");
        continue;
      }
      applyItem(guid, fields);
    }
  }

  // The rest of the project-wide state. The marker list is a whole field, like the
  // tempo map: a single edit re-emits and rebuilds all of it.
  if (changeset.contains("project") && changeset["project"].is_object()) {
    auto it = changeset["project"].find("project");
    if (it != changeset["project"].end() && it->is_object()) {
      const json& f = *it;
      if (f.contains("markers") && f["markers"].is_string()) {
        applyMarkers(f["markers"].get<std::string>(), g_mode == Mode::Hosting);
        activityEvent("peer_markers_changed", json::object(), "markers/regions changed");
      }
      if (f.contains("notes") && f["notes"].is_string()) {
        applyProjectNotes(f["notes"].get<std::string>());
        activityEvent("peer_notes_changed", json::object(), "project notes changed");
      }
      if (f.contains("title") && f["title"].is_string()) {
        applyProjectString("PROJECT_TITLE", f["title"].get<std::string>());
        activityEvent("peer_title_changed", json::object(), "project info changed");
      }
      if (f.contains("author") && f["author"].is_string()) {
        applyProjectString("PROJECT_AUTHOR", f["author"].get<std::string>());
        activityEvent("peer_title_changed", json::object(), "project info changed");
      }
      if (f.contains("groupnames") && f["groupnames"].is_string())
        applyGroupNames(f["groupnames"].get<std::string>());
      if (f.contains("timebase") && f["timebase"].is_string())
        applyProjectTimebase(f["timebase"].get<std::string>());
    }
  }
}

// Capture before re-baselining. Every site that writes to the project under
// g_applyingRemote and then re-baselines g_snapshot (remote apply, deferred
// item/receive flush, lock-tint paint) would otherwise fold in whatever local
// edit the capture throttle skipped since the last capture, and that edit
// would never be proposed, because the next diff compares it against itself.
// So the pending local delta is captured first, throttle or not. Gated on the
// change counter, so it costs nothing while the user isn't touching anything.
static void flushLocalEdits() {
  if (g_mode != Mode::Hosting && g_mode != Mode::ClientActive) return;
  if (g_noFx || g_applyingRemote) return;
  // Leaving because another project came to the front: against that one, all the
  // session has would count as deleted.
  if (currentProjectPath() != g_sessionProjectPath) return;
  if (GetProjectStateChangeCount(nullptr) == g_lastChangeCount) return;
  captureLocalChanges(/*force=*/true);
}

// Record what applying `changeset` writes, for rebaseline. Any track entry
// re-reads that track; a chunk-level part (or a new track) also re-reads its
// items, since the splice writes the whole track chunk back.
static void noteWritten(const json& changeset, Written& w) {
  if (!changeset.is_object()) return;
  if (auto t = changeset.find("tracks"); t != changeset.end() && t->is_object())
    for (auto it = t->begin(); it != t->end(); ++it) {
      w.tracks.insert(it.key());
      const json& f = it.value();
      if (!f.is_object()) continue;
      for (const auto& [field, value] : f.items()) w.fields["tracks/" + it.key()].insert(field);
      for (const char* k : {"present", "fxchain", "recfx", "env", "group", "lock", "recv"})
        if (f.contains(k)) {
          w.chunkTracks.insert(it.key());
          break;
        }
    }
  if (auto i = changeset.find("items"); i != changeset.end() && i->is_object())
    for (auto it = i->begin(); it != i->end(); ++it) {
      w.items.insert(it.key());
      if (!it.value().is_object()) continue;
      for (const auto& [field, value] : it.value().items()) w.fields["items/" + it.key()].insert(field);
    }
  if (auto p = changeset.find("project"); p != changeset.end() && p->is_object())
    if (auto f = p->find("project"); f != p->end() && f->is_object())
      for (const auto& [field, value] : f->items()) w.fields["project/project"].insert(field);
}

// ---------- a gesture and other people's edits ----------
//
// While the mouse button is down REAPER already has in the project what a drag, a
// fader or a knob changes, but it counts it as an edit only once the button is let
// go, so no capture has seen it yet. A remote write that comes in between must
// neither swallow it nor be overwritten by it:
//  - what the user changed and the write did not keeps its old baseline entry
//    (keepUnsent), so there still is a difference to send when the button goes up;
//  - what the write did change belongs to whoever wrote it, however long the gesture
//    goes on. If it is different once the button is up, it is put back and nothing is
//    sent (revertContested). Until then the editing lock would have lapsed.

// How many ticks a gesture goes on after the button went up: a script that works
// with the mouse finishes its edit a moment later.
static constexpr int kGestureTail = 15;
static int g_gestureTicks = 0;  // > 0: in a gesture

// Whether the item's new version still waits for its media (applyChangeset parked it).
static bool waitsForMedia(const std::string& guid) {
  return std::any_of(g_deferredItems.begin(), g_deferredItems.end(),
                     [&](const DeferredItem& d) { return d.guid == guid && !d.applied; });
}

// What the user has changed in the gesture under way and not sent, as a changeset.
// Asked right before a remote write: afterwards it couldn't be told apart from what
// the write brought along.
static json unsentEdits() {
  json none = json::object();
  if (g_gestureTicks == 0 || g_noFx || g_snapshot.tracks.empty()) return none;
  if (g_mode != Mode::Hosting && !(g_mode == Mode::ClientActive && g_bootstrapSynced)) return none;
  Snapshot now;
  CaptureCounts counts;
  const bool selective = !g_snapshot.trackPrints.empty() && projectWantsPrints();
  if (selective) {
    std::unordered_set<const void*> hints;
    collectEditHints(hints);
    ReuseRules rules;
    rules.hints = &hints;
    rules.printHints = true;
    now = snapshotProjectReusing(g_snapshot, rules, counts);
  } else {
    now = snapshotProject(/*withPrints=*/false);
  }
  pinLivePreviews(now);
  pinPlaceholderItems(now);
  const std::string cs =
      diffSnapshots(g_snapshot, now, selective ? &counts.reusedItems : nullptr);
  json out = cs.empty() ? none : json::parse(cs, nullptr, false);
  return out.is_object() ? out : none;
}

// `now` was read after a remote write (`w`), `old` is the baseline from before it:
// give whatever the user changed (`unsent`) and the write didn't its old entry back.
static void keepUnsent(const Snapshot& old, const json& unsent, Written& w, Snapshot& now) {
  const auto written = [&](const std::string& key, const std::string& field) {
    const auto f = w.fields.find(key);
    return f != w.fields.end() && f->second.count(field) > 0;
  };
  // A track that came, went or moved gives the others new numbers.
  bool renumbered = false;
  for (const auto& [key, fields] : w.fields)
    if (key.rfind("tracks/", 0) == 0 && (fields.count("present") || fields.count("index")))
      renumbered = true;
  if (const auto tracks = unsent.find("tracks"); tracks != unsent.end())
    for (const auto& [guid, fields] : tracks->items()) {
      const std::string key = "tracks/" + guid;
      const auto o = old.tracks.find(guid);
      const auto n = now.tracks.find(guid);
      if (o == old.tracks.end()) {  // a new one of the user's
        if (written(key, "present")) continue;
        now.tracks.erase(guid);
      } else if (!jsonBool(fields, "present", true)) {  // deleted
        if (n == now.tracks.end() && !written(key, "present")) now.tracks[guid] = o->second;
      } else if (n != now.tracks.end()) {
        for (const auto& [field, value] : fields.items())
          if (!written(key, field) && !(renumbered && field == "index"))
            takeField(n->second, o->second, field);
      }
      now.trackPrints.erase(guid);
    }
  if (const auto items = unsent.find("items"); items != unsent.end())
    for (const auto& [guid, fields] : items->items()) {
      const std::string key = "items/" + guid;
      const bool put = w.items.count(guid) && !w.tint && !waitsForMedia(guid);
      // Its position and its track are two things: somebody may have changed the one
      // while the user drags the other.
      if (put && (written(key, "chunk") == written(key, "track") || written(key, "present"))) continue;
      const auto o = old.items.find(guid);
      const auto n = now.items.find(guid);
      if (o == old.items.end()) {
        now.items.erase(guid);
      } else if (n == now.items.end()) {
        // Deleted by the user; anything else went down with its track.
        if (jsonBool(fields, "present", true)) continue;
        now.items[guid] = o->second;
      } else {
        ItemState kept = o->second;
        if (w.tint && w.items.count(guid)) kept.chunk = withItemColorOf(kept.chunk, n->second.chunk);
        if (put && written(key, "chunk")) kept.chunk = n->second.chunk;
        if (put && written(key, "track")) kept.track = n->second.track;
        n->second = std::move(kept);
      }
      now.itemPrints.erase(guid);
      if (!put) w.unsent.insert(guid);
    }
  if (const auto project = unsent.find("project"); project != unsent.end())
    if (const auto p = project->find("project"); p != project->end())
      for (const auto& [field, value] : p->items())
        if (!written("project/project", field)) takeField(now.project, old.project, field);
}

// The tracks both snapshots have, in the order they are in in `s`.
static std::vector<std::string> sharedOrder(const Snapshot& s, const Snapshot& other) {
  std::vector<std::pair<int, std::string>> order;
  for (const auto& [guid, ts] : s.tracks)
    if (other.tracks.count(guid)) order.emplace_back(ts.index, guid);
  std::sort(order.begin(), order.end());
  std::vector<std::string> out;
  for (auto& [index, guid] : order) out.push_back(std::move(guid));
  return out;
}

// A plugin's state can read back differently each time (a meter keeps its display in
// it), which is no change of anybody's.
static bool samePlugins(const std::string& a, const std::string& b) {
  return stripFxBlocks(a, /*takeFxOnly=*/true) == stripFxBlocks(b, /*takeFxOnly=*/true);
}

// Whether `fields` of an object are in the baseline as they were in `old`.
static bool writeChangedNothing(const Snapshot& old, const std::string& section, const std::string& id,
                                const std::set<std::string>& fields) {
  json was, is;
  if (section == "items") {
    const auto o = old.items.find(id);
    const auto n = g_snapshot.items.find(id);
    if (o == old.items.end() || n == g_snapshot.items.end()) return false;
    return o->second == n->second && !waitsForMedia(id);
  }
  if (section == "tracks") {
    const auto o = old.tracks.find(id);
    const auto n = g_snapshot.tracks.find(id);
    if (o == old.tracks.end() || n == g_snapshot.tracks.end()) return false;
    was = trackToJson(o->second);
    is = trackToJson(n->second);
  } else {
    was = projectToJson(old.project);
    is = projectToJson(g_snapshot.project);
  }
  return std::all_of(fields.begin(), fields.end(), [&](const std::string& field) {
    return field == "index" || field == "present" || was.value(field, json()) == is.value(field, json());
  });
}

// Remember what a remote write changed in the middle of the user's gesture. `old` is
// the baseline from before it.
static void noteContested(const Snapshot& old, const json& unsent, const Written& w) {
  if (g_gestureTicks == 0 || g_noFx || w.tint) return;
  LockHolders holders;
  const auto note = [&](const std::string& key, const char* section, const std::string& id) -> Contested& {
    Contested& c = g_contested[key];
    if (const std::string by = holders.name(section, id); !by.empty()) c.by = by;
    return c;
  };
  for (const auto& [key, fields] : w.fields) {
    // The number of a track alone says nothing, see below.
    if (fields.size() == fields.count("index")) continue;
    const std::string section = key.substr(0, key.find('/')), id = key.substr(section.size() + 1);
    json mine = json::object();
    if (const auto s = unsent.find(section); s != unsent.end()) mine = s->value(id, mine);
    // The first state after a join names everything, changed or not.
    if (mine.empty() && writeChangedNothing(old, section, id, fields)) continue;
    Contested& c = note(key, section.c_str(), id);
    if (section == "items") {  // goes back as a whole
      const auto was = old.items.find(id);
      if (!mine.empty() && (was == old.items.end() || !mine.contains("chunk") || mine.contains("track") ||
                            !samePlugins(was->second.chunk, jsonStr(mine, "chunk"))))
        c.undone = true;
      continue;
    }
    for (const std::string& field : fields) {
      if (field == "index") continue;
      c.fields.insert(field);
      if (mine.contains(field) && field != "fxchain" && field != "recfx") c.undone = true;
    }
  }
  if (sharedOrder(old, g_snapshot) == sharedOrder(g_snapshot, old)) return;
  for (const auto& [key, fields] : w.fields)
    if (key.rfind("tracks/", 0) == 0 && fields.count("index"))
      note("order/", "tracks", key.substr(7)).fields.insert("index");
}

// Tell the user, once a gesture, whose change stayed instead of theirs.
static void tellContested(const std::string& key, Contested& c) {
  if (std::exchange(c.told, true)) return;
  ++g_contestedReverts;
  std::string track;
  if (key.rfind("tracks/", 0) == 0) track = trackNameByGuid(key.substr(7));
  json params = json::object();
  if (!track.empty()) params["track"] = track;
  if (!c.by.empty()) params["by"] = c.by;
  activityEvent("edit_locked", params,
                c.by.empty() ? "your edit" + (track.empty() ? "" : " to " + track) + " snapped back"
                             : c.by + " is editing " + (track.empty() ? "this" : track));
}

// Put what others changed during the gesture back to how they left it, where `snap`
// (just read) says it is different now, and correct `snap` accordingly.
static void revertContested(Snapshot& snap) {
  if (g_contested.empty()) return;
  const bool settled = GetProjectStateChangeCount(nullptr) == g_lastChangeCount;
  json back = json::object();
  std::vector<std::string> items;
  std::optional<ItemRun> reading(std::in_place);
  for (auto& [key, c] : g_contested) {
    const size_t slash = key.find('/');
    const std::string section = key.substr(0, slash), id = key.substr(slash + 1);
    bool differs = false;
    if (section == "items") {
      const auto base = g_snapshot.items.find(id);
      const auto cur = snap.items.find(id);
      const bool gone = base == g_snapshot.items.end(), here = cur != snap.items.end();
      if (gone ? !here : here && cur->second == base->second) continue;
      if (!gone && here && cur->second.track == base->second.track &&
          samePlugins(cur->second.chunk, base->second.chunk)) {
        MediaItem* it = findItemByGuid(id);
        if (it && readItem(it, cur->second.track, mediaPathDirs()) != cur->second) {
          cur->second = base->second;
          continue;
        }
      }
      if (gone)
        snap.items.erase(cur);
      else
        snap.items[id] = base->second;
      items.push_back(id);
      differs = true;
    } else if (section == "tracks") {
      const auto base = g_snapshot.tracks.find(id);
      const auto cur = snap.tracks.find(id);
      if (cur == snap.tracks.end()) continue;  // deleting it is another matter
      if (base == g_snapshot.tracks.end()) {
        if (!c.fields.count("present")) continue;
        back["tracks"][id] = json{{"present", false}};
        snap.tracks.erase(cur);
        differs = true;
      } else {
        const json want = trackToJson(base->second), have = trackToJson(cur->second);
        TrackState again;
        for (const std::string& field : c.fields) {
          if (!want.contains(field) || want[field] == have[field]) continue;
          takeField(cur->second, base->second, field);
          if (field == "fxchain" || field == "recfx") {
            if (MediaTrack* tr = findTrackByGuid(id)) readTrackChunkFields(tr, again);
            if (trackToJson(again)[field] != have[field]) continue;
          }
          back["tracks"][id][field] = want[field];
          differs = true;
        }
      }
    } else if (section == "order") {
      if (sharedOrder(snap, g_snapshot) == sharedOrder(g_snapshot, snap)) continue;
      for (const auto& [guid, base] : g_snapshot.tracks)
        if (auto cur = snap.tracks.find(guid); cur != snap.tracks.end()) {
          back["tracks"][guid]["index"] = base.index;
          cur->second.index = base.index;
        }
      differs = true;
    } else {
      const json want = projectToJson(g_snapshot.project), have = projectToJson(snap.project);
      for (const std::string& field : c.fields) {
        if (!want.contains(field) || want[field] == have[field]) continue;
        takeField(snap.project, g_snapshot.project, field);
        back["project"]["project"][field] = want[field];
        differs = true;
      }
    }
    if (differs) tellContested(key, c);
  }
  reading.reset();
  if (back.empty() && items.empty()) return;
  if (!back.empty()) writeBack(back);
  g_applyingRemote = true;
  {
    const ItemRun run;
    for (const std::string& guid : items) {
      if (const auto base = g_snapshot.items.find(guid); base != g_snapshot.items.end())
        restoreItem(guid, base->second);
      else
        applyItem(guid, json{{"present", false}});
    }
  }
  UpdateArrange();
  g_applyingRemote = false;
  if (settled) g_lastChangeCount = GetProjectStateChangeCount(nullptr);
}

// The gesture is over. Whatever it left of others' changes has been captured and put
// right, unless REAPER counted no edit (a drag broken off with Esc puts its items
// back to where they were when it began).
static void endGesture() {
  if (g_contested.empty()) return;
  Snapshot now;
  const std::vector<std::string>& mediaDirs = mediaPathDirs();
  const bool order = g_contested.count("order/") > 0;
  for (int i = 0, n = CountTracks(nullptr); i < n; ++i) {
    MediaTrack* tr = GetTrack(nullptr, i);
    const std::string guid = trackGuid(tr);
    const bool wanted = contested("tracks", guid);
    if (!wanted && !order) continue;
    TrackState ts = trackScalars(tr, i);
    if (wanted) readTrackChunkFields(tr, ts);
    now.tracks[guid] = std::move(ts);
  }
  {
    const ItemRun run;
    for (const auto& [key, c] : g_contested)
      if (key.rfind("items/", 0) == 0)
        if (MediaItem* it = findItemByGuid(key.substr(6)))
          now.items[key.substr(6)] = readItem(it, trackGuid(GetMediaItem_Track(it)), mediaDirs);
  }
  if (g_contested.count("project/project")) captureProjectFields(now.project);
  pinLivePreviews(now);
  revertContested(now);
  for (auto& [key, c] : g_contested)
    if (c.undone) tellContested(key, c);
  g_contested.clear();
}

// Every tick, before the capture.
static void gestureTick() {
  static bool wasHeld = false;
  const bool held = cursor_overlay::mouseHeld();
  if (held && !std::exchange(wasHeld, held)) {
    flushLocalEdits();  // the end of the last one
    endGesture();
  }
  wasHeld = held;
  // The lock table can arrive after the edit it belongs to.
  LockHolders holders;
  for (auto& [key, c] : g_contested)
    if (c.by.empty() && c.asks > 0 && --c.asks % 5 == 0) {
      const size_t slash = key.find('/');
      c.by = holders.name(key.substr(0, slash).c_str(), key.substr(slash + 1));
    }
  if (held)
    g_gestureTicks = kGestureTail;
  else if (g_gestureTicks > 0 && GetProjectStateChangeCount(nullptr) == g_lastChangeCount &&
           --g_gestureTicks == 0)
    endGesture();
}

// Re-baseline after a remote write (under g_applyingRemote), so the write is
// never captured as a local edit. On a big project only what `written` names,
// plus whatever a print, pointer, owning track or index says changed, is
// re-read; every other object keeps its baseline entry. A full re-read would
// also fold in a local edit the last incremental capture has not seen yet
// (one only the bucket sweep would catch), and that edit would then never go
// out. Without prints to trust it reads everything. `unsent` (see unsentEdits) is
// from right before the write, and stays unsent. Returns the baseline from before.
static Snapshot rebaseline(Written& written, const json& unsent) {
  const bool selective = !g_snapshot.tracks.empty() &&
                         !g_snapshot.trackPrints.empty() &&
                         (g_mode != Mode::ClientActive || g_bootstrapSynced) &&
                         projectWantsPrints();
  Snapshot now;
  if (selective) {
    ReuseRules rules;
    rules.written = &written;
    CaptureCounts counts;
    now = snapshotProjectReusing(g_snapshot, rules, counts);
  } else {
    now = snapshotProject();
  }
  keepUnsent(g_snapshot, unsent, written, now);
  // A preview that is showing here is not the synced state.
  pinLivePreviews(now);
  std::swap(g_snapshot, now);
  g_lastChangeCount = GetProjectStateChangeCount(nullptr);
  return now;
}

// REAPER doesn't count what the API writes as a change, so it would close the
// session's project without asking to save what others did. Not for a view-only
// copy, nor while empty stand-ins are in it: that one must not be saved.
static void markUnsaved() {
  if (!g_noFx && !g_mediaLoading && g_placeholders.empty()) MarkProjectDirty(nullptr);
}

// What every remote write ends with (still under g_applyingRemote).
static void absorbRemoteWrite(Written& written, const json& unsent) {
  markUnsaved();
  const json before = snapshotOf(written);  // the baseline is still the old one
  const Snapshot old = rebaseline(written, unsent);
  noteRemoteEdits(before, written);
  noteContested(old, unsent, written);
  absorbTies(written);
}

static void applyRemoteChanges() {
  char* raw = reamesh_drain_remote(g_handle);
  std::string payload = raw ? raw : "[]";
  reamesh_free_string(raw);
  if (payload.empty() || payload == "[]") return;

  json changesets = json::parse(payload, nullptr, /*allow_exceptions=*/false);
  if (!changesets.is_array() || changesets.empty()) return;
  flushLocalEdits();
  const json unsent = unsentEdits();

  // Echo suppression: the setters below bump GetProjectStateChangeCount; with
  // the flag set and the re-baseline at the end, the capture loop never sees
  // (and never re-broadcasts) the delta we are about to create.
  g_applyingRemote = true;
  // No undo point for remote edits: Ctrl+Z must only ever target the user's
  // own actions, never silently roll back a peer's work. (REAPER undo is
  // snapshot-based and takes the remote edits since the previous undo point
  // along; the next capture puts those back, see g_remoteEdits.)
  freezeUI();
  SanitizeReport rep;
  Written written;
  for (auto& cs : changesets) {
    // A changeset is peer-authored JSON: a shape the apply code doesn't expect
    // drops that changeset, never unwinds through REAPER's timer.
    try {
      dropUnsafeMediaPaths(cs);
      const json clean = sanitizeIncoming(cs, g_noFx, rep);
      noteWritten(clean, written);
      applyChangeset(clean);
    } catch (const std::exception& e) {
      logEvent("bad_changeset", {{"error", e.what()}},
               std::string("dropped a malformed incoming edit: ") + e.what());
    }
  }
  thawUI();
  if (rep.invalid)
    throttledLog("bad_field", {{"count", rep.invalid}},
                 "ignored " + std::to_string(rep.invalid) +
                     " incoming change(s) that were not in the expected format",
                 std::chrono::seconds(10));
  if (rep.noFx)
    throttledLog("nofx_skipped", {{"count", rep.noFx}},
                 "skipped " + std::to_string(rep.noFx) +
                     " incoming change(s) that would load effects or other code",
                 std::chrono::seconds(10));
  TrackList_AdjustWindows(false);
  UpdateArrange();

  absorbRemoteWrite(written, unsent);
  // The owner's authoritative state has landed and is now our baseline; a
  // client may start proposing its own edits from here (see captureLocalChanges).
  if (g_mode == Mode::ClientActive) g_bootstrapSynced = true;
  g_applyingRemote = false;
}

// Put every entity a local edit touched (per `changeset`, the capture diff)
// back to the baseline `base`: tracks and items the baseline knows are
// re-applied whole, ones it doesn't (created locally) are removed, and changed
// project fields are restored. Echo-suppressed, no undo point, like a remote
// apply. Used while a progressive join is still loading (view-only phase).
static void revertWhileLoading(const json& changeset, const Snapshot& base) {
  json revert = json::object();
  if (changeset.contains("tracks") && changeset["tracks"].is_object()) {
    json tracks = json::object();
    for (auto it = changeset["tracks"].begin(); it != changeset["tracks"].end(); ++it) {
      auto b = base.tracks.find(it.key());
      tracks[it.key()] = b == base.tracks.end() ? json{{"present", false}} : trackToJson(b->second);
    }
    revert["tracks"] = std::move(tracks);
  }
  if (changeset.contains("items") && changeset["items"].is_object()) {
    json items = json::object();
    for (auto it = changeset["items"].begin(); it != changeset["items"].end(); ++it) {
      auto b = base.items.find(it.key());
      items[it.key()] = b == base.items.end()
                            ? json{{"present", false}}
                            : json{{"present", true}, {"track", b->second.track}, {"chunk", b->second.chunk}};
    }
    revert["items"] = std::move(items);
  }
  if (changeset.contains("project") && changeset["project"].is_object() &&
      changeset["project"].contains("project") && changeset["project"]["project"].is_object()) {
    json proj = json::object();
    const json& changed = changeset["project"]["project"];
    if (changed.contains("tempo")) proj["tempo"] = base.project.tempo;
    if (changed.contains("markers")) proj["markers"] = base.project.markers;
    if (changed.contains("notes")) proj["notes"] = base.project.notes;
    if (changed.contains("title")) proj["title"] = base.project.title;
    if (changed.contains("author")) proj["author"] = base.project.author;
    if (changed.contains("groupnames")) proj["groupnames"] = base.project.groupnames;
    if (changed.contains("timebase")) proj["timebase"] = base.project.timebase;
    if (!proj.empty()) revert["project"] = json{{"project", std::move(proj)}};
  }
  if (!revert.empty()) writeBack(revert);
}

// Write baseline state back into the project: echo-suppressed, no undo point, and
// the baseline stays as it is.
static void writeBack(const json& changeset) {
  g_applyingRemote = true;
  freezeUI();
  try {
    applyChangeset(changeset);
  } catch (const std::exception& e) {
    logEvent("bad_changeset", {{"error", e.what()}},
             std::string("couldn't put an edit back: ") + e.what());
  }
  thawUI();
  TrackList_AdjustWindows(false);
  UpdateArrange();
  g_applyingRemote = false;
}

// Sort the parked items by what became of their files, and hand back the ones
// that can be applied now.
static std::vector<DeferredItem> collectReadyItems() {
  std::vector<DeferredItem> ready;
  if (g_deferredItems.empty() && g_failedItems.empty()) return ready;
  const fs::path projDir = projectDir();
  const auto now = std::chrono::steady_clock::now();
  const auto allHere = [&](DeferredItem& d) {
    std::erase_if(d.missing,
                  [&](const std::string& rel) { return !pathOnDisk(projDir, rel).empty(); });
    return d.missing.empty();
  };

  std::string gaveUpOn;
  std::erase_if(g_deferredItems, [&](DeferredItem& d) {
    if (allHere(d)) {
      ready.push_back(std::move(d));
      return true;
    }
    // While the progressive join's background download is still streaming,
    // the file is simply queued: the give-up clock only starts once it ends.
    if (g_downloadBackground) d.since = now;
    if (now - d.since > MEDIA_GIVE_UP) {
      if (gaveUpOn.empty()) gaveUpOn = d.missing.front();
      // Shown from here on, the missing take offline: held back any longer it
      // would miss every edit others make to it.
      if (!d.applied) ready.push_back(d);
      d.applied = true;
      g_failedItems.push_back(std::move(d));
      return true;
    }
    // Keep nudging the fetch; it is idempotent while the file is missing.
    for (const std::string& rel : d.missing) reamesh_fetch_file(g_handle, rel.c_str());
    return false;
  });
  // The app toasts this, and a whole batch can give up at once.
  if (!gaveUpOn.empty())
    throttledLog("media_timeout", {{"file", gaveUpOn}}, "gave up waiting for media: " + gaveUpOn,
                 std::chrono::seconds(10));

  // No more fetches for these until the user asks (retryMissingMedia), but the
  // file can still turn up: another item fetched it, or someone copied it in.
  if (!g_failedItems.empty() && now - g_lastFailedCheck >= std::chrono::seconds(1)) {
    g_lastFailedCheck = now;
    std::erase_if(g_failedItems, [&](DeferredItem& d) {
      if (!allHere(d)) return false;
      ready.push_back(std::move(d));
      return true;
    });
  }
  return ready;
}

// The user asked for the missing items again: back to waiting, on a fresh clock.
// Backdated by the quiet period so the HUD's strip answers the click at once.
static void retryMissingMedia() {
  const auto now = std::chrono::steady_clock::now();
  for (DeferredItem& d : g_failedItems) {
    d.since = now - MEDIA_WAIT_QUIET;
    for (const std::string& rel : d.missing) reamesh_fetch_file(g_handle, rel.c_str());
    g_deferredItems.push_back(std::move(d));
  }
  g_failedItems.clear();
}

// Parked items for the app's count: a progressive join's are its own progress
// strip, and see MEDIA_WAIT_QUIET.
static size_t waitingMediaCount(std::chrono::steady_clock::time_point now) {
  if (g_mediaLoading) return 0;
  return static_cast<size_t>(
      std::count_if(g_deferredItems.begin(), g_deferredItems.end(),
                    [&](const DeferredItem& d) { return now - d.since >= MEDIA_WAIT_QUIET; }));
}

static std::string pathBaseName(const std::string& path) {
  const size_t slash = path.find_last_of("/\\");
  return slash == std::string::npos ? path : path.substr(slash + 1);
}

// {count, file} for the app, file = the first missing path's name; null if none.
static json missingMediaState(const std::vector<DeferredItem>& failed) {
  if (failed.empty()) return json();
  const auto& first = failed.front().missing;
  return json{{"count", failed.size()}, {"file", first.empty() ? "" : pathBaseName(first.front())}};
}

// Apply the items whose media files have arrived from the peers.
static void processDeferredItems() {
  // Shown without their media, and deleted since.
  std::erase_if(g_failedItems, [](const DeferredItem& d) {
    return d.applied && !g_snapshot.items.count(d.guid);
  });
  std::vector<DeferredItem> ready = collectReadyItems();
  if (ready.empty()) return;
  flushLocalEdits();
  const json unsent = unsentEdits();
  // One already in the project only loads its media: everything else about it may
  // have changed since it was parked.
  std::erase_if(ready, [](DeferredItem& d) {
    if (d.applied) d.fields = snapshotEntity("items", d.guid);
    return d.applied && !jsonBool(d.fields, "present", false);
  });
  g_applyingRemote = true;
  freezeUI();
  for (const ItemRun run; const DeferredItem& d : ready) {
    try {
      applyItem(d.guid, d.fields, /*freshMedia=*/true);
    } catch (const std::exception& e) {
      logEvent("bad_changeset", {{"error", e.what()}},
               std::string("dropped a malformed incoming edit: ") + e.what());
    }
  }
  thawUI();
  UpdateArrange();
  Written written;
  for (const DeferredItem& d : ready) {
    written.items.insert(d.guid);
    if (!d.applied)
      for (const auto& [field, value] : d.fields.items()) written.fields["items/" + d.guid].insert(field);
  }
  absorbRemoteWrite(written, unsent);
  g_applyingRemote = false;
  // The media behind these items was just fetched, so it has no local peaks
  // yet: applyItem queued them for processPeakJobs, which builds the peaks and
  // redraws when they're done (so the items don't sit there as flat blocks).
  // While a progressive join is still loading, items land in a steady trickle
  // and the progress strip tells the story; a per-batch line would flood the feed.
  const auto arrived = std::count_if(ready.begin(), ready.end(),
                                     [](const DeferredItem& d) { return d.missing.empty(); });
  if (!g_mediaLoading && arrived)
    logEvent("media_applied", {{"count", arrived}},
             "applied " + std::to_string(arrived) + " item(s) after media arrived");
}

// Retry receives parked because their source track hadn't arrived yet. Same
// shape as processDeferredItems: echo-suppressed, no undo point, re-baselined,
// and given up on after 90s so a source track that is never coming can't leave
// an entry behind forever.
static std::chrono::steady_clock::time_point g_lastRecvRetry{};

static void processDeferredRecv() {
  if (g_deferredRecv.empty()) return;
  const auto now = std::chrono::steady_clock::now();
  // Once a second is plenty: every retry serializes the parked track's chunk
  // (and resolves each unit's source by a GUID scan), and a source track can
  // only ever show up through a remote apply, never between two timer ticks.
  if (now - g_lastRecvRetry < std::chrono::seconds(1)) return;
  flushLocalEdits();
  const json unsent = unsentEdits();
  g_lastRecvRetry = now;
  bool changed = false;
  Written written;
  g_applyingRemote = true;
  freezeUI();
  for (auto it = g_deferredRecv.begin(); it != g_deferredRecv.end();) {
    written.tracks.insert(it->first);
    written.chunkTracks.insert(it->first);
    written.fields["tracks/" + it->first].insert("recv");
    const bool complete = applyRecvField(it->first, it->second.wire, &changed);
    if (complete || now - it->second.since > std::chrono::seconds(90))
      it = g_deferredRecv.erase(it);
    else
      ++it;
  }
  thawUI();
  // Only a retry that actually spliced something needs the re-baseline; the
  // common case is a parked entry still waiting, which writes nothing.
  if (changed) {
    TrackList_AdjustWindows(false);
    UpdateArrange();
    absorbRemoteWrite(written, unsent);
  }
  g_applyingRemote = false;
}

// ---------- session lifecycle ----------

static std::string currentProjectPath() {
  char fn[2048] = "";
  EnumProjects(-1, fn, sizeof(fn));
  return fn;
}

static std::string fileStem(const std::string& path) {
  std::string p = path;
  size_t slash = p.find_last_of("/\\");
  if (slash != std::string::npos) p = p.substr(slash + 1);
  size_t dot = p.find_last_of('.');
  if (dot != std::string::npos && dot > 0) p = p.substr(0, dot);
  return p;
}

// Defined in the control-server section below; needed by the reconnect logic.
static std::string jsonStr(const json& j, const char* key);
static bool jsonBool(const json& j, const char* key, bool dflt);
static double jsonNum(const json& j, const char* key, double dflt);
static json handleJson(char* (*fn)(ReameshHandle*), const json& fallback);

// The arrange layer (peer cursors section, near the end of the file).
static bool g_cursorAttached = false;
static void pushItemMarks();
// Takes it down until the next tick. Before a project goes: what is being
// written or ticked off on a note is handed over while it can be.
static void cursorStop();
// Notes in the arrange (note_ui.h).
static void holdNote();
static void keepHeldNote();
static void notesShownFromApp(bool show);
static void stickNoteHere();
static void stickNoteFromApp();
static void jumpToNote(const std::string& id, bool edit);
static void moveNoteHere(const std::string& id);
static void moveNoteBack(const std::string& id);
static bool notesDrawn();

// ---------- item-tint lock signal (local view transform only) ----------
//
// When another peer holds the editing lock on a media item, that item is painted
// dark grey locally ("the WAV is grey → someone's working on it"). This is a
// pure VIEW transform: the color is written into REAPER but the snapshot is
// re-baselined right after, so it never enters the capture diff and is never
// captured, proposed, synced, or written into anyone's .rpp. Our OWN held items
// are never tinted (reamesh_locked_entities filters our own holds out).
//
// The one place the tint could leak to disk is a project SAVE, which serializes
// the live (grey) item color. Two layers keep it out:
//   • Before the save, where we can hook it: dispatchCommand intercepts the
//     save actions (Ctrl+S, Save As, Save new version) and the actions that
//     end in a "save changes?" prompt (Quit, Close project, Close all, New /
//     Open project), and calls restoreAllItemTints() first, so REAPER writes
//     the REAL colors. While the prompt is up the timer doesn't tick, so
//     nothing re-greys underneath it; the next tick re-applies the tints (or
//     a cancelled quit simply carries on). leaveSession restores them too, and
//     a crash writes nothing.
//   • Everywhere else: the AUTO-SAVE, the Windows close button and whatever
//     else saves without an action we can see. There the save writes the grey,
//     but never alone: tintLedgerSave adds one `REAMESH_TINT <guid> <real>
//     <tint>` line per tinted item to every project save, so the file always
//     carries the way back. On the next load (outside a session) the ledger is
//     read back and every item still in exactly that grey gets its real colour
//     again (healPersistedTints). The ledger only exists in a file that holds
//     grey; a clean save writes none. The "atexit" hook stays registered, but
//     REAPER most likely calls it only after the quit prompt was answered, so
//     it is not what keeps a quit-time save clean.

// The dark grey a locked item is tinted with. Computed LOCALLY: never
// colorToWire, since this color never rides the wire; the high 0x1000000 bit is
// REAPER's "custom color is set" flag.
static int lockTintNative() { return 0x1000000 | ColorToNative(64, 64, 64); }

// The actions that leave the project and can end in a "save changes?" prompt.
static bool isCloseCommand(int command) {
  switch (command) {
    case 40004:  // File: Quit REAPER
    case 40860:  // Close current project tab
    case 40886:  // File: Close all projects
    case 40023:  // File: New project
    case 40025:  // File: Open project
      return true;
    default:
      // File: Recent projects, Project templates (from 48500 on it is layouts)
      return (command >= 44000 && command < 45000) || (command >= 48000 && command < 48500);
  }
}

// The actions that put another project in front of the session's: what closes or
// replaces it, and what opens a tab. Merely switching tabs isn't among them, that
// can be taken back (staysInSession), and with one tab it does nothing.
static bool leavesProject(int command) {
  switch (command) {
    case 40004:  // File: Quit REAPER, asked about in mayQuit
      return false;
    case 40859:  // New project tab
    case 41929:  // New project tab, ignore default template
    case 41816:  // Item: Open associated project in new tab
    case 43645:  // File: Duplicate project in new tab
    case 43697:  // File: Choose project(s) to open
      return true;
    default:
      return isCloseCommand(command);
  }
}

// Which action ids we intercept (in dispatchCommand) to drop the tints before
// REAPER serializes the project, so grey never reaches the .rpp: the saves
// themselves and what can end in a prompt.
static bool isSaveCommand(int command) {
  switch (command) {
    case 40026:  // File: Save project
    case 40022:  // File: Save project as…
    case 41895:  // File: Save new version of project
    case 40897:  // File: Save all projects
      return true;
    default:
      return isCloseCommand(command);
  }
}

// Who edits an item: their roster name and colour.
struct LockHolder {
  std::string name, color;
};

// Items whose editing lock is currently held by a peer OTHER than us, from the
// live lock table Rust maintains, with who holds each. These are the items to
// mark.
static std::map<std::string, LockHolder> lockedItemHolders() {
  std::map<std::string, LockHolder> out;
  if (!g_handle) return out;
  char* raw = reamesh_locked_entities(g_handle);
  std::string payload = raw ? raw : "[]";
  reamesh_free_string(raw);
  json arr = json::parse(payload, nullptr, false);
  if (!arr.is_array()) return out;
  for (const auto& e : arr) {
    if (!e.is_object() || jsonStr(e, "section") != "items") continue;
    std::string id = jsonStr(e, "id");
    if (!id.empty()) out.emplace(std::move(id), LockHolder{jsonStr(e, "name"), jsonStr(e, "color")});
  }
  return out;
}

static std::set<std::string> lockedItemsByOthers() {
  std::set<std::string> out;
  for (auto& [id, _] : lockedItemHolders()) out.insert(id);
  return out;
}

// Restore every tinted item to its real color and forget the tints. Used before
// a deliberate SAVE (so grey never reaches the .rpp) and whenever the session
// ends. Echo-suppressed and re-baselined like a remote apply, so the restore is
// never seen as a local edit and makes no undo point. After this the next
// reconcile tick re-applies whatever is still locked.
static void restoreAllItemTints() {
  if (g_itemTints.empty()) return;
  const bool inSession = g_mode == Mode::Hosting || g_mode == Mode::ClientActive;
  if (inSession) flushLocalEdits();
  const json unsent = inSession ? unsentEdits() : json::object();
  g_applyingRemote = true;
  Written written;
  written.tint = true;
  const ItemRun run;
  for (const auto& [guid, rec] : g_itemTints) {
    written.items.insert(guid);
    if (MediaItem* it = findItemByGuid(guid))
      SetMediaItemInfo_Value(it, "I_CUSTOMCOLOR", static_cast<double>(rec.real));
  }
  g_itemTints.clear();
  UpdateArrange();
  if (inSession) rebaseline(written, unsent);
  g_applyingRemote = false;
}

// ---- persisted-tint ledger ----
//
// Every project save (any path, auto-save included) calls tintLedgerSave, which
// records the tinted items' real colours next to the grey they were saved
// with. Loading such a file collects the lines (tintLedgerLine) and the next
// timer tick puts the real colours back (healPersistedTints). Undo states are
// left alone: they never reach a file.
struct TintLedgerEntry {
  int real;
  int tint;
};
static std::map<std::string, TintLedgerEntry> g_tintHeal;
static ReaProject* g_tintHealProject = nullptr;

static void tintLedgerSave(ProjectStateContext* ctx, bool isUndo, project_config_extension_t*) {
  if (isUndo || !ctx || g_itemTints.empty()) return;
  // The tints live in the active project; another tab saving is not ours.
  if (GetCurrentProjectInLoadSave() != EnumProjects(-1, nullptr, 0)) return;
  const int tint = lockTintNative();
  for (const auto& [guid, rec] : g_itemTints)
    if (!rec.expired)  // an expired tint already shows the real colour
      ctx->AddLine("REAMESH_TINT %s %d %d", guid.c_str(), rec.real, tint);
}

static bool tintLedgerLine(const char* line, ProjectStateContext*, bool isUndo,
                           project_config_extension_t*) {
  std::string_view t = ltrim(line ? std::string_view(line) : std::string_view());
  if (t.rfind("REAMESH_TINT ", 0) != 0) return false;
  if (isUndo) return true;
  char guid[96] = {};
  int real = 0, tint = 0;
  const std::string rest(t.substr(13));
  if (std::sscanf(rest.c_str(), "%95s %d %d", guid, &real, &tint) == 3) {
    g_tintHeal[guid] = {real, tint};
    g_tintHealProject = GetCurrentProjectInLoadSave();
  }
  return true;
}

static void tintLedgerBeginLoad(bool isUndo, project_config_extension_t*) {
  if (isUndo) return;
  g_tintHeal.clear();
  g_tintHealProject = nullptr;
}

static project_config_extension_t g_tintLedgerReg = {tintLedgerLine, tintLedgerSave,
                                                     tintLedgerBeginLoad, nullptr};

// Put back the real colours a loaded file's ledger names, on the tick after the
// load (the items exist by then). Only outside a session: a joiner's copy gets
// its colours from the owner's doc, and a session's own capture must never see
// this as an edit. An item someone has recoloured since is left alone: only
// exactly the recorded grey is replaced. No undo point; the project is marked
// changed, so the next save writes the real colours (and no ledger).
static void healPersistedTints() {
  if (g_tintHeal.empty()) return;
  std::map<std::string, TintLedgerEntry> heal;
  heal.swap(g_tintHeal);
  ReaProject* proj = std::exchange(g_tintHealProject, nullptr);
  if (g_mode != Mode::Idle && g_mode != Mode::Browsing) return;
  bool open = false;
  for (int i = 0; ReaProject* p = EnumProjects(i, nullptr, 0); ++i)
    if (p == proj) open = true;
  if (!proj || !open) return;
  int healed = 0;
  for (int i = 0, n = CountMediaItems(proj); i < n; ++i) {
    MediaItem* item = GetMediaItem(proj, i);
    auto e = heal.find(itemGuid(item));
    if (e == heal.end()) continue;
    if (static_cast<int>(GetMediaItemInfo_Value(item, "I_CUSTOMCOLOR")) != e->second.tint) continue;
    SetMediaItemInfo_Value(item, "I_CUSTOMCOLOR", static_cast<double>(e->second.real));
    ++healed;
  }
  if (healed == 0) return;
  MarkProjectDirty(proj);
  UpdateArrange();
  logEvent("tints_healed", {{"count", healed}},
           "restored the colour of " + std::to_string(healed) +
               " item(s) saved grey while another person was editing them");
}

// Reconcile the dark-grey tints against the live set of items another peer is
// editing. Newly-locked items get their real color stashed and are painted grey;
// released items are restored to that real color. The color writes are
// echo-suppressed and the snapshot is re-baselined to the tinted state, so the
// tint NEVER enters the capture diff. Runs on the main thread at the END of the
// Hosting/ClientActive tick: after remote applies, which restore the real color
// and drop the tint record (see applyItem), so a tinted item that was remotely
// recolored re-stashes its FRESH real color here and goes grey again. The
// restore color therefore tracks the live synced color, never a stale snapshot.
static void reconcileItemTints() {
  if (g_mode != Mode::Hosting && g_mode != Mode::ClientActive) return;
  // Where the arrange layer draws, locked items and placeholders are
  // marked there instead and nothing is tinted: the empty desired set below
  // restores anything still grey from before the layer attached.
  const bool drawn = g_cursorAttached && cursor_overlay::draws();
  if (drawn) pushItemMarks();
  // When the cue is switched off in the app, paint nothing (the empty desired
  // set restores every item to its real colour); the lock still binds: only
  // the visual cue is gone.
  const bool paint = g_tintEnabled && !drawn;
  std::set<std::string> desired = paint ? lockedItemsByOthers() : std::set<std::string>{};
  // Tint placeholders while their media is still downloading.
  if (paint) desired.insert(g_placeholders.begin(), g_placeholders.end());
  const int tint = lockTintNative();
  const auto now = std::chrono::steady_clock::now();
  bool changed = false;
  Written written;

  flushLocalEdits();
  // Only when something is going to be painted: this runs every tick.
  const bool pending =
      std::any_of(desired.begin(), desired.end(),
                  [](const std::string& guid) { return !g_itemTints.count(guid); }) ||
      std::any_of(g_itemTints.begin(), g_itemTints.end(), [&](const auto& t) {
        return !desired.count(t.first) || (!t.second.expired && now - t.second.since > TINT_MAX_AGE);
      });
  const json unsent = pending ? unsentEdits() : json::object();
  g_applyingRemote = true;
  written.tint = true;
  const ItemRun run;
  // Tint items newly locked by a peer (or freshly un-tinted by a remote apply,
  // which dropped their record so we re-stash the current real color), and
  // enforce the safety cap on a tint that has lingered too long.
  for (const std::string& guid : desired) {
    auto rec = g_itemTints.find(guid);
    if (rec == g_itemTints.end()) {
      MediaItem* it = findItemByGuid(guid);
      if (!it) continue;  // not local yet (e.g. its media is still downloading)
      g_itemTints[guid] = {static_cast<int>(GetMediaItemInfo_Value(it, "I_CUSTOMCOLOR")), now, false};
      SetMediaItemInfo_Value(it, "I_CUSTOMCOLOR", static_cast<double>(tint));
      written.items.insert(guid);
      changed = true;
    } else if (!rec->second.expired && now - rec->second.since > TINT_MAX_AGE &&
               !g_placeholders.count(guid)) {  // a placeholder stays grey until its media lands
      // Safety net: this tint has been up too long with no refreshing update, so
      // it is almost certainly stuck. Restore the real colour and mark it expired
      // so we don't immediately re-grey it; a genuine resume re-tints because the
      // remote update drops the record (see applyItem) and we re-stash fresh.
      if (MediaItem* it = findItemByGuid(guid))
        SetMediaItemInfo_Value(it, "I_CUSTOMCOLOR", static_cast<double>(rec->second.real));
      rec->second.expired = true;
      written.items.insert(guid);
      changed = true;
    }
  }
  // Restore items whose lock has released (an expired one already shows its real
  // colour, so just drop the record).
  for (auto it = g_itemTints.begin(); it != g_itemTints.end();) {
    if (desired.count(it->first)) {
      ++it;
      continue;
    }
    if (!it->second.expired)
      if (MediaItem* item = findItemByGuid(it->first))
        SetMediaItemInfo_Value(item, "I_CUSTOMCOLOR", static_cast<double>(it->second.real));
    written.items.insert(it->first);
    it = g_itemTints.erase(it);
    changed = true;
  }

  if (changed) {
    UpdateArrange();
    // Re-baseline so the color writes are folded into the baseline and the next
    // capture diffs to nothing for these items. Mirrors applyRemoteChanges.
    rebaseline(written, unsent);
  }
  g_applyingRemote = false;
}

// Put an item back to its synced state. It goes on its synced track first
// (setObjectStateChunk rebuilds the item but never moves it across tracks), then gets
// its chunk. An existing item does NOT go through applyItem, so its tint record (the
// real colour) survives.
static void restoreItem(const std::string& guid, const ItemState& base) {
  if (MediaItem* it = findItemByGuid(guid)) {
    if (MediaTrack* dst = findTrackByGuid(base.track))
      if (GetMediaItem_Track(it) != dst) MoveMediaItemToTrack(it, dst);
    if (MediaItem* it2 = findItemByGuid(guid)) writeItemChunk(it2, guid, base.chunk);
    return;
  }
  // Deleted here: re-create it. applyItem drops the tint record, so restore it
  // afterward (same real colour): the re-created item already carries the tint colour
  // from the baseline chunk, so reconcileItemTints then leaves it tinted.
  const int real = g_itemTints.count(guid) ? g_itemTints[guid].real : -1;
  applyItem(guid, json{{"present", true}, {"track", base.track}, {"chunk", base.chunk}});
  if (real != -1 && g_tintEnabled) g_itemTints[guid] = {real, std::chrono::steady_clock::now(), false};
}

// Keep locked and tinted items out of the capture diff.
//
// Items another peer holds are restored to their last synced state locally,
// without proposing an edit. Items in g_itemTints stay pinned to the baseline
// even after their lock expires, until the tint is removed. This closes the
// one-tick gap where an expired lock could let the grey color enter the diff.
//
// The local restore is echo-suppressed and re-baselines the change counter
// without an undo point. Keep g_itemTints intact so the real color remains
// available when the lock releases. Restore the owning track separately:
// the item chunk does not encode it, and a drag may have changed tracks.
static void revertLockedItemEdits(Snapshot& snap) {
  const std::set<std::string> locked = lockedItemsByOthers();
  if (locked.empty() && g_itemTints.empty()) return;

  // Everything to keep out of the diff: items a peer actively locks (snapped
  // back in REAPER too) plus anything we are currently tinting.
  std::set<std::string> pinned = locked;
  for (const auto& [guid, _] : g_itemTints) pinned.insert(guid);

  bool reverted = false;
  g_applyingRemote = true;
  const ItemRun run;
  for (const std::string& guid : pinned) {
    auto base = g_snapshot.items.find(guid);
    if (base == g_snapshot.items.end()) continue;  // not a synced item we baseline
    auto cur = snap.items.find(guid);
    const bool deleted = cur == snap.items.end();
    const bool moved = !deleted && cur->second.track != base->second.track;
    const bool edited = !deleted && cur->second.chunk != base->second.chunk;
    if (!deleted && !moved && !edited) continue;  // untouched this tick

    // Only an item a peer ACTIVELY locks gets its REAPER edit snapped back; a
    // merely-tinted (e.g. just-released) item is only pinned out of the diff so
    // its grey colour can't leak: the user's edit is theirs to keep.
    if (locked.count(guid)) {
      restoreItem(guid, base->second);
      reverted = true;
    }
    snap.items[guid] = base->second;  // pin: the capture diff proposes nothing for it
  }
  if (reverted) {
    UpdateArrange();
    g_lastChangeCount = GetProjectStateChangeCount(nullptr);
  }
  g_applyingRemote = false;
}

// ---------- pings, follow mode, session meta, verified open ----------

// Parse "#rrggbb" to a native REAPER color int (with the custom-color flag),
// 0 when the string isn't a color. Local display only: never on the wire.
static int colorFromHex(const std::string& hex) {
  if (hex.size() != 7 || hex[0] != '#') return 0;
  char* end = nullptr;
  const long v = strtol(hex.c_str() + 1, &end, 16);
  if (!end || *end) return 0;
  return 0x1000000 | ColorToNative((v >> 16) & 0xFF, (v >> 8) & 0xFF, v & 0xFF);
}

// This user's own roster entry (peers[] is self-first), for name/color.
static json selfPeerEntry() {
  json peers = handleJson(reamesh_peers, json::array());
  if (peers.is_array())
    for (const auto& p : peers)
      if (p.is_object() && jsonBool(p, "is_self", false)) return p;
  return json::object();
}

// ---------- pings ----------
//
// A ping points everyone at one spot on the timeline ("look here") without
// touching anyone's project: a line in the arrange and the HUD show it for a
// few seconds (who, what, where), the HUD with a click to jump there and one to keep it as a normal, synced
// marker (`add_marker`). On the wire it is still the 'M' shared-marker message,
// so an older peer receiving one inserts its local "⚑" marker as before.
struct Ping {
  uint64_t id = 0;
  long long at = 0;  // unix ms; the HUD times the notice from it
  std::string name, by, color, label;
  std::string from;  // sender's peer id ("" for our own)
  double pos = 0.0;
  bool self = false;
};
static std::vector<Ping> g_pings;
// The newest ping from someone else and the newest of our own, kept for the
// whole session (the HUD's list expires after kPingKeepMs): what the
// keyboard actions "jump to / mark / follow the latest ping" act on.
static std::optional<Ping> g_lastPeerPing, g_lastOwnPing;
static uint64_t g_pingSeq = 0;
// The HUD shows a ping for ~8s; the extension keeps it a little longer so a
// HUD that (re)connects in the meantime still sees it, and only a few at once.
constexpr long long kPingKeepMs = 15000;
constexpr size_t kPingMax = 5;

static long long unixMsNow() {
  using namespace std::chrono;
  return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
}

// The ping as a line in the arrange (nothing where there is no layer).
static void showPingLine(const Ping& p) {
  cursor_overlay::Ping l;
  l.who = p.self ? "self" : p.from;
  l.name = p.by;
  if (l.name.empty()) l.name = p.from.size() > 6 ? p.from.substr(p.from.size() - 6) : p.from;
  l.color = p.color;
  l.pos = p.pos;
  cursor_overlay::showPing(l);
}

static void addPing(const std::string& name, double pos, const std::string& by,
                    const std::string& color, bool self, const std::string& from = "") {
  Ping p;
  p.id = ++g_pingSeq;
  p.at = unixMsNow();
  p.name = name;
  p.by = by;
  p.color = color;
  p.pos = pos;
  p.self = self;
  p.from = from;
  // In this user's own ruler format (bars/beats, time, ...), as REAPER shows it.
  char buf[64] = "";
  format_timestr_pos(pos, buf, sizeof(buf), -1);
  p.label = buf;
  (self ? g_lastOwnPing : g_lastPeerPing) = p;
  showPingLine(p);
  g_pings.push_back(std::move(p));
  if (g_pings.size() > kPingMax) g_pings.erase(g_pings.begin());
}

// Recent pings for the ctl state; drops expired ones, and all of them outside
// a session.
static json pingsJson() {
  if (g_mode != Mode::Hosting && g_mode != Mode::ClientActive) {
    g_pings.clear();
    g_lastPeerPing.reset();
    g_lastOwnPing.reset();
  }
  const long long now = unixMsNow();
  g_pings.erase(std::remove_if(g_pings.begin(), g_pings.end(),
                               [now](const Ping& p) { return now - p.at > kPingKeepMs; }),
                g_pings.end());
  json out = json::array();
  for (const auto& p : g_pings)
    out.push_back({{"id", p.id}, {"at", p.at}, {"name", p.name}, {"by", p.by},
                   {"color", p.color}, {"pos", p.pos}, {"label", p.label},
                   {"self", p.self}});
  return out;
}

// Ping the current edit cursor to every peer. Our own HUD shows it too, as the
// confirmation that it went out (gossip never loops back).
static void sharePing(const std::string& rawName) {
  if ((g_mode != Mode::Hosting && g_mode != Mode::ClientActive) || !g_handle) return;
  const std::string name = clampUtf8(sanitizeMarkerName(rawName.c_str()), 200);
  if (name.empty()) return;
  const double pos = GetCursorPosition();
  const json m = {{"name", name}, {"pos", pos}};
  if (!reamesh_share_marker(g_handle, dumpJson(m).c_str())) return;
  const json self = selfPeerEntry();
  addPing(name, pos, jsonStr(self, "name"), jsonStr(self, "color"), true);
  logEvent("ping_sent", {{"name", name}}, "pinged \"" + name + "\"");
}

// Pings received from peers since the last tick.
static void drainPings() {
  if (!g_handle || (g_mode != Mode::Hosting && g_mode != Mode::ClientActive)) return;
  char* raw = reamesh_drain_markers(g_handle);
  std::string payload = raw ? raw : "[]";
  reamesh_free_string(raw);
  if (payload == "[]") return;
  json arr = json::parse(payload, nullptr, false);
  if (!arr.is_array() || arr.empty()) return;
  for (const auto& m : arr) {
    if (!m.is_object()) continue;
    const std::string name = sanitizeMarkerName(jsonStr(m, "name").c_str());
    const std::string by = jsonStr(m, "by");
    if (name.empty()) continue;
    addPing(name, jsonNum(m, "pos", 0.0), by, jsonStr(m, "color"), false, jsonStr(m, "from"));
    logEvent("ping_received", {{"name", name}, {"by", by}},
             by.empty() ? "ping \"" + name + "\"" : by + " pinged \"" + name + "\"");
  }
}

// The "ReaMesh: Ping" action: the same ping as the HUD's button, under the
// sender's profile name. Outside a session it does nothing.
static void pingFromAction() {
  if (g_mode != Mode::Hosting && g_mode != Mode::ClientActive) return;
  std::string name = jsonStr(selfPeerEntry(), "name");
  sharePing(name.empty() ? std::string("Ping") : name);
}

static void stopFollowing();

// A ping's "jump there": move the edit cursor and scroll the arrange view to
// it (a rolling transport follows, like click-to-follow). It ends following,
// which would pull the view back.
static void jumpTo(double pos) {
  if (g_mode != Mode::Hosting && g_mode != Mode::ClientActive) return;
  if (!std::isfinite(pos) || pos < 0) return;
  stopFollowing();
  SetEditCurPos(pos, true, true);
  UpdateArrange();
  // To a ping: its line shows once more, which may have been out of view.
  const auto there = [pos](const Ping& p) { return std::fabs(p.pos - pos) < 1e-9; };
  if (const auto it = std::find_if(g_pings.rbegin(), g_pings.rend(), there); it != g_pings.rend()) showPingLine(*it);
  else if (g_lastPeerPing && there(*g_lastPeerPing)) showPingLine(*g_lastPeerPing);
  else if (g_lastOwnPing && there(*g_lastOwnPing)) showPingLine(*g_lastOwnPing);
}

// The app's "Open in REAPER" for a joined or saved copy. Only a project file
// whose folder carries ReaMesh's link sidecar (a copy this machine received),
// and only outside a session, where switching the active project would turn
// it into the shared one. A tab that already has it just comes to the front;
// otherwise it opens in a tab of its own, leaving the current one alone.
static void restoreOpenedOriginals(const fs::path& dir);

// The tab that has this project file open, null when none does.
static ReaProject* tabWithFile(const fs::path& file) {
  for (int i = 0;; ++i) {
    char buf[4096] = {0};
    ReaProject* proj = EnumProjects(i, buf, sizeof(buf));
    std::error_code ec;
    if (!proj || (buf[0] && fs::equivalent(fsPath(buf), file, ec))) return proj;
  }
}

// Whether opening a project in the active tab would take something away from the
// user: anything but an untouched, empty tab without a file.
static bool activeTabTaken() {
  return !currentProjectPath().empty() || CountTracks(nullptr) > 0 || IsProjectDirty(nullptr) != 0;
}

static void openProjectCopy(const std::string& path) {
  if (g_mode != Mode::Idle && g_mode != Mode::Browsing) {
    g_lastError = logEvent("open_in_session", json::object(),
                           "Leave the session before opening another project");
    return;
  }
  cursorStop();
  std::error_code ec;
  const fs::path file = fsPath(path);
  restoreOpenedOriginals(file.parent_path());
  std::string ext = fsUtf8(file.extension());
  std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return (char)tolower(c); });
  if (ext != ".rpp" || !fs::is_regular_file(file, ec) ||
      !fs::is_regular_file(file.parent_path() / ".reamesh-link.json", ec) ||
      fsUtf8(file.filename()) == kNoFxCopy) {
    g_lastError = logEvent("open_copy_failed", json::object(), "That project could not be opened");
    return;
  }
  if (ReaProject* open = tabWithFile(file)) {
    SelectProjectInstance(open);
    return;
  }
  if (activeTabTaken()) Main_OnCommand(40859, 0);  // New project tab
  Main_openProject(fsUtf8(file).c_str());
  g_groupNamesAt = -1;  // different project: the cached group names are stale
}

// A ping's "keep as marker": a normal project marker in the pinger's color,
// so it syncs to everyone like any other marker. An ordinary local edit, with
// an undo point of its own.
static void addMarkerAt(const std::string& rawName, double pos, const std::string& colorHex) {
  if (g_mode != Mode::Hosting && g_mode != Mode::ClientActive) return;
  if (!std::isfinite(pos) || pos < 0) return;
  std::string name = sanitizeMarkerName(rawName.c_str());
  // The "⚑ " prefix would opt it out of sync, the opposite of the point.
  while (isSharedMarkerName(name.c_str())) name.erase(0, sizeof(kSharedMarkerPrefix) - 1);
  // The name came from someone else's ping: never an action marker here (see
  // the marker actions note).
  name = guardMarkerName(clampUtf8(name, 200));
  AddProjectMarker2(nullptr, false, pos, 0, name.c_str(), -1, colorFromHex(colorHex));
  Undo_OnStateChange("ReaMesh: add marker");
  UpdateArrange();
}

// ---------- keyboard actions ----------
//
// What the REAMESH_* actions do beyond host/leave/ping. Each does nothing
// outside the state it makes sense in (no session, no ping yet, no app).

static bool inSession() {
  return (g_mode == Mode::Hosting || g_mode == Mode::ClientActive) && g_handle;
}

// Start following `pid` ("" stops). Following yourself means nothing.
static void followPeer(const std::string& pid) {
  if (pid.empty()) {
    stopFollowing();
  } else if (jsonStr(selfPeerEntry(), "id") != pid) {
    stopFollowing();
    g_followPeer = pid;
  }
}

// Everyone else in the session, in roster order.
static std::vector<std::string> otherPeerIds() {
  std::vector<std::string> ids;
  json peers = handleJson(reamesh_peers, json::array());
  if (!peers.is_array()) return ids;
  for (const auto& p : peers)
    if (p.is_object() && !jsonBool(p, "is_self", false) && !jsonStr(p, "id").empty())
      ids.push_back(jsonStr(p, "id"));
  return ids;
}

static std::string hostPeerId() {
  json peers = handleJson(reamesh_peers, json::array());
  if (peers.is_array())
    for (const auto& p : peers)
      if (p.is_object() && jsonBool(p, "is_owner", false) && !jsonBool(p, "is_self", false))
        return jsonStr(p, "id");
  return "";
}

static void followHostAction() {
  if (!inSession() || g_mode != Mode::ClientActive) return;
  const std::string host = hostPeerId();
  if (host.empty()) return;
  followPeer(g_followPeer == host ? "" : host);
}

// Whoever pinged last; a second press while following them stops.
static void followPingerAction() {
  if (!inSession() || !g_lastPeerPing || g_lastPeerPing->from.empty()) return;
  const std::string who = g_lastPeerPing->from;
  if (g_followPeer == who) {
    stopFollowing();
    return;
  }
  const auto ids = otherPeerIds();
  if (std::find(ids.begin(), ids.end(), who) != ids.end()) followPeer(who);
}

// Not following: the first person. Following someone: the one after them.
// Past the last one: stop, so pressing it through goes round once and ends.
static void followNextAction() {
  if (!inSession()) return;
  const auto ids = otherPeerIds();
  if (ids.empty()) {
    stopFollowing();
    return;
  }
  auto it = std::find(ids.begin(), ids.end(), g_followPeer);
  if (g_followPeer.empty() || it == ids.end()) {
    followPeer(ids.front());
  } else if (++it == ids.end()) {
    stopFollowing();
  } else {
    followPeer(*it);
  }
}

// The ping the jump/mark actions act on: the newest from someone else, else
// our own newest.
static const Ping* latestPing() {
  if (g_lastPeerPing) return &*g_lastPeerPing;
  if (g_lastOwnPing) return &*g_lastOwnPing;
  return nullptr;
}

static void jumpToPingAction() {
  if (const Ping* p = inSession() ? latestPing() : nullptr) jumpTo(p->pos);
}

// Same rule as the HUD, which hides its marker button for a view-only join
// and while media is still loading (the edit would only snap back).
static void markPingAction() {
  if (!inSession() || g_noFx || g_mediaLoading) return;
  const Ping* p = latestPing();
  if (!p) return;
  const std::string color = p->self ? jsonStr(selfPeerEntry(), "color") : p->color;
  addMarkerAt(p->name, p->pos, color);
}

// A one-off frame to every connected ReaMesh app; how many it reached.
static unsigned ctlEvent(const json& e) {
  return reamesh_ctl_event(dumpJson(e).c_str());
}

// The HUD is the app's window, so the app flips its own setting (and tells
// us the result back through set_hud). Without an app there is no HUD.
static void toggleHudAction() {
  if (ctlEvent({{"type", "action"}, {"action", "hud"}, {"show", !g_hudShown}}) > 0)
    g_hudShown = !g_hudShown;
}

// Others' cursors are drawn here, so flip them at once; the app keeps the
// setting, so it hears the new value and stores it.
static void toggleCursorsAction() {
  g_cursorsShown = !g_cursorsShown;
  cursor_overlay::setShowCursors(g_cursorsShown);
  ctlEvent({{"type", "action"}, {"action", "cursors"}, {"show", g_cursorsShown}});
}

// Hand a URL to the system (the ReaMesh app registers reamesh://). Never
// waits for it.
static void openUrl(const char* url) {
#ifdef _WIN32
  ShellExecuteA(nullptr, "open", url, nullptr, nullptr, SW_SHOWNORMAL);
#else
#ifdef __APPLE__
  const char* tool = "/usr/bin/open";
#else
  const char* tool = "xdg-open";
#endif
  char* argv[] = {const_cast<char*>(tool), const_cast<char*>(url), nullptr};
  pid_t pid = 0;
  if (posix_spawnp(&pid, tool, nullptr, nullptr, argv, environ) == 0)
    std::thread([pid] { waitpid(pid, nullptr, 0); }).detach();
#endif
}

// A running app brings its window forward; none connected means it isn't
// running, so start it through its URL scheme.
static void openAppAction() {
  if (ctlEvent({{"type", "action"}, {"action", "show"}}) == 0) openUrl("reamesh://open");
}

// Toolbar state of the toggle actions: 1/0, or -1 for the others.
static int toggleActionState(Act a) {
  switch (a) {
    case Act::FollowHost: {
      if (g_followPeer.empty()) return 0;
      return inSession() && g_followPeer == hostPeerId() ? 1 : 0;
    }
    case Act::FollowNext: return g_followPeer.empty() ? 0 : 1;
    case Act::Hud: return g_hudShown ? 1 : 0;
    case Act::Cursors: return g_cursorsShown ? 1 : 0;
    case Act::Notes: return g_notesShown ? 1 : 0;
    default: return -1;
  }
}

// REAPER asks before drawing a toolbar button or menu item; it only asks
// again when told something changed, which the timer does here.
static void refreshActionToggles() {
  for (size_t i = 0; i < (size_t)Act::Count; ++i) {
    const int state = toggleActionState((Act)i);
    if (state < 0 || state == g_actionToggleSent[i]) continue;
    g_actionToggleSent[i] = state;
    if (g_actionCmd[i]) RefreshToolbar2(0, g_actionCmd[i]);
  }
}

// Follow mode: mirror the followed peer's transport and view. Runs every
// timer tick (~30Hz) while a target is set, so the receiving end reacts to a
// beacon within one tick of it landing. The followed peer sees our beacon's
// `follow` field and switches to the fast beacon cadence (~100ms, see
// PRESENCE_FAST_INTERVAL in lib.rs), so play starts/stops and cursor moves
// mirror within ~150ms end to end. The beacon's play position is dated: the
// roster reports how long ago it landed (`age`) and the smoothed ping RTT, and
// while the target rolls both are added back so we seek to where their
// transport is *now*, not where it was when the beacon left. A local pause is
// overridden (it starts again: following means following), and only real
// drift (> kFollowDriftSec, at most once a second) re-seeks a rolling
// transport, since a re-seek is audible.
static void followMirrorSelection(const json& target);
static void followMirrorFx(const json& target);
static void followNoteUserView();
static void followTrackDrag();
static void followRememberView();

static void followTick() {
  if (g_followPeer.empty()) return;
  json peers = handleJson(reamesh_peers, json::array());
  const json* target = nullptr;
  if (peers.is_array())
    for (const auto& p : peers)
      if (p.is_object() && jsonStr(p, "id") == g_followPeer) {
        target = &p;
        break;
      }
  if (!target) {
    // The peer left (or went stale): stop following rather than freezing on
    // their last known state.
    g_followPeer.clear();
    g_followDrag = FollowDrag{};
    g_followView = FollowView{};
    activityEvent("follow_ended", json::object(), "you stopped following because they left the session");
    return;
  }
  followNoteUserView();
  const bool tPlaying = target->value("playing", false);
  const double tPlay = target->value("play", 0.0);
  const std::string tFocus = jsonStr(*target, "focus");
  const double tv0 = target->value("v0", 0.0), tv1 = target->value("v1", 0.0);
  const bool playing = (GetPlayState() & 1) != 0;
  // Where their transport should be by now: the beacon position plus the time
  // it has spent in flight (half the round trip) and sitting here (`age`).
  // Only meaningful while they roll; a stopped cursor doesn't age.
  const double ageSec = target->value("age", 0.0) / 1000.0;
  const double rttSec = target->value("rtt", 0.0) / 1000.0;
  const double tNow = tPlaying ? tPlay + ageSec + rttSec * 0.5 : tPlay;
  const auto now = std::chrono::steady_clock::now();

  if (GetPlayState() & 4) {
    // Recording here: the transport stays the user's until that is over.
  } else if (tPlaying && !playing) {
    // They are rolling and we are not (they just hit play, or the local user
    // tried to pause): jump to where they are now and roll.
    SetEditCurPos(tNow, true, true);
    Main_OnCommand(1007, 0);  // Transport: Play
    g_followLastSeek = now;
  } else if (!tPlaying && playing) {
    Main_OnCommand(1016, 0);  // Transport: Stop
    SetEditCurPos(tPlay, true, false);
  } else if (tPlaying && playing) {
    if (std::abs(GetPlayPosition() - tNow) > kFollowDriftSec &&
        now - g_followLastSeek > std::chrono::seconds(1)) {
      SetEditCurPos(tNow, false, true);
      g_followLastSeek = now;
    }
  } else if (g_followLastPlay < 0 || std::abs(tPlay - g_followLastPlay) > 1e-9) {
    // Both stopped: mirror their edit cursor as it moves.
    SetEditCurPos(tPlay, true, false);
  }
  g_followLastPlay = tPlay;

  if (!tFocus.empty() && tFocus != g_followLastFocus) {
    if (MediaTrack* tr = findTrackByGuid(tFocus)) {
      SetOnlyTrackSelected(tr);
      Main_OnCommand(40913, 0);  // vertical scroll selected track into view
      g_followLastFocus = tFocus;  // only now: a track just added arrives after the beacon
    }
  }
  if (tv1 > tv0 &&
      (std::abs(tv0 - g_followV0) > 1e-6 || std::abs(tv1 - g_followV1) > 1e-6)) {
    double ns = tv0, ne = tv1;
    GetSet_ArrangeView2(nullptr, true, 0, 0, &ns, &ne);
    g_followV0 = tv0;
    g_followV1 = tv1;
  }
  followMirrorSelection(*target);
  followMirrorFx(*target);
  followTrackDrag();
  followRememberView();
}

// Mirror the followed peer's item selection: their beacon carries the GUIDs
// of the items they have selected, so what they are about to edit is what
// the follower sees highlighted. Applied only when the list changes (the
// follower's own clicks stand until the followed peer selects again), and
// only for items that exist locally: a GUID the follower doesn't have yet
// (media still streaming in, an item deferred on missing media) is skipped.
// Selection is per-user state and never captured, so this can't sync back.
static void followMirrorSelection(const json& target) {
  const json* sel = target.contains("sel") && target["sel"].is_array() ? &target["sel"] : nullptr;
  std::string key;
  if (sel)
    for (const auto& g : *sel)
      if (g.is_string()) key += g.get<std::string>() + '\n';
  if (key == g_followLastSel) return;
  g_followLastSel = key;
  std::unordered_set<std::string> want;
  if (sel)
    for (const auto& g : *sel)
      if (g.is_string()) want.insert(g.get<std::string>());
  freezeUI();
  const int n = CountMediaItems(nullptr);
  for (int i = 0; i < n; ++i) {
    MediaItem* item = GetMediaItem(nullptr, i);
    SetMediaItemSelected(item, want.count(itemGuid(item)) > 0);
  }
  thawUI();
  UpdateArrange();
}

static FollowFx parseFollowFx(const json& fx) {
  FollowFx f;
  if (!fx.is_object()) return f;
  f.track = jsonStr(fx, "track");
  if (f.track.empty()) return f;
  f.item = jsonStr(fx, "item");
  // Clamped, not cast: peer-supplied (input FX indices sit at 0x1000000+).
  f.take = fx.contains("take") && fx["take"].is_number_integer()
               ? clampToInt(fx["take"].get<double>(), 0, 1 << 20, 0)
               : 0;
  f.fx = fx.contains("fx") && fx["fx"].is_number_integer()
             ? clampToInt(fx["fx"].get<double>(), 0, 1 << 26, 0)
             : 0;
  f.flt = fx.contains("float") && fx["float"].is_boolean() && fx["float"].get<bool>();
  f.valid = f.take >= 0 && f.fx >= 0;
  return f;
}

// Show (open the chain window on that effect, or float it) or hide the FX
// window a beacon describes. Returns whether the target FX resolved locally.
// A plain index is bounds-checked against the local chain; an index carrying
// REAPER's input-FX / container bits is passed through as REAPER encodes it.
static bool followFxShow(const FollowFx& f, bool show) {
  if (!f.valid) return false;
  const bool plain = (f.fx & 0x3000000) == 0;
  const int flag = show ? (f.flt ? 3 : 1) : (f.flt ? 2 : 0);
  MediaTrack* tr = findTrackByGuid(f.track);
  if (!tr) return false;
  if (f.item.empty()) {
    if (plain && f.fx >= TrackFX_GetCount(tr)) return false;
    TrackFX_Show(tr, f.fx, flag);
    return true;
  }
  MediaItem* item = findItemByGuid(f.item);
  if (!item) return false;
  MediaItem_Take* take = GetMediaItemTake(item, f.take);
  if (!take) return false;
  if (plain && f.fx >= TakeFX_GetCount(take)) return false;
  TakeFX_Show(take, f.fx, flag);
  return true;
}

// Mirror the FX window the followed peer is editing in (their beacon's `fx`:
// the focused FX, whether it sits in the chain window or floats). Opening the
// same effect here shows *what* they are working on, not just where. When
// they switch effects inside one chain window the local chain window just
// selects the new effect (no close/reopen flicker); a move to another
// track/take or to a floating window closes what follow mode opened first,
// and a beacon without `fx` (they closed the window) closes it too. A no-FX
// join has no effects to show, so it only ever mirrors the selection.
static void followMirrorFx(const json& target) {
  const json fx = target.contains("fx") && target["fx"].is_object() ? target["fx"] : json();
  const std::string key = fx.is_null() ? std::string() : dumpJson(fx);
  if (key == g_followLastFx || g_noFx) return;
  const FollowFx next = parseFollowFx(fx);
  const bool sameChain = next.valid && g_followFxOpen.valid && !next.flt && !g_followFxOpen.flt &&
                         next.track == g_followFxOpen.track && next.item == g_followFxOpen.item &&
                         next.take == g_followFxOpen.take;
  if (!sameChain) {
    followFxShow(g_followFxOpen, false);
    g_followFxOpen = FollowFx{};
  }
  // An effect they just added arrives after the beacon that names it: the
  // beacon counts as handled only once the effect was found.
  if (next.valid && !followFxShow(next, true)) return;
  g_followFxOpen = next;
  g_followLastFx = key;
}

static void stopFollowing() {
  g_followPeer.clear();
  g_followLastFocus.clear();
  g_followLastPlay = -1.0;
  g_followV0 = g_followV1 = 0.0;
  g_followLastSeek = {};
  g_followLastSel.clear();
  g_followLastFx.clear();
  g_followDrag = FollowDrag{};
  g_followView = FollowView{};
  // Whatever follow mode opened stays open: the user keeps the view they had
  // when they stopped, exactly like the track focus and arrange span do.
  g_followFxOpen = FollowFx{};
}

// Read a whole file as UTF-8 text ("" on failure).
static std::string readFileText(const std::string& path) {
  std::ifstream f(fsPath(path), std::ios::binary);
  if (!f) return "";
  return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

// The hosted session's meta: track count + the plugin inventory of the .rpp
// actually being served. Recomputed when that file changes (a mid-session
// save), so a late joiner's preview matches what they will download.
static void refreshSessionMeta(bool force) {
  if (g_mode != Mode::Hosting || !g_handle || g_sessionProjectPath.empty()) return;
  const auto now = std::chrono::steady_clock::now();
  if (!force && now - g_lastMetaCheck < std::chrono::seconds(2)) return;
  g_lastMetaCheck = now;
  std::error_code ec;
  const auto mtime = fs::last_write_time(fsPath(g_sessionProjectPath), ec);
  if (ec || (!force && mtime == g_metaRppMtime)) return;
  g_metaRppMtime = mtime;
  const std::string text = readFileText(g_sessionProjectPath);
  if (text.empty()) return;
  json plugins = json::array();
  for (const std::string& p : collectPlugins(text)) plugins.push_back(p);
  // `reaper` is this host's REAPER version: a joiner on a different one is
  // warned in the trust dialog (a newer host's project may not load faithfully).
  // `plugin_tracks` runs alongside `plugins`: how many tracks use each one, so
  // a joiner can tell a missing plugin on one track from one on most of them.
  const json meta = {{"v", 1},
                     {"tracks", CountTracks(nullptr)},
                     {"plugins", plugins},
                     {"plugin_tracks", collectPluginTracks(text)},
                     {"reaper", g_reaperVersion},
                     {"project", g_hostProjectId}};
  reamesh_set_session_meta(g_handle, dumpJson(meta).c_str());
}

// Compare the received .rpp against what the host's manifest claimed it loads.
// Null means the project is clean and may open immediately. Otherwise return
// {"extras":[names...],"listed":bool}. If `listed` is false, every
// plugin found counts as unlisted (a host must not dodge verification by
// simply omitting the claim).
static json verifyDownloadedPlugins(const std::string& path) {
  const std::string text = readFileText(path);
  if (text.empty())  // nothing to check: the user decides
    return json{{"extras", json::array()}, {"listed", false}, {"unreadable", true}};
  const std::vector<std::string> found = collectPlugins(text);
  if (found.empty()) return json();
  std::set<std::string> claimed;
  bool listed = false;
  if (g_handle) {
    char* raw = reamesh_session_meta(g_handle);
    const std::string metaStr = raw ? raw : "";
    reamesh_free_string(raw);
    const json meta = json::parse(metaStr, nullptr, false);
    if (meta.is_object() && meta.contains("plugins") && meta["plugins"].is_array()) {
      listed = true;
      for (const auto& p : meta["plugins"])
        if (p.is_string()) claimed.insert(p.get<std::string>());
    }
  }
  json extras = json::array();
  for (const std::string& f : found)
    if (!claimed.count(f)) extras.push_back(f);
  if (extras.empty()) return json();
  return json{{"extras", extras}, {"listed", listed}};
}

// The host's manifest meta names its REAPER version. A different one here is
// worth a line in the Activity feed (the trust dialog already warned before the
// join): state chunks are REAPER's own serialization, so a field written by a
// newer REAPER can come back changed from an older one. An old host that sends
// no version says nothing.
static void noteHostReaperMismatch() {
  if (!g_handle || g_reaperVersion.empty()) return;
  char* raw = reamesh_session_meta(g_handle);
  const json meta = json::parse(raw ? raw : "", nullptr, false);
  reamesh_free_string(raw);
  const std::string host = meta.is_object() ? jsonStr(meta, "reaper") : "";
  if (host.empty() || reaperVersionKey(host) == reaperVersionKey(g_reaperVersion)) return;
  logEvent("reaper_mismatch", {{"host", host}, {"local", g_reaperVersion}},
           "the host runs REAPER " + host + ", you run " + g_reaperVersion +
               ". Some edits may not sync cleanly");
}

// Whether the project on screen is this guest's downloaded copy and fit to go to
// disk. Never while REAPER unloads us (the user may just have answered "don't
// save"), a no-FX join (that is a stripped sibling), or while media is still
// loading (its items are empty stand-ins and would overwrite the real paths). The
// path check covers a project switch the tick hasn't seen yet, and an empty path
// would make REAPER ask for a file name.
static bool sessionCopySavable(Mode mode, bool unloading, bool noFx, bool loading,
                               const std::string& current, const std::string& session) {
  return mode == Mode::ClientActive && !unloading && !noFx && !loading && !current.empty() &&
         current == session;
}

// Whether REAPER can save over this file without asking. A file it can't write
// makes Main_SaveProject open its Save As dialog (read-only) or an error box
// (held by another program), and it writes a sibling first, hence the room for
// two.
static bool fileRewritable(const std::string& path) {
  std::error_code ec;
  const fs::path file = fsPath(path);
  const auto size = fs::file_size(file, ec);
  if (ec) return false;
  const fs::space_info sp = fs::space(file.parent_path(), ec);
  if (!ec && (uint64_t)sp.available < (uint64_t)size * 2 + (16ull << 20)) return false;
  return std::ofstream(file, std::ios::binary | std::ios::app).is_open();
}

// The real items behind the stand-ins that are left, so the project can be saved:
// their takes are offline until the files are there.
static void fillPlaceholders() {
  if (g_placeholders.empty()) return;
  g_applyingRemote = true;
  for (const std::vector<DeferredItem>* list : {&g_deferredItems, &g_failedItems})
    for (const DeferredItem& d : *list)
      if (g_placeholders.count(d.guid)) applyItem(d.guid, d.fields);
  g_applyingRemote = false;
}

// Bring the guest's copy on disk up to what the session ended with, so a later
// "save as" of that folder takes the session's state along.
static void saveSessionCopy() {
  const std::string path = currentProjectPath();
  if (!sessionCopySavable(g_mode, g_unloading, g_noFx, g_mediaLoading, path, g_sessionProjectPath))
    return;
  fillPlaceholders();
  if (!g_placeholders.empty()) {
    logEvent("copy_not_saved_media", json::object(),
             "couldn't update your copy of the project: the files of some items never arrived");
    return;
  }
  if (!fileRewritable(path)) {
    logEvent("copy_not_saved", json::object(),
             "couldn't update your copy of the project: the file is read-only or in use");
    return;
  }
  // The timer stands still in case REAPER shows anything after all (the disk
  // filling up in this very moment): a tick would run on a half-left session.
  g_applyingRemote = true;
  Main_SaveProject(nullptr, false);
  g_applyingRemote = false;
}

// The user's own version of a joined copy, set aside for the session's.
static void ownVersionKept(const json& st) {
  const std::string kept =
      fsUtf8((fsPath(jsonStr(st, "dir")) / fsPath(jsonStr(st, "kept_copy"))).make_preferred());
  logEvent("own_version_kept", {{"path", kept}},
           "your copy had changes the host doesn't have. It was kept as " + kept);
}

// Project files a session was left in before all of its media had landed.
static std::set<std::string> g_incompleteTabs;

// Tear the session down. `code`/`params`/`text` describe why as a structured
// log event (also flagged to the app as the error); empty text = silent.
static void leaveSession(const char* code, json params, const std::string& text) {
  // First of all, while it can still be sent. A note that is being written stays
  // open, its project does too; who leaves on purpose closes it before (cursorStop).
  cursor_overlay::settleNotes();
  notesProjectClosing();
  // Repaint any locked-item tints back to their real colors before we drop the
  // session, so the user's still-open project is never left with grey items
  // (and a later save can't persist the tint). Runs while still in-session so
  // the suppress + re-baseline is correct; it's a no-op when nothing is tinted.
  restoreAllItemTints();
  saveSessionCopy();  // after the tints: the real colors go to disk
  // Left while media was still landing: that tab holds empty stand-ins, and its
  // folder lacks files. It stays what it is (see `movableCopyTab`).
  if (g_mode == Mode::ClientActive) {
    if (!g_placeholders.empty() || g_mediaLoading)
      g_incompleteTabs.insert(g_sessionProjectPath);
    else
      g_incompleteTabs.erase(g_sessionProjectPath);
  }
  // What is on disk now is what this copy last agreed on with the session. Not on
  // the way in: a download that broke off agreed on nothing.
  if (g_handle && g_mode == Mode::ClientActive) reamesh_note_local_project(g_handle);
  const json join = g_mode == Mode::Downloading ? handleJson(reamesh_status, json::object()) : json::object();
  if (g_handle) {
    reamesh_shutdown(g_handle);
    g_handle = nullptr;
  }
  // The session's version was never opened, so the user's own takes its place again.
  if (const std::string kept = jsonStr(join, "kept_copy");
      !kept.empty() && !reamesh_put_back(jsonStr(join, "dir").c_str(), kept.c_str()))
    ownVersionKept(join);
  g_mode = Mode::Idle;
  g_redial.reset();
  g_hostFolderVars.reset();
  g_sessionProjectPath.clear();
  g_snapshot = Snapshot{};
  g_deferredItems.clear();
  g_failedItems.clear();
  g_deferredRecv.clear();
  g_placeholders.clear();
  g_caseAlias.clear();
  g_remoteEdits.clear();
  g_contested.clear();
  g_foreignSources.clear();
  g_peakJobs.clear();  // REAPER builds whatever is left on demand
  g_mediaLoading = false;
  g_downloadBackground = false;
  g_placeholdersGivenUp = false;
  g_placeholderGraceSince = {};
  g_laneMemory = LaneMemory{};  // lanes remembered from the session's marker list
  g_lastChangeCount = -1;
  g_groupNamesAt = -1;  // a new project invalidates the cached group names
  g_lastPeerCount = 0;
  g_lastReverts = 0;
  g_contestedReverts = 0;
  g_bootstrapSynced = false;
  stopFollowing();
  g_pendingVerify = json();
  g_pendingOpenPath.clear();
  // g_noFx deliberately survives a leave: an auto-rejoin must come back in the
  // same mode the user chose. A fresh host/join sets it explicitly.
  if (!text.empty()) g_lastError = logEvent(code, std::move(params), text);
}

// Start LAN session discovery (Idle -> Browsing). Idempotent while browsing.
static bool startBrowse() {
  if (g_mode == Mode::Browsing) return true;
  if (g_mode != Mode::Idle) return false;
  std::string staging = std::string(GetResourcePath()) + "/ReaMesh";
  std::error_code ec;
  for (fs::directory_iterator it(fsPath(staging), ec), end; !ec && it != end; it.increment(ec)) {
    std::error_code dec;
    if (it->is_directory(dec)) restoreOpenedOriginals(it->path());
  }
  // Every project open in this REAPER (all tabs), so the staging sweep can
  // never remove a downloaded copy that is still open here.
  std::string open;
  for (int i = 0;; ++i) {
    char buf[4096] = {0};
    if (!EnumProjects(i, buf, sizeof(buf))) break;
    if (buf[0]) {
      open += buf;
      open += '\n';
    }
  }
  g_handle = reamesh_join(staging.c_str(), open.c_str());
  if (!g_handle) {
    g_lastError = logEvent("browse_failed", json::object(), "could not start session discovery");
    return false;
  }
  g_mode = Mode::Browsing;
  g_lastError = json();
  logEvent("browsing", json::object(), "searching for sessions on the network");
  return true;
}

// What REAPER can say about the edits in a tab that never reached the disk.
enum class TabEdits { None, Unsaved, Unknown };

// IsProjectDirty answers 0 for every tab with 'undo/prompt to save' off, which is
// the undo memory preference at 0 MB. A setting that can't be read counts as off.
static bool undoPromptOff(const void* undoMaxMem, int size) {
  if (undoMaxMem && size == (int)sizeof(int)) return *static_cast<const int*>(undoMaxMem) <= 0;
  if (undoMaxMem && size == (int)sizeof(double)) return *static_cast<const double*>(undoMaxMem) <= 0;
  return true;
}

// With that off nothing tells an edited tab from an untouched one: the change
// count also moves on a mere click, and whether it moves at all then is not
// documented. So such a tab is treated as holding edits, and every path that asks
// has a way out: saving, staying where it is, or closing the tab.
static TabEdits tabEditsFrom(bool dirty, bool promptOff) {
  if (dirty) return TabEdits::Unsaved;
  return promptOff ? TabEdits::Unknown : TabEdits::None;
}

// Whether a joined session may open in place of the project in front. REAPER asks
// about unsaved changes there, but not when it can't tell (Unknown), and it would
// end a recording. A rejoin can start by itself, minutes after the user moved on to
// another project, so it never takes one away either.
static bool joinTakesFrontTab(bool ownTab, bool rejoin, TabEdits edits, int playState) {
  return !ownTab && !rejoin && edits != TabEdits::Unknown && !(playState & 4);
}

static TabEdits tabEdits(ReaProject* proj) {
  int size = 0;
  const void* undoMaxMem = get_config_var("undomaxmem", &size);
  return tabEditsFrom(IsProjectDirty(proj) != 0, undoPromptOff(undoMaxMem, size));
}

// What REAPER may hold of a project in this folder that never reached the disk.
// The core can only compare files: opening the session's project in that tab would
// have REAPER offer to save those edits over what was just downloaded, or drop
// them without asking with the prompt off.
static TabEdits editsInFolder(const std::string& dir) {
  cursor_overlay::settleNotes();
  notesPull();  // a note is an edit too
  TabEdits found = TabEdits::None;
  for (int i = 0;; ++i) {
    char buf[4096] = {0};
    ReaProject* proj = EnumProjects(i, buf, sizeof(buf));
    if (!proj) return found;
    if (pathInsideDir(buf, dir).empty()) continue;
    const TabEdits edits = tabEdits(proj);
    if (edits == TabEdits::Unsaved) return edits;
    if (edits == TabEdits::Unknown) found = edits;
  }
}

// Why a linked folder can't change while one of its tabs may hold edits.
struct EditsRefusal {
  const char* code;
  const char* text;
};
static EditsRefusal editsRefusal(TabEdits edits) {
  if (edits == TabEdits::Unknown)
    return {"linked_copy_open",
            "with undo turned off REAPER can't tell whether your copy has unsaved changes. "
            "Save it and close its tab first"};
  return {"linked_copy_unsaved", "your copy has unsaved changes. Save them in REAPER first"};
}

// Whether two files hold the same bytes. One that can't be read matches nothing.
static bool filesIdentical(const std::string& a, const std::string& b) {
  std::error_code ea, eb;
  const auto sizeA = fs::file_size(fsPath(a), ea);
  const auto sizeB = fs::file_size(fsPath(b), eb);
  if (ea || eb || sizeA != sizeB) return false;
  std::ifstream fa(fsPath(a), std::ios::binary), fb(fsPath(b), std::ios::binary);
  if (!fa || !fb) return false;
  std::vector<char> ba(1 << 16), bb(1 << 16);
  while (fa && fb) {
    fa.read(ba.data(), (std::streamsize)ba.size());
    fb.read(bb.data(), (std::streamsize)bb.size());
    if (fa.gcount() != fb.gcount() || memcmp(ba.data(), bb.data(), (size_t)fa.gcount()) != 0)
      return false;
  }
  return fa.eof() && fb.eof() && !fa.bad() && !fb.bad();
}

// The folder of a joined copy by its name: a bare name, nothing else.
static std::string joinedCopyFolder(const std::string& name) {
  if (name.empty() || name[0] == '.' || name.find_first_of("/\\") != std::string::npos) return "";
  return std::string(GetResourcePath()) + "/ReaMesh/" + name;
}

// Where a project open from a joined copy's folder is in a "save as" of that
// folder, "" when it isn't in there or stays behind: the stripped sibling of a
// join without effects isn't copied, and opening the real project would load the
// plugins that join refused.
static std::string copyTabTarget(const std::string& tab, const std::string& from,
                                 const std::string& to) {
  const std::string rel = pathInsideDir(tab, from);
  if (rel.empty() || rel == kNoFxCopy || to.empty()) return "";
  return to + "/" + rel;
}

// A joined copy's tab may be saved or moved only with no session running here,
// which has its own claims on the open project, and if it isn't holding stand-ins
// for media that never landed: saving those would put empty sources in the file.
static bool movableCopyTab(const std::string& tab) {
  return (g_mode == Mode::Idle || g_mode == Mode::Browsing) && !g_incompleteTabs.count(tab);
}

// "Save as" takes along what is on screen: edits made in a joined copy's tab since
// the session have to reach its folder before that is copied.
static void flushCopyTabs(const std::string& name) {
  const std::string from = joinedCopyFolder(name);
  if (from.empty()) return;
  cursor_overlay::settleNotes();
  notesPull();
  for (int i = 0;; ++i) {
    char buf[4096] = {0};
    ReaProject* proj = EnumProjects(i, buf, sizeof(buf));
    if (!proj) return;
    if (copyTabTarget(buf, from, "/").empty() || !movableCopyTab(buf)) continue;
    if (tabEdits(proj) == TabEdits::None || !fileRewritable(buf)) continue;
    g_applyingRemote = true;  // same guard as saveSessionCopy
    Main_SaveProject(proj, false);
    g_applyingRemote = false;
  }
}

// What a finished "save as" means for one tab of the old folder. Reloading drops
// whatever the tab holds, so it goes over only with nothing on screen beyond its
// file and that file exactly what the copy has: the copy may have started before
// a save in REAPER, or before a flush held up by a dialog. A running transport is
// the user's to stop.
enum class CopyTabMove { Move, Differs, Playing };
static CopyTabMove copyTabMove(TabEdits edits, bool sameBytes, int playState) {
  if (edits != TabEdits::None || !sameBytes) return CopyTabMove::Differs;
  return playState != 0 ? CopyTabMove::Playing : CopyTabMove::Move;
}

// A "save as" of a joined copy is done: tabs of the old folder go over to the new
// one, so what the user does next ends up in the copy that stays. A tab that may
// hold something that copy doesn't, or that is playing, stays put and the user
// hears why. The active tab stays active.
static void moveTabsToCopy(const std::string& name, const std::string& to, bool linked) {
  const std::string from = joinedCopyFolder(name);
  if (from.empty() || to.empty()) return;
  cursorStop();
  ReaProject* active = EnumProjects(-1, nullptr, 0);
  int activeIndex = -1, moved = 0;
  bool differs = false, playing = false;
  for (int i = 0;; ++i) {
    char buf[4096] = {0};
    ReaProject* proj = EnumProjects(i, buf, sizeof(buf));
    if (!proj) break;
    if (proj == active) activeIndex = i;
    const std::string target = copyTabTarget(buf, from, to);
    std::error_code ec;
    if (target.empty() || !movableCopyTab(buf) || !fs::is_regular_file(fsPath(target), ec)) continue;
    const CopyTabMove move = copyTabMove(tabEdits(proj), filesIdentical(buf, target), GetPlayStateEx(proj));
    if (move != CopyTabMove::Move) {
      (move == CopyTabMove::Differs ? differs : playing) = true;
      continue;
    }
    g_applyingRemote = true;  // same guard as around every other open
    SelectProjectInstance(proj);
    Main_openProject(target.c_str());
    g_applyingRemote = false;
    char now[4096] = {0};
    if (ReaProject* tab = EnumProjects(i, now, sizeof(now))) {
      if (tab == EnumProjects(-1, nullptr, 0) && !pathInsideDir(now, to).empty()) ++moved;
    }
  }
  if (moved) {
    if (ReaProject* tab = activeIndex >= 0 ? EnumProjects(activeIndex, nullptr, 0) : nullptr)
      SelectProjectInstance(tab);
    g_groupNamesAt = -1;  // different project: the cached group names are stale
    logEvent("copy_opened", json::object(), "REAPER now has your saved copy open");
  }
  if (playing)
    g_lastError = logEvent("copy_not_opened_playing", json::object(),
                           "REAPER stays on the temporary copy because playback or recording is "
                           "under way. Your saved copy is ready to open");
  // Last: of the two, this is the one the user has to act on.
  if (differs)
    g_lastError = logEvent("copy_not_opened", json::object(),
                           "REAPER stays on the temporary copy: it may hold changes your saved "
                           "copy doesn't have. Save it as a copy again to keep them");
  // A way back into that session goes to the copy that stays from now on.
  const auto repoint = [&](LastSession& s) {
    if (linked && s.dest.empty() && !pathInsideDir(s.dir + "/x", from).empty()) s.dest = to;
  };
  if (g_lastSession) repoint(*g_lastSession);
  if (g_reconnect) repoint(*g_reconnect);
}

// Join a session (Browsing -> Downloading): one of the announced sessions by
// id, or (with a non-empty `ticket`) through a pasted invite ticket. For a
// ticket the Rust side dials the ticket's addresses and joins once the host's
// announce arrives over that connection; that is how a session outside
// mDNS/multicast reach (VPN, strict LAN) is joined. A `dest` is the folder of a
// linked copy, which then takes the download instead of a staging folder. An
// announced session is joined from `owner` only.
static bool joinSession(const std::string& sid, const std::string& owner,
                        const std::string& ticket,
                        const std::string& sname, const std::string& passphrase,
                        const std::string& dest, bool overwrite) {
  if (g_mode != Mode::Browsing || !g_handle) return false;
  if (!dest.empty()) {
    const TabEdits edits = editsInFolder(dest);
    if (edits != TabEdits::None) {
      const EditsRefusal why = editsRefusal(edits);
      g_lastError = logEvent(why.code, json::object(), why.text);
      return false;
    }
  }
  reamesh_set_join_dest(g_handle, dest.c_str(), overwrite);
  const bool ok = ticket.empty()
                      ? reamesh_join_session(g_handle, sid.c_str(), owner.c_str(), passphrase.c_str())
                      : reamesh_join_ticket(g_handle, ticket.c_str(), passphrase.c_str());
  if (!ok) {
    // Flagged as the error, not just logged: the app's join button is
    // fire-and-forget, so this is the only thing that tells the user why it
    // came back (a double-click on a join already under way is guarded on the
    // app side, so a refusal here is a genuine one).
    g_lastError =
        ticket.empty()
            ? logEvent("join_unavailable", {{"name", sname}},
                       "could not join \"" + sname + "\" (it may have just closed); try again")
            : logEvent("bad_ticket", json::object(),
                       "that invite link doesn't look valid. Copy it again from the host");
    reamesh_set_join_dest(g_handle, nullptr, false);
    return false;
  }
  // Rust resets its cumulative revert counter for the new session; match it
  // here so the first real override is detected as a delta rather than masked
  // by a count left over from a previous session (e.g. across an auto-rejoin).
  g_lastReverts = 0;
  g_mode = Mode::Downloading;
  g_lastError = json();
  g_joinPassphrase = passphrase;
  g_joinTicket = ticket;
  g_joinOwner = owner;
  g_joinDest = dest;
  logEvent("joining", {{"name", sname}}, "joining \"" + sname + "\". The project is downloading");
  return true;
}

// Where a way back into a session goes. A session's staging folder stays the same
// for the whole hosting run, so one the user kept since is where it would land, and
// that goes through the checks of a linked folder. Asked at the moment of the join:
// the keep mark is the app's, and may be set at any time. A kept folder that knows
// nothing of its project can't be checked: the core goes past it, as it does for
// any join that names no folder. So does a join without effects, a view-only copy
// that stays out of the user's folders, the one a "save as" repointed this to too.
static std::string wayBackDest(const LastSession& s, bool noFx) {
  if (noFx) return "";
  if (!s.dest.empty() || s.dir.empty()) return s.dest;
  std::error_code ec;
  const fs::path dir = fsPath(s.dir);
  if (!fs::exists(dir / ".reamesh-keep", ec) || !fs::exists(dir / ".reamesh-link.json", ec)) return "";
  return s.dir;
}

// Watch for that session again for a bounded window (Browsing only).
static void startReconnect(const LastSession& session) {
  Reconnect rc;
  static_cast<LastSession&>(rc) = session;
  rc.deadline = std::chrono::steady_clock::now() + std::chrono::seconds(45);
  logEvent("reconnecting", {{"name", rc.sessionName}},
           "connection to the host lost. Reconnecting to \"" + rc.sessionName + "\"");
  g_reconnect = std::move(rc);
}

// A view-only join (no plugins) asked to load the plugins after all: leave and
// come back to the same session with them, through the auto-rejoin path (a
// fresh swarm has to see the session's announce again, or re-dial its invite).
// The files are already here, so the download only checks them. The app asks
// the trust question first: from here on the host's plugins load.
static void loadPlugins() {
  if (g_mode != Mode::ClientActive || !g_noFx || !g_handle) return;
  char* raw = reamesh_status(g_handle);
  const json st = json::parse(raw ? raw : "{}", nullptr, false);
  reamesh_free_string(raw);
  if (!st.is_object()) return;
  Reconnect rc;
  rc.sessionId = jsonStr(st, "session_id");
  rc.sessionName = jsonStr(st, "session_name");
  if (rc.sessionName.empty()) rc.sessionName = "session";
  rc.passphrase = g_joinPassphrase;
  rc.ticket = g_joinTicket;
  rc.owner = g_joinOwner;
  rc.dir = jsonStr(st, "dir");
  if (rc.sessionId.empty() && rc.ticket.empty()) return;
  cursorStop();
  leaveSession("", json::object(), "");  // silent, and a view-only copy isn't saved
  g_noFx = false;
  if (!startBrowse()) {
    g_lastSession = static_cast<LastSession>(rc);
    g_lastError = logEvent("host_lost", json::object(), "lost the connection to the host");
    return;
  }
  rc.deadline = std::chrono::steady_clock::now() + std::chrono::seconds(45);
  logEvent("plugins_loading", {{"name", rc.sessionName}},
           "joining \"" + rc.sessionName + "\" again with plugins");
  g_lastSession = static_cast<LastSession>(rc);
  g_reconnect = std::move(rc);
}

// What the way back into the session this client is in takes.
static LastSession thisSession(const json& st) {
  LastSession session;
  session.sessionId = jsonStr(st, "session_id");
  session.sessionName = jsonStr(st, "session_name");
  if (session.sessionName.empty()) session.sessionName = "session";
  session.passphrase = g_joinPassphrase;
  session.ticket = g_joinTicket;
  session.owner = g_joinOwner;
  session.dest = g_joinDest;
  session.dir = jsonStr(st, "dir");
  return session;
}

// Recover from a host crash or network interruption. If the host returns, the
// session id remains valid and the staged download avoids duplicate transfers.
// Keep watching the lobby and reuse the passphrase for a bounded retry window.
static void beginReconnect(const json& st) {
  const LastSession session = thisSession(st);
  leaveSession("", json::object(), "");  // silent: this is not (yet) an error
  if (!session.sessionId.empty()) g_lastSession = session;
  if (session.sessionId.empty() || !startBrowse()) {
    g_lastError =
        logEvent("host_lost", json::object(), "lost the connection to the host");
    return;
  }
  startReconnect(session);
}

// Another project came to the front, which ends the session: its doc is bound to
// the shared project file. Leaving tidies up in the project in front (the tints,
// the notes, the copy on disk), so the session's own tab, if it is still open, is
// that one meanwhile. A guest may only have looked at something: the way back stays.
static void projectSwitched() {
  const LastSession session = g_mode == Mode::ClientActive
                                  ? thisSession(handleJson(reamesh_status, json::object()))
                                  : LastSession{};
  ReaProject* front = EnumProjects(-1, nullptr, 0);
  ReaProject* own = tabWithFile(fsPath(g_sessionProjectPath));
  if (own == front) own = nullptr;
  if (own) SelectProjectInstance(own);
  leaveSession("project_changed", json::object(), "project changed, so the session ended");
  if (own) SelectProjectInstance(front);
  if (!session.sessionId.empty()) g_lastSession = session;
}

// The question before another project, or quitting REAPER, ends the session.
// REAPER stands still while it is open, so nothing of ours may run meanwhile.
static bool g_askingToLeave = false;
// It was answered with yes for something that is about to happen.
static bool g_leaveAgreed = false;

// Its words, by what is about to happen. The app sends them in its language
// (set_ask_texts); these are for a REAPER no app has talked to yet.
struct LeaveTexts {
  leave_question::Text host{"Stop hosting the ReaMesh session?",
                            "Going to another project ends the session for everyone.", "Stay", "Stop hosting"};
  leave_question::Text guest{"Leave the ReaMesh session?", "Going to another project takes you out of the session.",
                             "Stay", "Leave session"};
  leave_question::Text hostQuit{"Stop hosting and quit REAPER?",
                                "If you quit, the ReaMesh session ends for everyone.", "Stay", "Stop hosting"};
  leave_question::Text guestQuit{"Leave the session and quit REAPER?",
                                 "If you quit, you leave the ReaMesh session. The others can carry on.", "Stay",
                                 "Leave session"};
};
static LeaveTexts g_leaveTexts;

// From the app: {"stay", "host": {"title","body","leave"}, "guest", "host_quit",
// "guest_quit"}. A text that is missing or empty stays as it was.
static LeaveTexts readLeaveTexts(const json& cmd, LeaveTexts texts) {
  const std::string stay = cleanLine(jsonStr(cmd, "stay"), 60);
  const auto read = [&](const char* key, leave_question::Text& out) {
    if (!stay.empty()) out.stay = stay;
    const auto it = cmd.find(key);
    if (it == cmd.end() || !it->is_object()) return;
    const auto take = [&](const char* name, size_t max, std::string& to) {
      if (std::string s = cleanLine(jsonStr(*it, name), max); !s.empty()) to = std::move(s);
    };
    take("title", 200, out.title);
    take("body", 400, out.body);
    take("leave", 60, out.leave);
  };
  read("host", texts.host);
  read("guest", texts.guest);
  read("host_quit", texts.hostQuit);
  read("guest_quit", texts.guestQuit);
  return texts;
}

static bool agreesToLeave(bool quitting = false) {
  const bool hosting = g_mode == Mode::Hosting;
  const leave_question::Text text = quitting ? (hosting ? g_leaveTexts.hostQuit : g_leaveTexts.guestQuit)
                                             : (hosting ? g_leaveTexts.host : g_leaveTexts.guest);
  g_askingToLeave = true;
  reamesh_set_asking(true);  // or the others would read "REAPER isn't responding"
  const bool leave = leave_question::ask(GetMainHwnd(), text);
  reamesh_set_asking(false);
  g_askingToLeave = false;
  return leave;
}

// Before REAPER quits. False: it keeps running. A yes holds while REAPER asks
// about unsaved changes, and is gone once that was cancelled.
static bool mayQuit() {
  if (g_askingToLeave) return false;
  if (!g_leaveAgreed && inSession()) g_leaveAgreed = agreesToLeave(true);
  return g_leaveAgreed || !inSession();
}

// Before an action that leaves the session's project. False: it must not run.
static bool mayLeaveProject() {
  if (g_askingToLeave) return false;
  if (g_leaveAgreed || !inSession() || currentProjectPath() != g_sessionProjectPath) return true;
  g_leaveAgreed = agreesToLeave();
  return g_leaveAgreed;
}

// Another tab came to the front, by a click, a shortcut or a script: back to the
// session's, and ask. A project that was closed or replaced can't be brought back.
static bool staysInSession() {
  if (std::exchange(g_leaveAgreed, false)) return false;
  ReaProject* front = EnumProjects(-1, nullptr, 0);
  ReaProject* own = tabWithFile(fsPath(g_sessionProjectPath));
  if (!own || own == front) return false;
  SelectProjectInstance(own);
  if (!agreesToLeave()) return true;
  SelectProjectInstance(front);
  return false;
}

// The session ended under us (status "ended"). A vanished host triggers an
// automatic rejoin attempt; everything else sends the user back to the lobby
// with a message that says why. Being kicked or banned is never retried:
// the host asked us to go (a kicked user can still rejoin by hand).
static void onSessionEnded(const json& st) {
  const std::string why = jsonStr(st, "end_reason");
  if (why != "host_lost") g_lastSession.reset();  // a rejoin in progress ends here too
  if (why == "host_lost") beginReconnect(st);
  else if (why == "kicked")
    leaveSession("kicked", json::object(), "the host removed you from the session");
  else if (why == "banned")
    leaveSession("banned", {{"minutes", 30}},
                 "the host blocked you from this session for 30 minutes");
  else leaveSession("host_ended", json::object(), "the host ended the session");
}

// A rejoin by invite didn't reach the host: try again while its time lasts.
static bool redialHost() {
  if (!g_redial || std::chrono::steady_clock::now() > g_redial->deadline) return false;
  Reconnect rc = std::move(*g_redial);
  leaveSession("", json::object(), "");  // silent: still reconnecting
  if (!startBrowse()) return true;       // which says why
  g_reconnect = std::move(rc);
  return true;
}

// Browsing-mode tick while an auto-rejoin is pending: rejoin as soon as the
// session is announced again, give up (back to the plain lobby) on deadline.
static void reconnectTick() {
  if (!g_reconnect) return;
  // Going back opens the host's version of the project and would end a recording.
  if (GetPlayState() & 4) {
    g_reconnect->deadline = std::chrono::steady_clock::now() + std::chrono::seconds(45);
    return;
  }
  if (std::chrono::steady_clock::now() > g_reconnect->deadline) {
    g_lastError = logEvent("reconnect_failed", {{"name", g_reconnect->sessionName}},
                           "could not reconnect to \"" + g_reconnect->sessionName + "\"");
    g_reconnect.reset();
    return;
  }
  // Ticket-joined session: the host is usually beyond mDNS reach, so its
  // announce will never show up here: re-dial the ticket instead. An attempt
  // that never reaches the host ends after a few seconds and is made again
  // (redialHost); a host that actually re-hosted has a new session id and
  // can't be auto-rejoined either way.
  if (!g_reconnect->ticket.empty()) {
    Reconnect rc = *g_reconnect;
    g_reconnect.reset();
    flushCopyTabs(fsUtf8(fsPath(rc.dir).filename()));
    if (joinSession("", "", rc.ticket, rc.sessionName, rc.passphrase, wayBackDest(rc, g_noFx), false))
      g_redial = std::move(rc);
    return;
  }
  json sessions = handleJson(reamesh_sessions, json::array());
  if (!sessions.is_array()) return;
  for (const auto& s : sessions) {
    if (s.is_object() && jsonStr(s, "session_id") == g_reconnect->sessionId &&
        jsonStr(s, "owner") == g_reconnect->owner) {
      Reconnect rc = *g_reconnect;
      g_reconnect.reset();
      // What the user did since the session ended has to be on disk, where the core
      // keeps it before the host's version takes its place.
      flushCopyTabs(fsUtf8(fsPath(rc.dir).filename()));
      joinSession(rc.sessionId, rc.owner, "", rc.sessionName, rc.passphrase,
                  wayBackDest(rc, g_noFx), false);
      return;
    }
  }
}

// Why `projDir` is a poor folder to host from, or "" when it is fine. Hosting
// walks the project folder with every subfolder to find the files the project
// uses, and REAPER records next to a project without a media path, so a
// project that shares its folder with everything else (saved straight onto
// the desktop, into Downloads, Documents or the home folder) makes hosting
// slow and that folder untidy. Judged by name, which is the same on disk on
// every language of macOS and Windows (only the displayed name is localized).
static std::string looseProjectFolder(const fs::path& projDir) {
  std::error_code ec;
  // A home folder: it holds a Desktop and a Documents folder.
  if (fs::is_directory(projDir / "Desktop", ec) && fs::is_directory(projDir / "Documents", ec))
    return "home";
  std::string name = fsUtf8(projDir.filename());
  std::transform(name.begin(), name.end(), name.begin(),
                 [](unsigned char c) { return (char)tolower(c); });
  if (name == "desktop") return "desktop";
  if (name == "downloads") return "downloads";
  if (name == "documents") return "documents";
  // Any other folder crowded with files (a project of its own rarely holds
  // more than a few thousand, peaks and backups not counted). The walk stops
  // at the limit, so a huge folder costs no more than a full one.
  constexpr int kCrowded = 4000;
  int files = 0;
  fs::recursive_directory_iterator it(projDir, fs::directory_options::skip_permission_denied, ec),
      end;
  for (; !ec && it != end && files <= kCrowded; it.increment(ec)) {
    const std::string fname = fsUtf8(it->path().filename());
    if (!fname.empty() && fname[0] == '.') {
      if (it->is_directory(ec)) it.disable_recursion_pending();
      continue;
    }
    if (it->is_regular_file(ec)) ++files;
  }
  return files > kCrowded ? "crowded" : "";
}

// What hosting would silently do to this machine, computed BEFORE the host
// starts: internalizeExternalMedia will copy every out-of-project source into
// the project folder (potentially tens of GB, with no free-space check), and a
// project inside a cloud-synced folder means the sync client will fight the
// session over the very files peers are transferring. Null = nothing to warn
// about; otherwise {files,bytes,free,free_known,cloud,enough,loose,folder} for
// the app's confirm dialog (`loose`: looseProjectFolder; `folder`: where the
// copies go, project-relative, "" = next to the project file).
static json hostPrecheck() {
  const std::string path = currentProjectPath();
  if (path.empty()) return json();  // nothing saved, so no folder to look at
  const fs::path projDir = fsPath(path).parent_path();

  // External media that hosting would copy in (dedup by source path).
  std::set<std::string> seen;
  uint64_t bytes = 0;
  int count = 0;
  const int n = CountMediaItems(nullptr);
  for (int i = 0; i < n; ++i) {
    MediaItem* item = GetMediaItem(nullptr, i);
    for (int t = 0, nt = CountTakes(item); t < nt; ++t) {
      const std::string fn = takeSourceFile(GetMediaItemTake(item, t));
      if (fn.empty()) continue;
      std::error_code ec;
      const fs::path source = fsPath(fn);
      const fs::path rel = fs::relative(source, projDir, ec);
      const bool outside = !rel.empty() && *rel.begin() == fs::path("..");
      if (!ec && !rel.empty() && !outside) continue;  // already inside
      if (!seen.insert(fn).second) continue;
      ++count;
      std::error_code sec;
      const auto sz = fs::file_size(source, sec);
      if (!sec) bytes += (uint64_t)sz;
    }
  }

  // Cloud-synced folders by their well-known path fragments.
  std::string lower = fsUtf8(projDir);
  std::transform(lower.begin(), lower.end(), lower.begin(),
                 [](unsigned char c) { return (char)tolower(c); });
  const bool cloud = lower.find("dropbox") != std::string::npos ||
                     lower.find("onedrive") != std::string::npos ||
                     lower.find("google drive") != std::string::npos ||
                     lower.find("googledrive") != std::string::npos ||
                     lower.find("com~apple~clouddocs") != std::string::npos ||
                     lower.find("mobile documents") != std::string::npos ||
                     lower.find("icloud") != std::string::npos;
  const std::string loose = looseProjectFolder(projDir);
  if (count == 0 && !cloud && loose.empty()) return json();

  std::error_code ec;
  const fs::space_info sp = fs::space(projDir, ec);
  const uint64_t freeB = ec ? 0 : (uint64_t)sp.available;
  // Reserve 256 MiB of free space beyond the media copy size.
  const bool enough = ec ? true : bytes + (256ull << 20) <= freeB;
  return json{{"files", count},
              {"bytes", bytes},
              {"free", freeB},
              {"free_known", !ec},
              {"cloud", cloud},
              {"enough", enough},
              {"loose", loose},
              {"folder", count > 0 ? mediaCopyFolderLabel(projDir) : std::string()}};
}

// Hosting shares the project file, so an untitled project has to get one first:
// REAPER's Save As, which blocks here until it closes. The timer stands still
// meanwhile, the same guard as around Main_openProject, since a tick in the
// middle could dispatch a second host on top of the dialog. False = cancelled.
static bool ensureProjectSaved() {
  if (!currentProjectPath().empty()) return true;
  g_applyingRemote = true;
  Main_SaveProject(nullptr, true);
  g_applyingRemote = false;
  if (!currentProjectPath().empty()) return true;
  ++g_hostAborted;
  return false;
}

// The id a guest's linked copy recognizes this project by, kept in the project
// itself so it survives a re-host, a restart and a move. A guest's own copy of the
// file carries it too, which does no harm: a link matches id and host together.
// Its notes know their authors by it.
static std::string lastingProjectId() {
  const std::string id = notesBeforeHosting();
  SetProjExtState(nullptr, "ReaMesh", "project_id", id.c_str());
  return id;
}

static void onHost(const std::string& passphrase) {
  if (g_mode == Mode::Hosting) return;
  // Before leaving the Lobby: a cancelled Save As changes nothing.
  if (!ensureProjectSaved()) return;
  g_reconnect.reset();
  g_lastSession.reset();
  cursorStop();
  if (g_mode != Mode::Idle) leaveSession("left", json::object(), "left previous session");
  g_noFx = false;  // hosting is always a full, read-write session

  const std::string path = currentProjectPath();
  g_hostProjectId = lastingProjectId();  // before the save, so it is in the file
  Main_SaveProject(nullptr, false);  // share what's on screen, not a stale file

  size_t slash = path.find_last_of("/\\");
  std::string dir = (slash != std::string::npos) ? path.substr(0, slash) : ".";
  std::string file = (slash != std::string::npos) ? path.substr(slash + 1) : path;
  std::string name = fileStem(file);

  g_handle = reamesh_host(name.c_str(), dir.c_str(), file.c_str(), passphrase.c_str());
  if (!g_handle) {
    g_lastError = logEvent("host_failed", json::object(), "could not start hosting");
    return;
  }
  g_mode = Mode::Hosting;
  g_hostFolderVars = folderVarsNow();
  g_bootstrapSynced = true;  // The owner is already the source of truth.
  muteActivity(std::chrono::seconds(6));
  g_lastError = json();
  g_sessionProjectPath = path;
  g_snapshot = Snapshot{};
  g_itemTints.clear();  // fresh session: no carried-over lock tints
  g_laneMemory = LaneMemory{};
  g_lastChangeCount = -1;  // force a full capture; this seeds the shared doc
  g_lastCapture = {};
  g_lastFullScan = {};
  g_captureCost = {};  // new project: re-learn what a capture costs
  // Copies from a previous session may still finish (drained harmlessly by
  // path match); only the per-session verdicts reset.
  g_copyFailed.clear();
  g_itemsAwaitingCopy.clear();
  g_lastPeerCount = 0;
  logEvent("hosting", {{"name", name}},
           passphrase.empty()
               ? "hosting \"" + name + "\". Sharing all files in " + dir
               : "hosting \"" + name + "\" with a passphrase. Sharing " + dir);
  // Inventory the served .rpp (track count + plugin list) so joiners see what
  // a join loads before downloading; kept fresh as the file changes.
  g_metaRppMtime = {};
  refreshSessionMeta(true);
}

static void onLeave() {
  g_reconnect.reset();  // a manual leave also cancels a pending auto-rejoin
  g_lastSession.reset();
  if (g_mode == Mode::Idle) return;
  cursorStop();
  leaveSession("left", json::object(), "left the session");
  g_lastError = json();  // user-initiated, nothing to flag in the app
}

// ---------- JSON helper ----------

static std::string jsonStr(const json& j, const char* key) {
  auto it = j.find(key);
  return (it != j.end() && it->is_string()) ? it->get<std::string>() : "";
}
// Typed reads of peer-authored JSON. nlohmann's value<T>() throws on a
// mismatched type, and nothing in the apply path may throw on REAPER's timer.
static bool jsonBool(const json& j, const char* key, bool dflt) {
  auto it = j.find(key);
  return (it != j.end() && it->is_boolean()) ? it->get<bool>() : dflt;
}
static double jsonNum(const json& j, const char* key, double dflt) {
  auto it = j.find(key);
  return (it != j.end() && it->is_number()) ? it->get<double>() : dflt;
}

// ---------- app control server ----------
//
// The Rust lib runs a localhost WebSocket server (reamesh_ctl_*) that the
// ReaMesh app connects to. The app's commands are queued there and
// drained here, on the main thread, where it is safe to drive the
// browse/host/join/leave paths; in return we push one composed state JSON
// (mode, session, people with names/colors, announced sessions, activity
// log) whenever it changes. The server itself never touches the session.

static const char* modeName() {
  switch (g_mode) {
    case Mode::Hosting: return "hosting";
    case Mode::Browsing: return "browsing";
    case Mode::Downloading: return "downloading";
    case Mode::ClientActive: return "client";
    case Mode::Idle: break;
  }
  return "idle";
}

static json handleJson(char* (*fn)(ReameshHandle*), const json& fallback) {
  if (!g_handle) return fallback;
  char* raw = fn(g_handle);
  json parsed = json::parse(raw ? raw : "", nullptr, false);
  reamesh_free_string(raw);
  return parsed.is_discarded() ? fallback : parsed;
}

// Click-to-follow moves this REAPER view to the peer's focused track and
// playhead position. Resolve presence again here so stale UI state cannot move
// the view to an old location.
static void revealPeer(const std::string& peerId) {
  if (peerId.empty()) return;
  json peers = handleJson(reamesh_peers, json::array());
  if (!peers.is_array()) return;
  std::string guid;
  double play = 0.0, pv0 = 0.0, pv1 = 0.0;
  bool havePlay = false;
  for (const auto& p : peers) {
    if (p.is_object() && jsonStr(p, "id") == peerId) {
      guid = jsonStr(p, "focus");
      if (p.contains("play") && p["play"].is_number()) {
        play = p["play"].get<double>();
        havePlay = true;
      }
      if (p.contains("v0") && p["v0"].is_number()) pv0 = p["v0"].get<double>();
      if (p.contains("v1") && p["v1"].is_number()) pv1 = p["v1"].get<double>();
      break;
    }
  }
  // Vertical: bring their focused track on-screen (if we can resolve it).
  // "Track: Vertical scroll selected tracks into view": non-activating, so it
  // never steals focus from REAPER (the overlay panel doesn't activate).
  if (MediaTrack* tr = guid.empty() ? nullptr : findTrackByGuid(guid)) {
    SetOnlyTrackSelected(tr);
    Main_OnCommand(40913, 0);
  }
  // Jump the edit cursor to where they are (their play cursor while rolling,
  // else their edit cursor); seekplay=true carries a rolling transport along,
  // so "follow" means follow, not just glance.
  if (havePlay) SetEditCurPos(play, false, true);
  // Horizontal: adopt the peer's own arrange-view span when their beacon
  // carries one: the follower lands with the same zoom and scroll they see.
  // Fallback (older peer, no view yet): keep our zoom and centre their cursor.
  if (pv1 > pv0) {
    double ns = pv0, ne = pv1;
    GetSet_ArrangeView2(nullptr, true, 0, 0, &ns, &ne);
  } else if (havePlay) {
    double t0 = 0, t1 = 0;
    GetSet_ArrangeView2(nullptr, false, 0, 0, &t0, &t1);
    const double span = t1 - t0;
    if (span > 0) {
      double ns = play - span / 2.0;
      if (ns < 0) ns = 0;
      double ne = ns + span;
      GetSet_ArrangeView2(nullptr, true, 0, 0, &ns, &ne);
    }
  }
  UpdateArrange();
}

// Host-side moderation from the app's roster: kick (they may rejoin at once)
// or ban (their device is kept out for 30 minutes; see reamesh_bans). The
// name is resolved before the call because the peer is gone from the roster
// the moment the core accepts it.
static void moderatePeer(const std::string& peerId, bool ban) {
  if (peerId.empty() || g_mode != Mode::Hosting || !g_handle) return;
  std::string name;
  json peers = handleJson(reamesh_peers, json::array());
  if (peers.is_array())
    for (const auto& p : peers)
      if (p.is_object() && jsonStr(p, "id") == peerId) name = jsonStr(p, "name");
  if (!reamesh_moderate(g_handle, peerId.c_str(), ban)) return;
  const std::string who = name.empty() ? "a guest" : name;
  if (ban)
    logEvent("peer_banned", {{"name", name}}, "blocked " + who + " for 30 minutes");
  else
    logEvent("peer_kicked", {{"name", name}}, "removed " + who + " from the session");
}

static void unbanPeer(const std::string& peerId) {
  if (peerId.empty()) return;
  std::string name;
  if (char* b = reamesh_bans()) {
    json bans = json::parse(b, nullptr, false);
    reamesh_free_string(b);
    if (bans.is_array())
      for (const auto& e : bans)
        if (e.is_object() && jsonStr(e, "id") == peerId) name = jsonStr(e, "name");
  }
  if (!reamesh_unban(peerId.c_str())) return;
  logEvent("peer_unbanned", {{"name", name}},
           "unblocked " + (name.empty() ? std::string("a guest") : name));
}

static void ctlDispatch(const json& cmd) {
  const std::string c = jsonStr(cmd, "cmd");
  const auto cmdBool = [&](const char* key) {
    return cmd.contains(key) && cmd[key].is_boolean() && cmd[key].get<bool>();
  };
  // Any explicit user action supersedes a pending auto-rejoin.
  if (c == "host" || c == "join" || c == "leave") g_reconnect.reset();
  if (c == "browse") {
    startBrowse();
  } else if (c == "host" || c == "host_relocate") {
    g_hostWarning = json();
    // First: the pre-check below has no folder to look at before the save.
    if (!ensureProjectSaved()) return;
    if (c == "host_relocate") {
      // The warning said the project shares its folder with everything else:
      // REAPER's Save As, where "Create subdirectory for project" moves it into
      // a folder of its own. Then the same checks as any first host, so a
      // cancelled dialog brings the warning straight back.
      g_applyingRemote = true;
      Main_SaveProject(nullptr, true);
      g_applyingRemote = false;
    }
    if (c == "host_relocate" || !cmdBool("confirm")) {
      // First pass: if hosting would copy external media in (or the project
      // lives in a cloud-synced folder), surface the numbers and wait for the
      // app's confirm instead of silently filling the disk.
      json w = hostPrecheck();
      if (!w.is_null()) {
        g_hostWarning = std::move(w);
        return;
      }
    }
    onHost(jsonStr(cmd, "passphrase"));
  } else if (c == "host_dismiss") {
    g_hostWarning = json();
  } else if (c == "join") {
    if (g_mode == Mode::Idle) startBrowse();
    const std::string name = jsonStr(cmd, "session_name");
    // "Join without effects": strictly view-only, every FX chain stripped.
    // Adopted only once the join is under way: a join refused because one is
    // already in progress must not flip the flag of the session it refused for.
    // Always a temporary copy, never a linked folder.
    const bool nofx = cmdBool("nofx");
    const std::string sid = jsonStr(cmd, "session_id");
    std::string owner;
    for (const auto& s : handleJson(reamesh_sessions, json::array()))
      if (s.is_object() && jsonStr(s, "session_id") == sid) owner = jsonStr(s, "owner");
    if (joinSession(sid, owner, jsonStr(cmd, "ticket"),
                    name.empty() ? "session" : name, jsonStr(cmd, "passphrase"),
                    nofx ? "" : jsonStr(cmd, "dest"), cmdBool("overwrite"))) {
      g_noFx = nofx;
      g_lastSession.reset();
    }
  } else if (c == "copy_flush") {
    cursorStop();
    flushCopyTabs(jsonStr(cmd, "dir"));
    g_copyFlushed = jsonNum(cmd, "seq", 0);  // answered in the next state frame
  } else if (c == "copy_saved") {
    moveTabsToCopy(jsonStr(cmd, "dir"), jsonStr(cmd, "to"), cmdBool("linked"));
  } else if (c == "reconnect_cancel") {
    // Stop retrying, stay in the Lobby; the session can still be retried by hand.
    if (g_reconnect) {
      g_reconnect.reset();
      g_lastError = logEvent("host_lost", json::object(), "lost the connection to the host");
    }
  } else if (c == "reconnect") {
    if (g_lastSession && !g_lastSession->refused && !g_reconnect &&
        (g_mode == Mode::Idle || g_mode == Mode::Browsing) && startBrowse()) {
      g_lastError = json();
      startReconnect(*g_lastSession);
    }
  } else if (c == "load_plugins") {
    loadPlugins();
  } else if (c == "open_confirm") {
    // The user read the "loads plugins that weren't listed" warning and chose
    // to continue: open the held-back download now.
    if (!g_pendingOpenPath.empty() && g_mode == Mode::Downloading)
      finishDownload(g_pendingOpenPath);
  } else if (c == "open_no_fx") {
    // Or to see it without them, like a join without effects. That is a view-only
    // copy, which stays out of the user's own folders.
    if (!g_pendingOpenPath.empty() && g_mode == Mode::Downloading && g_joinDest.empty()) {
      g_noFx = true;
      finishDownload(g_pendingOpenPath);
    }
  } else if (c == "open_project") {
    openProjectCopy(jsonStr(cmd, "path"));
  } else if (c == "retry_media") {
    retryMissingMedia();
  } else if (c == "share_marker") {
    sharePing(jsonStr(cmd, "name"));
  } else if (c == "jump_to") {
    jumpTo(jsonNum(cmd, "pos", -1.0));
  } else if (c == "add_marker") {
    addMarkerAt(jsonStr(cmd, "name"), jsonNum(cmd, "pos", -1.0), jsonStr(cmd, "color"));
  } else if (c == "kick" || c == "ban") {
    moderatePeer(jsonStr(cmd, "peer_id"), c == "ban");
  } else if (c == "unban") {
    unbanPeer(jsonStr(cmd, "peer_id"));
  } else if (c == "follow") {
    followPeer(jsonStr(cmd, "peer_id"));
  } else if (c == "check") {
    // Passphrase pre-check: verify with the owner BEFORE the app shows the
    // trust dialog or starts downloading. Stays in Browsing; the result rides
    // the status `probe` field. Never transitions the session. With a `ticket`
    // the check dials the ticket's host instead of an announced session.
    if (g_mode == Mode::Idle) startBrowse();
    if (g_handle && g_mode == Mode::Browsing) {
      std::string ticket = jsonStr(cmd, "ticket");
      if (!ticket.empty()) {
        reamesh_check_ticket(g_handle, ticket.c_str(), jsonStr(cmd, "passphrase").c_str());
      } else {
        reamesh_check_passphrase(g_handle, jsonStr(cmd, "session_id").c_str(),
                                 jsonStr(cmd, "passphrase").c_str());
      }
    }
  } else if (c == "hint") {
    // A nearby host's addresses, read by the app off its Bluetooth
    // advertisement: dial them so the host's signed lobby announce can arrive.
    // Only meaningful in the Lobby; the core filters to our own subnets and
    // rate-limits, and nothing shows up unless a real session answers.
    if (g_handle && g_mode == Mode::Browsing) {
      auto port = [&](const char* k) {
        const double p = jsonNum(cmd, k, 0);
        return (p >= 1 && p <= 65535) ? (int)p : 0;
      };
      json hint = {{"ips", cmd.contains("ips") && cmd["ips"].is_array() ? cmd["ips"] : json::array()},
                   {"tcp", port("tcp")},
                   {"quic", port("quic")}};
      reamesh_dial_hint(g_handle, dumpJson(hint).c_str());
    }
  } else if (c == "leave") {
    onLeave();
  } else if (c == "reveal_peer") {
    revealPeer(jsonStr(cmd, "peer_id"));
  } else if (c == "set_cursors") {
    // App settings: show other people's cursors, share our own.
    g_cursorsShown = jsonBool(cmd, "show", true);
    g_cursorShared = jsonBool(cmd, "share", true);
    cursor_overlay::setShowCursors(g_cursorsShown);
  } else if (c == "set_hud") {
    // App setting: the HUD window at all (for the toggle action's state).
    g_hudShown = jsonBool(cmd, "on", true);
  } else if (c == "set_join_tab") {
    // App setting: where the next joined session opens.
    g_joinOwnTab = jsonBool(cmd, "own", true);
  } else if (c == "set_ask_texts") {
    // The question before leaving a session, in the app's language.
    g_leaveTexts = readLeaveTexts(cmd, g_leaveTexts);
  } else if (c == "set_notes") {
    notesShownFromApp(jsonBool(cmd, "show", true));
  } else if (c == "note_begin") {
    stickNoteFromApp();
  } else if (c == "note_jump" || c == "note_edit") {
    jumpToNote(jsonStr(cmd, "id"), c == "note_edit");
  } else if (c == "note_move") {
    moveNoteHere(jsonStr(cmd, "id"));
  } else if (c == "note_move_back") {
    moveNoteBack(jsonStr(cmd, "id"));
  } else if (c == "set_media_folder") {
    // App setting: where media copied into the project goes (mediaCopyDir).
    // Applies to the next copy; what was copied before stays where it is.
    const std::string mode = jsonStr(cmd, "mode");
    g_mediaFolderMode = mode == "beside"   ? MediaFolderMode::Beside
                        : mode == "custom" ? MediaFolderMode::Custom
                                           : MediaFolderMode::Reaper;
    g_mediaFolderCustom = jsonStr(cmd, "folder");
  } else if (c == "set_tint") {
    // App overlay setting: whether to mark items someone else is editing (an
    // outline in the arrange layer, or the dark-grey tint where it can't draw).
    const bool on = cmd.contains("on") && cmd["on"].is_boolean() ? cmd["on"].get<bool>() : true;
    if (on != g_tintEnabled) {
      g_tintEnabled = on;
      // Turning it off: drop the grey at once (reconcileItemTints would catch up
      // next tick anyway, but this is immediate). Turning it on: the next tick's
      // reconcile re-applies whatever is still locked.
      if (!on) restoreAllItemTints();
    }
  }
}

// Compose the extension's state and publish it to the ReaMesh app when it
// changed. Kept apart from the command drain (ctlTick) so a long main-thread
// operation can publish an interim state on its own: openDownloadedProject
// does, right before Main_openProject blocks, without dispatching queued
// commands from inside itself: a `leave` landing there would tear the session
// down underneath the rest of that function.
static void ctlPublishState() {
  json state;
  // Each peer's beacon carries the GUID of the track they're focused on;
  // resolve it against THIS instance's tracks so the roster shows that track's
  // name, or a locally-correct 1-based number when it has none. The GUID is the
  // shared identity; the index is per-project, so the resolution must happen
  // here, never on the wire. The raw GUID is dropped from what the app sees.
  json peers = handleJson(reamesh_peers, json::array());
  if (peers.is_array()) {
    for (auto& p : peers) {
      if (!p.is_object()) continue;
      std::string guid = jsonStr(p, "focus");
      p.erase("focus");
      // The app never shows timeline positions, view spans or beacon ages;
      // keeping them would republish the whole state on every presence beacon
      // (ten a second for a followed peer) while someone scrolls or plays
      // (click-to-follow asks the extension directly via `reveal_peer`).
      // `follow`, `frozen` and `view` stay: the roster paints the "following
      // you", "REAPER isn't responding" and "view only" lines from them.
      p.erase("play");
      p.erase("v0");
      p.erase("v1");
      p.erase("playing");
      p.erase("age");
      p.erase("sel");
      p.erase("fx");
      p.erase("rec");
      if (guid.empty()) continue;
      if (MediaTrack* tr = findTrackByGuid(guid)) {
        int n = static_cast<int>(GetMediaTrackInfo_Value(tr, "IP_TRACKNUMBER"));
        if (n > 0) {
          p["track"] = n;
          p["track_name"] = trackStringAttr(tr, "P_NAME");  // "" when unnamed
        }
      }
    }
  }
  json st = handleJson(reamesh_status, json::object());
  // An edit of this user's just snapped back because someone else holds the
  // soft editing lock on that field. This fires for the client whose proposal
  // lost AND for the owner the lock bound (the host isn't privileged). Surface
  // a calm "X is editing <track>" notice plus a cumulative counter the app
  // toasts on the increase.
  long reverts = (st.contains("reverts") && st["reverts"].is_number_integer())
                     ? st["reverts"].get<long>()
                     : 0;
  if (g_mode == Mode::ClientActive || g_mode == Mode::Hosting) {
    if (reverts > g_lastReverts) {
      const long delta = reverts - g_lastReverts;
      // The status carries a tail of recent (section,id,by) snap-backs; the last
      // `delta` are new. Name the track and who is holding it.
      std::vector<std::pair<std::string, std::string>> events;  // (track, holder)
      std::vector<std::string> seenIds;
      if (st.contains("reverted") && st["reverted"].is_array()) {
        const json& rv = st["reverted"];
        const long start = std::max<long>(0, static_cast<long>(rv.size()) - delta);
        for (long i = start; i < static_cast<long>(rv.size()); ++i) {
          const json& e = rv[i];
          if (!e.is_object() || jsonStr(e, "section") != "tracks") continue;
          std::string id = jsonStr(e, "id");
          if (std::find(seenIds.begin(), seenIds.end(), id) != seenIds.end()) continue;
          seenIds.push_back(id);
          events.emplace_back(trackNameByGuid(id), peerNameById(peers, jsonStr(e, "by")));
        }
      }
      // Route through activityEvent so a burst on the same track collapses to
      // one notice (de-dupes identical text within a few seconds).
      if (events.empty()) {
        activityEvent("edit_locked", {{"count", delta}},
                      "that edit was undone because someone else is editing the same thing");
      } else {
        for (const auto& [nm, by] : events) {
          json params = json::object();
          if (!nm.empty()) params["track"] = nm;
          if (!by.empty()) params["by"] = by;
          std::string text =
              by.empty()
                  ? (nm.empty() ? "your edit snapped back"
                                : "your edit to " + nm + " snapped back")
                  : (nm.empty() ? by + " is editing this" : by + " is editing " + nm);
          activityEvent("edit_locked", params, text);
        }
      }
      g_lastReverts = reverts;
    }
    reverts += g_contestedReverts;  // and those told by tellContested
  } else {
    reverts = 0;
  }
  state["type"] = "state";
  state["mode"] = modeName();
  state["project"] = fileStem(currentProjectPath());
  // Full paths this REAPER is using, so the app's joined-projects list never
  // offers to trash one of them: every open project tab, the session's
  // project, and the folder a join is downloading into (before it is open).
  {
    json inUse = json::array();
    for (int i = 0;; ++i) {
      char buf[4096] = {0};
      if (!EnumProjects(i, buf, sizeof(buf))) break;
      if (buf[0]) inUse.push_back(std::string(buf));
    }
    if ((g_mode == Mode::Hosting || g_mode == Mode::ClientActive) && !g_sessionProjectPath.empty())
      inUse.push_back(g_sessionProjectPath);
    // The folder of this guest's copy: what the app can offer to save when the
    // session is over, and what it must not while the session is running.
    std::string sessionDir;
    if (g_mode == Mode::Downloading || g_mode == Mode::ClientActive) {
      sessionDir = jsonStr(st, "dir");
      if (!sessionDir.empty()) inUse.push_back(sessionDir);
    }
    state["in_use"] = std::move(inUse);
    state["session_dir"] = sessionDir;
    state["session_linked"] = !sessionDir.empty() && !g_joinDest.empty();
  }
  // This REAPER's version, for the app's host-version mismatch warning.
  state["reaper"] = g_reaperVersion;
  state["copy_flushed"] = g_copyFlushed;
  state["error"] = g_lastError;
  state["log"] = g_log;
  state["overridden"] = reverts;
  // Recent pings, for the HUD notice (see sharePing).
  state["pings"] = pingsJson();
  state["reconnecting"] = static_cast<bool>(g_reconnect);
  state["can_reconnect"] = g_lastSession.has_value() && !g_reconnect && !g_lastSession->refused;
  // What the normal join path needs to find that session again.
  state["last_join"] = g_lastSession ? json{{"session_id", g_lastSession->sessionId},
                                            {"ticket", g_lastSession->ticket}}
                                     : json();
  // Passphrase pre-check result ({session_id, ok|null} or null), passed through
  // so the Lobby can show "wrong password" inline without a session transition.
  state["probe"] = (st.contains("probe")) ? st["probe"] : json();
  state["state"] = jsonStr(st, "state");
  state["progress"] =
      (st.contains("progress") && st["progress"].is_number()) ? st["progress"].get<double>() : 0.0;
  // Byte counters behind the download progress; the app renders "412 MB /
  // 1.3 GB" plus a transfer rate from consecutive states.
  state["done_bytes"] = (st.contains("done_bytes") && st["done_bytes"].is_number())
                            ? st["done_bytes"].get<uint64_t>()
                            : 0;
  state["total_bytes"] = (st.contains("total_bytes") && st["total_bytes"].is_number())
                             ? st["total_bytes"].get<uint64_t>()
                             : 0;
  state["files_done"] = (st.contains("files_done") && st["files_done"].is_number())
                            ? st["files_done"].get<uint64_t>()
                            : 0;
  state["files_total"] = (st.contains("files_total") && st["files_total"].is_number())
                             ? st["files_total"].get<uint64_t>()
                             : 0;
  // Who sent pieces of the download in the last few seconds (peer ids).
  state["sources"] = (st.contains("sources") && st["sources"].is_array()) ? st["sources"] : json::array();
  // Relative path of the file currently being fetched, or "" outside a download.
  state["current_file"] = jsonStr(st, "current_file");
  state["opening"] = g_openingProject;
  std::string session = jsonStr(st, "session_name");
  if (session.empty() && !g_sessionProjectPath.empty()) session = fileStem(g_sessionProjectPath);
  state["session"] = session;
  // Invite ticket for the hosted session ("" while addresses are still being
  // learned, and always "" when not hosting): the app shows a copy control.
  std::string ticket;
  if (g_mode == Mode::Hosting && g_handle) {
    if (char* t = reamesh_session_ticket(g_handle)) {
      ticket = t;
      reamesh_free_string(t);
    }
  }
  state["ticket"] = ticket;
  // Live ban table ([{id,name,expires_at}]): process-global, so it is shown
  // (and revocable) whether or not a session is running right now.
  {
    json bans = json::array();
    if (char* b = reamesh_bans()) {
      json parsed = json::parse(b, nullptr, false);
      reamesh_free_string(b);
      if (parsed.is_array()) bans = std::move(parsed);
    }
    state["bans"] = std::move(bans);
  }
  // Pre-host media-copy warning ({files,bytes,free,cloud,enough} or null):
  // the app confirms before re-sending host with confirm:true.
  state["host_warning"] = g_hostWarning;
  state["host_aborted"] = g_hostAborted;
  // Post-download plugin verification ({extras,listed} or null): the app
  // confirms (open_confirm) or leaves; the open is held meanwhile.
  state["verify"] = g_pendingVerify;
  // This client joined without effects (view-only).
  state["nofx"] = g_noFx;
  // Progressive join: still receiving the project (media streaming in the
  // background and/or placeholder items waiting for it). Edits snap back
  // meanwhile; the byte/file counters above keep moving.
  state["loading"] = g_mediaLoading;
  state["placeholders"] = g_placeholders.size();
  // The HUD holds messages and notes back while a take is being recorded.
  state["recording"] = (GetPlayState() & 4) != 0;
  state["notes_draw"] = notesDrawn();
  // Outside a progressive join: items waiting for a file a peer just added, the
  // bytes on their way, and the items that gave up ({count, file} or null).
  state["waiting_media"] = waitingMediaCount(std::chrono::steady_clock::now());
  state["fetch_done"] = (st.contains("fetch_done") && st["fetch_done"].is_number())
                            ? st["fetch_done"].get<uint64_t>()
                            : 0;
  state["fetch_total"] = (st.contains("fetch_total") && st["fetch_total"].is_number())
                             ? st["fetch_total"].get<uint64_t>()
                             : 0;
  state["missing_media"] = missingMediaState(g_failedItems);
  // Files this guest brought in that the host is still missing: leaving now takes
  // them along.
  state["sending"] = (st.contains("sending") && st["sending"].is_number())
                         ? st["sending"].get<uint64_t>()
                         : 0;
  state["sessions"] = handleJson(reamesh_sessions, json::array());
  state["peers"] = std::move(peers);

  static std::string lastPublished;
  std::string out = dumpJson(state);
  if (out != lastPublished) {
    lastPublished = out;
    reamesh_ctl_publish(out.c_str());
  }
}

static void ctlTick() {
  // Alive beacon for the control server's watchdog: when this stops beating
  // (a modal REAPER dialog blocks the main thread), the server tells the app
  // "REAPER isn't responding" so a stuck Downloading/Lobby screen explains
  // itself instead of looking hung.
  reamesh_ctl_heartbeat();
  for (;;) {
    char* raw = reamesh_ctl_poll();
    if (!raw) break;
    json cmd = json::parse(raw, nullptr, false);
    reamesh_free_string(raw);
    if (cmd.is_object()) ctlDispatch(cmd);
  }
  ctlPublishState();
}

// ---------- timer ----------

// Sample the presence detail followers mirror: the selected item GUIDs (capped
// at kPresenceSelMax) and the FX window this user is editing in. The focused
// FX is REAPER's own notion (GetFocusedFX2: the FX whose window last had
// focus, as long as it is still open), reported as track GUID + raw FX index,
// or item GUID + take + index for a take FX, plus whether it floats or sits
// in the chain window. Master-track FX are out of scope like the master track
// itself. Rate-limited to the fast beacon cadence.
static void samplePresenceDetail() {
  const auto now = std::chrono::steady_clock::now();
  if (now - g_presSampled < std::chrono::milliseconds(100)) return;
  g_presSampled = now;

  json sel = json::array();
  const int n = CountSelectedMediaItems(nullptr);
  for (int i = 0; i < n && sel.size() < kPresenceSelMax; ++i)
    if (MediaItem* item = GetSelectedMediaItem(nullptr, i)) sel.push_back(itemGuid(item));
  g_presSel = std::move(sel);

  json fx;
  int trackNo = 0, itemNo = -1, fxNo = 0;
  const int what = GetFocusedFX2(&trackNo, &itemNo, &fxNo) & 3;
  if (what && trackNo > 0) {
    if (MediaTrack* tr = GetTrack(nullptr, trackNo - 1)) {
      if (what == 1) {
        fx = {{"track", trackGuid(tr)},
              {"fx", fxNo},
              {"float", TrackFX_GetFloatingWindow(tr, fxNo) != nullptr}};
      } else if (itemNo >= 0) {
        if (MediaItem* item = GetTrackMediaItem(tr, itemNo)) {
          // Take FX index: low word = FX index in the chain, high word = take.
          const int takeIdx = (fxNo >> 16) & 0xFFFF, idx = fxNo & 0xFFFF;
          if (MediaItem_Take* take = GetMediaItemTake(item, takeIdx))
            fx = {{"track", trackGuid(tr)},
                  {"item", itemGuid(item)},
                  {"take", takeIdx},
                  {"fx", idx},
                  {"float", TakeFX_GetFloatingWindow(take, idx) != nullptr}};
        }
      }
    }
  }
  g_presFx = std::move(fx);
}

// Publish the focused track GUID and current timeline position with the user's
// presence. Peers resolve the GUID against their own project. Track and item
// selections stay local state (never synced); item locks are shown with the
// local grey tint instead. The selected items and the open FX window do ride
// the beacon, but only so a *follower* can mirror them.
static void pushLocalPresence() {
  MediaTrack* focusTr = GetSelectedTrack(nullptr, 0);
  std::string focus = focusTr ? trackGuid(focusTr) : std::string();

  // "Where they are" on the timeline: the play cursor while the transport rolls,
  // otherwise the edit cursor.
  const bool playing = (GetPlayState() & 1) != 0;  // bit 0: playing
  const double play = playing ? GetPlayPosition() : GetCursorPosition();

  // The arrange-view span rides along so click-to-follow on a peer can adopt
  // this user's zoom + scroll, not just centre on their cursor.
  double v0 = 0, v1 = 0;
  GetSet_ArrangeView2(nullptr, false, 0, 0, &v0, &v1);

  // The selection + FX-window detail belongs to the shared project only: while
  // browsing or downloading, whatever is open is the user's previous project.
  if (g_mode == Mode::Hosting || g_mode == Mode::ClientActive) {
    samplePresenceDetail();
  } else {
    g_presSel = json::array();
    g_presFx = json();
    g_presSampled = {};
  }
  // A recording in progress: where it started and the tracks it records on,
  // so the others see the take grow before it exists for them.
  static bool recording = false;
  static double recStart = 0;
  json rec;
  if ((GetPlayState() & 4) && (g_mode == Mode::Hosting || g_mode == Mode::ClientActive)) {
    if (!recording) recStart = GetPlayPosition();
    recording = true;
    json tracks = json::array();
    for (int i = 0, n = CountTracks(nullptr); i < n && tracks.size() < 64; ++i) {
      MediaTrack* tr = GetTrack(nullptr, i);
      // Record mode 2 is "none": armed for monitoring only, nothing is written.
      if (GetMediaTrackInfo_Value(tr, "I_RECARM") != 0 && GetMediaTrackInfo_Value(tr, "I_RECMODE") != 2)
        tracks.push_back(trackGuid(tr));
    }
    if (!tracks.empty()) rec = {{"t0", recStart}, {"tracks", tracks}};
  } else {
    recording = false;
  }
  json p = {{"focus", focus}, {"play", play},          {"v0", v0},
            {"v1", v1},       {"playing", playing},    {"follow", g_followPeer},
            {"sel", g_presSel}, {"fx", g_presFx},
            // Joined without effects: rosters say this person only watches.
            {"view", g_noFx && g_mode == Mode::ClientActive},
            {"rec", rec}};
  // Deliberately UNCONDITIONAL (no change-gate): every call also proves the
  // main thread is alive, which is what keeps this peer's beacon from
  // reporting "frozen" while the user simply sits still.
  reamesh_set_presence(dumpJson(p).c_str());
}

// While REAPER opens a rewritten project file, the downloaded original waits
// beside it under a hidden name, which no manifest lists. The stand-in carries
// the original's modification time: if REAPER dies in between, that is how
// restoreOpenedOriginals knows the file is still the stand-in.
static constexpr const char* kOriginalPrefix = ".reamesh-original-";

static fs::path originalOf(const fs::path& file) {
  return file.parent_path() / fsPath(kOriginalPrefix + fsUtf8(file.filename()));
}

// Put `text` in the place of `file`, whole or not at all.
static bool swapInStandIn(const fs::path& file, const std::string& text) {
  const fs::path tmp = file.parent_path() / ".reamesh-open.tmp";
  const fs::path original = originalOf(file);
  std::error_code ec, ignored;
  const auto stamp = fs::last_write_time(file, ec);
  bool ok = !ec;
  if (ok) {
    std::ofstream o(tmp, std::ios::binary | std::ios::trunc);
    o << text;
    o.close();
    ok = static_cast<bool>(o);
  }
  if (ok) {
    fs::last_write_time(tmp, stamp, ec);
    if (!ec) fs::rename(file, original, ec);
    if (!ec) {
      fs::rename(tmp, file, ec);
      if (ec) fs::rename(original, file, ignored);
    }
    ok = !ec;
  }
  if (!ok) fs::remove(tmp, ignored);
  return ok;
}

static bool swapOriginalBack(const fs::path& file) {
  const fs::path original = originalOf(file);
  std::error_code ec;
  if (!fs::exists(original, ec)) return !ec;
  fs::rename(original, file, ec);
  return !ec;
}

// Originals left behind in `dir` by a REAPER that died while opening. A file
// saved or downloaded since is newer than its original and stays.
static void restoreOpenedOriginals(const fs::path& dir) {
  std::error_code ec;
  std::vector<fs::path> files;
  for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
    const std::string name = fsUtf8(it->path().filename());
    if (name.rfind(kOriginalPrefix, 0) == 0)
      files.push_back(dir / fsPath(name.substr(strlen(kOriginalPrefix))));
  }
  for (const fs::path& file : files) {
    std::error_code e1, e2, e3;
    const bool gone = !fs::exists(file, e1) && !e1;
    const auto a = fs::last_write_time(file, e2);
    const auto b = fs::last_write_time(originalOf(file), e3);
    if (gone || (!e2 && !e3 && a == b)) swapOriginalBack(file);
  }
}

static bool projectInFront(const std::string& path) {
  const std::string now = currentProjectPath();
  std::error_code ec;
  return now == path || fs::equivalent(fsPath(now), fsPath(path), ec);
}

// Whether REAPER has just opened this file. Cancel at its question about unsaved
// changes leaves the project that was in front, which is somebody's own: a session
// that went on with it would write the host's tracks and notes into it. So both have
// to say yes, the path, and that a project was loaded at all.
static bool projectOpened(const std::string& path) { return projectInFront(path) && projectLoaded(); }

// The tab the session's project opens in: the one that has it from an earlier
// join, with or without effects, else one of its own, so whatever the user has
// open stays as it is, unless they chose the tab in front.
struct SessionTab {
  ReaProject* before = nullptr;  // the tab in front until then
  bool added = false;
};

static SessionTab frontTabFor(const std::string& path, const std::string& original) {
  SessionTab tab{EnumProjects(-1, nullptr, 0)};
  const std::string known[] = {path, original, fsUtf8(fsPath(original).parent_path() / kNoFxCopy)};
  if (std::any_of(std::begin(known), std::end(known), projectInFront)) return tab;
  ReaProject* had = nullptr;
  for (const std::string& file : known)
    if (!had) had = tabWithFile(fsPath(file));
  if (had) {
    SelectProjectInstance(had);
  } else if (activeTabTaken() &&
             !joinTakesFrontTab(g_joinOwnTab, g_lastSession.has_value(), tabEdits(nullptr), GetPlayState())) {
    Main_OnCommand(40859, 0);  // New project tab
    tab.added = true;
  }
  return tab;
}

// Nothing was opened: back to what was in front, without the empty tab.
static void undoSessionTab(const SessionTab& tab) {
  if (EnumProjects(-1, nullptr, 0) == tab.before) return;
  if (tab.added && !activeTabTaken()) Main_OnCommand(40860, 0);  // Close current project tab
  SelectProjectInstance(tab.before);
}

// Open the finished download in REAPER (Downloading -> ClientActive). In
// no-FX mode a stripped sibling copy is written and opened instead: the
// downloaded original stays byte-identical so this peer can still serve it to
// other joiners (swarming hashes must keep matching the manifest).
static void openDownloadedProject(std::string path) {
  const std::string original = path;
  g_pendingVerify = json();
  g_pendingOpenPath.clear();
  // Progressive join: the download reported ready with media still streaming
  // (status.background). Items whose media isn't here yet open as empty
  // placeholders; see the g_placeholders notes.
  const json st = handleJson(reamesh_status, json::object());
  const bool progressive = jsonBool(st, "background", false);
  g_downloadBackground = progressive;
  g_placeholders.clear();
  g_placeholdersGivenUp = false;
  g_placeholderGraceSince = {};
  g_caseAlias.clear();
  std::string text = readFileText(path);
  const auto noStrippedCopy = [] {
    leaveSession("nofx_failed", json::object(),
                 "couldn't make the copy without plugins, so the project wasn't opened");
  };
  if (g_noFx && text.empty()) return noStrippedCopy();
  bool rewritten = false;
  if (!text.empty()) {
    // Media the project names in another case than the folder holds: REAPER
    // gets the folder's spelling, or it would report those files missing.
    bool respelled = false;
    std::string local = spellPathsForDisk(text, fsPath(path).parent_path(), &respelled);
    if (respelled) {
      text = std::move(local);
      rewritten = true;
    }
  }
  if (g_noFx && !text.empty()) {
    text = blankCodeSources(stripFxBlocks(text, /*takeFxOnly=*/false));
    rewritten = true;
  }
  if (progressive && !text.empty()) {
    const fs::path projDir = fsPath(path).parent_path();
    BlankResult r = blankMissingSources(text, [&](const std::string& f) {
      std::error_code ec;
      const fs::path fp = fsPath(f);
      return fs::exists(fp.is_absolute() ? fp : projDir / fp, ec);
    });
    if (!r.guids.empty()) {
      text = std::move(r.text);
      g_placeholders = std::move(r.guids);
      rewritten = true;
      logEvent("progressive_open", {{"count", g_placeholders.size()}},
               "opening the project now; " + std::to_string(g_placeholders.size()) +
                   " item(s) are waiting for their media");
    }
  }
  // What REAPER opens vs. what we keep on disk. The downloaded original must
  // stay byte-identical (this copy is served to other joiners and has to match
  // the manifest hashes), so a rewritten text goes to a sibling in no-FX mode
  // (where the project deliberately stays a view-only copy), and otherwise
  // (a progressive open, respelled media paths) is written over the real path
  // just for the duration of Main_openProject and restored right after:
  // REAPER reads the file once, and the project keeps its real name.
  bool restore = false;
  if (rewritten && g_noFx) {
    const fs::path stripped = fsPath(path).parent_path() / kNoFxCopy;
    std::ofstream o(stripped, std::ios::binary | std::ios::trunc);
    o << text;
    o.close();
    // Never the original instead: it loads every plugin the user said no to.
    if (!o) return noStrippedCopy();
    path = fsUtf8(stripped);
    logEvent("nofx_open", json::object(),
             "opening a view-only copy without effects. No third-party code is loaded");
  } else if (rewritten) {
    restore = swapInStandIn(fsPath(path), text);
    if (!restore) g_placeholders.clear();  // couldn't rewrite: REAPER opens the original as before
  }
  // Over its own older version, a note that is being written goes on afterwards.
  if (projectInFront(path)) holdNote();
  else cursorStop();
  logEvent("download_complete", json::object(), "download complete. Opening " + path);
  // Main_openProject blocks the main thread for seconds on a big project and
  // the next state publish only happens afterwards (mode=client): publish
  // the "opening" phase first so the app's stepper doesn't sit frozen on the
  // download bar meanwhile.
  g_openingProject = true;
  // Publish only (no command drain): a `leave` dispatched from here would tear
  // the session down underneath the rest of this function.
  ctlPublishState();
  g_applyingRemote = true;
  const SessionTab tab = frontTabFor(path, original);
  Main_openProject(path.c_str());
  if (restore && !swapOriginalBack(fsPath(path)))
    logEvent("copy_not_saved", json::object(),
             "couldn't update your copy of the project: the file is read-only or in use");
  if (!projectOpened(path)) {
    undoSessionTab(tab);
    g_applyingRemote = g_openingProject = false;
    leaveSession("open_copy_failed", json::object(), "the project was not opened, so you left the session");
    return;
  }
  // The loaded project IS the owner's state; baseline it so the load is
  // never diffed as a burst of local edits.
  g_groupNamesAt = -1;  // different project: the cached group names are stale
  g_snapshot = snapshotProject();
  g_lastChangeCount = GetProjectStateChangeCount(nullptr);
  g_itemTints.clear();  // fresh download: start with no lock tints
  g_captureCost = {};   // new project: re-learn what a capture costs
  g_copyFailed.clear();
  g_itemsAwaitingCopy.clear();
  // Everything this project loads came from the host, not from our user.
  g_foreignSources.clear();
  noteAllSourcesForeign();
  g_applyingRemote = false;
  g_openingProject = false;
  // Peak caches (.reapeaks) are deliberately not transferred, and REAPER
  // does not always rebuild them on its own (e.g. with a central peaks
  // folder, or "build peaks on the fly" off): items then render as flat
  // blocks. Queue the missing ones now; the build runs in the background.
  Main_OnCommand(40047, 0);  // Peaks: Build any missing peaks
  g_mode = Mode::ClientActive;
  g_redial.reset();
  g_lastSession.reset();  // back in, a rejoin included
  // Don't propose anything until the owner's authoritative state has applied
  // and re-baselined us; and don't narrate that settle (the whole project
  // arriving as one changeset) as a flurry of "a track was added" events.
  g_bootstrapSynced = false;
  g_clientActiveSince = std::chrono::steady_clock::now();
  g_mediaLoading = progressive || !g_placeholders.empty();
  muteActivity(std::chrono::seconds(6));
  g_sessionProjectPath = currentProjectPath();
  logEvent("connected", json::object(),
           g_noFx ? "connected without effects in view-only mode"
                  : "connected. You can edit live, but the session owner wins conflicts");
  noteHostReaperMismatch();
  if (!jsonStr(st, "kept_copy").empty()) ownVersionKept(st);
}

// A download is whole and its plugins are accepted. A linked copy changes only
// here, right before it opens: the old project stayed usable during the download,
// and opening over unsaved edits would have REAPER offer to save them on top of
// the new file. Saved edits are the core's to refuse.
static void finishDownload(std::string path) {
  const json st = handleJson(reamesh_status, json::object());
  if (jsonBool(st, "commit_pending", false)) {
    g_pendingVerify = json();
    g_pendingOpenPath.clear();
    const TabEdits edits = editsInFolder(g_joinDest);
    if (edits != TabEdits::None) {
      // The way back stays: once the user has dealt with it, the same check passes.
      const EditsRefusal why = editsRefusal(edits);
      leaveSession(why.code, json::object(), why.text);
      return;
    }
    // A refusal reaches pollDownload as a failed status on the next tick.
    if (!reamesh_commit_join(g_handle)) return;
  }
  openDownloadedProject(std::move(path));
}

static void pollDownload() {
  char* raw = reamesh_status(g_handle);
  std::string payload = raw ? raw : "{}";
  reamesh_free_string(raw);
  json st = json::parse(payload, nullptr, false);
  if (!st.is_object()) return;
  std::string state = st.value("state", "");

  if (state == "ready") {
    // Already holding for the user's verify answer: do nothing until the app
    // confirms (open_confirm) or the user leaves.
    if (!g_pendingOpenPath.empty()) return;
    // On the way back into a session: opening it would end a recording.
    if (g_lastSession && (GetPlayState() & 4)) return;
    std::string path = st.value("project_path", "");
    // In no-FX mode every chain is stripped before the open: nothing
    // third-party loads, so there is nothing to verify against the claim.
    if (!g_noFx) {
      // A linked copy's new project file still waits under its temp name.
      const std::string held = jsonStr(st, "verify_path");
      json verify = verifyDownloadedPlugins(held.empty() ? path : held);
      if (!verify.is_null()) {
        g_pendingOpenPath = path;
        g_pendingVerify = std::move(verify);
        g_pendingVerify["nofx"] = g_joinDest.empty();
        logEvent("verify_hold", {{"count", g_pendingVerify["extras"].size()}},
                 "the downloaded project uses plugins missing from the host's list. Waiting for you");
        return;
      }
    }
    finishDownload(path);
  } else if (state == "failed") {
    std::string msg = st.value("message", std::string("unknown error"));
    // Every routine failure gets a stable code so the app can render it in the
    // user's language. Without one, the raw English status text is spliced into
    // the localized sentence and a German user reads
    // "Beitritt fehlgeschlagen: manifest timeout". `join_failed` with a
    // {reason} stays as the last-resort fallback for anything genuinely
    // unexpected.
    const auto refused = [] {
      if (g_lastSession) g_lastSession->refused = true;
    };
    if (msg.find("your copy of the project has changed") != std::string::npos) {
      refused();
      leaveSession("local_copy_changed", json::object(),
                   "your copy of the project has changed since the last session");
    } else if (msg.find("linked folder not found") != std::string::npos) {
      refused();
      leaveSession("linked_copy_missing", json::object(), "couldn't find the folder of your copy");
    } else if (msg.find("linked folder holds something else") != std::string::npos) {
      refused();
      leaveSession("linked_copy_foreign", json::object(),
                   "the folder of your copy holds a different project");
    } else if (msg.find("a file of your copy is in use") != std::string::npos) {
      const size_t colon = msg.rfind(": ");
      const std::string file = colon == std::string::npos ? "" : msg.substr(colon + 2);
      leaveSession("linked_copy_busy", {{"file", file}},
                   file + " is still open. Close the project in REAPER and join again");
    } else if (msg.find("not enough disk space") != std::string::npos)
      leaveSession("disk_space", json::object(),
                   "not enough free disk space to download this project");
    else if (msg.find("project too large") != std::string::npos)
      leaveSession("project_too_large", json::object(),
                   "the project is too large to download");
    else if (msg.find("banned from this session") != std::string::npos)
      leaveSession("banned", {{"minutes", 30}},
                   "the host has blocked you from this session");
    else if (msg.find("version mismatch") != std::string::npos)
      leaveSession("version_mismatch", json::object(),
                   "the host runs a different ReaMesh version");
    else if (msg.find("could not prove the session passphrase") != std::string::npos)
      leaveSession("host_unverified", json::object(),
                   "the host could not prove it knows the session password");
    else if (msg.find("passphrase") != std::string::npos)
      leaveSession("wrong_password", json::object(), "join failed: " + msg);
    else if (msg.find("ticket host unreachable") != std::string::npos && redialHost())
      return;
    else if (msg.find("ticket host unreachable") != std::string::npos)
      leaveSession("ticket_unreachable", json::object(),
                   "couldn't reach the host from that invite link");
    else if (msg.find("manifest") != std::string::npos)
      leaveSession("manifest_timeout", json::object(),
                   "the host never sent the project file list");
    else if (msg.find("stall") != std::string::npos)
      leaveSession("download_stalled", json::object(),
                   "the download stopped partway through");
    else if (msg.find("no longer announced") != std::string::npos ||
             msg.find("owner") != std::string::npos)
      leaveSession("host_unreachable", json::object(), "couldn't reach the host");
    else
      leaveSession("join_failed", {{"reason", msg}}, "join failed: " + msg);
  } else if (state == "ended") {
    // The host went away while we were still downloading. Deliberate stop →
    // leave; vanished without a farewell → try to rejoin automatically (the
    // partial download dedups, so the retry is cheap).
    onSessionEnded(st);
  }
}

// Progressive join: track whether this client is still receiving its project
// (background download running, or placeholders waiting for media) and flip
// the editing gate accordingly. Placeholders that outlive the download by
// PLACEHOLDER_GRACE (their media never came) stop holding the gate but stay
// pinned out of the sync for good.
static void updateLoadingState(const json& st) {
  const bool background = jsonBool(st, "background", false);
  // A download that broke off ends here too, with files still missing.
  if (g_downloadBackground && !background &&
      jsonNum(st, "files_done", 0) >= jsonNum(st, "files_total", 0))
    logEvent("media_downloaded", json::object(), "all media files are downloaded");
  g_downloadBackground = background;
  const auto now = std::chrono::steady_clock::now();
  bool waiting = !g_placeholders.empty() && !g_placeholdersGivenUp;
  if (waiting && !background) {
    if (g_placeholderGraceSince == std::chrono::steady_clock::time_point{})
      g_placeholderGraceSince = now;
    else if (now - g_placeholderGraceSince > PLACEHOLDER_GRACE) {
      g_placeholdersGivenUp = true;
      waiting = false;
      logEvent("placeholders_unresolved", {{"count", g_placeholders.size()}},
               std::to_string(g_placeholders.size()) +
                   " item(s) never received their media and stay empty here");
    }
  } else {
    g_placeholderGraceSince = {};
  }
  const bool loading = background || waiting;
  const bool finished = g_mediaLoading && !loading;
  if (finished) logEvent("media_ready", json::object(), "everything is here. You can edit now");
  g_mediaLoading = loading;
  if (finished) markUnsaved();
}

// The whole extension on a REAPER older than kMinReaperVersion: keep the control
// server answering so the app can say "update REAPER" instead of mistaking the
// extension for missing, and do nothing else. Commands are drained and dropped,
// and no REAPER function is called: on a REAPER old enough to lack an import,
// those pointers are null.
static void unsupportedTick() {
  reamesh_ctl_heartbeat();
  while (char* raw = reamesh_ctl_poll()) reamesh_free_string(raw);
  static bool published = false;
  if (published) return;
  published = true;
  const json state = {{"type", "state"},
                      {"mode", "idle"},
                      {"state", ""},
                      {"progress", 0.0},
                      {"session", ""},
                      {"project", ""},
                      {"error", nullptr},
                      {"log", json::array()},
                      {"sessions", json::array()},
                      {"peers", json::array()},
                      {"bans", json::array()},
                      {"reaper", g_reaperVersion},
                      {"unsupported", {{"version", g_reaperVersion}, {"min", kMinReaperVersion}}}};
  reamesh_ctl_publish(dumpJson(state).c_str());
}

// ---------- peer cursors and edit marks in the arrange ----------
//
// Everyone's mouse over the arrange, drawn by cursor_overlay inside REAPER,
// plus an outline around each item someone else is editing. Positions go out
// semantically: project seconds, track GUID and the height fraction inside
// that track, so a cursor lands on the same spot of the song whatever each
// person's zoom and scroll.

// GUID -> track, valid while the project state change count holds (adding,
// removing or reordering tracks bumps it). nullptr caches "not here".
static std::map<std::string, MediaTrack*> g_cursorTracks;
static int g_cursorTracksStamp = -1;

static bool cursorReady() { return !g_applyingRemote && !g_openingProject; }

static bool cursorTimeAxis(double* t0, double* spp) {
  double a = 0, b = 0, end = 0;
  GetSet_ArrangeView2(nullptr, false, 0, 0, t0, &end);
  GetSet_ArrangeView2(nullptr, false, 0, 1000, &a, &b);
  *spp = (b - a) / 1000.0;
  return *spp > 0.0;
}

// The same for items.
static ItemsByGuid g_cursorItems;
static int g_cursorItemScans = 0;
static int g_cursorItemsAll = -1;  // once all are in there: how many the project had
static int g_cursorItemsStamp = -1;

static MediaTrack* cursorTrack(const std::string& guid) {
  const int stamp = GetProjectStateChangeCount(nullptr);
  if (stamp != g_cursorTracksStamp) {
    g_cursorTracks.clear();
    g_cursorTracksStamp = stamp;
  }
  auto it = g_cursorTracks.find(guid);
  // Checked on every hit: a pointer must never outlive its track, whatever
  // the change count did.
  if (it != g_cursorTracks.end() && (!it->second || ValidatePtr2(nullptr, it->second, "MediaTrack*")))
    return it->second;
  MediaTrack* hit = findTrackByGuid(guid);
  g_cursorTracks[guid] = hit;
  return hit;
}

static MediaItem* cursorItem(const std::string& guid) {
  const int stamp = GetProjectStateChangeCount(nullptr);
  if (stamp != g_cursorItemsStamp) {
    g_cursorItems.clear();
    g_cursorItemScans = 0;
    g_cursorItemsAll = -1;
    g_cursorItemsStamp = stamp;
  }
  auto it = g_cursorItems.find(guid);
  if (it != g_cursorItems.end() && (!it->second || ValidatePtr2(nullptr, it->second, "MediaItem*")))
    return it->second;
  if (it == g_cursorItems.end()) {
    // A project that is still loading has a mark on every item.
    if (g_cursorItemsAll < 0 && ++g_cursorItemScans > kItemScans) {
      addAllItems(g_cursorItems);
      g_cursorItemsAll = CountMediaItems(nullptr);
      return g_cursorItems.emplace(guid, nullptr).first->second;
    }
    if (g_cursorItemsAll == CountMediaItems(nullptr)) return g_cursorItems[guid] = nullptr;
  }
  return g_cursorItems[guid] = findItemByGuid(guid);
}

static bool cursorItemSpan(const char* guid, double* t0, double* t1, double* y, double* h,
                           std::string* track) {
  MediaItem* it = cursorItem(guid);
  if (!it) return false;
  MediaTrack* tr = GetMediaItem_Track(it);
  if (track && tr) *track = trackGuid(tr);
  if (!tr || GetMediaTrackInfo_Value(tr, "B_SHOWINTCP") == 0.0) return false;
  const double th = GetMediaTrackInfo_Value(tr, "I_TCPH");
  if (th <= 0) return false;
  *t0 = GetMediaItemInfo_Value(it, "D_POSITION");
  *t1 = *t0 + GetMediaItemInfo_Value(it, "D_LENGTH");
  // The item's rows as REAPER last drew them; before its first draw (a
  // window that was never on screen) the whole track row.
  const double ih = GetMediaItemInfo_Value(it, "I_LASTH");
  const double ty = GetMediaTrackInfo_Value(tr, "I_TCPY");
  *y = ih > 0 ? ty + GetMediaItemInfo_Value(it, "I_LASTY") : ty;
  *h = ih > 0 ? ih : th;
  return true;
}

// The fade lengths REAPER draws: an automatic (crossfade) length, when the
// item has one, overrides the manual one.
static void itemFadeLens(MediaItem* it, double* in, double* out) {
  const double ain = GetMediaItemInfo_Value(it, "D_FADEINLEN_AUTO");
  const double aout = GetMediaItemInfo_Value(it, "D_FADEOUTLEN_AUTO");
  *in = ain > 0 ? ain : GetMediaItemInfo_Value(it, "D_FADEINLEN");
  *out = aout > 0 ? aout : GetMediaItemInfo_Value(it, "D_FADEOUTLEN");
}

static bool cursorItemLook(const char* guid, cursor_overlay::ItemLook* out) {
  MediaItem* it = cursorItem(guid);
  if (!it) return false;
  itemFadeLens(it, &out->in.len, &out->out.len);
  out->in.shape = static_cast<int>(GetMediaItemInfo_Value(it, "C_FADEINSHAPE"));
  out->out.shape = static_cast<int>(GetMediaItemInfo_Value(it, "C_FADEOUTSHAPE"));
  out->in.curve = GetMediaItemInfo_Value(it, "D_FADEINDIR");
  out->out.curve = GetMediaItemInfo_Value(it, "D_FADEOUTDIR");
  out->vol = GetMediaItemInfo_Value(it, "D_VOL");
  MediaItem_Take* take = GetActiveTake(it);
  out->rate = take ? GetMediaItemTakeInfo_Value(take, "D_PLAYRATE") : 1.0;
  return true;
}

// A take recorded on `track` from t0 to t1 has arrived: an item there starts
// near t0 and reaches past the middle of the recording.
static bool cursorRecordingLanded(const char* track, double t0, double t1) {
  MediaTrack* tr = cursorTrack(track);
  if (!tr) return true;  // the track is gone: nothing left to wait for
  for (int i = 0, n = CountTrackMediaItems(tr); i < n; ++i) {
    MediaItem* it = GetTrackMediaItem(tr, i);
    const double pos = GetMediaItemInfo_Value(it, "D_POSITION");
    const double end = pos + GetMediaItemInfo_Value(it, "D_LENGTH");
    if (std::fabs(pos - t0) < 0.5 && end > (t0 + t1) / 2) return true;
  }
  return false;
}

static bool cursorTrackShift(const char* guid, int by, std::string* out) {
  MediaTrack* tr = cursorTrack(guid);
  if (!tr) return false;
  const int idx = static_cast<int>(GetMediaTrackInfo_Value(tr, "IP_TRACKNUMBER")) - 1 + by;
  MediaTrack* dst = idx >= 0 ? GetTrack(nullptr, idx) : nullptr;
  if (!dst) return false;
  *out = trackGuid(dst);
  return true;
}

// Changes when item rows may have moved with the time axis standing still:
// any project change, a vertical scroll (the first track's top moves) and a
// track height change (the last track's top or height moves).
static unsigned long long cursorRowsStamp() {
  unsigned long long h = static_cast<unsigned>(GetProjectStateChangeCount(nullptr));
  auto mix = [&h](double v) { h = (h ^ static_cast<unsigned long long>(std::llround(v))) * 1099511628211ull; };
  const int n = CountTracks(nullptr);
  mix(n);
  if (n > 0) {
    MediaTrack* first = GetTrack(nullptr, 0);
    MediaTrack* last = GetTrack(nullptr, n - 1);
    mix(GetMediaTrackInfo_Value(first, "I_TCPY"));
    mix(GetMediaTrackInfo_Value(last, "I_TCPY"));
    mix(GetMediaTrackInfo_Value(last, "I_TCPH"));
  }
  return h;
}

// Hands the layer the items to mark: those someone else is editing (outlined
// in their colour) and placeholders still waiting for their media (veiled).
// Nothing while the cue is switched off in the app.
static void pushItemMarks() {
  std::vector<cursor_overlay::Mark> marks;
  if (g_tintEnabled) {
    for (auto& [id, who] : lockedItemHolders()) {
      cursor_overlay::Mark m;
      m.item = id;
      m.name = who.name;
      m.color = who.color;
      marks.push_back(std::move(m));
    }
    for (const std::string& id : g_placeholders) {
      cursor_overlay::Mark m;
      m.item = id;
      m.loading = true;
      marks.push_back(std::move(m));
    }
  }
  cursor_overlay::setMarks(marks);
}

static bool cursorTrackSpan(const char* guid, double* y, double* h) {
  MediaTrack* tr = cursorTrack(guid);
  if (!tr) return false;
  const bool shown = GetMediaTrackInfo_Value(tr, "B_SHOWINTCP") != 0.0;
  *y = GetMediaTrackInfo_Value(tr, "I_TCPY");
  *h = shown ? GetMediaTrackInfo_Value(tr, "I_TCPH") : 0.0;
  return true;
}

static bool cursorTrackAt(double y, std::string* guid, double* fy) {
  const int n = CountTracks(nullptr);
  for (int i = 0; i < n; ++i) {
    MediaTrack* tr = GetTrack(nullptr, i);
    if (GetMediaTrackInfo_Value(tr, "B_SHOWINTCP") == 0.0) continue;
    const double ty = GetMediaTrackInfo_Value(tr, "I_TCPY");
    const double th = GetMediaTrackInfo_Value(tr, "I_TCPH");
    if (th > 0 && y >= ty && y < ty + th) {
      *guid = trackGuid(tr);
      *fy = (y - ty) / th;
      return true;
    }
  }
  return false;
}

// Whether the layer shows a session: it is taken down with it, so nothing of
// the others stays, and put up again if there are notes (noteUiTick).
static bool g_cursorSession = false;

static void cursorStop() {
  keepHeldNote();
  if (!g_cursorAttached) return;
  cursor_overlay::detach();
  g_cursorAttached = g_cursorSession = false;
  g_cursorTracks.clear();
  g_cursorItems.clear();
}

// An item drag in progress, for the others' preview. A press on an item (not
// on its edges, where it would trim) arms it; once the pointer has moved, the
// dragged items (the selection if the pressed item is in it) go out with how
// far they have come in time (snapped like REAPER snaps) and in tracks.
// Measured from the pointer, not the items: REAPER only commits the move when
// the button is let go. Null when not dragging.
static json cursorDrag(const cursor_overlay::Local& l, bool pressed) {
  static bool armed = false;
  static double pressT = 0, pressPx = 0, origStart = 0;
  static int pressTrack = 0, lastDtr = 0;
  static std::string hit;
  static std::vector<std::string> items;
  if (!l.down) {
    armed = false;
    items.clear();
    return json();
  }
  double t0 = 0, spp = 0;
  if (!cursorTimeAxis(&t0, &spp)) return json();
  // Only a press with the plain pointer moves items; over a handle (an edge,
  // a fade) REAPER shows another cursor and the press edits the item instead.
  if (pressed && l.in && l.tool.empty()) {
    armed = false;
    items.clear();
    MediaTrack* tr = cursorTrack(l.guid);
    const auto under = [&](MediaItem* it) {
      const double pos = GetMediaItemInfo_Value(it, "D_POSITION");
      return l.t >= pos && l.t < pos + GetMediaItemInfo_Value(it, "D_LENGTH");
    };
    // The item REAPER itself grabs: of overlapping items, the one drawn on
    // top. Checked against the press, since the pointer may have moved on.
    int mx = 0, my = 0;
    GetMousePosition(&mx, &my);
    MediaItem* it = GetItemFromPoint(mx, my, false, nullptr);
    if (it && (GetMediaItem_Track(it) != tr || !under(it))) it = nullptr;
    if (!it && tr) {
      // Otherwise the last one under the press (later items are drawn on top).
      const double ly = l.fy * GetMediaTrackInfo_Value(tr, "I_TCPH");
      for (int i = 0, n = CountTrackMediaItems(tr); i < n; ++i) {
        MediaItem* c = GetTrackMediaItem(tr, i);
        const double iy = GetMediaItemInfo_Value(c, "I_LASTY"), ih = GetMediaItemInfo_Value(c, "I_LASTH");
        if (under(c) && !(ih > 0 && (ly < iy || ly >= iy + ih))) it = c;
      }
    }
    if (it) {
      const double pos = GetMediaItemInfo_Value(it, "D_POSITION");
      const double len = GetMediaItemInfo_Value(it, "D_LENGTH");
      // On an edge the press trims instead.
      const double edge = 6 * cursor_overlay::pixelScale();
      if ((l.t - pos) / spp >= edge && (pos + len - l.t) / spp >= edge) {
        armed = true;
        hit = itemGuid(it);
        pressT = l.t;
        pressPx = l.px;
        origStart = pos;
        pressTrack = static_cast<int>(GetMediaTrackInfo_Value(tr, "IP_TRACKNUMBER"));
        lastDtr = 0;
      }
    }
  }
  if (!armed) return json();
  if (items.empty()) {
    const bool still = std::fabs(l.px - pressPx) < 3 * cursor_overlay::pixelScale();
    if (still && l.guid.empty()) return json();
    if (still && cursorTrack(l.guid) &&
        static_cast<int>(GetMediaTrackInfo_Value(cursorTrack(l.guid), "IP_TRACKNUMBER")) == pressTrack)
      return json();
    // The selection as it stands now (the press has selected by now).
    bool hitSelected = false;
    for (int i = 0, n = CountSelectedMediaItems(nullptr); i < n && items.size() < 16; ++i)
      if (MediaItem* it = GetSelectedMediaItem(nullptr, i)) {
        items.push_back(itemGuid(it));
        hitSelected |= items.back() == hit;
      }
    if (!hitSelected) items.assign(1, hit);
  }
  double dt = l.t - pressT;
  if (GetToggleCommandState(1157) == 1) dt = SnapToGrid(nullptr, origStart + dt) - origStart;
  if (MediaTrack* tr = l.in ? cursorTrack(l.guid) : nullptr)
    lastDtr = static_cast<int>(GetMediaTrackInfo_Value(tr, "IP_TRACKNUMBER")) - pressTrack;
  // REAPER copies instead of moving with command (macOS) / ctrl held.
  return {{"items", items}, {"dt", dt}, {"dtr", lastDtr}, {"copy", (l.mods & 2) != 0}};
}

// ---------- item handles and razor edits, for the others' preview ----------
//
// REAPER changes an item while one of its handles is dragged (an edge, a fade
// or its curve, a crossfade, the volume line) but commits only when the
// button is let go, so the edit reaches the others only then. Meanwhile what
// the item would become goes out with the cursor: read off the items
// themselves as soon as REAPER moves them, and until then (or where it
// doesn't) worked out from the pointer for the handles whose effect is plain.

// What a handle drag can change on an item.
struct HandleVals {
  double p = 0, l = 0, fi = 0, fo = 0, ci = 0, co = 0, v = 1, r = 1;
};

static HandleVals handleVals(MediaItem* it) {
  HandleVals h;
  h.p = GetMediaItemInfo_Value(it, "D_POSITION");
  h.l = GetMediaItemInfo_Value(it, "D_LENGTH");
  itemFadeLens(it, &h.fi, &h.fo);
  h.ci = GetMediaItemInfo_Value(it, "D_FADEINDIR");
  h.co = GetMediaItemInfo_Value(it, "D_FADEOUTDIR");
  h.v = GetMediaItemInfo_Value(it, "D_VOL");
  MediaItem_Take* take = GetActiveTake(it);
  h.r = take ? GetMediaItemTakeInfo_Value(take, "D_PLAYRATE") : 1.0;
  return h;
}

// The fields of `now` that differ from `was`, as a preview item (null when
// nothing does). `volOnly`: a press with the plain pointer, which can only be
// the volume line here; the start of an item move must not read as a trim.
static json handleDiff(const std::string& guid, const HandleVals& was, const HandleVals& now, bool volOnly) {
  json o = {{"g", guid}};
  const auto put = [&](const char* k, double a, double b) {
    if (std::fabs(a - b) > 1e-9 && (!volOnly || k[0] == 'v')) o[k] = b;
  };
  put("p", was.p, now.p);
  put("l", was.l, now.l);
  put("fi", was.fi, now.fi);
  put("fo", was.fo, now.fo);
  put("ci", was.ci, now.ci);
  put("co", was.co, now.co);
  put("v", was.v, now.v);
  put("r", was.r, now.r);
  return o.size() > 1 ? o : json();
}

static double snapped(double at) { return GetToggleCommandState(1157) == 1 ? SnapToGrid(nullptr, at) : at; }

// The items on the pointer's track whose rows hold the pointer's height, give
// or take a few pixels: a fade handle sits on the item's top edge and is
// grabbed just above it as often as just below.
static std::vector<MediaItem*> itemsInRow(const cursor_overlay::Local& l) {
  std::vector<MediaItem*> out;
  MediaTrack* tr = l.in ? cursorTrack(l.guid) : nullptr;
  if (!tr) return out;
  const double ly = l.fy * GetMediaTrackInfo_Value(tr, "I_TCPH");
  const double slack = 6 * cursor_overlay::pixelScale();
  for (int i = 0, n = CountTrackMediaItems(tr); i < n; ++i) {
    MediaItem* c = GetTrackMediaItem(tr, i);
    const double iy = GetMediaItemInfo_Value(c, "I_LASTY"), ih = GetMediaItemInfo_Value(c, "I_LASTH");
    if (ih > 0 && (ly < iy - slack || ly >= iy + ih + slack)) continue;
    out.push_back(c);
  }
  return out;
}

static json cursorHandle(const cursor_overlay::Local& l, bool pressed, bool moving) {
  enum Role { Pressed, Selected, Left, Right, Near };
  struct Held {
    std::string guid;
    HandleVals was;
    Role role;
  };
  static bool armed = false, live = false, alt = false, curveOut = false;
  static std::string kind;
  static double pressT = 0, pressFy = 0, handleAt = 0;
  static std::vector<Held> items;
  if (!l.down) {
    armed = false;
    items.clear();
    return json();
  }
  double t0 = 0, spp = 0;
  if (!cursorTimeAxis(&t0, &spp)) return json();
  if (pressed) {
    armed = live = false;
    items.clear();
    kind = l.tool;
    alt = (l.mods & 4) != 0;
    if (kind.rfind("razor", 0) == 0) return json();
    const double slack = 10 * cursor_overlay::pixelScale() * spp;
    // Where each item's handle for this glyph sits; the press grabbed the
    // nearest one (later items are drawn on top, so they win a tie).
    MediaItem* best = nullptr;
    double bestDist = slack;
    const std::vector<MediaItem*> row = itemsInRow(l);
    for (MediaItem* c : row) {
      const HandleVals h = handleVals(c);
      const double end = h.p + h.l;
      double dist = 0;
      if (kind == "trim_l") dist = std::fabs(l.t - h.p);
      else if (kind == "trim_r") dist = std::fabs(l.t - end);
      else if (kind == "fade_in") dist = std::fabs(l.t - (h.p + h.fi));
      else if (kind == "fade_out") dist = std::fabs(l.t - (end - h.fo));
      else if (kind == "fade_curve") dist = (std::min)(std::fabs(l.t - (h.p + h.fi)), std::fabs(l.t - (end - h.fo)));
      else dist = l.t < h.p ? h.p - l.t : l.t > end ? l.t - end : 0;
      if (dist <= bestDist) {
        bestDist = dist;
        best = c;
      }
    }
    if (!best) return json();
    const HandleVals b = handleVals(best);
    const std::string hit = itemGuid(best);
    items.push_back({hit, b, Pressed});
    curveOut = kind == "fade_curve" && std::fabs(l.t - (b.p + b.l - b.fo)) < std::fabs(l.t - (b.p + b.fi));
    handleAt = kind == "trim_l"     ? b.p
               : kind == "trim_r"   ? b.p + b.l
               : kind == "fade_in"  ? b.p + b.fi
               : kind == "fade_out" ? b.p + b.l - b.fo
                                    : l.t;
    // Items next to it or overlapping it: one end of a crossfade or of a
    // shared edge.
    for (MediaItem* c : row) {
      if (c == best || items.size() >= 8) continue;
      const HandleVals h = handleVals(c);
      const bool touches = h.p <= b.p + b.l + slack && h.p + h.l >= b.p - slack;
      if (!touches) continue;
      Role role = Near;
      if (std::fabs(h.p + h.l - l.t) <= slack && h.p < l.t) role = Left;
      else if (std::fabs(h.p - l.t) <= slack && h.p + h.l > l.t) role = Right;
      items.push_back({itemGuid(c), h, role});
    }
    // REAPER changes the whole selection when the pressed item is part of it.
    if (GetMediaItemInfo_Value(best, "B_UISEL") != 0)
      for (int i = 0, n = CountSelectedMediaItems(nullptr); i < n && items.size() < 8; ++i)
        if (MediaItem* it = GetSelectedMediaItem(nullptr, i)) {
          const std::string g = itemGuid(it);
          if (std::none_of(items.begin(), items.end(), [&](const Held& h) { return h.guid == g; }))
            items.push_back({g, handleVals(it), Selected});
        }
    // The pressed item's own role on a shared edge.
    if (kind == "trim_m" || kind == "xfade_move")
      items[0].role = std::fabs(b.p + b.l - l.t) < std::fabs(b.p - l.t) ? Left : Right;
    // A crossfade's curve: the earlier of the two items under the pointer
    // fades out, the later one fades in.
    if (kind == "xfade") {
      Held* first = nullptr;
      Held* last = nullptr;
      for (Held& h : items) {
        if (h.role == Selected || l.t < h.was.p || l.t > h.was.p + h.was.l) continue;
        if (!first || h.was.p < first->was.p) first = &h;
        if (!last || h.was.p >= last->was.p) last = &h;
      }
      if (first && last && first != last) {
        first->role = Left;
        last->role = Right;
      }
    }
    pressT = l.t;
    pressFy = l.fy;
    armed = true;
  }
  if (!armed || moving) return json();

  json out = json::array();
  // As REAPER has them right now.
  std::vector<HandleVals> now(items.size());
  for (size_t i = 0; i < items.size(); ++i) {
    MediaItem* it = cursorItem(items[i].guid);
    now[i] = it ? handleVals(it) : items[i].was;
    if (!handleDiff(items[i].guid, items[i].was, now[i], kind.empty()).is_null()) live = true;
  }
  if (!live) {
    // REAPER hasn't moved anything (yet): what the pointer says, for the
    // handles whose effect is plain.
    const double d = snapped(handleAt + (l.t - pressT)) - handleAt;
    for (size_t i = 0; i < items.size(); ++i) {
      HandleVals& h = now[i];
      const HandleVals& w = items[i].was;
      const Role role = items[i].role;
      const bool mine = role == Pressed || role == Selected;
      const double minLen = 2 * spp;
      if (kind == "trim_l" && mine) {
        h.p = w.p + (std::min)(d, w.l - minLen);
        h.l = w.l - (h.p - w.p);
      } else if (kind == "trim_r" && mine) {
        h.l = (std::max)(w.l + d, minLen);
      } else if (kind == "fade_in" && mine) {
        h.fi = std::clamp(w.fi + d, 0.0, w.l);
      } else if (kind == "fade_out" && mine) {
        h.fo = std::clamp(w.fo - d, 0.0, w.l);
      } else if (kind == "fade_curve" && mine) {
        // Dragging up bends towards a fast start.
        const double c = std::clamp((curveOut ? w.co : w.ci) + (pressFy - l.fy) * 2, -1.0, 1.0);
        (curveOut ? h.co : h.ci) = c;
      } else if (kind == "xfade" && (role == Left || role == Right)) {
        // Dragging up bends both fades outwards, as for a single fade.
        double& c = role == Left ? h.co : h.ci;
        c = std::clamp((role == Left ? w.co : w.ci) + (pressFy - l.fy) * 2, -1.0, 1.0);
      } else if ((kind == "trim_m" || kind == "xfade_move") && role == Left) {
        h.l = (std::max)(w.l + d, minLen);
      } else if ((kind == "trim_m" || kind == "xfade_move") && role == Right) {
        h.p = w.p + (std::min)(d, w.l - minLen);
        h.l = w.l - (h.p - w.p);
      }
      // A trim with option / alt held stretches the item instead.
      if (alt && mine && (kind == "trim_l" || kind == "trim_r") && h.l > 0) h.r = w.r * w.l / h.l;
    }
  }
  for (size_t i = 0; i < items.size(); ++i) {
    json o = handleDiff(items[i].guid, items[i].was, now[i], kind.empty());
    if (!o.is_null()) out.push_back(std::move(o));
  }
  if (out.empty()) return json();
  json m = {{"kind", kind}, {"items", out}};
  // Older builds drop a cursor message over 2 KiB whole.
  while (m["items"].size() > 1 && dumpJson(m).size() > 1500) m["items"].erase(m["items"].size() - 1);
  return m;
}

// Track-level razor areas (envelope areas left out), in track order.
static std::vector<cursor_overlay::Razor::Area> razorAreas() {
  std::vector<cursor_overlay::Razor::Area> out;
  char buf[4096];
  for (int i = 0, n = CountTracks(nullptr); i < n; ++i) {
    MediaTrack* tr = GetTrack(nullptr, i);
    buf[0] = 0;
    if (!GetSetMediaTrackInfo_String(tr, "P_RAZOREDITS", buf, false) || !buf[0]) continue;
    // "start end \"envelope GUID or empty\"" triples.
    const char* s = buf;
    while (*s) {
      char* e = nullptr;
      const double a = strtod(s, &e);
      if (e == s) break;
      s = e;
      const double b = strtod(s, &e);
      if (e == s) break;
      s = e;
      while (*s == ' ') ++s;
      std::string env;
      if (*s == '"') {
        const char* q = strchr(s + 1, '"');
        if (!q) break;
        env.assign(s + 1, q);
        s = q + 1;
      }
      if (env.empty() && b > a) out.push_back({a, b, trackGuid(tr)});
      while (*s == ' ') ++s;
    }
  }
  return out;
}

static bool sameAreas(const std::vector<cursor_overlay::Razor::Area>& a,
                      const std::vector<cursor_overlay::Razor::Area>& b) {
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); ++i)
    if (a[i].track != b[i].track || std::fabs(a[i].t0 - b[i].t0) > 1e-9 || std::fabs(a[i].t1 - b[i].t1) > 1e-9)
      return false;
  return true;
}

// A razor edit being drawn or dragged: its areas as REAPER has them once it
// changes them, until then from the pointer (a new area from the press to
// the pointer across the tracks between; a move or copy shifts the areas).
static json cursorRazor(const cursor_overlay::Local& l, bool pressed) {
  static bool armed = false;
  static std::string kind;
  static double pressT = 0;
  static int pressTrack = 0;
  static std::vector<cursor_overlay::Razor::Area> before;
  if (!l.down) {
    armed = false;
    return json();
  }
  const auto trackNo = [](const std::string& guid) {
    MediaTrack* tr = guid.empty() ? nullptr : cursorTrack(guid);
    return tr ? static_cast<int>(GetMediaTrackInfo_Value(tr, "IP_TRACKNUMBER")) : 0;
  };
  if (pressed) {
    armed = l.in && (l.tool == "razor" || l.tool == "razor_move" || l.tool == "razor_copy");
    if (!armed) return json();
    kind = l.tool;
    pressT = l.t;
    pressTrack = trackNo(l.guid);
    before = razorAreas();
  }
  if (!armed) return json();
  std::vector<cursor_overlay::Razor::Area> areas = razorAreas();
  if (sameAreas(areas, before)) {
    const int cur = l.in ? trackNo(l.guid) : pressTrack;
    areas.clear();
    if (kind == "razor") {
      const double a = snapped((std::min)(pressT, l.t)), b = snapped((std::max)(pressT, l.t));
      if (b > a && pressTrack > 0 && cur > 0)
        for (int n = (std::min)(pressTrack, cur); n <= (std::max)(pressTrack, cur) && areas.size() < 16; ++n)
          if (MediaTrack* tr = GetTrack(nullptr, n - 1)) areas.push_back({a, b, trackGuid(tr)});
    } else if (!before.empty()) {
      const double dt = snapped(before[0].t0 + (l.t - pressT)) - before[0].t0;
      const int dtr = cur > 0 && pressTrack > 0 ? cur - pressTrack : 0;
      for (const auto& a : before) {
        const int n = trackNo(a.track) + dtr;
        if (MediaTrack* tr = n >= 1 && n <= CountTracks(nullptr) ? GetTrack(nullptr, n - 1) : nullptr)
          areas.push_back({a.t0 + dt, a.t1 + dt, trackGuid(tr)});
      }
    }
  }
  if (areas.empty()) return json();
  json arr = json::array();
  for (const auto& a : areas) {
    if (arr.size() >= 16) break;
    arr.push_back(json::array({a.t0, a.t1, a.track}));
  }
  return {{"kind", kind}, {"areas", arr}};
}

// ---------- follow mode and the followed person's item drag ----------
//
// While the person we follow drags items, their pointer (which holds the
// dragged items, so it sits on the drag preview) is kept in view: the arrange
// scrolls along, horizontally and vertically, at most every 100ms and only
// when the pointer moved. Horizontally the adopted view span (followTick)
// mostly does this already, since their REAPER scrolls its own view along an
// edge drag; this covers the beacon lagging behind and older peers. The
// vertical direction is not mirrored otherwise (track heights and vertical
// scroll differ per person), so dragging to a track off our screen scrolls it
// in. Scrolling or zooming during the drag hands the view back to the user
// until the drag ends.

static constexpr auto kFollowDragEvery = std::chrono::milliseconds(100);
// No cursor message for this long ends the drag: a pointer resting mid-drag
// only sends its 3s keep-alive.
static constexpr auto kFollowDragStale = std::chrono::seconds(4);
// Where a pointer that left the view horizontally is brought back to: this
// share of the view in from the edge it left by.
static constexpr double kFollowDragMarginX = 0.1;
// Rows kept free above and below the track under their pointer, in points.
static constexpr double kFollowDragMarginY = 24;

static void followNoteCursor(const cursor_overlay::Remote& r) {
  FollowDrag& d = g_followDrag;
  if (!r.in || r.drag.items.empty()) {
    d = FollowDrag{};
    return;
  }
  if (!d.on || d.t != r.t || d.track != r.guid) d.moved = true;
  d.on = true;
  d.t = r.t;
  d.track = r.guid;
  d.at = std::chrono::steady_clock::now();
}

static double followRowsY() {
  MediaTrack* first = CountTracks(nullptr) > 0 ? GetTrack(nullptr, 0) : nullptr;
  return first ? GetMediaTrackInfo_Value(first, "I_TCPY") : 0.0;
}

// Before follow mode moves anything this tick: did the view change since its
// last tick? Then the user scrolled or zoomed (a rolling transport scrolls on
// its own, so the start of the view counts only while stopped; our own
// vertical scroll may show up a pass late).
static void followNoteUserView() {
  FollowDrag& d = g_followDrag;
  if (!d.on || d.userView || !g_followView.valid) return;
  double v0 = 0, v1 = 0;
  GetSet_ArrangeView2(nullptr, false, 0, 0, &v0, &v1);
  const bool rolling = (GetPlayState() & 1) != 0;
  const bool zoomed = std::abs((v1 - v0) - (g_followView.v1 - g_followView.v0)) > 1e-6;
  const bool panned = !rolling && std::abs(v0 - g_followView.v0) > 1e-6;
  const bool rows = std::abs(followRowsY() - g_followView.rowsY) >= 1 &&
                    std::chrono::steady_clock::now() - d.scrolled > std::chrono::milliseconds(150);
  if (zoomed || panned || rows) d.userView = true;
}

// After follow mode moved what it moves this tick.
static void followRememberView() {
  GetSet_ArrangeView2(nullptr, false, 0, 0, &g_followView.v0, &g_followView.v1);
  g_followView.rowsY = followRowsY();
  g_followView.valid = true;
}

// Scrolls the arrange vertically until `tr` has moved up by `by` (down when
// negative). REAPER has no call that sets the vertical scroll, and
// CSurf_OnScroll steps by an amount of its own, so this steps and measures
// the track's row until it is there, the list ends or nothing moves. Returns
// whether anything moved.
static bool followScrollRows(MediaTrack* tr, double by) {
  int dir = by > 0 ? 1 : -1;
  double left = by;
  bool flipped = false, any = false;
  for (int i = 0; i < 256 && std::abs(left) >= 1 && (left > 0) == (by > 0); ++i) {
    const double before = GetMediaTrackInfo_Value(tr, "I_TCPY");
    CSurf_OnScroll(0, dir);
    const double moved = before - GetMediaTrackInfo_Value(tr, "I_TCPY");
    if (moved == 0) break;
    any = true;
    left -= moved;
    if ((moved > 0) != (dir > 0)) {
      // The step went the other way: steps run opposite to what was assumed.
      if (flipped) break;
      flipped = true;
      dir = -dir;
    }
  }
  // A step longer than the way left the row further off than it was: one back.
  if (any && !flipped && std::abs(left) > std::abs(by)) CSurf_OnScroll(0, -dir);
  return any;
}

static void followTrackDrag() {
  FollowDrag& d = g_followDrag;
  if (!d.on) return;
  const auto now = std::chrono::steady_clock::now();
  if (now - d.at > kFollowDragStale) {
    d = FollowDrag{};
    return;
  }
  // Only where the drag preview is drawn: without it the view would jump for
  // no visible reason.
  if (d.userView || !d.moved || !g_cursorsShown || !cursor_overlay::draws() || !cursorReady()) return;
  static auto last = std::chrono::steady_clock::time_point{};
  if (now - last < kFollowDragEvery) return;
  last = now;
  d.moved = false;
  bool scrolled = false;

  double v0 = 0, v1 = 0;
  GetSet_ArrangeView2(nullptr, false, 0, 0, &v0, &v1);
  const double span = v1 - v0;
  if (span > 0 && (d.t < v0 || d.t > v1)) {
    const double m = span * kFollowDragMarginX;
    double ns = (std::max)(0.0, d.t < v0 ? d.t - m : d.t + m - span);
    double ne = ns + span;
    GetSet_ArrangeView2(nullptr, true, 0, 0, &ns, &ne);
    scrolled = true;
  }

  MediaTrack* tr = d.track.empty() ? nullptr : cursorTrack(d.track);
  double vw = 0, vh = 0;
  if (tr && GetMediaTrackInfo_Value(tr, "B_SHOWINTCP") != 0.0 && cursor_overlay::viewSize(&vw, &vh)) {
    const double y = GetMediaTrackInfo_Value(tr, "I_TCPY");
    const double h = GetMediaTrackInfo_Value(tr, "I_TCPH");
    const double m = (std::min)(kFollowDragMarginY * cursor_overlay::pixelScale(), vh / 4);
    double by = 0;
    if (y < m) by = y - m;
    // A track taller than the view keeps its top in view.
    else if (y + h > vh - m) by = (std::min)(y + h - (vh - m), y - m);
    if (std::abs(by) >= 1 && followScrollRows(tr, by)) {
      d.scrolled = now;
      scrolled = true;
    }
  }
  if (scrolled) UpdateArrange();
}

// Network side of the cursors, pumped by the layer in every run-loop pass
// right before it draws (and from the extension timer as well):
// hands arrived cursor updates to the layer, and sends the local pointer,
// sampled at most every 16ms and sent at most every 33ms while it changes
// (plus a keep-alive every 3s while it rests in the arrange, so peers don't
// fade it as stale). A click goes out with the next sample. With sharing off
// in the app, one last "left the arrange" goes out and then nothing.
static void cursorPump() {
  if (!g_cursorAttached || !inSession() || !cursorReady()) return;
  char* raw = reamesh_drain_cursors(g_handle);
  const std::string payload = raw ? raw : "[]";
  reamesh_free_string(raw);
  if (payload != "[]") {
    const json arr = json::parse(payload, nullptr, false);
    if (arr.is_array())
      for (const auto& c : arr) {
        if (!c.is_object()) continue;
        cursor_overlay::Remote r;
        r.id = jsonStr(c, "by");
        r.name = jsonStr(c, "name");
        r.color = jsonStr(c, "color");
        r.t = jsonNum(c, "t", 0.0);
        r.guid = jsonStr(c, "g");
        r.fy = jsonNum(c, "fy", 0.0);
        r.in = jsonBool(c, "in", false);
        r.click = jsonBool(c, "click", false);
        r.down = jsonBool(c, "down", false);
        r.tool = jsonStr(c, "k");
        if (c.contains("drag") && c["drag"].is_object()) {
          const json& d = c["drag"];
          if (d.contains("items") && d["items"].is_array())
            for (const auto& i : d["items"])
              if (i.is_string()) r.drag.items.push_back(i.get<std::string>());
          r.drag.dt = jsonNum(d, "dt", 0.0);
          r.drag.dtr = static_cast<int>(jsonNum(d, "dtr", 0.0));
        }
        if (c.contains("drag") && c["drag"].is_object()) r.drag.copy = jsonBool(c["drag"], "copy", false);
        if (c.contains("trim") && c["trim"].is_object()) {
          const json& d = c["trim"];
          r.trim.kind = jsonStr(d, "kind");
          if (d.contains("items") && d["items"].is_array())
            for (const auto& i : d["items"]) {
              if (!i.is_object()) continue;
              cursor_overlay::ItemEdit e;
              e.item = jsonStr(i, "g");
              const auto num = [&](const char* k) { return i.contains(k) && i[k].is_number() ? i[k].get<double>() : cursor_overlay::kNone; };
              e.p = num("p");
              e.l = num("l");
              e.fi = num("fi");
              e.fo = num("fo");
              e.ci = num("ci");
              e.co = num("co");
              e.v = num("v");
              e.r = num("r");
              if (!e.item.empty()) r.trim.items.push_back(std::move(e));
            }
        }
        if (c.contains("razor") && c["razor"].is_object()) {
          const json& d = c["razor"];
          r.razor.kind = jsonStr(d, "kind");
          if (d.contains("areas") && d["areas"].is_array())
            for (const auto& a : d["areas"])
              if (a.is_array() && a.size() >= 3 && a[0].is_number() && a[1].is_number() && a[2].is_string())
                r.razor.areas.push_back({a[0].get<double>(), a[1].get<double>(), a[2].get<std::string>()});
        }
        if (!g_followPeer.empty() && r.id == g_followPeer) followNoteCursor(r);
        cursor_overlay::update(r);
      }
  }

  static cursor_overlay::Local last;
  static std::string lastDrag;
  static auto lastSent = std::chrono::steady_clock::time_point{};
  static auto lastSample = std::chrono::steady_clock::time_point{};
  const auto now = std::chrono::steady_clock::now();
  if (now - lastSample < std::chrono::milliseconds(16)) return;
  lastSample = now;
  cursor_overlay::Local l;
  if (!cursor_overlay::sampleLocal(&l)) return;
  static bool prevDown = false;
  const bool pressed = l.down && !prevDown;
  prevDown = l.down;
  // What REAPER's cursor shows goes out once it has held for a moment, so
  // brushing past an item edge doesn't make the others' cursor flicker; with
  // the button down (a drag starting) it goes out at once.
  static std::string toolShown, toolSeen;
  static auto toolSince = std::chrono::steady_clock::time_point{};
  if (l.tool != toolSeen) {
    toolSeen = l.tool;
    toolSince = now;
  }
  if (toolSeen != toolShown && (l.down || now - toolSince >= std::chrono::milliseconds(70))) toolShown = toolSeen;
  l.tool = l.in ? toolShown : "";
  // While the button is down, REAPER's cursor says what the drag does: it
  // keeps a handle's cursor for the whole drag. The press itself can show the
  // plain arrow for a moment (an item that isn't selected yet gets selected
  // first), so a handle's cursor showing up later takes the press again as
  // that handle's drag, from where it started.
  static cursor_overlay::Local pressLocal;
  static std::string pressTool;
  if (pressed) {
    pressLocal = l;
    pressTool = l.tool;
  }
  bool retake = false;
  if (l.down && !pressed && !l.tool.empty() && l.tool != pressTool && l.tool.rfind("razor", 0) != 0) {
    pressTool = l.tool;
    retake = true;
  }
  json drag, trim, razor;
  if (g_cursorShared) {
    if (retake) {
      cursorDrag(cursor_overlay::Local{}, false);  // not an item move after all
      cursor_overlay::Local p = pressLocal;
      p.tool = l.tool;
      cursorHandle(p, true, false);
    }
    drag = cursorDrag(l, pressed);
    trim = cursorHandle(l, pressed, !drag.is_null());
    razor = cursorRazor(l, pressed);
  } else {
    if (!last.in) return;
    l = cursor_overlay::Local{};
  }
  const std::string dragKey = (drag.is_null() ? "" : dumpJson(drag)) + (trim.is_null() ? "" : dumpJson(trim)) +
                              (razor.is_null() ? "" : dumpJson(razor));
  // Leaving the arrange goes out only once it lasts: crossing the ruler or a
  // scroll bar on the way back shouldn't make the others' cursor blink.
  static auto outSince = std::chrono::steady_clock::time_point{};
  if (g_cursorShared && !l.in && last.in) {
    if (outSince == std::chrono::steady_clock::time_point{}) outSince = now;
    if (now - outSince < std::chrono::milliseconds(300)) return;
  } else {
    outSince = {};
  }
  const auto since = now - lastSent;
  const bool changed = l.in != last.in || l.down != last.down || dragKey != lastDrag || l.tool != last.tool ||
                       (l.in && (std::fabs(l.px - last.px) >= 1 || std::fabs(l.py - last.py) >= 1 ||
                                 l.guid != last.guid || l.t != last.t));
  const bool send = l.click || (changed && since >= std::chrono::milliseconds(33)) ||
                    (l.in && since >= std::chrono::seconds(3));
  if (!send) return;
  json m = {{"t", l.t}, {"g", l.guid}, {"fy", l.fy}, {"in", l.in}, {"click", l.click}, {"down", l.down}};
  if (!drag.is_null()) m["drag"] = drag;
  if (!trim.is_null()) m["trim"] = trim;
  if (!razor.is_null()) m["razor"] = razor;
  if (!l.tool.empty()) m["k"] = l.tool;
  reamesh_send_cursor(g_handle, dumpJson(m).c_str());
  last = l;
  lastDrag = dragKey;
  lastSent = now;
}

// From everyone's presence, a few times a second: the person we follow (a
// frame round the arrange).
static void cursorPresence() {
  static auto last = std::chrono::steady_clock::time_point{};
  const auto now = std::chrono::steady_clock::now();
  if (now - last < std::chrono::milliseconds(250)) return;
  last = now;
  const json peers = handleJson(reamesh_peers, json::array());
  std::string followName, followColor;
  if (peers.is_array() && !g_followPeer.empty())
    for (const auto& p : peers) {
      if (!p.is_object() || jsonBool(p, "is_self", false) || jsonStr(p, "id") != g_followPeer) continue;
      followName = jsonStr(p, "name");
      followColor = jsonStr(p, "color");
      if (followName.empty()) followName = g_followPeer.size() > 6 ? g_followPeer.substr(g_followPeer.size() - 6) : g_followPeer;
      break;
    }
  cursor_overlay::setFollow(followName.empty() ? "" : g_followPeer, followName, followColor);

  // Everyone recording: where they started, and where their transport is now
  // (their beaconed position plus how old that is and half the way here).
  std::vector<cursor_overlay::Recording> recs;
  if (peers.is_array())
    for (const auto& p : peers) {
      if (!p.is_object() || jsonBool(p, "is_self", false) || !p.contains("rec") || !p["rec"].is_object()) continue;
      const json& rc = p["rec"];
      cursor_overlay::Recording r;
      r.id = jsonStr(p, "id");
      r.name = jsonStr(p, "name");
      r.color = jsonStr(p, "color");
      r.t0 = jsonNum(rc, "t0", 0.0);
      r.playing = jsonBool(p, "playing", false);
      r.pos = jsonNum(p, "play", r.t0);
      if (r.playing) r.pos += (jsonNum(p, "age", 0.0) + jsonNum(p, "rtt", 0.0) / 2) / 1000.0;
      if (rc.contains("tracks") && rc["tracks"].is_array())
        for (const auto& t : rc["tracks"])
          if (t.is_string()) r.tracks.push_back(t.get<std::string>());
      if (!r.id.empty() && !r.tracks.empty()) recs.push_back(std::move(r));
    }
  cursor_overlay::setRecordings(recs);
}

#include "note_ui.h"

static bool cursorAttach() {
  if (g_cursorAttached) return true;
  static const cursor_overlay::Host host = {
      cursorReady,     cursorTimeAxis, cursorTrackSpan,   cursorTrackAt,     cursorItemSpan,
      cursorTrackShift, cursorRowsStamp, cursorPump,    cursorItemLook,    cursorRecordingLanded,
      noteSpots,       noteButtons,    noteEvent,         noteItemAt};
  g_notesFed = false;
  g_cursorAttached = cursor_overlay::attach(GetMainHwnd(), host);
  return g_cursorAttached;
}

// Nothing of the others stays. Somebody who is writing a note writes on.
static void cursorSessionOver() {
  if (!cursor_overlay::noteInUse()) return cursorStop();
  g_cursorSession = false;
  cursor_overlay::setShowCursors(false);
  cursor_overlay::setShowCursors(g_cursorsShown);
  cursor_overlay::setFollow("", "", "");
  cursor_overlay::setMarks({});
  cursor_overlay::setRecordings({});
  cursor_overlay::clearPings();
}

static void cursorTick() {
  if (!cursorAttach()) return;
  g_cursorSession = true;
  cursorPump();
  cursorPresence();
  cursor_overlay::tick();
}

// ---------- live values during gestures ----------
//
// REAPER commits a fader drag or a plug-in knob turn only when the button is
// let go, so the edit reaches the others only then. Meanwhile the values
// themselves go out as a preview (TAG_LIVE) at the timer rate: volume, pan
// and width of every track that differs from what was last synced, and the
// last-touched plug-in parameter while the button is held. Mute and solo stay
// per-user, as everywhere else. Receivers show the preview but keep it out of
// their own capture (pinLivePreviews), and drop it when the real edit arrives
// or after a short silence.

struct LiveTrackVals {
  double vol = 1, pan = 0, width = 1;
  bool operator==(const LiveTrackVals&) const = default;
};
// What we last streamed, per track.
static std::map<std::string, LiveTrackVals> g_liveSent;
struct LiveFxSent {
  std::string key;  // guid:fx:param
  double v = -1;
};
static LiveFxSent g_liveFxSent;
// Previews applied here: per track, when they were last refreshed, and for
// a plug-in parameter its value before the preview.
struct LivePin {
  std::chrono::steady_clock::time_point at;
  bool scalars = false;
  bool fx = false;
  int fxIdx = 0, param = 0;
  double fxOrig = 0;
};
static std::map<std::string, LivePin> g_livePins;
static constexpr std::chrono::milliseconds kLiveExpire{1200};

static bool liveNear(double a, double b) { return std::fabs(a - b) < 1e-9; }

static void liveTick() {
  if (!g_handle || (g_mode != Mode::Hosting && g_mode != Mode::ClientActive)) return;
  static auto last = std::chrono::steady_clock::time_point{};
  const auto now = std::chrono::steady_clock::now();
  if (now - last < std::chrono::milliseconds(30)) return;
  last = now;
  const bool held = cursor_overlay::mouseHeld();
  const bool playing = (GetPlayState() & 1) != 0;
  // An edit the next capture sends anyway is no gesture. After an undo the faders
  // stand on values that capture may yet put back (see g_remoteEdits).
  const bool edited = GetProjectStateChangeCount(nullptr) != g_lastChangeCount;
  json tracks = json::object();
  std::set<std::string> seen;
  for (int i = 0, n = CountTracks(nullptr); i < n; ++i) {
    MediaTrack* tr = GetTrack(nullptr, i);
    const std::string guid = trackGuid(tr);
    auto base = g_snapshot.tracks.find(guid);
    if (base == g_snapshot.tracks.end() || g_livePins.count(guid)) continue;
    const LiveTrackVals v{GetMediaTrackInfo_Value(tr, "D_VOL"), GetMediaTrackInfo_Value(tr, "D_PAN"),
                          GetMediaTrackInfo_Value(tr, "D_WIDTH")};
    const bool differs = !liveNear(v.vol, base->second.vol) || !liveNear(v.pan, base->second.pan) ||
                         !liveNear(v.width, base->second.width);
    // While playing, only a gesture counts (automation moves values too).
    if (differs && (held || (!playing && !edited))) {
      seen.insert(guid);
      auto s = g_liveSent.find(guid);
      if (s == g_liveSent.end() || !(s->second == v)) {
        tracks[guid] = {{"vol", v.vol}, {"pan", v.pan}, {"width", v.width}};
        g_liveSent[guid] = v;
      }
    }
  }
  // Gestures that ended (captured, or back where they were).
  for (auto it = g_liveSent.begin(); it != g_liveSent.end();) {
    if (seen.count(it->first)) {
      ++it;
      continue;
    }
    tracks[it->first] = {{"end", true}};
    it = g_liveSent.erase(it);
  }
  json fx;
  int trackNo = 0, fxNo = 0, param = 0;
  if (held && GetLastTouchedFX(&trackNo, &fxNo, &param) && trackNo > 0 && (trackNo >> 16) == 0 &&
      (fxNo >> 16) == 0) {
    if (MediaTrack* tr = GetTrack(nullptr, trackNo - 1)) {
      const std::string guid = trackGuid(tr);
      const double v = TrackFX_GetParamNormalized(tr, fxNo, param);
      const std::string key = guid + ":" + std::to_string(fxNo) + ":" + std::to_string(param);
      if (!g_livePins.count(guid) && (key != g_liveFxSent.key || !liveNear(v, g_liveFxSent.v))) {
        if (key == g_liveFxSent.key)  // a change while held: the knob is moving
          fx = {{"g", guid}, {"fx", fxNo}, {"p", param}, {"v", v}};
        g_liveFxSent = {key, v};
      }
    }
  }
  if (tracks.empty() && fx.is_null()) return;
  json m = json::object();
  if (!tracks.empty()) m["tracks"] = tracks;
  if (!fx.is_null()) m["fx"] = fx;
  reamesh_send_live(g_handle, dumpJson(m).c_str());
}

// Put a track's previewed values back to what was last synced.
static void liveRestore(const std::string& guid, const LivePin& pin) {
  MediaTrack* tr = findTrackByGuid(guid);
  auto base = g_snapshot.tracks.find(guid);
  if (!tr) return;
  if (pin.scalars && base != g_snapshot.tracks.end()) {
    SetMediaTrackInfo_Value(tr, "D_VOL", base->second.vol);
    SetMediaTrackInfo_Value(tr, "D_PAN", base->second.pan);
    SetMediaTrackInfo_Value(tr, "D_WIDTH", base->second.width);
  }
  if (pin.fx) TrackFX_SetParamNormalized(tr, pin.fxIdx, pin.param, pin.fxOrig);
}

static void liveApply() {
  if (!g_handle || (g_mode != Mode::Hosting && g_mode != Mode::ClientActive)) return;
  char* raw = reamesh_drain_live(g_handle);
  const std::string payload = raw ? raw : "[]";
  reamesh_free_string(raw);
  const auto now = std::chrono::steady_clock::now();
  // Whether the counter already stands for an edit of the user's own.
  const bool settled = GetProjectStateChangeCount(nullptr) == g_lastChangeCount;
  bool touched = false;
  g_applyingRemote = true;
  if (payload != "[]") {
    const json arr = json::parse(payload, nullptr, false);
    // Fields someone holds: only the holder's preview of them is shown (anyone
    // else's edit there is going to be undone anyway).
    std::map<std::string, std::string> holders;  // "guid/field" -> holder
    {
      char* lr = reamesh_locked_entities(g_handle);
      const json locks = json::parse(lr ? lr : "[]", nullptr, false);
      reamesh_free_string(lr);
      if (locks.is_array())
        for (const auto& e : locks)
          if (e.is_object() && jsonStr(e, "section") == "tracks")
            holders[jsonStr(e, "id") + "/" + jsonStr(e, "field")] = jsonStr(e, "holder");
    }
    auto heldByOther = [&](const std::string& guid, const char* field, const std::string& by) {
      auto h = holders.find(guid + "/" + field);
      return h != holders.end() && h->second != by;
    };
    for (const auto& u : arr.is_array() ? arr : json::array()) {
      if (!u.is_object()) continue;
      const std::string by = jsonStr(u, "by");
      if (u.contains("tracks") && u["tracks"].is_object())
        for (const auto& [guid, vals] : u["tracks"].items()) {
          // Our own gesture on this track wins locally.
          if (g_liveSent.count(guid) || !vals.is_object()) continue;
          MediaTrack* tr = findTrackByGuid(guid);
          if (!tr) continue;
          if (jsonBool(vals, "end", false)) {
            if (auto p = g_livePins.find(guid); p != g_livePins.end() && p->second.scalars) {
              // The real edit follows (or already came): drop the pin on
              // the next capture rather than snapping back here.
              p->second.at = now - kLiveExpire + std::chrono::milliseconds(600);
            }
            continue;
          }
          if (heldByOther(guid, "vol", by) || heldByOther(guid, "pan", by)) continue;
          SetMediaTrackInfo_Value(tr, "D_VOL", jsonNum(vals, "vol", 1.0));
          SetMediaTrackInfo_Value(tr, "D_PAN", jsonNum(vals, "pan", 0.0));
          SetMediaTrackInfo_Value(tr, "D_WIDTH", jsonNum(vals, "width", 1.0));
          LivePin& pin = g_livePins[guid];
          pin.at = now;
          pin.scalars = true;
          touched = true;
        }
      if (u.contains("fx") && u["fx"].is_object()) {
        const json& f = u["fx"];
        const std::string guid = jsonStr(f, "g");
        MediaTrack* tr = findTrackByGuid(guid);
        const int fxIdx = static_cast<int>(jsonNum(f, "fx", -1)), param = static_cast<int>(jsonNum(f, "p", -1));
        if (!tr || fxIdx < 0 || param < 0 || fxIdx >= TrackFX_GetCount(tr) || heldByOther(guid, "fxchain", by))
          continue;
        LivePin& pin = g_livePins[guid];
        if (!pin.fx || pin.fxIdx != fxIdx || pin.param != param) {
          if (pin.fx) TrackFX_SetParamNormalized(tr, pin.fxIdx, pin.param, pin.fxOrig);
          pin.fx = true;
          pin.fxIdx = fxIdx;
          pin.param = param;
          pin.fxOrig = TrackFX_GetParamNormalized(tr, fxIdx, param);
        }
        TrackFX_SetParamNormalized(tr, fxIdx, param, jsonNum(f, "v", 0.0));
        pin.at = now;
        touched = true;
      }
    }
  }
  // A preview that went quiet without its real edit (cancelled, or undone
  // by the owner): back to what was last synced.
  for (auto it = g_livePins.begin(); it != g_livePins.end();) {
    if (now - it->second.at < kLiveExpire) {
      ++it;
      continue;
    }
    liveRestore(it->first, it->second);
    touched = true;
    it = g_livePins.erase(it);
  }
  g_applyingRemote = false;
  if (touched && settled) g_lastChangeCount = GetProjectStateChangeCount(nullptr);
}

// The real edit arrived for a previewed track: it replaces the preview.
static void liveArrived(const std::string& guid, const json& fields) {
  auto p = g_livePins.find(guid);
  if (p == g_livePins.end()) return;
  if (fields.contains("vol") || fields.contains("pan") || fields.contains("width")) p->second.scalars = false;
  if (fields.contains("fxchain")) p->second.fx = false;
  if (!p->second.scalars && !p->second.fx) g_livePins.erase(p);
}

// Keep previewed values out of the capture diff and the baseline: they are someone
// else's gesture, not ours. The print was taken from the preview, so it goes too.
static void pinLivePreviews(Snapshot& snap) {
  for (const auto& [guid, pin] : g_livePins) {
    auto cur = snap.tracks.find(guid);
    auto base = g_snapshot.tracks.find(guid);
    if (cur == snap.tracks.end() || base == g_snapshot.tracks.end()) continue;
    if (pin.scalars) {
      cur->second.vol = base->second.vol;
      cur->second.pan = base->second.pan;
      cur->second.width = base->second.width;
    }
    if (pin.fx) cur->second.fxchain = base->second.fxchain;
    snap.trackPrints.erase(guid);
  }
}

static void timerTickBody() {
  if (g_unsupported) {
    unsupportedTick();
    return;
  }
  if (g_applyingRemote || g_askingToLeave) return;
  noteProjectCheck();
  // App commands and state mirroring run in every mode, including
  // Idle (the app may connect before any session exists).
  ctlTick();
  healPersistedTints();
  refreshActionToggles();
  if (g_cursorSession && !inSession()) cursorSessionOver();
  if (!g_handle) return;

  switch (g_mode) {
    case Mode::Idle:
      return;
    case Mode::Browsing:
      reconnectTick();
      return;
    case Mode::Downloading:
      // Keep the main-thread-alive presence feed running during the download
      // too: beacons already flow (the topic is joined at manifest time), and
      // without a touch this peer would read as "frozen" in everyone's roster.
      pushLocalPresence();
      pollDownload();
      return;
    case Mode::Hosting:
    case Mode::ClientActive: {
      if (currentProjectPath() != g_sessionProjectPath) {
        if (!staysInSession()) projectSwitched();
        return;
      }
      // What it was meant for was cancelled, unless a dialog about it is still open.
      if (g_leaveAgreed && !leave_question::dialogOpen(GetMainHwnd())) g_leaveAgreed = false;
      // The owner stopping the session (farewell broadcast, or the
      // owner-vanished fallback) surfaces as status "ended": drop out
      // cleanly instead of editing into a dead doc. A deliberate stop sends
      // the user back to the lobby; a vanished host triggers an automatic
      // rejoin attempt first.
      if (g_mode == Mode::ClientActive) {
        json st = handleJson(reamesh_status, json::object());
        if (jsonStr(st, "state") == "ended") {
          onSessionEnded(st);
          return;
        }
        updateLoadingState(st);
      }
      unsigned peers = reamesh_peer_count(g_handle);
      if (peers != g_lastPeerCount) {
        if (peers > g_lastPeerCount)
          logEvent("peer_joined", json::object(), "a peer joined the session");
        else
          logEvent("peer_left", json::object(), "a peer left the session");
        g_lastPeerCount = peers;
      }
      pushLocalPresence();
      followTick();
      drainPings();
      cursorTick();
      liveTick();
      liveApply();
      if (g_mode == Mode::Hosting) refreshSessionMeta(false);
      gestureTick();
      // Capture before apply, so an edit made by the user in this tick
      // interval is diffed against the old baseline before remote
      // application re-baselines. A no-FX client NEVER captures: it is
      // view-only, and proposing anything from a stripped project would sooner
      // or later wipe the host's plugins.
      if (!g_noFx) captureLocalChanges(/*force=*/false);
      applyRemoteChanges();
      processDeferredItems();
      processDeferredRecv();
      processPeakJobs();
      // Last: re-paint the local lock tints. After capture (so the grey is
      // already invisible to it via the re-baseline) and after the applies (so a
      // remotely-recolored locked item re-tints with its fresh real color).
      reconcileItemTints();
      return;
    }
  }
}

// An exception must never unwind into REAPER (it would take the whole process
// down). Whatever threw: hand back every UI freeze this extension still holds,
// drop the apply guard, and, if the tick died in the middle of writing remote
// state into the project, re-baseline so that half-applied state isn't
// captured as the user's own edit.
static void recoverFromTickError(const char* what) {
  const bool wasApplying = g_applyingRemote;
  while (g_uiFrozen > 0) thawUI();
  g_openingProject = false;
  if (wasApplying && (g_mode == Mode::Hosting || g_mode == Mode::ClientActive)) {
    try {
      g_snapshot = snapshotProject();
      g_lastChangeCount = GetProjectStateChangeCount(nullptr);
    } catch (...) {
    }
  }
  g_applyingRemote = false;
  try {
    throttledLog("tick_error", {{"error", what}},
                 std::string("recovered from an internal error: ") + what,
                 std::chrono::seconds(10));
  } catch (...) {
  }
}

static void timerTick() {
  try {
    timerTickBody();
    if (!g_unsupported && !g_applyingRemote && !g_askingToLeave) {
      notesTick();
      noteUiTick();
    }
  } catch (const std::exception& e) {
    recoverFromTickError(e.what());
  } catch (...) {
    recoverFromTickError("unknown error");
  }
}

// ---------- actions / entry point ----------

// Which of our actions a command id is (Act::Count: not ours).
static Act ourAction(int command) {
  if (command == 0) return Act::Count;
  for (size_t i = 0; i < (size_t)Act::Count; ++i)
    if (g_actionCmd[i] == command) return (Act)i;
  return Act::Count;
}

static bool dispatchCommand(int command) {
  if (command == 0) return false;
  // Save protection: just before REAPER serializes the project, drop the local
  // lock tints so the REAL item colors hit the .rpp, never our grey. We do NOT
  // consume the action (return false): REAPER still performs the save; the next
  // tick's reconcileItemTints re-applies whatever is still locked. Covers the
  // saves and the actions that end in a "save changes?" prompt; auto-save and
  // the like are covered by the tint ledger (see the note in the header).
  // Same rule as the timer: nothing may unwind into REAPER's action dispatch.
  try {
    if (command == 40004 ? !mayQuit() : leavesProject(command) && !mayLeaveProject()) return true;
    if (isSaveCommand(command)) {
      restoreAllItemTints();
      if (isCloseCommand(command)) cursorStop();
      else cursor_overlay::endNote(true);
    }
    if (command == g_noteMenuCmd) {
      stickNoteFromMenu();
      return true;
    }
    if (command == 40029 || command == 40030) g_undoPressed = true;  // Edit: Undo, Redo
    switch (ourAction(command)) {
      case Act::Host: onHost(""); break;
      case Act::Leave: onLeave(); break;
      case Act::Ping: pingFromAction(); break;
      case Act::FollowHost: followHostAction(); break;
      case Act::FollowPinger: followPingerAction(); break;
      case Act::FollowNext: followNextAction(); break;
      case Act::FollowStop: stopFollowing(); break;
      case Act::JumpPing: jumpToPingAction(); break;
      case Act::MarkPing: markPingAction(); break;
      case Act::Hud: toggleHudAction(); break;
      case Act::Cursors: toggleCursorsAction(); break;
      case Act::StickNote: stickNoteHere(); break;
      case Act::Message: messageAction(); break;
      case Act::NextNote: stepNote(1); break;
      case Act::PrevNote: stepNote(-1); break;
      case Act::Notes: setNotesShown(!g_notesShown); break;
      case Act::OpenApp: openAppAction(); break;
      case Act::Count: return false;
    }
    refreshActionToggles();
    return true;
  } catch (const std::exception& e) {
    recoverFromTickError(e.what());
  } catch (...) {
    recoverFromTickError("unknown error");
  }
  return ourAction(command) != Act::Count;
}

static int toggleAction(int command) {
  const Act a = ourAction(command);
  if (a == Act::Count) return -1;
  try {
    return toggleActionState(a);
  } catch (...) {
    return -1;
  }
}

static bool hookCommand(int command, int flag) {
  (void)flag;
  return dispatchCommand(command);
}

static bool hookCommand2(KbdSectionInfo* sec, int command, int val, int valhw,
                         int relmode, HWND hwnd) {
  (void)sec; (void)val; (void)valhw; (void)relmode; (void)hwnd;
  return dispatchCommand(command);
}

extern "C" REAPER_PLUGIN_DLL_EXPORT int REAPER_PLUGIN_ENTRYPOINT(
    REAPER_PLUGIN_HINSTANCE hInstance, reaper_plugin_info_t* rec) {
  (void)hInstance;
  if (!rec) {
    // Plugin unloading.
    if (g_rec && g_unsupported) {
      // Stub mode registered the timer and nothing else, and there is no
      // session to leave (leaveSession would call into REAPER).
      g_rec->Register("-timer", (void*)timerTick);
      g_rec = nullptr;
      return 0;
    }
    if (g_rec) {
      g_rec->Register("-timer", (void*)timerTick);
      g_rec->Register("-hookcommand", (void*)hookCommand);
      g_rec->Register("-hookcommand2", (void*)hookCommand2);
      g_rec->Register("-atexit", (void*)restoreAllItemTints);
      g_rec->Register("-projectconfig", &g_tintLedgerReg);
      g_rec->Register("-projectconfig", &g_notesReg);
      unregisterNoteHooks(g_rec);
      g_rec->Register("-toggleaction", (void*)toggleAction);
      for (auto& a : g_actions) g_rec->Register("-custom_action", &a);
    }
    leave_question::unwatchQuit();
    g_unloading = true;  // REAPER is on its way out: leave its project alone
    cursorStop();
    leaveSession("", json::object(), "");
    g_rec = nullptr;
    return 0;
  }
  if (rec->caller_version != REAPER_PLUGIN_VERSION || !rec->GetFunc) return 0;
  // A missing import used to abort the load, which left the user with an app
  // that calls the extension "not running" and no hint why. Load anyway and
  // let the app explain: too old a REAPER (by version, or by a missing
  // function) runs the stub mode, which touches no REAPER API past this point.
  const int missingApis = REAPERAPI_LoadAPI(rec->GetFunc);
  const std::string appVersion = GetAppVersion ? GetAppVersion() : "";
  g_reaperVersion = reaperVersionLabel(appVersion);
  if (missingApis != 0 || !reaperVersionSupported(appVersion)) {
    g_unsupported = true;
    g_rec = rec;
    rec->Register("timer", (void*)timerTick);
    reamesh_ctl_start();
    return 1;
  }

  g_rec = rec;
  // Ruler lanes: fetched one by one, never through REAPERAPI_LoadAPI (see
  // loadRulerLaneApi); an older REAPER simply runs lane-blind.
  loadRulerLaneApi(rec->GetFunc, appVersion);
  // Lasting per-install network identity: persisted under REAPER's resource
  // dir, so this machine keeps one peer id across sessions and restarts
  // (remembered hosts, tickets that survive). Resettable from the app.
  {
    const std::string idPath = std::string(GetResourcePath()) + "/reamesh-identity.key";
    reamesh_identity_init(idPath.c_str());
  }
  for (size_t i = 0; i < (size_t)Act::Count; ++i) {
    g_actionCmd[i] = rec->Register("custom_action", &g_actions[i]);
    g_actionToggleSent[i] = -1;
  }
  rec->Register("toggleaction", (void*)toggleAction);
  rec->Register("hookcommand", (void*)hookCommand);
  rec->Register("hookcommand2", (void*)hookCommand2);
  rec->Register("timer", (void*)timerTick);
  // Restore real item colours when REAPER quits. Probably only after the quit
  // prompt (dispatchCommand covers that); kept as a last tidy-up.
  rec->Register("atexit", (void*)restoreAllItemTints);
  // Every project save carries the real colours of tinted items; every load
  // puts them back (see the persisted-tint ledger).
  rec->Register("projectconfig", &g_tintLedgerReg);
  rec->Register("projectconfig", &g_notesReg);
  registerNoteHooks(rec);
  loadNotesShown();
  leave_question::watchQuit(GetMainHwnd(), mayQuit);
  reamesh_ctl_start();
  return 1;
}
