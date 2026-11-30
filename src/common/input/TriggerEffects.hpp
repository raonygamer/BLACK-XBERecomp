#pragma once
#include "common/input/TriggerProfile.hpp"
#include <cstdint>
namespace controller {
struct TriggerEffects {
    void (*aim)(uint8_t*, int, int, AimMode);
    void (*fire)(uint8_t*, const TriggerProfile&, bool, bool);
};
}
