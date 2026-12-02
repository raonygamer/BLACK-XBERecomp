#include "app/app.h"
#include "mods/lifecycle/ModManager.hpp"
#include "xdk/hle.h"
#include <blackout/GuestProbe.hpp>
#include <blackout/RetailGameState.hpp>
#include <windows.h>

namespace
{
    class ProbeSlot
    {
    public:
        bool invoke(const char* name, X86Context& cpu)
        {
            const auto revision = mods::serviceRevision();
            if (m_Revision != revision)
            {
                m_Provider = mods::service<blackout::GuestProbe>(name);
                m_Revision = revision;
            }
            auto provider = m_Provider.lock();
            return !provider || provider->Invoke(cpu);
        }

    private:
        std::uint64_t m_Revision{};
        std::weak_ptr<const blackout::GuestProbe> m_Provider;
    };
}

#define BLACKOUT_PROBE(ReturnType, Name, Result)         \
    ReturnType Name(X86Context& cpu, std::uint8_t*)      \
    {                                                    \
        static thread_local ProbeSlot s_Slot;            \
        Result s_Slot.invoke("guest.probe." #Name, cpu); \
    }
BLACKOUT_PROBE(void, DistanceShorter, )
BLACKOUT_PROBE(void, DistanceShorterSquared, )
BLACKOUT_PROBE(void, LimitLonger, )
BLACKOUT_PROBE(void, CharacterDetail, )
BLACKOUT_PROBE(void, PropLimit, )
BLACKOUT_PROBE(void, ParticleFade, )
BLACKOUT_PROBE(void, GroundCoverFull, )
BLACKOUT_PROBE(void, DrawListRoom, )
BLACKOUT_PROBE(bool, ReloadBlur, return)
BLACKOUT_PROBE(void, GameLanguage, )
BLACKOUT_PROBE(void, SpeechLanguageGate, )
BLACKOUT_PROBE(void, SpeechBankLanguage, )
BLACKOUT_PROBE(void, SpeechStreamLanguage, )
BLACKOUT_PROBE(void, ZoomStep, )
BLACKOUT_PROBE(void, RecoilDecay, )
BLACKOUT_PROBE(void, SwayBegin, )
BLACKOUT_PROBE(void, SwayEnd, )
BLACKOUT_PROBE(void, MoveEase, )
BLACKOUT_PROBE(void, PhysicsTime, )
BLACKOUT_PROBE(void, BodyDamping, )
BLACKOUT_PROBE(void, BodyTopSpeed, )
BLACKOUT_PROBE(bool, BodyRestTick, return)
BLACKOUT_PROBE(void, JointTurnCap, )
BLACKOUT_PROBE(void, JointTurnCapNext, )
BLACKOUT_PROBE(void, ContactReach, )
BLACKOUT_PROBE(void, RagdollLookAhead, )
BLACKOUT_PROBE(void, JointAnchorGap, )
BLACKOUT_PROBE(void, JointTurnBack, )
BLACKOUT_PROBE(bool, ShardTick, return)
BLACKOUT_PROBE(bool, SoundCountdownTick, return)
BLACKOUT_PROBE(void, ShardSpinGain, )
BLACKOUT_PROBE(void, ShardTurn, )
BLACKOUT_PROBE(void, ShardStep, )
BLACKOUT_PROBE(void, ReloadBlurHold, )
BLACKOUT_PROBE(void, SkipVideo, )
BLACKOUT_PROBE(void, MouseLook, )
BLACKOUT_PROBE(void, StickLook, )
BLACKOUT_PROBE(void, HoldAim, )
BLACKOUT_PROBE(bool, AimAssist, return)
#undef BLACKOUT_PROBE

void MenuTick(X86Context& cpu, std::uint8_t*)
{
    const auto session = kernel::R32(retail::Game::Current.address());
    const auto* game = session ? static_cast<const retail::Game*>(kernel::HostPtr(session)) : nullptr;
    const bool playing = game && kernel::R32(retail::World::Current.address()) && game->State.address() != session + offsetof(retail::Game, Frontend);
    mods::tick(playing, GetForegroundWindow() == app::Window(), playing ? game->Level : -1);
    static thread_local ProbeSlot s_Slot;
    // EAX already contains the guest movie delta when no provider claims the probe.
    s_Slot.invoke("guest.probe.MenuTick", cpu);
}
