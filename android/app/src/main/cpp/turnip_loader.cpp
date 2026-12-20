#include "turnip_loader.h"

#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>

#if defined(__ANDROID__)
#include <android/log.h>
#endif

#if defined(__ANDROID__) && defined(HAVE_ADRENOTOOLS)
#include <adrenotools/driver.h>
#endif

namespace {

constexpr const char *kLogTag = "turnip_loader";

char g_last_driver_name[256] = {};

void set_last_driver_name(const char *name) {
    if (!name) {
        g_last_driver_name[0] = '\0';
        return;
    }
    std::snprintf(g_last_driver_name, sizeof(g_last_driver_name), "%s", name);
}

void log_info(const char *fmt, ...) {
    va_list args;
    va_start(args, fmt);
#if defined(__ANDROID__)
    __android_log_vprint(ANDROID_LOG_INFO, kLogTag, fmt, args);
#else
    std::fprintf(stderr, "[%s] ", kLogTag);
    std::vfprintf(stderr, fmt, args);
    std::fputc('\n', stderr);
#endif
    va_end(args);
}

void log_error(const char *fmt, ...) {
    va_list args;
    va_start(args, fmt);
#if defined(__ANDROID__)
    __android_log_vprint(ANDROID_LOG_ERROR, kLogTag, fmt, args);
#else
    std::fprintf(stderr, "[%s] ERROR: ", kLogTag);
    std::vfprintf(stderr, fmt, args);
    std::fputc('\n', stderr);
#endif
    va_end(args);
}

#if defined(__ANDROID__) && defined(HAVE_ADRENOTOOLS)
bool is_non_empty(const char *s) {
    return s != nullptr && s[0] != '\0';
}
#endif

} // namespace

bool turnip_load_vulkan(const char *driver_dir,
                        const char *driver_lib_name,
                        const char *tmp_lib_dir,
                        void **out_handle,
                        void **out_vkGetInstanceProcAddr) {
    void *handle = nullptr;
    const char *loaded_name = nullptr;

#if defined(__ANDROID__) && defined(HAVE_ADRENOTOOLS)
    char custom_name_buf[256] = {};
    const char *hook_lib_dir = std::getenv("RECOMP_NATIVE_LIB_DIR");
    if (is_non_empty(driver_dir) && is_non_empty(driver_lib_name)) {
        log_info("Attempting adrenotools custom driver: dir=%s lib=%s hook=%s tmp=%s",
                 driver_dir, driver_lib_name,
                 hook_lib_dir ? hook_lib_dir : "(null)",
                 tmp_lib_dir ? tmp_lib_dir : "(null)");
        handle = adrenotools_open_libvulkan(
            RTLD_NOW,
            ADRENOTOOLS_DRIVER_CUSTOM,
            tmp_lib_dir,
            hook_lib_dir,
            driver_dir,
            driver_lib_name,
            nullptr,
            nullptr);
        if (handle != nullptr) {
            std::snprintf(custom_name_buf, sizeof(custom_name_buf), "turnip:%s", driver_lib_name);
            loaded_name = custom_name_buf;
        } else {
            const char *err = dlerror();
            log_error("adrenotools_open_libvulkan failed for %s/%s (%s); falling back to system libvulkan.so",
                      driver_dir, driver_lib_name, err ? err : "unknown error");
        }
    }
#else
    (void)driver_dir;
    (void)driver_lib_name;
    (void)tmp_lib_dir;
#endif

    if (handle == nullptr) {
#if defined(__ANDROID__)
        const char *system_lib = "libvulkan.so";
#else
        const char *system_lib = "libvulkan.so.1";
#endif
        handle = dlopen(system_lib, RTLD_NOW | RTLD_LOCAL);
        if (handle == nullptr) {
            const char *err = dlerror();
            log_error("dlopen(%s) failed: %s", system_lib, err ? err : "unknown error");
            return false;
        }
        loaded_name = system_lib;
    }

    dlerror(); // clear any stale error
    void *proc = dlsym(handle, "vkGetInstanceProcAddr");
    if (proc == nullptr) {
        const char *err = dlerror();
        log_error("dlsym(vkGetInstanceProcAddr) failed for %s: %s",
                  loaded_name ? loaded_name : "unknown", err ? err : "unknown error");
        dlclose(handle);
        return false;
    }

    set_last_driver_name(loaded_name);
    log_info("Loaded Vulkan driver: %s", g_last_driver_name);

    if (out_handle != nullptr) {
        *out_handle = handle;
    }
    if (out_vkGetInstanceProcAddr != nullptr) {
        *out_vkGetInstanceProcAddr = proc;
    }
    return true;
}

void turnip_unload_vulkan(void *handle) {
    if (handle != nullptr) {
        dlclose(handle);
    }
}

const char *turnip_last_driver_name() {
    return g_last_driver_name;
}
