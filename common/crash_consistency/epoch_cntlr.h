#pragma once

#include "checkpoint_reason.h"
#include "fixed_types.h"
#include "hooks_manager.h"
#include "subsecond_time.h"
#include "versioned_domain.h"
#include "watchdog.h"

#include <array>
#include <atomic>
#include <optional>
#include <span>
#include <vector>

struct CommitRequest
{
   CheckpointReason reason;
   core_id_t trigger_core = INVALID_CORE_ID;// core that caused the commit, if any
   IntPtr trigger_pc      = 0;              // instruction that caused the commit, if any
};

// Controls the epochs of one versioned domain. Any thread may call it; it takes no simulator lock
// and holds none while it calls hooks.
//
// Each epoch raises HOOK_EPOCH_START, HOOK_EPOCH_END (still the current epoch), HOOK_EPOCH_COMMITTED
// and HOOK_EPOCH_PERSISTED, and HOOK_EPOCH_TIMEOUT whenever it reaches a multiple of its maximum
// interval, always in this order. What to write back, and when, is up to the mechanism: a timeout does not commit.
// The hooks of a commit run in the thread that requested it.
class EpochCntlr
{
public:
   // An interval of 0 disables that limit
   EpochCntlr(UInt32 domain_id, std::vector<core_id_t> core_ids, SubsecondTime max_interval_time,
              UInt64 max_interval_instructions);

   EpochCntlr(const EpochCntlr&)            = delete;
   EpochCntlr& operator=(const EpochCntlr&) = delete;

   // Raises the start of the first epoch and begins to watch its duration
   void start();

   [[nodiscard]] UInt32 getDomainID() const { return m_domain_id; }
   [[nodiscard]] std::span<const core_id_t> getCoreIDs() const { return m_core_ids; }

   [[nodiscard]] UInt64 getCurrentEID() const { return m_domain.getCurrentEID(); }
   [[nodiscard]] UInt64 getPersistedEID() const { return m_domain.getPersistedEID(); }
   [[nodiscard]] UInt64 getNumPending() const { return m_domain.getNumPending(); }

   // Ends the current epoch and starts the next one. Returns false, with no effect, if another commit
   // is in progress or the epoch expected_eid (0: any) is not the current one anymore
   bool commit(const CommitRequest& request, UInt64 expected_eid = 0);

   // The cores read or wrote data of epoch remote_eid of another domain. If it is later than the
   // current epoch, commits this one and goes to remote_eid (Lamport clock)
   void observe(UInt64 remote_eid);

   // The current epoch cannot persist before epoch eid of source, already committed
   void depend(const EpochCntlr& source, UInt64 eid);

   [[nodiscard]] bool isPersistable(const UInt64 eid) const { return m_domain.isPersistable(eid); }

   // All data of the epochs up to eid are in the NVM. Takes effect after the HOOK_EPOCH_COMMITTED of the
   // last one, if called before it or from within it
   // persisted_at: when they got there, if it is not the current time (it may be later)
   void notifyPersisted(UInt64 eid, std::optional<SubsecondTime> persisted_at = std::nullopt);

private:
   const UInt32 m_domain_id;
   const std::vector<core_id_t> m_core_ids;
   const SubsecondTime m_max_interval_time;
   const UInt64 m_max_interval_instructions;

   VersionedDomain m_domain;
   std::optional<Watchdog> m_watchdog;

   // Moment the current epoch started
   std::atomic<UInt64> m_start_time{ 0 };
   std::atomic<UInt64> m_start_instructions{ 0 };

   UInt64 m_max_pending{ 0 };
   std::array<UInt64, static_cast<size_t>(CheckpointReason::NUM_REASONS)> m_commits{};

   void advance(const CommitRequest& request);
   void persist(UInt64 eid, std::optional<SubsecondTime> persisted_at = std::nullopt);
   void checkTimeout(const Watchdog::Event& event);
   void callHooks(HookType::hook_type_t type, UInt64 eid, SubsecondTime time, const CommitRequest* request = nullptr) const;

   [[nodiscard]] static SubsecondTime getGlobalTime();
};
