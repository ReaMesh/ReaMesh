// The question before leaving a session, with buttons that say what they do, and
// the ways to quit REAPER that don't go through its actions (the window's close
// button; Quit in the Dock on macOS). One file per platform: leave_question_mac.mm,
// leave_question_win.cpp, leave_question_linux.cpp.
//
// Everything here runs on REAPER's main thread.
#pragma once

#include <string>

namespace leave_question {

// UTF-8, one paragraph each.
struct Text {
  std::string title, body;
  std::string stay, leave;  // the buttons
};

// Shows the question over REAPER's main window and waits for the answer. True:
// leave. Closing it in any other way (Escape, its close button) means stay.
bool ask(void* main, const Text& text);

// Some modal dialog is open in REAPER.
bool dialogOpen(void* main);

// Calls `mayQuit` before REAPER quits by a way that isn't an action; false keeps
// it running. Not called when the system is logging out or shutting down.
void watchQuit(void* main, bool (*mayQuit)());
void unwatchQuit();

}  // namespace leave_question
