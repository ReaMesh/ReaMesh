// Linux part of leave_question.h. SWELL's message box only has its own button
// labels, so the question is answered with Yes and No here.

// SWELL defines min/max as macros, which libstdc++ does not guard against.
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "../WDL/swell/swell-types.h"
#include "leave_question.h"

namespace cursor_overlay {
void* swellFunc(const char* name);  // cursor_overlay_linux.cpp
}

namespace leave_question {
namespace {

bool (*g_mayQuit)() = nullptr;
HWND g_main = nullptr;
WNDPROC g_prev = nullptr;

template <class Fn>
Fn swell(const char* name) {
  return reinterpret_cast<Fn>(cursor_overlay::swellFunc(name));
}
using GetLong = LONG_PTR (*)(HWND, int);
using SetLong = LONG_PTR (*)(HWND, int, LONG_PTR);

LRESULT mainProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
  const WNDPROC prev = g_prev;
  if (msg == WM_CLOSE && g_mayQuit && !g_mayQuit()) return 1;
  if (msg == WM_DESTROY) unwatchQuit();
  return prev ? prev(h, msg, wp, lp) : 0;
}

}  // namespace

bool ask(void* main, const Text& text) {
  const auto box = swell<int (*)(HWND, const char*, const char*, int)>("MessageBox");
  // Without a way to ask, what the user did counts.
  return !box || box(static_cast<HWND>(main), (text.title + "\n\n" + text.body).c_str(), "ReaMesh", MB_YESNO) == IDYES;
}

bool dialogOpen(void* main) {
  const auto enabled = swell<bool (*)(HWND)>("IsWindowEnabled");
  return main && enabled && !enabled(static_cast<HWND>(main));
}

void watchQuit(void* main, bool (*mayQuit)()) {
  const auto get = swell<GetLong>("GetWindowLong");
  const auto set = swell<SetLong>("SetWindowLong");
  if (!main || !get || !set) return;
  const HWND h = static_cast<HWND>(main);
  g_prev = reinterpret_cast<WNDPROC>(get(h, GWL_WNDPROC));
  if (!g_prev) return;
  g_mayQuit = mayQuit;
  g_main = h;
  set(h, GWL_WNDPROC, reinterpret_cast<LONG_PTR>(&mainProc));
}

void unwatchQuit() {
  const auto get = swell<GetLong>("GetWindowLong");
  const auto set = swell<SetLong>("SetWindowLong");
  const auto alive = swell<bool (*)(HWND)>("IsWindow");
  if (g_main && get && set && alive && alive(g_main) &&
      get(g_main, GWL_WNDPROC) == reinterpret_cast<LONG_PTR>(&mainProc))
    set(g_main, GWL_WNDPROC, reinterpret_cast<LONG_PTR>(g_prev));
  g_mayQuit = nullptr;
  g_main = nullptr;
}

}  // namespace leave_question
