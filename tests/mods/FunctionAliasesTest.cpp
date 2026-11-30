#include "mods/symbols/FunctionAliases.hpp"
#include <cassert>
#include <string_view>

int main() {
    mods::FunctionAliases aliases;
    int first{}, second{};
    assert(aliases.add(&first, 1, "loadGameMovie", 0xD3620));
    auto original = aliases.find("loadGameMovie");
    assert(original && original->GuestAddress == 0xD3620 && original->IsFunction);
    assert(!aliases.add(&second, 2, "loadGameMovie", 0x1234));
    assert(aliases.add(&first, 5, "movie", 0xD3620, "?Movie@@YAXXZ"));
    assert(aliases.find("?Movie@@YAXXZ")->GuestAddress == aliases.find("movie")->GuestAddress);
    assert(!aliases.add(&second, 6, "unused", 0x1234, "?Movie@@YAXXZ"));
    assert(!aliases.find("unused"));
    assert(aliases.remove(&first, 5));
    assert(!aliases.find("movie") && !aliases.find("?Movie@@YAXXZ"));
    assert(!aliases.remove(&second, 1));
    assert(aliases.remove(&first, 1));
    assert(!aliases.find("loadGameMovie"));
    assert(aliases.add(&second, 3, "loadGameMovie", 0x1234));
    assert(aliases.add(&first, 4, "otherFunction", 0xD3620));
    aliases.removeOwner(&second);
    assert(!aliases.find("loadGameMovie") && aliases.find("otherFunction"));
    assert(original->GuestAddress == 0xD3620 && std::string_view(original->Name) == "loadGameMovie");
}
