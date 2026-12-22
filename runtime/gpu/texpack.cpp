#include "gpu/texpack.h"

#include <atomic>
#include <cctype>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <unordered_map>

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#include "stb_image.h"

#define XXH_INLINE_ALL
#include "xxhash/xxhash.h"
#include "gpu/cityhash.h"

namespace fs = std::filesystem;

namespace texpack {
namespace {

std::mutex g_mtx;
std::string g_name;
std::unordered_map<u64, std::string> g_native_map;
std::unordered_map<u64, std::string> g_citra_map;
std::atomic<u32> g_gen{0};
std::atomic<bool> g_active{false};
std::atomic<bool> g_has_citra{false};
std::atomic<bool> g_flip_y{false};

bool parse_hex16(const char *s, u64 &out) {
    u64 v = 0;
    for (int i = 0; i < 16; i++) {
        const char c = s[i];
        u64 d = 0;
        if (c >= '0' && c <= '9') d = (u64)(c - '0');
        else if (c >= 'a' && c <= 'f') d = (u64)(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') d = (u64)(c - 'A' + 10);
        else return false;
        v = (v << 4) | d;
    }
    out = v;
    return true;
}

bool to_lower_eq(const char *a, const char *b, size_t n) {
    for (size_t i = 0; i < n; i++)
        if (std::tolower((unsigned char)a[i]) != std::tolower((unsigned char)b[i])) return false;
    return true;
}

// Parse Citra/Azahar format: tex1_<W>x<H>_<16 hex>_<fmt>[_mip0].png
bool parse_citra_stem(const std::string &stem, u64 &hash_out) {
    if (stem.size() < 24 || !to_lower_eq(stem.c_str(), "tex1_", 5)) return false;
    // Skip non-zero mip levels (_mip1, _mip2, ...) so mip0 is always kept
    const size_t mip_pos = stem.rfind("_mip");
    if (mip_pos != std::string::npos && stem.compare(mip_pos, 5, "_mip0") != 0) return false;
    const size_t us = stem.find('_', 5);
    if (us == std::string::npos || us + 1 + 16 > stem.size()) return false;
    if (us + 1 + 16 < stem.size() && stem[us + 1 + 16] != '_') return false;
    return parse_hex16(stem.c_str() + us + 1, hash_out);
}

bool decode_png_file(const std::string &path, bool flip_y, Image &out) {
    FILE *f = fopen(path.c_str(), "rb");
    if (!f) return false;
    fseek(f, 0, SEEK_END);
    const long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz <= 0 || sz > 64 * 1024 * 1024) {
        fclose(f);
        return false;
    }
    std::vector<u8> buf((size_t)sz);
    const size_t got = fread(buf.data(), 1, (size_t)sz, f);
    fclose(f);
    if (got != (size_t)sz) return false;

    int w = 0, h = 0, comp = 0;
    stbi_uc *px = stbi_load_from_memory(buf.data(), (int)buf.size(), &w, &h, &comp, 4);
    if (!px || w <= 0 || h <= 0) {
        if (px) stbi_image_free(px);
        return false;
    }
    out.w = (u32)w;
    out.h = (u32)h;
    out.rgba.resize((size_t)w * (size_t)h);
    if (flip_y) {
        const size_t row_bytes = (size_t)w * 4;
        for (int y = 0; y < h; y++) {
            memcpy(out.rgba.data() + (size_t)(h - 1 - y) * (size_t)w,
                   px + (size_t)y * row_bytes, row_bytes);
        }
    } else {
        memcpy(out.rgba.data(), px, (size_t)w * (size_t)h * 4);
    }
    stbi_image_free(px);
    return true;
}

bool parse_json_bool(const std::string &text, const char *key, bool def_val) {
    const size_t pos = text.find(key);
    if (pos == std::string::npos) return def_val;
    const size_t colon = text.find(':', pos);
    if (colon == std::string::npos) return def_val;
    size_t i = colon + 1;
    while (i < text.size() && std::isspace((unsigned char)text[i])) i++;
    if (text.compare(i, 4, "true") == 0) return true;
    if (text.compare(i, 5, "false") == 0) return false;
    return def_val;
}

bool load_pack_json_flip_y(const fs::path &root) {
    const fs::path jp = root / "pack.json";
    FILE *f = fopen(jp.string().c_str(), "rb");
    if (!f) return false;
    fseek(f, 0, SEEK_END);
    const long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz <= 0 || sz > 1024 * 1024) {
        fclose(f);
        return false;
    }
    std::string text((size_t)sz, '\0');
    const size_t got = fread(text.data(), 1, (size_t)sz, f);
    fclose(f);
    if (got != (size_t)sz) return false;
    return parse_json_bool(text, "\"flip_png_files\"", false);
}

}  // namespace

void reload(const std::string &base_dir, const std::string &pack_name) {
    std::unordered_map<u64, std::string> native_map;
    std::unordered_map<u64, std::string> citra_map;
    std::string active_name;
    bool flip_y = false;

    if (!pack_name.empty()) {
        const fs::path root = fs::path(base_dir) / pack_name;
        std::error_code ec;
        if (fs::is_directory(root, ec)) {
            flip_y = load_pack_json_flip_y(root);
            for (auto it = fs::recursive_directory_iterator(root, fs::directory_options::skip_permission_denied, ec);
                 it != fs::recursive_directory_iterator(); it.increment(ec)) {
                if (ec) {
                    ec.clear();
                    continue;
                }
                if (!it->is_regular_file(ec)) continue;
                const fs::path &p = it->path();
                std::string ext = p.extension().string();
                if (ext.size() != 4 || !to_lower_eq(ext.c_str(), ".png", 4)) continue;
                const std::string stem = p.stem().string();
                u64 h = 0;
                if (stem.size() == 16 && parse_hex16(stem.c_str(), h)) {
                    native_map.emplace(h, p.string());
                } else if (parse_citra_stem(stem, h)) {
                    citra_map.emplace(h, p.string());
                }
            }
            active_name = pack_name;
        }
    }

    {
        std::lock_guard<std::mutex> lk(g_mtx);
        const bool changed = active_name != g_name || native_map.size() != g_native_map.size() ||
                             citra_map.size() != g_citra_map.size() || flip_y != g_flip_y.load(std::memory_order_relaxed);
        g_name = active_name;
        g_native_map.swap(native_map);
        g_citra_map.swap(citra_map);
        g_flip_y.store(flip_y, std::memory_order_relaxed);
        g_has_citra.store(!g_citra_map.empty(), std::memory_order_relaxed);
        g_active.store(!g_native_map.empty() || !g_citra_map.empty(), std::memory_order_relaxed);
        if (changed) g_gen.fetch_add(1, std::memory_order_relaxed);
        LOG("texpack: '%s' -> %zu native, %zu citra textures (flip_y=%d)\n",
            g_name.empty() ? "(off)" : g_name.c_str(), g_native_map.size(), g_citra_map.size(), flip_y ? 1 : 0);
    }
}

std::string current_name() {
    std::lock_guard<std::mutex> lk(g_mtx);
    return g_name;
}

u32 generation() { return g_gen.load(std::memory_order_relaxed); }
bool active() { return g_active.load(std::memory_order_relaxed); }
bool has_citra() { return g_has_citra.load(std::memory_order_relaxed); }

bool load_replacement(u64 e_hash, const u8 *raw, u32 raw_size, u32 mip0_size, Image &out) {
    if (!active()) return false;
    std::string path;
    bool flip_y = false;
    {
        std::lock_guard<std::mutex> lk(g_mtx);
        flip_y = g_flip_y.load(std::memory_order_relaxed);
        auto it = g_native_map.find(e_hash);
        if (it != g_native_map.end()) {
            path = it->second;
        } else if (!g_citra_map.empty() && raw) {
            // Citra "use_new_hash": true uses CityHash64 over mip0 raw bytes
            if (mip0_size > 0) {
                const u64 ch0 = cityhash::hash64(raw, mip0_size);
                auto cit = g_citra_map.find(ch0);
                if (cit != g_citra_map.end()) path = cit->second;
            }
            if (path.empty() && raw_size > 0 && raw_size != mip0_size) {
                const u64 ch = cityhash::hash64(raw, raw_size);
                auto cit = g_citra_map.find(ch);
                if (cit != g_citra_map.end()) path = cit->second;
            }
            // Fallback: XXH64 (used by some Azahar/modern packs)
            if (path.empty() && mip0_size > 0) {
                const u64 xh0 = XXH64(raw, mip0_size, 0);
                auto cit = g_citra_map.find(xh0);
                if (cit != g_citra_map.end()) path = cit->second;
            }
            if (path.empty() && raw_size > 0 && raw_size != mip0_size) {
                const u64 xh = XXH64(raw, raw_size, 0);
                auto cit = g_citra_map.find(xh);
                if (cit != g_citra_map.end()) path = cit->second;
            }
        }
    }
    if (path.empty()) return false;
    return decode_png_file(path, flip_y, out);
}

}  // namespace texpack
