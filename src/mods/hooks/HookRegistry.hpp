#pragma once
#include <blackout/ModAPI.hpp>
#include <memory>
#include <atomic>

namespace mods {
// Changes are serialized on the lifecycle thread. Dispatch may enter on any guest thread.
bool InstallHook(void* target, blackout::GuestFunction replacement, blackout::GuestFunction* original,
                 const std::shared_ptr<void>& owner, const std::atomic<bool>* active);
void RemoveHook(void* target);
}
