#pragma once
#include <blackout/ModsMenu.hpp>
namespace blackout
{
    struct ModImport
    {
        void (*Choose)(void*, MenuLineWriter);
        void (*Poll)(void*, MenuLineWriter);
        void (*Preview)(void*, MenuLineWriter);
        void (*Finish)(bool, void*, MenuLineWriter);
        void choose(void* context, MenuLineWriter write) const
        {
            Choose(context, write);
        }
        void poll(void* context, MenuLineWriter write) const
        {
            Poll(context, write);
        }
        void preview(void* context, MenuLineWriter write) const
        {
            Preview(context, write);
        }
        void finish(bool accepted, void* context, MenuLineWriter write) const
        {
            Finish(accepted, context, write);
        }
    };
    inline constexpr char ModImportService[] = "mods.import.1";
}
