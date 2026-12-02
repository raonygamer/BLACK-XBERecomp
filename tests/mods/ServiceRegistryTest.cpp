#include "mods/services/ServiceRegistry.hpp"
#include <cassert>
#include <thread>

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
    registry.resumeClients(&active);
    auto first = registry.acquireForMod("settings", &client);
    auto second = registry.acquireForMod("settings", &client);
    value.reset();
    registry.removeOwner(&active);
    std::thread worker([&]
    {
        registry.release(first);
    });
    worker.join();
    assert(registry.hasClient(&active));
    assert(*static_cast<const int*>(second.Interface) == 42);
    registry.release(second);
    assert(!registry.hasClient(&active));
    registry.publishHost("hardware", &client);
    auto hardware = registry.acquireForMod("hardware", &active);
    assert(hardware.Interface == &client && hardware.Token);
    registry.release(hardware);
    assert(!registry.acquireForMod("settings", &active).Interface);
}
