#include "mods/services/ServiceRegistry.hpp"
#include <cassert>

int main()
{
    mods::ServiceRegistry registry;
    bool active = false;
    bool client = true;
    auto value = std::make_shared<int>(42);
    assert(registry.publish(&active, [](const void* owner)
    {
        return *static_cast<const bool*>(owner);
    }, "settings", value));

    auto own = registry.acquireForMod("settings", &active);
    assert(own.Interface == value.get());
    assert(!registry.hasClient(&active));
    assert(!registry.acquireForMod("settings", &client).Interface);
    assert(!registry.acquire("settings"));
    assert(registry.names("settings").empty());
    assert(registry.matching("settings").empty());
    registry.release(own);

    active = true;
    auto other = registry.acquireForMod("settings", &client);
    assert(other.Interface == value.get());
    assert(!registry.suspendClients(&active));
    registry.release(other);
    assert(registry.suspendClients(&active));
    assert(!registry.acquireForMod("settings", &active).Interface);
    assert(!registry.acquireForMod("settings", &client).Interface);
    registry.removeOwner(&active);
    assert(!registry.acquireForMod("settings", &active).Interface);
}
