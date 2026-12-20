#pragma once

// Dynamic Vulkan loader wrapper with optional libadrenotools Turnip support on Android.

// Loads either a custom Turnip Vulkan driver (when built with HAVE_ADRENOTOOLS on Android
// and driver_dir/driver_lib_name are non-empty) or the system Vulkan library.
// On success, writes the dlopen handle to *out_handle (if non-null) and the resolved
// vkGetInstanceProcAddr function pointer to *out_vkGetInstanceProcAddr (if non-null).
bool turnip_load_vulkan(const char *driver_dir,
                        const char *driver_lib_name,
                        const char *tmp_lib_dir,
                        void **out_handle,
                        void **out_vkGetInstanceProcAddr);

// Unloads a Vulkan library handle previously returned by turnip_load_vulkan().
void turnip_unload_vulkan(void *handle);

// Returns a human-readable name describing the last successfully loaded Vulkan driver,
// or an empty string if none has been loaded yet.
const char *turnip_last_driver_name();
