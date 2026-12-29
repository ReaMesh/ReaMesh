// FFI smoke test: drives the Rust library through the exact C ABI the REAPER
// extension uses: one owner hosting a temp project, one client joining over
// loopback, downloading the files and exchanging edits. No REAPER needed.
//
// Build & run (from the repo root, after ./build.sh):
//   clang++ -std=c++20 -Iextension/include tools/ffi_smoke.cpp \
//     rust/target/release/libreamesh.a \
//     -framework CoreFoundation -framework Security \
//     -framework SystemConfiguration -lresolv -o /tmp/ffi_smoke && /tmp/ffi_smoke
// Linux:
//   g++ -std=c++20 -Iextension/include tools/ffi_smoke.cpp \
//     rust/target/release/libreamesh.a -lpthread -ldl -lm \
//     -o /tmp/ffi_smoke && /tmp/ffi_smoke

#include "reamesh_ffi.h"

#include <unistd.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>

namespace fs = std::filesystem;

static std::string take(char* raw) {
  std::string out = raw ? raw : "";
  reamesh_free_string(raw);
  return out;
}

static bool drainUntil(ReameshHandle* h, const char* needle, int seconds) {
  auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
  while (std::chrono::steady_clock::now() < deadline) {
    std::string out = take(reamesh_drain_remote(h));
    if (out.find(needle) != std::string::npos) {
      printf("  drained: %s\n", out.c_str());
      return true;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
  }
  return false;
}

// Extract a top-level string value from a flat JSON object (good enough for
// the status/session payloads this test reads).
static std::string jsonStr(const std::string& js, const std::string& key) {
  std::string pat = "\"" + key + "\":\"";
  size_t p = js.find(pat);
  if (p == std::string::npos) return "";
  p += pat.size();
  size_t e = js.find('"', p);
  return e == std::string::npos ? "" : js.substr(p, e - p);
}

static bool pollNotes(ReameshHandle* h, const char* needle, int seconds) {
  auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
  while (std::chrono::steady_clock::now() < deadline) {
    if (take(reamesh_notes_poll(h, 0)).find(needle) != std::string::npos) return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
  }
  return false;
}

int main() {
  const auto base = fs::temp_directory_path() / ("reamesh-smoke-" + std::to_string(getpid()));
  const auto proj = base / "project";
  const auto staging = base / "staging";
  fs::create_directories(proj / "Audio");
  fs::create_directories(staging);
  // Only files the project references are shared, so the project names the wav.
  std::ofstream(proj / "Smoke.rpp")
      << "<REAPER_PROJECT 0.1\n  <ITEM\n    <SOURCE WAVE\n      FILE \"Audio/kick.wav\"\n    >\n  >\n>\n";
  {
    std::ofstream wav(proj / "Audio" / "kick.wav", std::ios::binary);
    for (int i = 0; i < 1500000; ++i) wav.put((char)(i % 251));
  }

  printf("notes without a session...\n");
  const std::string note = "00000000000000000000000000000001";
  const std::string add = "{\"op\":\"add\",\"id\":\"" + note +
      "\",\"text\":\"snare\",\"place\":{\"t\":1.5,\"q\":3}}";
  if (reamesh_talk_cmd(nullptr, add.c_str())) {
    fprintf(stderr, "FAIL: a note without a project\n");
    return 1;
  }
  if (!reamesh_notes_load(nullptr,
          "{\"key\":\"P\",\"pid\":\"0123456789abcdef0123456789abcdef\",\"notes\":{},\"chat\":{}}") ||
      reamesh_notes_load(nullptr, nullptr) || !reamesh_talk_cmd(nullptr, add.c_str()) ||
      reamesh_talk_cmd(nullptr, nullptr) || !pollNotes(nullptr, "\"text\":\"snare\"", 1)) {
    fprintf(stderr, "FAIL: notes of the open project\n");
    return 1;
  }
  reamesh_notes_places(nullptr, ("{\"" + note + "\":{\"pos\":1.5,\"label\":\"1.3.00\",\"free\":true}}").c_str());
  reamesh_notes_places(nullptr, nullptr);
  {
    // Nothing new since that number: nothing to do.
    std::string polled = take(reamesh_notes_poll(nullptr, 0));
    size_t at = polled.find("\"rev\":");
    uint64_t rev = at == std::string::npos ? 0 : strtoull(polled.c_str() + at + 6, nullptr, 10);
    if (!rev || !take(reamesh_notes_poll(nullptr, rev)).empty()) {
      fprintf(stderr, "FAIL: notes poll with a known revision: %s\n", polled.c_str());
      return 1;
    }
  }

  printf("hosting...\n");
  ReameshHandle* owner = reamesh_host("Smoke", proj.c_str(), "Smoke.rpp", "");
  printf("browsing...\n");
  ReameshHandle* client = reamesh_join(staging.c_str(), nullptr);
  if (!owner || !client) {
    fprintf(stderr, "FAIL: init returned null\n");
    return 1;
  }
  std::string sid = jsonStr(take(reamesh_status(owner)), "session_id");

  printf("waiting for the client to discover session %s...\n", sid.c_str());
  auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(15);
  bool found = false;
  while (!getenv("REAMESH_SMOKE_TICKET") && std::chrono::steady_clock::now() < deadline) {
    if (take(reamesh_sessions(client)).find(sid) != std::string::npos) { found = true; break; }
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
  }

  printf("joining + downloading...\n");
  if (found) {
    if (!reamesh_join_session(client, sid.c_str(), "", "")) {
      fprintf(stderr, "FAIL: join_session refused\n");
      return 1;
    }
  } else {
    // No multicast (CI runners block it): dial the host from its invite link.
    std::string ticket;
    deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (ticket.empty() && std::chrono::steady_clock::now() < deadline) {
      ticket = take(reamesh_session_ticket(owner));
      if (ticket.empty()) std::this_thread::sleep_for(std::chrono::milliseconds(200));
    }
    printf("not discovered, joining by invite link\n");
    if (ticket.empty() || !reamesh_join_ticket(client, ticket.c_str(), "")) {
      fprintf(stderr, "FAIL: session never discovered and the invite-link join failed\n");
      return 1;
    }
  }
  std::string projectPath;
  deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
  while (std::chrono::steady_clock::now() < deadline) {
    std::string st = take(reamesh_status(client));
    std::string state = jsonStr(st, "state");
    if (state == "ready") { projectPath = jsonStr(st, "project_path"); break; }
    if (state == "failed") {
      fprintf(stderr, "FAIL: download failed: %s\n", st.c_str());
      return 1;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
  }
  if (projectPath.empty()) {
    fprintf(stderr, "FAIL: download never completed\n");
    return 1;
  }
  if (!fs::exists(projectPath) ||
      fs::file_size(fs::path(projectPath).parent_path() / "Audio" / "kick.wav") != 1500000) {
    fprintf(stderr, "FAIL: downloaded project incomplete at %s\n", projectPath.c_str());
    return 1;
  }
  printf("project downloaded to %s\n", projectPath.c_str());

  printf("waiting for the session mesh...\n");
  deadline = std::chrono::steady_clock::now() + std::chrono::seconds(15);
  while (std::chrono::steady_clock::now() < deadline &&
         (reamesh_peer_count(owner) == 0 || reamesh_peer_count(client) == 0)) {
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
  }
  if (reamesh_peer_count(owner) == 0 || reamesh_peer_count(client) == 0) {
    fprintf(stderr, "FAIL: session mesh never formed\n");
    return 1;
  }

  printf("notes in the session...\n");
  if (!pollNotes(client, "\"text\":\"snare\"", 15) ||
      !reamesh_talk_cmd(client, ("{\"op\":\"done\",\"id\":\"" + note + "\",\"done\":true}").c_str()) ||
      reamesh_talk_cmd(client, ("{\"op\":\"del\",\"id\":\"" + note + "\"}").c_str()) ||
      !pollNotes(owner, "\"done\":true", 10)) {
    fprintf(stderr, "FAIL: notes never made it through the session (owner: %s, client: %s)\n",
            take(reamesh_notes_poll(owner, 0)).c_str(), take(reamesh_notes_poll(client, 0)).c_str());
    return 1;
  }

  printf("owner pushes a track...\n");
  reamesh_push_local(owner,
      "{\"tracks\":{\"{SMOKE-1}\":{\"present\":true,\"index\":0,\"name\":\"Vox\","
      "\"vol\":0.8,\"pan\":0.1,\"mute\":false,\"fxen\":true}}}");
  if (!drainUntil(client, "Vox", 10)) {
    fprintf(stderr, "FAIL: client never drained the owner's track\n");
    return 1;
  }

  printf("client proposes a rename (after the owner-priority window)...\n");
  std::this_thread::sleep_for(std::chrono::milliseconds(3200));
  reamesh_push_local(client, "{\"tracks\":{\"{SMOKE-1}\":{\"name\":\"Lead Vox\"}}}");
  if (!drainUntil(owner, "Lead Vox", 10)) {
    fprintf(stderr, "FAIL: owner never drained the client's proposal\n");
    return 1;
  }

  // No echo: both queues must be quiet once the proposal is confirmed
  // (confirmation is swallowed client-side, application re-baselined
  // owner-side).
  std::this_thread::sleep_for(std::chrono::milliseconds(4000));
  std::string ra = take(reamesh_drain_remote(owner));
  std::string rb = take(reamesh_drain_remote(client));
  if (ra != "[]" || rb != "[]") {
    fprintf(stderr, "FAIL: echo detected (owner: %s, client: %s)\n", ra.c_str(), rb.c_str());
    return 1;
  }

  // The item references the snare the owner records next: the owner serves a
  // file outside the manifest only while the live doc references it.
  printf("owner pushes a media item...\n");
  reamesh_push_local(owner,
      "{\"items\":{\"{SMOKE-I1}\":{\"present\":true,\"track\":\"{SMOKE-1}\","
      "\"chunk\":\"<ITEM\\nPOSITION 2.5\\n<SOURCE WAVE\\nFILE \\\"Audio/snare.wav\\\"\\n>\\n>\"}}}");
  if (!drainUntil(client, "POSITION 2.5", 10)) {
    fprintf(stderr, "FAIL: client never drained the owner's item\n");
    return 1;
  }

  printf("client fetches media that appeared mid-session...\n");
  {
    std::ofstream wav(proj / "Audio" / "snare.wav", std::ios::binary);
    for (int i = 0; i < 300000; ++i) wav.put((char)(i % 241));
  }
  const fs::path clientSnare = fs::path(projectPath).parent_path() / "Audio" / "snare.wav";
  deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
  while (std::chrono::steady_clock::now() < deadline && !fs::exists(clientSnare)) {
    reamesh_fetch_file(client, "Audio/snare.wav");
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
  }
  if (!fs::exists(clientSnare) || fs::file_size(clientSnare) != 300000) {
    fprintf(stderr, "FAIL: mid-session media fetch never completed\n");
    return 1;
  }

  reamesh_shutdown(client);
  reamesh_shutdown(owner);
  fs::remove_all(base);
  printf("OK: %s, file transfer, track + item round trips, media fetch, notes, no echo\n", found ? "discovery" : "invite-link join");
  return 0;
}
