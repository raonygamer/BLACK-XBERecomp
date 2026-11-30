#include "common/options.h"
#include "game/flash.h"
#include "game/menu_icons.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <unordered_map>
#include <vector>

namespace {
using namespace kernel;

// The Flash draw pass consumes six affine-matrix and eight colour-transform components.
using Transform = std::array<float, 14>;
static_assert(sizeof(Transform) == flash::kClipParent - flash::kClipMatrix);
struct ClipPose {
    uint32_t Data, Parent, Depth, Frame;
    Transform Values;
    std::array<float, 2> Travel{};

    bool samePlacement(const ClipPose& other) const {
        return Data == other.Data && Parent == other.Parent && Depth == other.Depth;
    }
};
struct DrawChange {
    uint32_t Clip;
    Transform Values;
};

class MenuInterpolation {
public:
    void begin(uint32_t root, uint32_t tick, uint32_t interval, uint32_t remainder) {
        if (root != m_Root || !interval) {
            m_Previous.clear();
            m_Current.clear();
            m_Root = root;
        }
        if (!root || !interval) return;
        bool first = m_Current.empty();
        bool capture = first || tick != m_Tick;
        if (capture) {
            m_Previous.swap(m_Current);
            m_Current.clear();
            // A missed timeline frame or a movie replacement is a cut.
            if (tick - m_Tick != interval) m_Previous.clear();
        }
        m_Tick = tick;
        float fraction = std::min(1.f, float(remainder) / interval);
        visit(root, capture, fraction, false);
    }

    void end() {
        for (const auto& change : m_Changes)
            std::memcpy(HostPtr(change.Clip + flash::kClipMatrix), change.Values.data(), sizeof(Transform));
        m_Changes.clear();
    }

private:
    void visit(uint32_t clip, bool capture, float fraction, bool parentWrapped) {
        if (!(R32(clip + flash::kClipFlags) & flash::kClipShown)) return;
        auto data = R32(clip + flash::kClipData);
        bool timeline = flash::Type(clip) == flash::kMovie || flash::Type(clip) == flash::kSprite;
        uint32_t frame = timeline && data && data != flash::kNoData ? R32(data + flash::kDataFrame) : 0;
        ClipPose pose{R32(clip + flash::kClipData), R32(clip + flash::kClipParent), static_cast<uint32_t>(flash::Depth(clip)), frame, {}};
        auto matrix = static_cast<float*>(HostPtr(clip + flash::kClipMatrix));
        std::memcpy(pose.Values.data(), matrix, sizeof(Transform));
        auto before = m_Previous.find(clip);
        if (capture) {
            if (before != m_Previous.end() && before->second.samePlacement(pose) && !parentWrapped) {
                for (size_t axis = 0; axis < 2; ++axis)
                    pose.Travel[axis] = pose.Values[4 + axis] - before->second.Values[4 + axis];
            }
            m_Current.emplace(clip, pose);
        }
        auto after = m_Current.find(clip);
        if (before != m_Previous.end() && after != m_Current.end() &&
            before->second.samePlacement(pose) && after->second.samePlacement(pose)) {
            bool saved = false;
            for (size_t i = 0; i < pose.Values.size(); ++i) {
                float from = before->second.Values[i], to = after->second.Values[i];
                // Scripts and host-controlled fades can already update between timeline steps.
                if (from == to || matrix[i] != to) continue;
                if (parentWrapped && i < 6) {
                    // A tiled strip resets its origin when its parent's movie loops.
                    // Finish the last step in the outgoing direction across that seam.
                    if (i < 4) continue;
                    float step = before->second.Travel[i-4];
                    if (step*(to-from) >= 0 || std::abs(to-from) <= 2*std::abs(step)) continue;
                    to = from + step;
                }
                if (!saved) m_Changes.push_back({clip, pose.Values});
                saved = true;
                matrix[i] = std::lerp(from, to, fraction);
            }
        }
        bool wrapped = before != m_Previous.end() && frame < before->second.Frame;
        for (auto child = flash::FirstChild(clip); child; child = R32(child + flash::kClipNext))
            visit(child, capture, fraction, wrapped);
    }
    uint32_t m_Root = 0, m_Tick = 0;
    std::unordered_map<uint32_t, ClipPose> m_Previous, m_Current;
    std::vector<DrawChange> m_Changes;
};
}

X86_EXTERN_FUNC(__imp__sub_0010B400);
X86_FUNC(sub_0010B400) {
    using namespace kernel;
    // Only the frontend's outer display-list draw. Other callers can draw nested clips.
    if (R32(ctx.esp) != 0x121EC6) return __imp__sub_0010B400(ctx, base);
    static MenuInterpolation s_Interpolation;
    auto root = game::Opt().menu_animations && mods::Service("frontend.timing.1") ? flash::Level(flash::kMenuLevel) : 0;
    auto movies = R32(ctx.ecx);
    auto head = movies ? R32(movies) : 0;
    auto first = head ? R32(head + flash::kClipNext) : 0;
    auto data = flash::Type(first) == flash::kMovie ? R32(first + flash::kClipData) : 0;
    auto character = data ? R32(data + flash::kDataCharacter) : 0;
    s_Interpolation.begin(root, R32(0x2EC9C8), character ? R32(character + 0x24) : 0, data ? R32(data + 0x30) : 0);
    X86Context lookup = ctx;
    game::ResolveMenuIcons(lookup, flash::Level(flash::kMenuLevel));
    game::SampleTitleWatermark();
    __imp__sub_0010B400(ctx, base);
    s_Interpolation.end();
}
