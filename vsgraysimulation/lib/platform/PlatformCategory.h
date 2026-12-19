#pragma once
#include <cstdint>
namespace vsgraysim::platform {
enum class PlatformCategory : uint8_t {
    GROUND_VEHICLE = 0,  // 地面目标 (坦克/装甲车)
    AIRCRAFT       = 1,  // 空中目标 (飞机/无人机)
    NAVAL_VESSEL   = 2,  // 海面目标 (舰船)
    MISSILE        = 3,  // 导弹
    STATIC         = 4,  // 静止目标 (建筑/设施)
    OTHER          = 5
};
}
