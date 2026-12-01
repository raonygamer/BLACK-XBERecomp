#include "WeaponDischarge.hpp"
#include "kernel/kernel.h"
namespace game
{
    namespace
    {
        template <class T>
        const T& record(blackout::GPointer<T> pointer)
        {
            return *static_cast<const T*>(kernel::HostPtr(pointer.address()));
        }
    }
    WeaponDischarge::WeaponDischarge(const retail::WeaponInstance& weapon) :
        m_Primary(weapon.Primary),
        m_Secondary(weapon.Secondary)
    {
        if (m_Primary)
            m_Rounds = record(m_Primary).Rounds;
        if (m_Secondary)
            m_Reserve = record(m_Secondary).Reserve;
    }
    bool WeaponDischarge::occurred(const retail::WeaponInstance& weapon) const
    {
        return (m_Primary && m_Primary == weapon.Primary && record(m_Primary).Rounds + 1 == m_Rounds) ||
               (m_Secondary && m_Secondary == weapon.Secondary && m_Reserve && record(m_Secondary).Reserve == m_Reserve - 1);
    }
}
