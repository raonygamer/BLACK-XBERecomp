#include <blackout/GAllocator.hpp>
#include <blackout/GCallback.hpp>
#include <memory>
#include <string_view>

namespace
{
    struct Work;
    using WorkPointer = blackout::GPointer<Work>;
    using Notify = void(WorkPointer);

    struct Work
    {
        blackout::GFunction<Notify> NotifyOwner;
        WorkPointer Argument;
        std::uint32_t Count;
    };

    static_assert(offsetof(Work, Argument) == 4 && offsetof(Work, Count) == 8);

    const blackout::ModAPI* s_API{};
    blackout::GFunction<void(WorkPointer)> s_Dispatch;
    blackout::GCallback<Notify> s_Notify;
    blackout::Handle s_Hook{};
    blackout::GuestFunction s_Original{};
    thread_local unsigned s_Calls{};

    void increment(WorkPointer work)
    {
        ++work->Count;
    }

    void observe(X86Context* cpu, std::uint8_t* base)
    {
        ++s_Calls;
        s_Original(cpu, base);
    }
}

BLACKOUT_EXPORT bool BlackoutLoad(const blackout::ModAPI* api, const char*)
{
    if (!api || !blackout::bindGuestMemory(*api) || !api->ImageSHA1 ||
        std::string_view(api->ImageSHA1) != "c5bfed25449c8212d7a976f15246e87ead57713f")
        return false;
    s_API = api;
    const auto* symbol = api->findSymbol("sub_000C1000");
    if (!symbol || !(s_Dispatch = symbol->toFunction<void(WorkPointer)>()))
        return false;
    s_Notify = blackout::registerGuestCallback<&increment>(*api);
    if (!s_Notify)
        return false;
    s_Hook = api->registerHook(symbol->GuestAddress, observe, &s_Original);
    return s_Hook != 0;
}

BLACKOUT_EXPORT void BlackoutEvent(const blackout::EventInfo* event)
{
    if (event->Type != blackout::Event::Frame || !s_Hook)
        return;
    auto work = blackout::GAllocator::allocate<Work>();
    if (!work)
        return;
    std::construct_at(work.resolve(), Work{ s_Notify.Function, work, 41 });
    const auto callsBefore = s_Calls;
    try
    {
        s_Dispatch(work);
        s_API->log(work->Count == 42 && s_Calls == callsBefore + 1 ? "Guest example passed: hook ran, callback changed 41 to 42" : "Guest example failed: unexpected counter or hook count");
    }
    catch (const std::exception& error)
    {
        s_API->log(error.what());
    }
    std::destroy_at(work.resolve());
    blackout::GAllocator::free(work);
    s_API->unregister(s_Hook);
    s_API->unregister(s_Notify.Registration);
    s_Hook = 0;
}
