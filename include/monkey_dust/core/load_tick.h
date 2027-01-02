#pragma once
// A long load calls this between its pieces (a pipeline made, a feature mesh read) so that the program can answer its window and move a progress bar.
// The program sets the function; none set: nothing happens.
namespace md {
inline void (*g_load_tick)(const char* what) = nullptr;
inline void LoadTick(const char* what) { if (g_load_tick) g_load_tick(what); }
}  // namespace md
