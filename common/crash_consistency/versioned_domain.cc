#include "versioned_domain.h"

#include <algorithm>
#include <cassert>
#include <utility>

UInt64 VersionedDomain::getNumPending() const
{
   const std::lock_guard lock(m_mutex);
   return m_pending.size();
}

bool VersionedDomain::beginCommit(const UInt64 expected_eid)
{
   const std::lock_guard lock(m_mutex);
   if (m_committing || (expected_eid != 0 && expected_eid != m_current_eid))
      return false;
   m_committing = true;
   return true;
}

bool VersionedDomain::beginObserve(const UInt64 remote_eid)
{
   if (remote_eid <= getCurrentEID())
      return false;

   const std::lock_guard lock(m_mutex);
   m_observed_eid = std::max(m_observed_eid, remote_eid);
   if (m_committing || m_observed_eid <= m_current_eid)
      return false;
   m_committing = true;
   return true;
}

bool VersionedDomain::isCommitting() const
{
   const std::lock_guard lock(m_mutex);
   return m_committing;
}

void VersionedDomain::advance()
{
   const std::lock_guard lock(m_mutex);
   assert(m_committing);
   m_announced = false;
   m_pending.push_back({ m_current_eid, std::exchange(m_dependences, {}) });
   m_current_eid.store(std::max(m_current_eid + 1, m_observed_eid), std::memory_order_release);
}

void VersionedDomain::announceCommit()
{
   const std::lock_guard lock(m_mutex);
   m_announced = true;
}

bool VersionedDomain::endCommit()
{
   const std::lock_guard lock(m_mutex);
   assert(m_committing);
   if (m_observed_eid > m_current_eid)
      return false;
   m_committing = false;
   return true;
}

void VersionedDomain::depend(const VersionedDomain& source, const UInt64 eid)
{
   assert(&source != this && eid < source.getCurrentEID());
   if (eid <= source.getPersistedEID())
      return;

   const std::lock_guard lock(m_mutex);
   const auto known = std::ranges::find(m_dependences, &source, &Dependence::source);
   if (known == m_dependences.end())
      m_dependences.push_back({ &source, eid });
   else
      known->eid = std::max(known->eid, eid);
}

bool VersionedDomain::isPersistable(const UInt64 eid) const
{
   const std::lock_guard lock(m_mutex);
   for (const auto& epoch: m_pending)
   {
      if (epoch.eid > eid)
         break;
      if (!std::ranges::all_of(epoch.dependences, [](const Dependence& dependence) {
             return dependence.eid <= dependence.source->getPersistedEID();
          }))
         return false;
   }
   return true;
}

bool VersionedDomain::beginPersist(const UInt64 eid)
{
   const std::lock_guard lock(m_mutex);
   m_persist_eid = std::max(m_persist_eid, eid);
   return !std::exchange(m_persisting, true);
}

UInt64 VersionedDomain::persistNext()
{
   const std::lock_guard lock(m_mutex);
   if (m_pending.empty() || m_pending.front().eid > m_persist_eid || (m_pending.size() == 1 && !m_announced))
   {
      m_persisting = false;
      return 0;
   }

   const UInt64 persisted = m_pending.front().eid;
   m_pending.pop_front();
   // Numbers skipped by observe() have no data, so they are persisted as soon as the previous epoch is
   const UInt64 next = m_pending.empty() ? m_current_eid.load() : m_pending.front().eid;
   m_persisted_eid.store(next - 1, std::memory_order_release);
   return persisted;
}
