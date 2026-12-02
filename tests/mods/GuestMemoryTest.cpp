#include <array>
#include <blackout/GAllocator.hpp>
#include <blackout/GFunction.hpp>
#include <blackout/Padding.hpp>
#include <cassert>

namespace
{
    struct Item
    {
        std::uint32_t Value;
    };

    using blackout::GAllocator;
    using blackout::GPointer;
    template <class P>
    concept Indexable = requires(P p) { p[0]; };
    static_assert(!Indexable<GPointer<void>>);
    static_assert(!std::is_convertible_v<GPointer<const Item>, GPointer<Item>>);
    static_assert(sizeof(GPointer<GPointer<Item>>) == sizeof(std::uint32_t));
}

int main()
{
    std::array<Item, 4> items{};
    assert(!GAllocator::allocate<Item>() && GAllocator::free(nullptr));
    blackout::ModAPI api{};
    api.Version = blackout::APIVersion;
    api.Size = sizeof(api);
    api.GuestBase = reinterpret_cast<std::uint8_t*>(items.data());
    api.AllocateGuest = [](std::uint32_t n) -> std::uint32_t
    {
        return n == 2 * sizeof(Item) ? sizeof(Item) : 0;
    };
    api.FreeGuest = [](std::uint32_t p)
    {
        return p == sizeof(Item);
    };
    api.ReallocateGuest = [](std::uint32_t address, std::uint32_t size) -> std::uint32_t
    {
        return address == sizeof(Item) && size == 3 * sizeof(Item) ? 2 * sizeof(Item) : 0;
    };
    api.InvokeGuest = [](std::uint32_t address, const std::uint32_t* words, std::size_t count,
                         blackout::GuestCallResult* result)
    {
        if (address != 12 || count != 4)
            return false;
        assert(words[0] == sizeof(Item) && words[1] == 0 && words[2] == 0x3ff00000);
        assert(words[3] == 0xffffffff);
        result->Integer = 0x1122334455667788ull;
        return true;
    };
    assert(blackout::bindGuestMemory(api));
    const blackout::Symbol dataSymbol{ "item", sizeof(Item), 0 };
    assert(dataSymbol.toPointer<Item>().resolve() == &items[1]);
    assert(!dataSymbol.toFunction<void()>());
    const blackout::Symbol functionSymbol{ "test", 12, 1 };
    assert(functionSymbol.toFunction<void()>().address() == 12);
    auto p = GAllocator::allocate<Item>(2);
    assert(p && p.resolve() == &items[1]);
    p->Value = 7;
    p[1].Value = 11;
    assert((*p).Value == 7 && items[2].Value == 11);
    GPointer<const Item> read = p;
    assert(read == p && read != nullptr && nullptr != read);
    auto next = p++;
    assert(p - next == 1 && next - p == -1 && next < p && 1 + next == p);
    assert(--p == next && (p + 1) - 1 == p);
    assert(GAllocator::reallocate(p, 3) == p + 1);
    assert(!GAllocator::reallocate(p, std::size_t(-1)));
    using Function = blackout::GFunction<std::uint64_t(GPointer<Item>, double, std::int32_t)>;
    assert(Function(12)(p, 1.0, -1) == 0x1122334455667788ull);
    try
    {
        Function{}(p, 0.0, 0);
        assert(false);
    }
    catch (const std::runtime_error&)
    {
    }
    alignas(4) blackout::Padding<8> layout{};
    static_assert(sizeof(layout) == 8);
    layout.write(1, std::uint32_t{ 42 });
    assert(layout.read<std::uint32_t>(1) == 42);
    assert(layout.recast<Item>(4) && !layout.recast<Item>(1) && !layout.recast<Item>(SIZE_MAX));
    try
    {
        layout.read<Item>(6);
        assert(false);
    }
    catch (const std::out_of_range&)
    {
    }
    assert(GAllocator::free(read));
    assert(!GAllocator::allocate<Item>(std::size_t(-1)));
    assert(GPointer<void>{}.resolve() == nullptr);
}
