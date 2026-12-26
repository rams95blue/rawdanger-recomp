#pragma once

#include <cstdint>
#include <string>

void start_profile(std::uint64_t from_frame);
void write_profile(const char *path);
// rawdanger-recomp v0.10.43: the slow watchdog's profile. profile_note_thread() is called once on the emulation thread (it is the one
// sampled); profile_burst() samples it for `seconds` from any thread, on a thread of its own, and writes the list to `path` after
// (false when a burst already runs, or where this is not built: Linux has none yet).
void profile_note_thread();
bool profile_burst(const std::string &path, double seconds);
