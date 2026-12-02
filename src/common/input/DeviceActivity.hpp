#pragma once
#include <blackout/InputActivity.hpp>
#include <memory>

namespace input
{
    std::shared_ptr<const blackout::InputActivity> deviceActivity();
}
