// Platforms without a cursor layer.
#include "cursor_overlay.h"

namespace cursor_overlay {

bool attach(void*, const Host&) { return false; }
void detach() {}
bool draws() { return false; }
void setShowCursors(bool) {}
void update(const Remote&) {}
void setFollow(const std::string&, const std::string&, const std::string&) {}
void setMarks(const std::vector<Mark>&) {}
void setRecordings(const std::vector<Recording>&) {}
void showPing(const Ping&) {}
void clearPings() {}
void tick() {}
bool sampleLocal(Local*) { return false; }
bool viewSize(double*, double*) { return false; }
double pixelScale() { return 1; }
bool mouseHeld() { return false; }
void setNotes(const std::vector<Note>&, bool) {}
void openNote(const std::string&) {}
std::string openedNote() { return {}; }
bool editNote(const std::string&) { return false; }
std::string editedNote() { return {}; }
void endNote(bool) {}
void settleNotes() {}
bool noteInUse() { return false; }
bool notesMoving() { return false; }
NoteSupport noteSupport() { return {}; }
int noteKey(void*) { return 0; }
bool isNoteField(void*) { return false; }
#ifdef __linux__
void* swellFunc(const char*) { return nullptr; }
#endif

}  // namespace cursor_overlay
