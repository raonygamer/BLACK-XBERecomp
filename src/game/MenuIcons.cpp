#include "game/MenuIcons.hpp"
#include "common/Aspect.hpp"
#include "common/PromptArt.hpp"
#include "game/flash/ClipBounds.hpp"

#include <array>

namespace game
{
    namespace
    {
        thread_local std::vector<blackout::ViewSprite> s_Visible;
    }

    const blackout::SpriteAtlas& spriteAtlas()
    {
        static constexpr blackout::SpriteAtlas s_Service{ [](const char* name) -> std::uint32_t
        {
            const auto* art = name ? prompts::find(name) : nullptr;
            return art ? static_cast<std::uint32_t>(art - prompts::Icons) + 1 : 0;
        } };
        return s_Service;
    }

    const blackout::SpriteFont& spriteFont()
    {
        static const auto s_Glyphs = []
        {
            std::array<std::string, std::size(prompts::Icons)> result;
            for (std::size_t i = 0; i < result.size(); ++i)
                result[i] = prompts::glyph(prompts::Icons[i]);
            return result;
        }();
        static constexpr blackout::SpriteFont s_Service{ [](const char* name) -> const char*
        {
            const auto id = spriteAtlas().find(name);
            return id ? s_Glyphs[id - 1].c_str() : nullptr;
        } };
        return s_Service;
    }

    void collectSprites(X86Context& cpu, std::uint32_t root, const blackout::MovieSprites* provider)
    {
        s_Visible.clear();
        if (root && provider)
            provider->collect({ cpu, root, game::aspect(), clipBox, [](const blackout::ViewSprite& sprite)
            {
                if (sprite.Image && sprite.Image <= std::size(prompts::Icons))
                    s_Visible.push_back(sprite);
            } });
    }

    void clearSprites()
    {
        s_Visible.clear();
    }

    void swapSprites(std::vector<blackout::ViewSprite>& frame)
    {
        s_Visible.swap(frame);
    }

    const std::vector<blackout::ViewSprite>& sprites()
    {
        return s_Visible;
    }
}
