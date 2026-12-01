#include "common/translations.h"
#include "mods/lifecycle/ModManager.hpp"
#include <blackout/TextPresentation.hpp>

std::string app::Ui(std::string_view text, bool caps)
{
    auto provider = mods::Service<blackout::TextPresentation>(blackout::TextPresentationService);
    if (!provider)
        return std::string(text);
    std::string result;
    provider->Caption(text.data(), text.size(), caps, &result, [](void* context, const char* content, std::size_t size)
    {
        static_cast<std::string*>(context)->assign(content, size);
    });
    return result;
}
