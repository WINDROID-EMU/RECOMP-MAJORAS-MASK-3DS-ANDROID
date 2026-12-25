// Cheats for Majora's Mask 3D EUR (0004000000125600): writes into the game's save data in guest memory.
// The bit of each cheat in Settings::cheats ("cheats=" in settings.ini) is shared with assets/settings.html.
#pragma once
#include "rt.h"

namespace cheats {

enum Cheat {
    INFINITE_HEALTH, MAX_HEARTS, INFINITE_MAGIC, MAX_RUPEES,
    ARROWS, BOMBS, BOMBCHUS, DEKU_STICKS, DEKU_NUTS, MAGIC_BEANS, POWDER_KEGS,
    ALL_MASKS, ALL_ITEMS, COUNT
};

struct Info {
    const char *name, *note;
};
extern const Info kInfo[COUNT];

// Applies the cheats set in `mask`. Does nothing unless a save looks loaded. Call with the kernel lock held.
void apply(u32 mask);

}  // namespace cheats
