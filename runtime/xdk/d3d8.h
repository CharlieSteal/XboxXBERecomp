#pragma once
#include <mutex>

#include "gpu/state.h"

namespace d3d {

gpu::State& State();
std::recursive_mutex& Lock();
// one XMV overlay frame: surface, source rect, destination rect, drawn over the current picture
void ShowMovie(uint32_t surface, uint32_t src_rect, uint32_t dst_rect);

}  // namespace d3d
