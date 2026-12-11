#ifndef SOURCE_REVERB224XSTORE_H_
#define SOURCE_REVERB224XSTORE_H_

// Snake Leg: the 224X reverb's settings (engine, program, variation, pots, levels) live in their
// own small file next to project.mt ("reverb224x.bin"), so Tracker CE's project file and old
// projects stay untouched. A project without the file gets the defaults (224X on, Concert Hall).

constexpr char cReverb224xFileNameInWorkspace[] = "Workspace/reverb224x.bin";
constexpr char cReverb224xFileInProjectsFormat[] = "%s/%s/reverb224x.bin";

bool reverb224xSaveFile(const char* path);
void reverb224xLoadFile(const char* path);
bool reverb224xCopyFile(const char* src, const char* dest);
void reverb224xReset();

// The UI calls this after every edit, so the workspace autosave picks it up.
void reverb224xMarkChanged();

#endif /* SOURCE_REVERB224XSTORE_H_ */
