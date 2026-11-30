#include <blackout/GAllocator.hpp>
#include <array>
#include <cassert>

namespace {
struct Item { std::uint32_t Value; };
using blackout::GAllocator;
using blackout::GPointer;
template<class P> concept Indexable = requires(P p) { p[0]; };
static_assert(!Indexable<GPointer<void>>);
static_assert(!std::is_convertible_v<GPointer<const Item>, GPointer<Item>>);
static_assert(sizeof(GPointer<GPointer<Item>>) == sizeof(std::uint32_t));
}

int main() {
    std::array<Item, 4> items{};
    assert(!GAllocator::allocate<Item>() && GAllocator::free(nullptr));
    blackout::ModAPI api{};
    api.Version = blackout::APIVersion;
    api.Size = sizeof(api);
    api.GuestBase = reinterpret_cast<std::uint8_t*>(items.data());
    api.AllocateGuest = [](std::uint32_t n) -> std::uint32_t { return n == 2*sizeof(Item) ? sizeof(Item) : 0; };
    api.FreeGuest = [](std::uint32_t p) { return p == sizeof(Item); };
    assert(blackout::BindGuestMemory(api));
    auto p = GAllocator::allocate<Item>(2);
    assert(p && p.resolve() == &items[1]);
    p->Value = 7;
    p[1].Value = 11;
    assert((*p).Value == 7 && items[2].Value == 11);
    GPointer<const Item> read = p;
    assert(read == p && read != nullptr && nullptr != read);
    auto next = p++;
    assert(p-next == 1 && next-p == -1 && next < p && 1+next == p);
    assert(--p == next && (p+1)-1 == p);
    assert(GAllocator::free(read));
    assert(!GAllocator::allocate<Item>(std::size_t(-1)));
    assert(GPointer<void>{}.resolve() == nullptr);
}
