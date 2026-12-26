#include <android/log.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/syscall.h>
#include <time.h>
#include <cstdlib>
#include <cstring>
#include <cmath>
#include <thread>
#include <atomic>
#include "shared.h"

#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, "FFAntiBan", __VA_ARGS__)

static std::atomic<bool> g_active{false};
static std::atomic<bool> g_trigger_held{false};

void set_active(bool on) { g_active.store(on); }
void set_trigger(bool held) { g_trigger_held.store(held); }

static uint64_t g_seed = 0;

static void init_seed() {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    g_seed = (uint64_t)ts.tv_nsec ^ ((uint64_t)getpid() << 32) ^ (uint64_t)ts.tv_sec;
    srand((unsigned)g_seed);
}

static uint32_t rnd(uint32_t min, uint32_t max) {
    return min + (rand() % (max - min + 1));
}

static inline long sys_nanosleep(long ns) {
    struct timespec ts{0, ns};
    return syscall(SYS_nanosleep, &ts, nullptr);
}

static inline long sys_pread(int fd, void* buf, size_t n, off_t off) {
    return syscall(SYS_pread64, fd, buf, n, off);
}

static inline long sys_pwrite(int fd, const void* buf, size_t n, off_t off) {
    return syscall(SYS_pwrite64, fd, buf, n, off);
}

static float smooth_aim(float current, float target, float factor) {
    float diff = target - current;
    float step = diff * factor;
    step += ((rand() % 100) - 50) * 0.001f;
    return current + step;
}

static bool is_in_match(uintptr_t lp) {
    int state = 0;
    sys_pread(g_fd, &state, sizeof(state), lp + 0x2A0);
    return state == 2;
}

struct SessionProfile {
    uint32_t min_delay_ms;
    uint32_t max_delay_ms;
    float jitter_deg;
    float smooth_factor;
    bool use_trigger_key;
};

static SessionProfile g_profile;

static void init_profile() {
    g_profile.min_delay_ms    = rnd(8, 15);
    g_profile.max_delay_ms    = rnd(30, 55);
    g_profile.jitter_deg      = 0.10f + (rand() % 20) * 0.01f;
    g_profile.smooth_factor   = 0.15f + (rand() % 15) * 0.01f;
    g_profile.use_trigger_key = (rand() % 2) == 1;
    LOGI("profile: delay=%u-%u jitter=%.2f smooth=%.2f trig=%d",
         g_profile.min_delay_ms, g_profile.max_delay_ms,
         g_profile.jitter_deg, g_profile.smooth_factor,
         g_profile.use_trigger_key);
}

static void hardened_loop(int pid) {
    init_seed();
    init_profile();
    g_active.store(true); // auto aktif setelah inject

    float cur_yaw = 0, cur_pitch = 0;
    bool cur_init = false;

    while (true) {
        if (!g_active.load()) {
            sys_nanosleep(50000000);
            continue;
        }

        uintptr_t pm = 0;
        sys_pread(g_fd, &pm, sizeof(pm), g_base + OFF_PM);
        if (!pm) { sys_nanosleep(20000000); continue; }

        uintptr_t lp = 0;
        sys_pread(g_fd, &lp, sizeof(lp), pm + OFF_LP);
        if (!lp) { sys_nanosleep(20000000); continue; }

        if (!is_in_match(lp)) {
            sys_nanosleep(100000000);
            continue;
        }

        if (g_profile.use_trigger_key && !g_trigger_held.load()) {
            sys_nanosleep(15000000);
            continue;
        }

        Vec3 lpos{};
        sys_pread(g_fd, &lpos, sizeof(lpos), lp + OFF_POS);

        uintptr_t el = 0;
        sys_pread(g_fd, &el, sizeof(el), pm + OFF_EL);
        if (!el) { sys_nanosleep(20000000); continue; }

        int cnt = 0;
        sys_pread(g_fd, &cnt, sizeof(cnt), el + 0x8);
        if (cnt <= 0 || cnt > 50) { sys_nanosleep(20000000); continue; }

        uintptr_t arr = 0;
        sys_pread(g_fd, &arr, sizeof(arr), el + 0x10);

        Vec3 best{}; float bestd = 99999.f;
        for (int i = 0; i < cnt; i++) {
            uintptr_t e = 0;
            sys_pread(g_fd, &e, sizeof(e), arr + i * 8);
            if (!e) continue;
            Vec3 h{};
            sys_pread(g_fd, &h, sizeof(h), e + OFF_HEAD);
            float dx = h.x - lpos.x, dy = h.y - lpos.y, dz = h.z - lpos.z;
            float d = sqrtf(dx*dx + dy*dy + dz*dz);
            if (d < bestd) { bestd = d; best = h; }
        }
        if (bestd > 500.f) { sys_nanosleep(20000000); continue; }

        float dx = best.x - lpos.x, dy = best.y - lpos.y, dz = best.z - lpos.z;
        float tgt_yaw   = atan2f(dx, dz) * 57.2958f;
        float tgt_pitch = -atan2f(dy, sqrtf(dx*dx + dz*dz)) * 57.2958f;

        if (!cur_init) { cur_yaw = tgt_yaw; cur_pitch = tgt_pitch; cur_init = true; }

        cur_yaw   = smooth_aim(cur_yaw, tgt_yaw, g_profile.smooth_factor);
        cur_pitch = smooth_aim(cur_pitch, tgt_pitch, g_profile.smooth_factor);

        float jy = ((rand() % 100) - 50) * g_profile.jitter_deg * 0.01f;
        float jp = ((rand() % 100) - 50) * g_profile.jitter_deg * 0.01f;

        float out_yaw   = cur_yaw + jy;
        float out_pitch = cur_pitch + jp;

        sys_pwrite(g_fd, &out_yaw,   sizeof(out_yaw),   lp + 0x1A0);
        sys_pwrite(g_fd, &out_pitch, sizeof(out_pitch), lp + 0x1A4);

        sys_nanosleep((rnd(g_profile.min_delay_ms, g_profile.max_delay_ms)) * 1000000L);
    }
}

void start_antiban_loop(int pid) {
    std::thread(hardened_loop, pid).detach();
}