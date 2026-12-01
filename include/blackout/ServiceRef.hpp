#pragma once
#include <blackout/ModAPI.hpp>
namespace blackout
{
    // Pins the provider across a call. The referenced ModAPI must outlive the lease.
    template <class T>
    class ServiceRef
    {
    public:
        ServiceRef(const ModAPI& api, const char* name) :
            m_API(api),
            m_Lease(api.acquireService(name))
        {
        }
        ServiceRef(const ServiceRef&) = delete;
        ServiceRef& operator=(const ServiceRef&) = delete;
        ~ServiceRef()
        {
            if (m_Lease.Token)
                m_API.releaseService(m_Lease);
        }
        explicit operator bool() const
        {
            return m_Lease.Interface != nullptr;
        }
        const T* operator->() const
        {
            return static_cast<const T*>(m_Lease.Interface);
        }
        const T& operator*() const
        {
            return *operator->();
        }

    private:
        const ModAPI& m_API;
        ServiceLease m_Lease;
    };
}
