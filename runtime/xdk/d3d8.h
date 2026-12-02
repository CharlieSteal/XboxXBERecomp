#pragma once
#include <mutex>

#include "gpu/state.h"

namespace d3d {

gpu::State& State();
std::recursive_mutex& Lock();
// one XMV overlay frame: surface, source rect, destination rect, presented on its own layer
void ShowMovie(uint32_t surface, uint32_t src_rect, uint32_t dst_rect);
// present the movie frame already on screen, while the player waits out a long picture
void PumpMovie();

}  // namespace d3d
