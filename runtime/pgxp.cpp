// Sub-pixel vertex table, see pgxp.h.
#include <cstring>

#include "pgxp.h"
#include "psx.h"
#include "state.h"

namespace psx {

bool g_pgxp = false;

namespace {

struct Entry {
    uint32_t key;
    bool used;
    float x, y, z;
    float vx, vy;  // view space (z is the view Z)
};

constexpr int kBits = 16;
Entry table[1 << kBits];
int64_t stamp[1 << kBits];  // frame each entry was stored (not saved: only used to tell 3D from 2D)

inline uint32_t slot(uint32_t key) { return (key * 2654435761u) >> (32 - kBits); }

}  // namespace

void pgxp_store(uint32_t sxy, float x, float y, float z, float vx, float vy) {
    Entry& e = table[slot(sxy)];
    stamp[slot(sxy)] = frame_count();
    e.key = sxy;
    e.used = true;
    e.x = x;
    e.y = y;
    e.z = z;
    e.vx = vx;
    e.vy = vy;
}

bool pgxp_lookup_view(uint32_t sxy, float* vx, float* vy, float* vz) {
    const Entry& e = table[slot(sxy)];
    if (!e.used || e.key != sxy) return false;
    *vx = e.vx;
    *vy = e.vy;
    *vz = e.z;
    return true;
}

bool pgxp_lookup(uint32_t sxy, float* x, float* y, float* z) {
    const Entry& e = table[slot(sxy)];
    if (!e.used || e.key != sxy) return false;
    *x = e.x;
    *y = e.y;
    if (z) *z = e.z;
    return true;
}

int64_t pgxp_age(uint32_t sxy) {
    const Entry& e = table[slot(sxy)];
    if (!e.used || e.key != sxy) return 1 << 30;
    return frame_count() - stamp[slot(sxy)];
}

// part of save states: entries from earlier frames still decide how some vertices are drawn
void pgxp_state(StateIO& s) {
    s.section(0x50475801);
    s.bytes(table, sizeof table);
}

}  // namespace psx
