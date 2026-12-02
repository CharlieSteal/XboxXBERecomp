#pragma once
#include <cstdint>

namespace dsound {

// linear gain, 0 silent and 1 full, on a host voice already created for this guest object
void SetLevel(uint32_t obj, float gain);

}  // namespace dsound
