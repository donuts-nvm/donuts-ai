#include "epoch_cntlr.h"
#include "clock_skew_minimization_object.h"
#include "core_manager.h"
#include "log.h"
#include "simulator.h"
#include "stats.h"

#include <algorithm>
#include <utility>

EpochCntlr::EpochCntlr(const UInt32 domain_id, std::vector<core_id_t> core_ids, const SubsecondTime max_interval_time,
                       const UInt64 max_interval_instructions) :
    m_domain_id(domain_id),
    m_core_ids(std::move(core_ids)),
    m_max_interval_time(max_interval_time),
    m_max_interval_instructions(max_interval_instructions)
{
   auto* stats = Sim()->getStatsManager();
   stats->registerMetric(new StatsMetricCallback(
         "epoch", domain_id, "current_eid",
         [](String, UInt32, String, const UInt64 arg) { return reinterpret_cast<EpochCntlr*>(arg)->getCurrentEID(); },
         reinterpret_cast<UInt64>(this)));
   stats->registerMetric(new StatsMetricCallback(
         "epoch", domain_id, "persisted_eid",
         [](String, UInt32, String, const UInt64 arg) { return reinterpret_cast<EpochCntlr*>(arg)->getPersistedEID(); },
         reinterpret_cast<UInt64>(this)));
   registerStatsMetric("epoch", domain_id, "max_pending", &m_max_pending);
   for (size_t i = 0; i < m_commits.size(); ++i)
      registerStatsMetric("epoch", domain_id, String("commits-") + toString(static_cast<CheckpointReason>(i)), &m_commits[i]);
}

void EpochCntlr::start()
{
   LOG_ASSERT_ERROR(!m_watchdog, "Epoch domain %u was already started", m_domain_id);
   m_watchdog.emplace([this](const Watchdog::Event& event) { checkTimeout(event); },
                      m_max_interval_time, m_max_interval_instructions, m_core_ids);
   callHooks(HookType::HOOK_EPOCH_START, getCurrentEID(), getGlobalTime());
}

bool EpochCntlr::commit(const CommitRequest& request, const UInt64 expected_eid)
{
   if (!m_domain.beginCommit(expected_eid))
      return false;

   advance(request);
   // Catch up with the epochs observed during the commit
   while (!m_domain.endCommit())
      advance({ CheckpointReason::REMOTE_EPOCH });
   return true;
}

void EpochCntlr::observe(const UInt64 remote_eid)
{
   if (!m_domain.beginObserve(remote_eid))
      return;

   do
      advance({ CheckpointReason::REMOTE_EPOCH });
   while (!m_domain.endCommit());
}

void EpochCntlr::depend(const EpochCntlr& source, const UInt64 eid)
{
   LOG_ASSERT_ERROR(&source != this && eid < source.getCurrentEID(),
                    "Epoch domain %u cannot depend on epoch %" PRIu64 " of domain %u, which did not commit it",
                    m_domain_id, eid, source.m_domain_id);
   m_domain.depend(source.m_domain, eid);
}

void EpochCntlr::notifyPersisted(const UInt64 eid, const std::optional<SubsecondTime> persisted_at)
{
   LOG_ASSERT_ERROR(eid < getCurrentEID(), "Epoch %" PRIu64 " of domain %u persisted before its commit", eid, m_domain_id);
   LOG_ASSERT_ERROR(isPersistable(eid), "Epoch %" PRIu64 " of domain %u persisted before an epoch it depends on",
                    eid, m_domain_id);
   persist(eid, persisted_at);
}

void EpochCntlr::persist(const UInt64 eid, const std::optional<SubsecondTime> persisted_at)
{
   if (!m_domain.beginPersist(eid))
      return;
   while (const UInt64 persisted = m_domain.persistNext())
      callHooks(HookType::HOOK_EPOCH_PERSISTED, persisted, persisted_at.value_or(getGlobalTime()));
}

// Only the thread that began the commit gets here
void EpochCntlr::advance(const CommitRequest& request)
{
   LOG_ASSERT_ERROR(m_watchdog, "Epoch domain %u was not started", m_domain_id);

   const UInt64 eid = getCurrentEID();
   callHooks(HookType::HOOK_EPOCH_END, eid, getGlobalTime(), &request);

   // The boundary between the epochs is a single moment, although a barrier may pass meanwhile. It is
   // set before the new epoch is visible, so that checkTimeout() never charges it for the previous one
   const SubsecondTime boundary = getGlobalTime();
   m_start_time                 = boundary.getFS();
   m_start_instructions         = Sim()->getCoreManager()->getInstructionCount(m_core_ids);
   m_domain.advance();
   m_watchdog->restart();

   ++m_commits[static_cast<size_t>(request.reason)];
   m_max_pending = std::max(m_max_pending, getNumPending());

   callHooks(HookType::HOOK_EPOCH_COMMITTED, eid, boundary, &request);
   m_domain.announceCommit();
   persist(0);// if notifyPersisted() came before the line above
   callHooks(HookType::HOOK_EPOCH_START, getCurrentEID(), boundary);
}

void EpochCntlr::checkTimeout(const Watchdog::Event& event)
{
   const bool by_time = event.trigger == Watchdog::Trigger::TIME;
   const UInt64 eid   = getCurrentEID();

   // Another thread may commit between the watchdog's check and this call: the limit was
   // reached by the previous epoch, not by the current one
   if (by_time ? event.time.getFS() < m_start_time + m_max_interval_time.getFS()
               : event.instructions < m_start_instructions + m_max_interval_instructions)
      return;

   // Another thread is ending this epoch, or has not announced its start yet
   if (m_domain.isCommitting())
      return;

   const CommitRequest request{ by_time ? CheckpointReason::PERIODIC_TIME : CheckpointReason::PERIODIC_INSTRUCTIONS };
   callHooks(HookType::HOOK_EPOCH_TIMEOUT, eid, event.time, &request);
}

void EpochCntlr::callHooks(const HookType::hook_type_t type, const UInt64 eid, const SubsecondTime time,
                           const CommitRequest* request) const
{
   HooksManager::Epoch epoch{ m_domain_id, eid, request, time };
   Sim()->getHooksManager()->callHooks(type, reinterpret_cast<UInt64>(&epoch));
}

SubsecondTime EpochCntlr::getGlobalTime()
{
   return Sim()->getClockSkewMinimizationServer()->getGlobalTime();
}
