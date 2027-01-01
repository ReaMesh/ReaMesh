// Windows part of leave_question.h: a task dialog, and a subclass of the main
// window for its close button.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <commctrl.h>

#include "leave_question.h"

namespace leave_question {
namespace {

constexpr UINT_PTR kSubclassId = 0x524D5155;  // "RMQU"
constexpr int kLeave = 100;

bool (*g_mayQuit)() = nullptr;
HWND g_main = nullptr;

std::wstring widen(const std::string& s) {
  const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
  std::wstring w(static_cast<size_t>(n > 0 ? n : 0), L'\0');
  if (n > 0) MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
  return w;
}

LRESULT CALLBACK mainProc(HWND h, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR) {
  if (msg == WM_CLOSE && g_mayQuit && !g_mayQuit()) return 0;
  if (msg == WM_NCDESTROY) RemoveWindowSubclass(h, mainProc, kSubclassId);
  return DefSubclassProc(h, msg, wp, lp);
}

}  // namespace

bool ask(void* main, const Text& text) {
  const HWND owner = static_cast<HWND>(main);
  const std::wstring title = widen(text.title), body = widen(text.body);
  const std::wstring stay = widen(text.stay), leave = widen(text.leave);
  // Looked up at run time: only version 6 of the common controls has it, and
  // whether REAPER's process loads that one is up to REAPER's manifest.
  using TaskDialogIndirectFn = HRESULT(WINAPI*)(const TASKDIALOGCONFIG*, int*, int*, BOOL*);
  if (const HMODULE lib = LoadLibraryW(L"comctl32.dll")) {
    const auto show = reinterpret_cast<TaskDialogIndirectFn>(
        reinterpret_cast<void*>(GetProcAddress(lib, "TaskDialogIndirect")));
    const TASKDIALOG_BUTTON buttons[] = {{kLeave, leave.c_str()}, {IDCANCEL, stay.c_str()}};
    TASKDIALOGCONFIG c{};
    c.cbSize = sizeof c;
    c.hwndParent = owner;
    c.dwFlags = TDF_POSITION_RELATIVE_TO_WINDOW | TDF_ALLOW_DIALOG_CANCELLATION;
    c.pszWindowTitle = L"ReaMesh";
    c.pszMainInstruction = title.c_str();
    c.pszContent = body.c_str();
    c.cButtons = ARRAYSIZE(buttons);
    c.pButtons = buttons;
    c.nDefaultButton = IDCANCEL;
    int pressed = 0;
    const bool shown = show && SUCCEEDED(show(&c, &pressed, nullptr, nullptr));
    FreeLibrary(lib);
    if (shown) return pressed == kLeave;
  }
  return MessageBoxW(owner, (title + L"\n\n" + body).c_str(), L"ReaMesh", MB_YESNO | MB_DEFBUTTON2) == IDYES;
}

bool dialogOpen(void* main) { return main && !IsWindowEnabled(static_cast<HWND>(main)); }

void watchQuit(void* main, bool (*mayQuit)()) {
  g_mayQuit = mayQuit;
  g_main = static_cast<HWND>(main);
  if (g_main) SetWindowSubclass(g_main, mainProc, kSubclassId, 0);
}

void unwatchQuit() {
  g_mayQuit = nullptr;
  if (g_main) RemoveWindowSubclass(g_main, mainProc, kSubclassId);
  g_main = nullptr;
}

}  // namespace leave_question
