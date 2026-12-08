// Sub-pixel vertex precision ("PGXP"-style). The GTE rounds projected screen coordinates
// to whole pixels, which makes geometry wobble at any resolution. RTPS/RTPT record the
// unrounded position of every SXY they output, keyed by the rounded 32-bit SXY word; the
// GPU looks up each vertex word it receives. A stale or colliding entry has the same
// rounded value, so the worst case is an error below one native pixel (never worse than
// the original).
#pragma once
#include <cstdint>

namespace psx {

extern bool g_pgxp;

void pgxp_store(uint32_t sxy, float x, float y, float z, float vx = 0, float vy = 0);
bool pgxp_lookup(uint32_t sxy, float* x, float* y, float* z);
// view-space position (camera coordinates, before projection) of a projected vertex
bool pgxp_lookup_view(uint32_t sxy, float* vx, float* vy, float* vz);
// frames since the entry for sxy was stored (large if never): an entry from long ago matched by a
// 2D primitive is a coincidence, not a 3D vertex
int64_t pgxp_age(uint32_t sxy);

}  // namespace psx
