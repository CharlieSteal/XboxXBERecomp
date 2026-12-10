#pragma once
#include <mutex>

#include "gpu/state.h"

namespace d3d {

gpu::State& State();
std::recursive_mutex& Lock();
// one XMV overlay frame: surface, source rect, destination rect, presented on its own layer
void ShowMovie(uint32_t surface, uint32_t src_rect, uint32_t dst_rect);
// Queued with the draws. p is 12 floats: 1/scale xy, centre xy, depth offset and scale, fog, GTAO, strength.
void Occlusion(const float (&p)[12]);
// present the movie frame already on screen, while the player waits out a long picture
void PumpMovie();

}  // namespace d3d
