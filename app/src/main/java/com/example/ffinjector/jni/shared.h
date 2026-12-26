#pragma once
#include <cstdint>

struct Vec3 { float x, y, z; };

extern int g_fd;
extern uintptr_t g_base;

extern uintptr_t OFF_PM;
extern uintptr_t OFF_LP;
extern uintptr_t OFF_EL;
extern uintptr_t OFF_HEAD;
extern uintptr_t OFF_POS;

void start_antiban_loop(int pid);
void set_active(bool on);
void set_trigger(bool held);
