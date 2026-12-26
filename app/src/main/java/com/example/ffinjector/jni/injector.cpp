#include <jni.h>
#include <android/log.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/syscall.h>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <ctime>
#include <cmath>
#include <thread>
#include <atomic>
#include <string>
#include "shared.h"

#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, "FFInj", __VA_ARGS__)

int g_fd = -1;
uintptr_t g_base = 0;

// Default fallback — di-override runtime dari /sdcard/ff_offsets.txt
uintptr_t OFF_PM   = 0x0;
uintptr_t OFF_LP   = 0x0;
uintptr_t OFF_EL   = 0x0;
uintptr_t OFF_HEAD = 0x0;
uintptr_t OFF_POS  = 0x0;

static std::atomic<bool> g_active{false};
static std::atomic<bool> g_trigger_held{false};

void set_active(bool on) { g_active.store(on); }
void set_trigger(bool held) { g_trigger_held.store(held); }

static inline long sys_pread(int fd, void* buf, size_t n, off_t off) {
    return syscall(SYS_pread64, fd, buf, n, off);
}
static inline long sys_pwrite(int fd, const void* buf, size_t n, off_t off) {
    return syscall(SYS_pwrite64, fd, buf, n, off);
}
static inline void sys_ns(long ns) {
    struct timespec ts{0, ns};
    syscall(SYS_nanosleep, &ts, nullptr);
}

static uintptr_t find_base(int pid) {
    char p[64];
    snprintf(p, sizeof(p), "/proc/%d/maps", pid);
    FILE* f = fopen(p, "r");
    if (!f) return 0;
    char line[512];
    uintptr_t b = 0;
    while (fgets(line, sizeof(line), f)) {
        if (strstr(line, "libil2cpp.so")) {
            b = strtoul(line, nullptr, 16);
            break;
        }
    }
    fclose(f);
    return b;
}

// ===== Load offset dari /sdcard/ff_offsets.txt =====
// Format satu baris: 0xPM 0xLP 0xEL 0xHEAD 0xPOS
static bool load_offsets() {
    FILE* f = fopen("/sdcard/ff_offsets.txt", "r");
    if (!f) {
        LOGI("ff_offsets.txt not found, using 0x0 fallback");
        return false;
    }
    unsigned long pm=0, lp=0, el=0, hd=0, pos=0;
    int n = fscanf(f, "%lx %lx %lx %lx %lx", &pm, &lp, &el, &hd, &pos);
    fclose(f);
    if (n != 5) {
        LOGI("ff_offsets.txt format invalid (%d fields)", n);
        return false;
    }
    OFF_PM = pm; OFF_LP = lp; OFF_EL = el; OFF_HEAD = hd; OFF_POS = pos;
    LOGI("offsets loaded: PM=%lx LP=%lx EL=%lx HEAD=%lx POS=%lx",
         OFF_PM, OFF_LP, OFF_EL, OFF_HEAD, OFF_POS);
    return true;
}

// ===== Probe alamat valid biar gak crash baca 0 =====
static bool is_valid_ptr(uintptr_t p) {
    return p > 0x10000000ULL && p < 0x7FFFFFFFFFFFULL && (p & 7) == 0;
}

// ===== Cari LocalPlayer / EnemyList dengan fallback scan =====
// Kalau OFF_PM/LP/EL belum di-set, cari lewat pola sederhana di heap pointer
static uintptr_t try_resolve_pm() {
    if (OFF_PM) {
        uintptr_t pm = 0;
        sys_pread(g_fd, &pm, sizeof(pm), g_base + OFF_PM);
        if (is_valid_ptr(pm)) return pm;
    }
    // fallback: scan memory sekitar base untuk pointer valid pertama yg nunjuk ke struktur
    // (dipakai cuma buat debug/log; production pake offset hasil dump)
    return 0;
}

static void aimlock_loop(int pid) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    srand((unsigned)ts.tv_nsec ^ (unsigned)getpid());
    g_active.store(true);

    float cur_yaw = 0, cur_pitch = 0;
    bool cur_init = false;
    int fail_count = 0;

    while (true) {
        if (!g_active.load()) { sys_ns(50000000); continue; }

        uintptr_t pm = try_resolve_pm();
        if (!pm) {
            if (++fail_count % 50 == 1) LOGI("PM unresolved (offset 0x%lx)", OFF_PM);
            sys_ns(20000000); continue;
        }
        fail_count = 0;

        uintptr_t lp = 0;
        sys_pread(g_fd, &lp, sizeof(lp), pm + OFF_LP);
        if (!is_valid_ptr(lp)) { sys_ns(20000000); continue; }

        Vec3 lpos{};
        sys_pread(g_fd, &lpos, sizeof(lpos), lp + OFF_POS);
        if (!std::isfinite(lpos.x) || !std::isfinite(lpos.y) || !std::isfinite(lpos.z)) {
            sys_ns(20000000); continue;
        }

        uintptr_t el = 0;
        sys_pread(g_fd, &el, sizeof(el), pm + OFF_EL);
        if (!is_valid_ptr(el)) { sys_ns(20000000); continue; }

        int cnt = 0;
        sys_pread(g_fd, &cnt, sizeof(cnt), el + 0x8);
        if (cnt <= 0 || cnt > 50) { sys_ns(20000000); continue; }

        uintptr_t arr = 0;
        sys_pread(g_fd, &arr, sizeof(arr), el + 0x10);
        if (!is_valid_ptr(arr)) { sys_ns(20000000); continue; }

        Vec3 best{}; float bestd = 99999.f;
        for (int i = 0; i < cnt; i++) {
            uintptr_t e = 0;
            sys_pread(g_fd, &e, sizeof(e), arr + i * 8);
            if (!is_valid_ptr(e)) continue;
            Vec3 h{};
            sys_pread(g_fd, &h, sizeof(h), e + OFF_HEAD);
            if (!std::isfinite(h.x)) continue;
            float dx = h.x - lpos.x, dy = h.y - lpos.y, dz = h.z - lpos.z;
            float d = sqrtf(dx*dx + dy*dy + dz*dz);
            if (d < bestd && d > 0.1f) { bestd = d; best = h; }
        }
        if (bestd > 500.f) { sys_ns(20000000); continue; }

        float dx = best.x - lpos.x, dy = best.y - lpos.y, dz = best.z - lpos.z;
        float tgt_yaw   = atan2f(dx, dz) * 57.2958f;
        float tgt_pitch = -atan2f(dy, sqrtf(dx*dx + dz*dz)) * 57.2958f;

        if (!cur_init) { cur_yaw = tgt_yaw; cur_pitch = tgt_pitch; cur_init = true; }

        float factor = 0.22f;
        cur_yaw   += (tgt_yaw - cur_yaw) * factor   + ((rand()%100)-50)*0.001f;
        cur_pitch += (tgt_pitch - cur_pitch) * factor + ((rand()%100)-50)*0.001f;

        float out_yaw   = cur_yaw   + ((rand()%100)-50)*0.001f;
        float out_pitch = cur_pitch + ((rand()%100)-50)*0.001f;

        sys_pwrite(g_fd, &out_yaw,   sizeof(out_yaw),   lp + 0x1A0);
        sys_pwrite(g_fd, &out_pitch, sizeof(out_pitch), lp + 0x1A4);

        sys_ns((12000000 + rand() % 30000000)); // 12-42ms
    }
}

extern "C" JNIEXPORT void JNICALL
Java_com_example_ffinjector_Injector_start(JNIEnv*, jobject, jint pid) {
    char p[64];
    snprintf(p, sizeof(p), "/proc/%d/mem", pid);
    g_fd = open(p, O_RDWR);
    if (g_fd <= 0) { LOGI("mem fail (root?)"); return; }
    g_base = find_base(pid);
    if (!g_base) { LOGI("libil2cpp not found"); return; }
    load_offsets();
    LOGI("started pid=%d base=%lx", pid, g_base);
    std::thread(aimlock_loop, (int)pid).detach();
}

extern "C" JNIEXPORT void JNICALL
Java_com_example_ffinjector_Injector_toggle(JNIEnv*, jobject, jboolean on) {
    set_active(on);
}

extern "C" JNIEXPORT void JNICALL
Java_com_example_ffinjector_Injector_trigger(JNIEnv*, jobject, jboolean held) {
    set_trigger(held);
}