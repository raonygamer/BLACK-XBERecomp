#include "game/subtitles.h"

#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>

#include "app/app.h"
#include "core/log.h"
#include "game/layout.h"
#include "json.hpp"

namespace subtitles {
namespace {
using namespace kernel;
using namespace layout;

struct Clip {
    std::string speaker;
    std::vector<Cue> cues;
};
constexpr int kShared = 9;
using Banks = std::array<std::vector<Clip>, kShared + 1>;

// The original small HUD font has ASCII punctuation.
std::string HudText(std::string text) {
    for (const auto& [from, to] : {std::pair{"’", "'"}, {"—", "-"}, {"…", "..."}}) {
        size_t pos;
        while ((pos = text.find(from)) != std::string::npos) text.replace(pos, std::strlen(from), to);
    }
    return text;
}

std::string SpeakerLabel(const nlohmann::json& item) {
    for (const char* key : {"speaker", "speaker_callsign"}) {
        auto field = item.find(key);
        if (field == item.end() || !field->is_string()) continue;
        const auto& value = field->get_ref<const std::string&>();
        if (value.find_first_not_of(" \t\r\n") != std::string::npos) return HudText(value);
    }
    return {};
}

Banks Load() {
    Banks banks;
    try {
        std::ifstream file(app::ExeDir() / "subtitles" / "black-subtitles-v1.json", std::ios::binary);
        auto pack = nlohmann::json::parse(file);
        if (pack.at("format") != "black-subtitles" || pack.at("version") != 1)
            throw std::runtime_error("unsupported subtitle format");
        for (int i = 0; i <= kShared; ++i) {
            char path[64];
            std::snprintf(path, sizeof(path), "/levels/level_%02d/spch_EN.bks", i);
            const auto& groups = pack.at("banks");
            const char* key = i == kShared ? "/levels/global/Speech.bks" : path;
            if (!groups.contains(key)) continue;
            for (const auto& item : groups.at(key).at("clips")) {
                Clip clip{SpeakerLabel(item), {}};
                for (const auto& data : item.at("tracks").at("en").at("cues")) {
                    Cue cue{data.at("start_ms"), data.at("end_ms"), {}};
                    for (const auto& w : data.at("words"))
                        cue.words.push_back({w.at("start_ms"), w.at("end_ms"), HudText(w.at("text"))});
                    if (cue.words.empty()) {
                        std::istringstream text(HudText(data.at("text")));
                        for (std::string word; text >> word;) cue.words.push_back({-1, -1, word});
                    }
                    clip.cues.push_back(std::move(cue));
                }
                banks[i].push_back(std::move(clip));
            }
        }
    } catch (const std::exception& e) {
        LOGW("subtitles: %s", e.what());
        return {};
    }
    return banks;
}

const Banks& Library() {
    static const Banks banks = Load();
    return banks;
}

// Native playback and HUD hooks execute on the game thread. One row for mission radio,
// one for the latest shared-bank voice. A new line on either channel supersedes the old one.
struct Playing {
    uint32_t voice{}, world{};
    int level{};
    float start{};
    const Clip* clip{};
};
std::array<Playing, 2> playing;

void Start(uint32_t header, uint32_t entry, uint32_t voice, bool shared) {
    auto& slot = playing[shared];
    slot = {};
    uint32_t game = R32(kGame), world = R32(kWorld);
    if (!header || !entry || !voice || !game || !world) return;
    uint32_t table = R32(header + 0x18);
    if (!table || entry < table || (entry - table) % 8) return;
    unsigned index = (entry - table) / 8;
    int level = G<uint8_t>(game + 0x2020C);
    int bank = shared ? kShared : level;
    if (!shared && (level >= kShared || R32(0x2D0D78) > 1)) return;
    const auto& clips = Library()[bank];
    if (index >= clips.size() || index >= G<uint16_t>(header + 0x16)) return;
    slot = {voice, world, level, G<float>(world + kTimerTime), &clips[index]};
}
}  // namespace

std::array<Caption, 2> Current() {
    Library();  // Load during the front end, before the first voice starts.
    std::array<Caption, 2> result{};
    uint32_t game = R32(kGame), world = R32(kWorld);
    for (size_t i = 0; i < playing.size(); ++i) {
        auto& p = playing[i];
        if (!p.clip) continue;
        if (!game || !world || world != p.world || p.level != G<uint8_t>(game + 0x2020C) ||
            R32(game + kGameState) == game + kFrontEnd) {
            p = {};
            continue;
        }
        int ms = static_cast<int>((G<float>(world + kTimerTime) - p.start) * 1000);
        if (ms < 0 || p.clip->cues.empty() || ms >= p.clip->cues.back().end) {
            p = {};
            continue;
        }
        for (const Cue& cue : p.clip->cues) {
            if (ms >= cue.start && ms < cue.end) {
                result[i] = {&cue, &p.clip->speaker, ms};
                break;
            }
        }
    }
    return result;
}
}  // namespace subtitles

void MissionSubtitle(X86Context& ctx, uint8_t*) {
    using namespace kernel;
    uint32_t slot = R32(ctx.ebx + 0x2C);
    if (slot) subtitles::Start(R32(ctx.ebx + 0x4C), R32(slot + 4), ctx.eax, false);
}

void EnemySubtitle(X86Context& ctx, uint8_t*) {
    using namespace kernel;
    subtitles::Start(R32(ctx.ebp + 0x14), R32(ctx.ebp + 0x10), ctx.eax, true);
}

void StopSubtitle(X86Context& ctx, uint8_t*) {
    uint32_t voice = kernel::R32(ctx.esp + 4);
    for (auto& slot : subtitles::playing)
        if (slot.voice == voice) slot = {};
}
