#include "game/RowReveal.hpp"
#include "game/menu_icons.h"
#include <algorithm>
#include <cmath>
#include <string>

namespace game {
using namespace kernel;
namespace {
uint32_t Character(uint32_t clip) {
    if (flash::Type(clip) != flash::kSprite) return 0;
    auto data = R32(clip + flash::kClipData);
    return data && data != flash::kNoData ? R32(data + flash::kDataCharacter) : 0;
}
void ShowClip(uint32_t clip, bool shown) {
    auto& flags = G<uint32_t>(clip + flash::kClipFlags);
    if (shown) flags |= flash::kClipShown;
    else flags &= ~flash::kClipShown;
}
float RowY(uint32_t clip) { return G<float>(clip + flash::kClipY); }
bool LooksLikeRowFlash(X86Context& ctx, uint32_t part, std::span<const uint32_t> rows) {
    if (!Character(part) || *flash::Name(part) || flash::Depth(part) >= 16384) return false;
    const auto child = flash::FirstChild(part);
    if (!child || std::abs(G<float>(child + flash::kClipScaleX)) < 8.f) return false;
    if (std::ranges::none_of(rows,[&](uint32_t row){return std::abs(RowY(row)-RowY(part)) < 6.f;})) return false;
    float bounds[4]{};
    ClipBox(ctx,part,bounds,true);
    const float h=bounds[3]-bounds[1], w=bounds[2]-bounds[0];
    return h>5.f && h<40.f && w>4*h;
}
}
std::vector<uint32_t> MenuRows(X86Context& ctx, uint32_t root, uint32_t holder) {
    std::vector<uint32_t> rows;
    auto focus = flash::Member(ctx, flash::Member(ctx, root, "MyMenu"), "mFocusButton");
    if (!focus) return rows;
    std::vector<uint32_t> buttons{focus};
    for (size_t i=0; i<buttons.size(); ++i) {
        auto members=flash::Members(ctx,buttons[i]);
        auto clip=flash::Find(members,"movieClip");
        if (flash::IsClip(clip) && R32(clip+flash::kClipParent)==holder &&
            (R32(clip+flash::kClipFlags)&flash::kClipShown) && std::ranges::find(rows,clip)==rows.end())
            rows.push_back(clip);
        for (const char* key : {"buttonDown","buttonUp","buttonLeft","buttonRight"}) {
            auto next=flash::Find(members,key);
            if (next && std::ranges::find(buttons,next)==buttons.end()) buttons.push_back(next);
        }
    }
    std::ranges::stable_sort(rows, {}, RowY);
    return rows;
}
void RowReveal::update(X86Context& ctx, uint32_t holder, bool textAnim, std::span<const uint32_t> rows,
                       int sourceDepth, float widthScale) {
    if (!holder || !Character(holder) || rows.empty()) return;
    auto frame=R32(R32(holder+flash::kClipData)+flash::kDataFrame);
    if (holder!=m_Holder || frame<m_LastFrame) {
        *this={};
        m_Holder=holder;
    }
    m_LastFrame=frame;
    if (!m_Character) {
        uint32_t source=0;
        if (sourceDepth>=0) source=flash::ChildAtDepth(holder,sourceDepth);
        else for (auto part=flash::FirstChild(holder);part;part=R32(part+flash::kClipNext)) {
            if (LooksLikeRowFlash(ctx,part,rows)) {source=part;break;}
        }
        if (!Character(source)) return;
        auto data=R32(source+flash::kClipData);
        auto age=R32(data+flash::kDataFrame);
        if (age>=10 || age>frame) return;
        if (!flash::Set(ctx,holder,"RC_RevealSource",source)) return;
        m_Character=Character(source);
        m_FirstFrame=frame-age;
        // Generated rows can begin at a different stage position than the stock source.
        m_OffsetX=8.8f; m_OffsetY=-.7f;
        if (sourceDepth!=9) {
            auto nearest=*std::ranges::min_element(rows,{},[&](uint32_t row){return std::abs(RowY(row)-RowY(source));});
            m_OffsetX=G<float>(source+flash::kClipX)-G<float>(nearest+flash::kClipX);
            m_OffsetY=RowY(source)-RowY(nearest);
        }
    }
    // Each authored square is replaced by the copies over the actual button rows.
    for (auto part=flash::FirstChild(holder);part;part=R32(part+flash::kClipNext))
        if (flash::Depth(part)<16384 && Character(part)==m_Character) ShowClip(part,false);
    const unsigned elapsed=frame-m_FirstFrame;
    const size_t spread=std::min<size_t>(9,3*(rows.size()-1));
    for (size_t i = rows.size(); i < m_Copies.size(); ++i)
        if (m_Copies[i]) ShowClip(m_Copies[i], false);
    m_Copies.resize(rows.size());
    for (size_t i=0;i<rows.size();++i) {
        const auto start=rows.size()==1 ? 0 : (i*spread+(rows.size()-1)/2)/(rows.size()-1);
        auto& part=m_Copies[i];
        if (elapsed<start || elapsed>=start+10) {
            if (part) ShowClip(part,false);
            continue;
        }
        if (!part) {
            auto name="RC_Reveal"+std::to_string(i);
            auto depth=std::to_string(1024+i);
            ctx.eax=flash::Text(textAnim ? "_level4.Main.TextAnim.RC_RevealSource" : "_level4.Main.RC_RevealSource");
            CallGuest(ctx,flash::kCall,{flash::Text("duplicateMovieClip"),0,2,flash::Text(name.c_str()),flash::Text(depth.c_str())});
            part=flash::Member(ctx,holder,name.c_str());
            if (!part) continue;
        }
        ShowClip(part,true);
        G<float>(part+flash::kClipScaleX)=widthScale;
        G<float>(part+flash::kClipX)=G<float>(rows[i]+flash::kClipX)+m_OffsetX+(1-widthScale)*-7.7f;
        G<float>(part+flash::kClipY)=RowY(rows[i])+m_OffsetY;
    }
}
}
