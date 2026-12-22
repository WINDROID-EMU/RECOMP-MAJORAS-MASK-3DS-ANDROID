// Custom HD texture pack loader: supports both native (<hash16>.png using TexEntry::hash)
// and Citra/Azahar (tex1_<W>x<H>_<xxh64>_<fmt>.png using XXH64 of raw 3DS texture bytes).
#pragma once

#include <string>
#include <vector>

#include "rt.h"

namespace texpack {

struct Image {
    u32 w = 0, h = 0;
    std::vector<u32> rgba;  // packed RGBA8888 (r | g<<8 | b<<16 | a<<24), row-major, top row first
};

// Loads (or clears if pack_name is empty) a texture pack from <base_dir>/<pack_name>.
void reload(const std::string &base_dir, const std::string &pack_name);

// Current pack name (empty if disabled or failed to find any PNGs).
std::string current_name();

// Monotonically increasing counter incremented on every reload() that changes state.
u32 generation();

bool active();
bool has_citra();

// Attempts to load a replacement PNG for a texture identified by e_hash (native) or raw bytes (Citra CityHash64/XXH64).
// Returns true and fills `out` if a replacement exists and decoded cleanly.
bool load_replacement(u64 e_hash, const u8 *raw, u32 raw_size, u32 mip0_size, Image &out);

}  // namespace texpack
