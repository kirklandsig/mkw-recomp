#pragma once
// mali_arena.c: the memory of Mali's shader compiler.
#ifdef __ANDROID__
void mali_arena_install(void);   // once, after the driver is loaded and before a pipeline is made
void mali_arena_trim(void);      // after a program that took gigabytes: what is free of them goes back
#else
static inline void mali_arena_install(void) {}
static inline void mali_arena_trim(void) {}
#endif
