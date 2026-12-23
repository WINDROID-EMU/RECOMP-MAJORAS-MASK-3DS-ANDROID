// runtime/platform.h on Linux (and other POSIX systems without Apple's frameworks).
#include "platform.h"

#include <SDL3/SDL.h>
#include <dirent.h>
#if !defined(__ANDROID__)
#include <execinfo.h>
#endif
#include <dlfcn.h>
#include <sched.h>
#include <semaphore.h>
#include <signal.h>
#include <sys/syscall.h>
#include <ucontext.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <climits>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#include "uiview.h"

namespace platform {

std::string exe_path() {
#ifdef __ANDROID__
    return "";
#else
    char buf[PATH_MAX];
    const ssize_t n = readlink("/proc/self/exe", buf, sizeof buf - 1);
    return n > 0 ? std::string(buf, (size_t)n) : "";
#endif
}

std::string app_data_dir() {
#ifdef __ANDROID__
    if (const char *p = SDL_GetAndroidInternalStoragePath(); p && *p) return p;
    if (const char *p = SDL_GetAndroidExternalStoragePath(); p && *p) return p;
    return ".";
#else
    if (const char *x = getenv("XDG_DATA_HOME"); x && *x == '/') return std::string(x) + "/3dsrecomp";
    const char *home = getenv("HOME");
    return std::string(home ? home : ".") + "/.local/share/3dsrecomp";
#endif
}

const char *module_suffix() { return ".so"; }

void open_folder(const std::string &path) { SDL_OpenURL(("file://" + path).c_str()); }

std::string device_name() {
#ifdef HOST_NAME_MAX
    char name[HOST_NAME_MAX + 1] = {};
#else
    char name[256] = {};
#endif
    if (gethostname(name, sizeof name - 1) != 0 || !name[0]) return "Linux";
    return name;
}

void set_thread_interactive() { SDL_SetCurrentThreadPriority(SDL_THREAD_PRIORITY_HIGH); }

#ifdef __ANDROID__
namespace {
struct CpuTopo {
    cpu_set_t big{}, prime{}, little{};
    bool ok = false;
};
const CpuTopo &cpu_topo() {
    static const CpuTopo t = [] {
        CpuTopo res;
        CPU_ZERO(&res.big);
        CPU_ZERO(&res.prime);
        CPU_ZERO(&res.little);
        struct Info { int cpu; long freq; };
        std::vector<Info> infos;
        long min_f = LONG_MAX, max_f = 0;
        for (int i = 0; i < 64; i++) {
            char p[96];
            snprintf(p, sizeof p, "/sys/devices/system/cpu/cpu%d/cpufreq/cpuinfo_max_freq", i);
            FILE *f = fopen(p, "r");
            if (!f) continue;
            long hz = 0;
            if (fscanf(f, "%ld", &hz) == 1 && hz > 0) {
                infos.push_back({i, hz});
                min_f = std::min(min_f, hz);
                max_f = std::max(max_f, hz);
            }
            fclose(f);
        }
        if (infos.size() >= 2 && max_f > min_f) {
            for (const auto &in : infos) {
                if (in.freq <= min_f) CPU_SET(in.cpu, &res.little);
                else CPU_SET(in.cpu, &res.big);
                if (in.freq >= max_f) CPU_SET(in.cpu, &res.prime);
            }
            // If prime is a single core (e.g. X2 on SD8G1), also include the next tier so gx isn't alone if X2 throttles
            if (CPU_COUNT(&res.prime) == 1) {
                for (const auto &in : infos) {
                    if (in.freq > min_f && in.freq < max_f) {
                        CPU_SET(in.cpu, &res.prime);
                        break;
                    }
                }
            }
            res.ok = CPU_COUNT(&res.big) > 0 && CPU_COUNT(&res.little) > 0;
        }
        return res;
    }();
    return t;
}

struct AdpfApi {
    void *(*get_manager)() = nullptr;
    void *(*create_session)(void *, const int32_t *, size_t, int64_t) = nullptr;
    int (*report_duration)(void *, int64_t) = nullptr;
    void (*close_session)(void *) = nullptr;
    void *mgr = nullptr;
    bool loaded = false;
};
AdpfApi &adpf() {
    static AdpfApi api = [] {
        AdpfApi a;
        if (void *h = dlopen("libandroid.so", RTLD_NOW | RTLD_LOCAL)) {
            a.get_manager = (void *(*)())dlsym(h, "APerformanceHint_getManager");
            a.create_session = (void *(*)(void *, const int32_t *, size_t, int64_t))dlsym(h, "APerformanceHint_createSession");
            a.report_duration = (int (*)(void *, int64_t))dlsym(h, "APerformanceHint_reportActualWorkDuration");
            a.close_session = (void (*)(void *))dlsym(h, "APerformanceHint_closeSession");
            if (a.get_manager && a.create_session && a.report_duration) {
                a.mgr = a.get_manager();
                a.loaded = (a.mgr != nullptr);
            }
        }
        return a;
    }();
    return api;
}
std::mutex g_adpf_mtx;
std::vector<int32_t> g_adpf_tids;
void *g_adpf_session = nullptr;
bool g_adpf_dirty = false;
}  // namespace
#endif

void set_thread_cores(CoreClass c) {
#ifdef __ANDROID__
    const CpuTopo &t = cpu_topo();
    if (!t.ok) return;
    const cpu_set_t *m = nullptr;
    if (c == CoreClass::Big) m = &t.big;
    else if (c == CoreClass::Prime) m = &t.prime;
    else if (c == CoreClass::Little) m = &t.little;
    if (m && CPU_COUNT(m) > 0) sched_setaffinity(0, sizeof(*m), m);
#else
    (void)c;
#endif
}

void perf_hint_register_thread() {
#ifdef __ANDROID__
    if (!adpf().loaded) return;
    const int32_t tid = (int32_t)syscall(SYS_gettid);
    std::lock_guard<std::mutex> lk(g_adpf_mtx);
    if (std::find(g_adpf_tids.begin(), g_adpf_tids.end(), tid) == g_adpf_tids.end()) {
        g_adpf_tids.push_back(tid);
        g_adpf_dirty = true;
    }
#endif
}

void perf_hint_report_frame(int64_t actual_ns) {
#ifdef __ANDROID__
    auto &a = adpf();
    if (!a.loaded || actual_ns <= 0) return;
    std::lock_guard<std::mutex> lk(g_adpf_mtx);
    if (g_adpf_dirty && !g_adpf_tids.empty()) {
        if (g_adpf_session && a.close_session) a.close_session(g_adpf_session);
        g_adpf_session = a.create_session(a.mgr, g_adpf_tids.data(), g_adpf_tids.size(), 16666667ll);
        g_adpf_dirty = false;
    }
    if (g_adpf_session) a.report_duration(g_adpf_session, actual_ns);
#else
    (void)actual_ns;
#endif
}

void set_thread_name(const char *name) {
    char n[16];
    snprintf(n, sizeof n, "%s", name);
    pthread_setname_np(pthread_self(), n);
}

// each thread's time on a CPU (ns) from /proc/self/task/<tid>/schedstat, its name from comm
std::string thread_cpu_report(double span_s) {
#ifdef __linux__
    static std::map<long, uint64_t> last;
    std::map<long, uint64_t> now;
    std::map<std::string, double> by_name;
    if (DIR *d = opendir("/proc/self/task")) {
        while (dirent *e = readdir(d)) {
            const long tid = atol(e->d_name);
            if (tid <= 0) continue;
            char path[64], name[32] = {};
            unsigned long long ns = 0;
            snprintf(path, sizeof path, "/proc/self/task/%ld/schedstat", tid);
            if (FILE *f = fopen(path, "r")) {
                if (fscanf(f, "%llu", &ns) != 1) ns = 0;
                fclose(f);
            }
            snprintf(path, sizeof path, "/proc/self/task/%ld/comm", tid);
            if (FILE *f = fopen(path, "r")) {
                if (!fgets(name, sizeof name, f)) name[0] = 0;
                fclose(f);
            }
            name[strcspn(name, "\n")] = 0;
            now[tid] = ns;
            const auto it = last.find(tid);
            if (it != last.end() && ns > it->second) by_name[name] += (ns - it->second) / 1e6 / span_s;
        }
        closedir(d);
    }
    last = std::move(now);
    std::vector<std::pair<double, std::string>> v;
    for (auto &[n, ms] : by_name)
        if (ms >= 5) v.push_back({ms, n});
    std::sort(v.rbegin(), v.rend());
    std::string out;
    for (auto &[ms, n] : v) out += (out.empty() ? "" : ", ") + n + " " + std::to_string((int)(ms + 0.5));
    return out;
#else
    (void)span_s;
    return "";
#endif
}

// ---------------------------------------------------------------- thread sampling
// The sampled thread is sent a signal; its handler walks its own stack with the unwinder (x86-64 code keeps no
// frame pointers, but every function has unwind tables) and hands the addresses back.
namespace {
std::mutex sample_mx;  // one sample at a time
sem_t sample_done;
uint64_t sample_buf[96];  // (not the caller's: an answer may come after the caller gave up)
std::atomic<int> sample_n;
int sample_sig() { return SIGRTMAX - 2; }

void sample_handler(int, siginfo_t *, void *ctx) {
    const int saved = errno;
    int n = 0;
    sample_buf[n++] = fault_pc(ctx);
#if !defined(__ANDROID__)
    void *frames[95];
    const int k = backtrace(frames, 95);
    for (int i = 0; i < k; i++) sample_buf[n++] = (uint64_t)frames[i];
#endif
    sample_n = n;
    sem_post(&sample_done);
    errno = saved;
}

void sample_init() {
    static std::once_flag once;
    std::call_once(once, [] {
#if !defined(__ANDROID__)
        void *warm[2];
        backtrace(warm, 2);  // (the first call loads the unwinder: not in a signal handler)
#endif
        sem_init(&sample_done, 0, 0);
        struct sigaction sa {};
        sa.sa_sigaction = sample_handler;
        sa.sa_flags = SA_SIGINFO | SA_RESTART;
        sigemptyset(&sa.sa_mask);
        sigaction(sample_sig(), &sa, nullptr);
    });
}
}  // namespace

uint64_t thread_handle(pthread_t t) {
    sample_init();
    return (uint64_t)t;
}

bool is_current_thread(uint64_t handle) { return handle && pthread_equal((pthread_t)handle, pthread_self()); }

int sample_thread_pcs(uint64_t handle, uint64_t *pcs, int max) {
    if (!handle || max <= 0 || is_current_thread(handle)) return 0;
    std::lock_guard<std::mutex> lk(sample_mx);
    while (sem_trywait(&sample_done) == 0) {}  // (a late answer to an earlier sample)
    sample_n = 0;
    if (pthread_kill((pthread_t)handle, sample_sig()) != 0) return 0;
    timespec until;
    clock_gettime(CLOCK_REALTIME, &until);
    until.tv_nsec += 200000000;
    if (until.tv_nsec >= 1000000000) until.tv_sec++, until.tv_nsec -= 1000000000;
    while (sem_timedwait(&sample_done, &until) != 0)
        if (errno != EINTR) return 0;  // (it did not answer: blocked signals)
    const int n = std::min(max, sample_n.load());
    std::copy(sample_buf, sample_buf + n, pcs);
    return n;
}

bool can_single_step() {
#if defined(__x86_64__)
    return true;
#else
    return false;
#endif
}

void set_single_step(void *ucontext, bool on) {
#if defined(__x86_64__)
    auto *uc = (ucontext_t *)ucontext;
    if (on) uc->uc_mcontext.gregs[REG_EFL] |= 0x100;  // TF
    else uc->uc_mcontext.gregs[REG_EFL] &= ~0x100;
#else
    (void)ucontext;
    (void)on;
#endif
}

uint64_t fault_pc(void *ucontext) {
    const auto *uc = (const ucontext_t *)ucontext;
#if defined(__x86_64__)
    return (uint64_t)uc->uc_mcontext.gregs[REG_RIP];
#elif defined(__aarch64__)
    return (uint64_t)uc->uc_mcontext.pc;
#else
    (void)uc;
    return 0;
#endif
}

}  // namespace platform

// (iOS only: runtime/uiview.mm)
namespace uiview {
bool keep_filling(SDL_Renderer *) { return false; }
}  // namespace uiview
