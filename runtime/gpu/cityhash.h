// Minimal self-contained CityHash64 (Google CityHash, MIT license).
// Matches Citra's Common::ComputeHash64 / custom texture "use_new_hash": true.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace cityhash {

static constexpr uint64_t k0 = 0xc3a5c85c97cb3127ULL;
static constexpr uint64_t k1 = 0xb492b66fbe98f273ULL;
static constexpr uint64_t k2 = 0x9ae16a3b2f90404fULL;

struct Uint128 {
    uint64_t first;
    uint64_t second;
};

inline uint64_t fetch64(const char *p) {
    uint64_t result;
    std::memcpy(&result, p, sizeof(result));
    return result;
}

inline uint32_t fetch32(const char *p) {
    uint32_t result;
    std::memcpy(&result, p, sizeof(result));
    return result;
}

inline uint64_t rotate(uint64_t val, int shift) {
    return shift == 0 ? val : ((val >> shift) | (val << (64 - shift)));
}

inline uint64_t shift_mix(uint64_t val) {
    return val ^ (val >> 47);
}

inline uint64_t hash_len_16(uint64_t u, uint64_t v, uint64_t mul) {
    uint64_t a = (u ^ v) * mul;
    a ^= (a >> 47);
    uint64_t b = (v ^ a) * mul;
    b ^= (b >> 47);
    b *= mul;
    return b;
}

inline uint64_t hash_len_0_to_16(const char *s, size_t len) {
    if (len >= 8) {
        uint64_t mul = k2 + len * 2;
        uint64_t a = fetch64(s) + k2;
        uint64_t b = fetch64(s + len - 8);
        uint64_t c = rotate(b, 37) * mul + a;
        uint64_t d = (rotate(a, 25) + b) * mul;
        return hash_len_16(c, d, mul);
    }
    if (len >= 4) {
        uint64_t mul = k2 + len * 2;
        uint64_t a = fetch32(s);
        return hash_len_16(len + (a << 3), fetch32(s + len - 4), mul);
    }
    if (len > 0) {
        uint8_t a = static_cast<uint8_t>(s[0]);
        uint8_t b = static_cast<uint8_t>(s[len >> 1]);
        uint8_t c = static_cast<uint8_t>(s[len - 1]);
        uint32_t y = static_cast<uint32_t>(a) + (static_cast<uint32_t>(b) << 8);
        uint32_t z = static_cast<uint32_t>(len) + (static_cast<uint32_t>(c) << 2);
        return shift_mix(y * k2 ^ z * k0) * k2;
    }
    return k2;
}

inline uint64_t hash_len_17_to_32(const char *s, size_t len) {
    uint64_t mul = k2 + len * 2;
    uint64_t a = fetch64(s) * k1;
    uint64_t b = fetch64(s + 8);
    uint64_t c = fetch64(s + len - 8) * mul;
    uint64_t d = fetch64(s + len - 16) * k2;
    return hash_len_16(rotate(a + b, 43) + rotate(c, 30) + d,
                       a + rotate(b + k2, 18) + c, mul);
}

inline Uint128 weak_hash_len_32_with_seeds(uint64_t w, uint64_t x, uint64_t y, uint64_t z,
                                           uint64_t a, uint64_t b) {
    a += w;
    b = rotate(b + a + z, 21);
    uint64_t c = a;
    a += x;
    a += y;
    b += rotate(a, 44);
    return {a + z, b + c};
}

inline Uint128 weak_hash_len_32_with_seeds(const char *s, uint64_t a, uint64_t b) {
    return weak_hash_len_32_with_seeds(fetch64(s), fetch64(s + 8), fetch64(s + 16), fetch64(s + 24), a, b);
}

inline uint64_t hash_len_33_to_64(const char *s, size_t len) {
    uint64_t mul = k2 + len * 2;
    uint64_t a = fetch64(s) * k2;
    uint64_t b = fetch64(s + 8);
    uint64_t c = fetch64(s + len - 24);
    uint64_t d = fetch64(s + len - 32);
    uint64_t e = fetch64(s + 16) * k2;
    uint64_t f = fetch64(s + 24) * 9;
    uint64_t g = fetch64(s + len - 8);
    uint64_t h = fetch64(s + len - 16) * mul;
    uint64_t u = rotate(a + g, 43) + (rotate(b, 30) + c) * 9;
    uint64_t v = ((a + g) ^ d) + f + 1;
    uint64_t w = __builtin_bswap64((u + v) * mul) + h;
    uint64_t x = rotate(e + f, 42) + c;
    uint64_t y = (__builtin_bswap64((v + w) * mul) + g) * mul;
    uint64_t z = e + f + c;
    a = __builtin_bswap64((x + z) * mul + y) + b;
    b = shift_mix((z + a) * mul + d + h) * mul;
    return b + x;
}

inline uint64_t hash64(const void *data, size_t len) {
    const char *s = static_cast<const char *>(data);
    if (len <= 32) {
        if (len <= 16) {
            return hash_len_0_to_16(s, len);
        } else {
            return hash_len_17_to_32(s, len);
        }
    } else if (len <= 64) {
        return hash_len_33_to_64(s, len);
    }

    uint64_t x = fetch64(s + len - 40);
    uint64_t y = fetch64(s + len - 16) + fetch64(s + len - 56);
    uint64_t z = hash_len_16(fetch64(s + len - 48) + len, fetch64(s + len - 24), 0x9ddfea08eb382d69ULL);
    Uint128 v = weak_hash_len_32_with_seeds(s + len - 64, len, z);
    Uint128 w = weak_hash_len_32_with_seeds(s + len - 32, y + k1, x);
    x = x * k1 + fetch64(s);

    len = (len - 1) & ~static_cast<size_t>(63);
    do {
        x = rotate(x + y + v.first + fetch64(s + 8), 37) * k1;
        y = rotate(y + v.second + fetch64(s + 48), 42) * k1;
        x ^= w.second;
        y += v.first + fetch64(s + 40);
        z = rotate(z + w.first, 33) * k1;
        v = weak_hash_len_32_with_seeds(s, v.second * k1, x + w.first);
        w = weak_hash_len_32_with_seeds(s + 32, z + w.second, y + fetch64(s + 16));
        std::swap(z, x);
        s += 64;
        len -= 64;
    } while (len != 0);
    return hash_len_16(hash_len_16(v.first, w.first, 0x9ddfea08eb382d69ULL) + shift_mix(y) * k1 + z,
                       hash_len_16(v.second, w.second, 0x9ddfea08eb382d69ULL) + x,
                       0x9ddfea08eb382d69ULL);
}

}  // namespace cityhash
