#pragma once

#include <vsgraysim/view_runtime/ViewScheduler.h>
#include <cstddef>
#include <cstdint>

namespace vsgraysim::engine::stream {
// The service passes only sealed mailboxes, never VkDevice handles. A GPU
// owner receives one wake-up pair and four descriptors per offscreen view.
inline constexpr unsigned groupSlots=6, groupWidth=1440, groupHeight=900;
inline constexpr size_t rgbaBytes=size_t(groupWidth)*groupHeight*4;
inline constexpr size_t rawCapacity=rgbaBytes+65536;

using ViewArbiter=view_runtime::ViewArbiter<groupSlots>;
using ViewScheduler=view_runtime::ViewScheduler<groupSlots>;
}
