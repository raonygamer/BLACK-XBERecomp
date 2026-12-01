#include "mods/lifecycle/ModManager.hpp"
#include "mods/services/SubtitleProvider.hpp"
void MissionSubtitle(X86Context& ctx, uint8_t* base)
{
    if (auto p = mods::service<subtitles::Provider>("hud.subtitles.1"))
        p->mission(ctx, base);
}
void EnemySubtitle(X86Context& ctx, uint8_t* base)
{
    if (auto p = mods::service<subtitles::Provider>("hud.subtitles.1"))
        p->enemy(ctx, base);
}
void StopSubtitle(X86Context& ctx, uint8_t* base)
{
    if (auto p = mods::service<subtitles::Provider>("hud.subtitles.1"))
        p->stop(ctx, base);
}
