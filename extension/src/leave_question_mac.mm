// macOS part of leave_question.h: an NSAlert, SWELL's window procedure for the
// close button and the app delegate for Quit in the Dock.
#import <Cocoa/Cocoa.h>
#import <objc/runtime.h>

#include "../WDL/swell/swell-types.h"
#include "leave_question.h"

// What REAPER's app delegate hands plug-ins: any SWELL function by name.
@interface NSObject (ReaMeshSwell)
- (void*)swellGetAPPAPIFunc;
@end

namespace leave_question {
namespace {

NSString* str(const std::string& s) { return [NSString stringWithUTF8String:s.c_str()] ?: @""; }

bool (*g_mayQuit)() = nullptr;
__weak id g_main = nil;
WNDPROC g_mainPrev = nullptr;
Method g_terminate = nullptr;
IMP g_terminatePrev = nullptr;

LONG_PTR (*g_getLong)(HWND, int) = nullptr;
LONG_PTR (*g_setLong)(HWND, int, LONG_PTR) = nullptr;

bool loadSwell() {
  if (g_getLong && g_setLong) return true;
  id app = NSApp.delegate;
  if (![app respondsToSelector:@selector(swellGetAPPAPIFunc)]) return false;
  auto* get = reinterpret_cast<void* (*)(const char*)>([app swellGetAPPAPIFunc]);
  if (!get) return false;
  g_getLong = reinterpret_cast<decltype(g_getLong)>(get("GetWindowLong"));
  g_setLong = reinterpret_cast<decltype(g_setLong)>(get("SetWindowLong"));
  return g_getLong && g_setLong;
}

LRESULT mainProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
  const WNDPROC prev = g_mainPrev;
  if (msg == WM_CLOSE && g_mayQuit && !g_mayQuit()) return 1;
  return prev ? prev(h, msg, wp, lp) : 0;
}

// Logging out, restarting and shutting down say so in the quit event.
bool systemQuits() {
  NSAppleEventDescriptor* why =
      [NSAppleEventManager.sharedAppleEventManager.currentAppleEvent attributeDescriptorForKeyword:kAEQuitReason];
  return why.enumCodeValue != 0 || why.typeCodeValue != 0;
}

NSApplicationTerminateReply shouldTerminate(id self, SEL cmd, NSApplication* app) {
  if (g_mayQuit && !systemQuits() && !g_mayQuit()) return NSTerminateCancel;
  return reinterpret_cast<NSApplicationTerminateReply (*)(id, SEL, NSApplication*)>(g_terminatePrev)(self, cmd, app);
}

}  // namespace

bool ask(void*, const Text& text) {
  @autoreleasepool {
    NSAlert* alert = [[NSAlert alloc] init];
    alert.messageText = str(text.title);
    alert.informativeText = str(text.body);
    NSButton* stay = [alert addButtonWithTitle:str(text.stay)];
    [alert addButtonWithTitle:str(text.leave)];
    // Return and Escape both stay. A button has one key, so Escape comes this way.
    id keys = [NSEvent addLocalMonitorForEventsMatchingMask:NSEventMaskKeyDown
                                                    handler:^NSEvent*(NSEvent* e) {
                                                      if (e.keyCode != 53) return e;
                                                      [stay performClick:nil];
                                                      return nil;
                                                    }];
    const NSModalResponse answer = [alert runModal];
    [NSEvent removeMonitor:keys];
    return answer == NSAlertSecondButtonReturn;
  }
}

bool dialogOpen(void*) { return NSApp.modalWindow != nil; }

void watchQuit(void* main, bool (*mayQuit)()) {
  g_mayQuit = mayQuit;
  if (main && loadSwell()) {
    g_main = (__bridge id)main;
    g_mainPrev = reinterpret_cast<WNDPROC>(g_getLong(static_cast<HWND>(main), GWL_WNDPROC));
    if (g_mainPrev) g_setLong(static_cast<HWND>(main), GWL_WNDPROC, reinterpret_cast<LONG_PTR>(&mainProc));
  }
  g_terminate = class_getInstanceMethod(object_getClass(NSApp.delegate), @selector(applicationShouldTerminate:));
  if (g_terminate) g_terminatePrev = method_setImplementation(g_terminate, reinterpret_cast<IMP>(&shouldTerminate));
}

void unwatchQuit() {
  g_mayQuit = nullptr;
  if (id main = g_main; main && g_mainPrev) {
    const HWND h = (__bridge HWND)main;
    if (g_getLong(h, GWL_WNDPROC) == reinterpret_cast<LONG_PTR>(&mainProc))
      g_setLong(h, GWL_WNDPROC, reinterpret_cast<LONG_PTR>(g_mainPrev));
  }
  g_main = nil;
  if (g_terminate && method_getImplementation(g_terminate) == reinterpret_cast<IMP>(&shouldTerminate))
    method_setImplementation(g_terminate, g_terminatePrev);
  g_terminate = nullptr;
}

}  // namespace leave_question
