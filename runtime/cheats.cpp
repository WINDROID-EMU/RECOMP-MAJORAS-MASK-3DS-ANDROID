// See cheats.h. Addresses are for the build this project recompiles: game::CommonData at 0x7751D8, the same
// layout hud.cpp reads. Public EUR cheat lists that use 0x776xxx are 0x1000 above these.
#include "cheats.h"

namespace cheats {

const Info kInfo[COUNT] = {
    {"Vida infinita", "Os corações ficam sempre cheios."},
    {"20 corações", "Aumenta o máximo para 20. Fica gravado no save."},
    {"Magia infinita", "O medidor fica cheio (depois que a magia for liberada)."},
    {"999 rúpias", "Mantém a carteira em 999."},
    {"Flechas infinitas", "99 flechas."},
    {"Bombas infinitas", "99 bombas."},
    {"Bombchus infinitos", "99 bombchus."},
    {"Deku Sticks infinitos", "99 gravetos Deku."},
    {"Deku Nuts infinitas", "99 nozes Deku."},
    {"Magic Beans infinitos", "99 feijões mágicos."},
    {"Powder Kegs infinitos", "99 barris de pólvora."},
    {"Todas as máscaras", "Preenche os espaços de máscara vazios. Fica gravado no save."},
    {"Todos os itens", "Preenche os espaços de item vazios. Fica gravado no save."},
};

namespace {
constexpr u32 kCommon = 0x007751D8u;
constexpr u32 kPlayer = kCommon + 0x120u;
constexpr u32 kHealthMax = kPlayer + 0x1Au;  // u16, 16 per heart
constexpr u32 kHealth = kPlayer + 0x1Cu;     // u16
constexpr u32 kMagicType = kPlayer + 0x1Eu;  // u8: 0 none, 1 normal, 2 double
constexpr u32 kMagic = kPlayer + 0x1Fu;      // u8
constexpr u32 kRupees = kPlayer + 0x20u;     // u16
constexpr u32 kItems = kCommon + 0x17Cu;     // u8[24], 0xFF empty
constexpr u32 kMasks = kItems + 24;          // u8[24], 0xFF empty
constexpr u32 kEmpty = 0xFF;

struct Slot {
    u8 slot, id;
};
// item slot -> item id (six bottle slots start empty; slot 5 has no item)
constexpr Slot kAllItems[] = {
    {0, 0x00},  {1, 0x01},  {2, 0x02},  {3, 0x03},  {4, 0x04},  {6, 0x06},  {7, 0x07},  {8, 0x08},
    {9, 0x09},  {10, 0x0A}, {12, 0x0C}, {13, 0x0D}, {14, 0x0E}, {15, 0x0F}, {16, 0x10},
};
constexpr u32 kBottles = kCommon + 0x1ACu;  // 0x775384, after the masks

void fill_empty(u32 a, u8 v) {
    if (r8(a) == kEmpty) w8(a, v);
}
}  // namespace

void apply(u32 mask) {
    if (!mask) return;
    const u16 max = r16(kHealthMax);
    // the same sanity check as the HUD: no save loaded (or another layout) -> write nothing
    if (max < 48 || max > 320 || (max & 15) || r16(kHealth) > max) return;
    auto on = [mask](Cheat c) { return (mask >> c) & 1u; };

    if (on(MAX_HEARTS)) w16(kHealthMax, 320);
    if (on(INFINITE_HEALTH)) w16(kHealth, r16(kHealthMax));
    const u8 magic = r8(kMagicType);
    if (on(INFINITE_MAGIC) && (magic == 1 || magic == 2)) w8(kMagic, 48 * magic);
    if (on(MAX_RUPEES)) w16(kRupees, 999);

    // ammo counts (public list, rebased by -0x1000)
    static constexpr struct { Cheat c; u32 addr; } kAmmo[] = {
        {ARROWS, 0x00775391u},      {BOMBS, 0x00775396u},       {BOMBCHUS, 0x00775397u},
        {DEKU_STICKS, 0x00775398u}, {DEKU_NUTS, 0x00775399u},   {MAGIC_BEANS, 0x0077539Au},
        {POWDER_KEGS, 0x0077539Cu},
    };
    for (const auto &a : kAmmo)
        if (on(a.c)) w8(a.addr, 99);

    // only empty slots: what the player already has (and what is in the bottles) stays
    if (on(ALL_MASKS))
        for (u32 i = 0; i < 24; i++) fill_empty(kMasks + i, (u8)(0x32 + i));
    if (on(ALL_ITEMS)) {
        for (const Slot &s : kAllItems) fill_empty(kItems + s.slot, s.id);
        for (u32 i = 0; i < 5; i++) fill_empty(kBottles + i, 0x12);
        fill_empty(kBottles + 5, 0x2C);
        fill_empty(kBottles + 6, 0x2D);
    }
}

}  // namespace cheats
