#pragma once

#include "cache_state.h"
#include "dirty_aware_set_factory.h"
#include "epoch_cntlr.h"
#include "epoch_predictor.h"
#include "persist_order.h"
#include "fixed_types.h"
#include "shmem_perf.h"
#include "subsecond_time.h"

#include <atomic>
#include <memory>
#include <mutex>
#include <optional>
#include <queue>
#include <utility>
#include <vector>

class CacheSet;
namespace ParametricDramDirectoryMSI
{
class CacheCntlr;
class CacheParameters;
}
namespace PrL1PrL2DramDirectoryMSI { class ShmemMsg; }
class ShmemPerfModel;

namespace donuts
{

// Commits the epochs of DONUTS, in the last-level cache (LLC). A commit writes every modified block of the
// LLC to the NVM and keeps it in the cache, clean, so that the next epoch finds it there:
//   1. the copies in the L1 and L2 become SHARED, and give the LLC the newest value if one of them has it.
//      The LLC thus knows of the first write to the block in the next epoch;
//   2. the block goes to the directory and from there to the NVM (COMMIT_REQ). Nobody waits for it;
//   3. the block becomes EXCLUSIVE in the LLC and in the directory, or SHARED in MSI, which lacks that state.
// An epoch ends when an insertion finds too many modified blocks in its set (<LLC>/cache_set_threshold) or in
// the whole cache (<LLC>/cache_threshold), or at the limits of the [epoch] section. It is persisted after the
// memory controller processed all its writes.
//
// With persist/mode = paced, a commit only does step 1 and leaves the blocks pending, still modified,
// to be written in the background in the order of persist/order (see PersistOrder):
//   - at most persist/max_occupancy of the write queue of the NVM in writes in flight. The memory answers
//     each one when it leaves the queue (COMMIT_ACK_REP), and the next one leaves at the time of that answer.
//     The simulator processes a message as soon as it is sent, whatever its simulated time, so the answer is
//     only recorded, and the next write waits for the global time to get there (HOOK_PERIODIC);
//   - a write of the running epoch to a pending block sends the old value first;
//   - a pending block may be evicted, which writes it back. It does not count for the thresholds;
//   - only one epoch is persisted at a time: a commit that finds blocks of the previous one still here
//     sends them and makes the cores wait until that epoch is persisted.
//
// A commit is atomic: it holds the locks of all the sets, which stops every access to the caches. Hence a
// thread that commits can hold no other set lock, and a callback of the epoch hooks, which runs in the middle
// of a commit, can neither access the memory hierarchy nor wait for a thread that does.
//
// With a log (perf_model/nvm/log_policy, see donuts::LogNvmCntlr), a commit first tells the memory the
// strategy of the epoch that ends and of that which starts (LOG_CHECKPOINT_REQ), and, with Logging-on-Read,
// the first modification in an epoch of a block that the LLC has had since an earlier one asks the memory
// to record its value. The LLC keeps the epoch of each block for that. With the hybrid policy the
// EpochPredictor is here, where the PC of the commit and the counts of the epoch are.
//
// Not modelled: recovery, and the pause of the cores for the commit itself. The collection of the values from
// the L1 and L2 takes no time, but it is counted.
class CommitCntlr
{
public:
   // llc: the only LLC of the system, still without its cache
   CommitCntlr(ParametricDramDirectoryMSI::CacheCntlr& llc, const String& name,
               const ParametricDramDirectoryMSI::CacheParameters& parameters);
   ~CommitCntlr();

   CommitCntlr(const CommitCntlr&)            = delete;
   CommitCntlr& operator=(const CommitCntlr&) = delete;

   // To build the cache, which owns the sets; called once for each index, in order
   [[nodiscard]] CacheSet* createCacheSet(UInt32 set_index);

   // The LLC is going to insert this address, whose set the caller has locked. Commits the epoch if that is
   // what it takes to have a block to evict, or if the cache has too many modified blocks. The set may be
   // unlocked meanwhile, but is locked on return
   void prepareInsertion(IntPtr address, core_id_t requester, SubsecondTime now);

   // The LLC is going to ask the directory for this address, which it does not have
   void startFill(const IntPtr address)
   {
      if (m_log)
         addFill(address);
   }

   // This address of the LLC, whose set the caller has locked, went from one state to another. Every change has
   // to be reported: the counters of dirty blocks and the log depend on it. perf: the clocks of the caller
   void trackState(const IntPtr address, const CacheState::cstate_t old_state, const CacheState::cstate_t new_state,
                   ShmemPerfModel& perf)
   {
      if (m_log && old_state == CacheState::INVALID && new_state != CacheState::INVALID)
         endFill(address);
      if (DirtyAwareCacheSet::isDirty(old_state) != DirtyAwareCacheSet::isDirty(new_state))
      {
         // A pending block that another path wrote to the memory, or took away
         if (m_draining.load(std::memory_order_relaxed) && !DirtyAwareCacheSet::isDirty(new_state))
            dropPending(address);
         updateNumDirty(address, old_state, new_state);
         if (m_log && DirtyAwareCacheSet::isDirty(new_state))
            logModification(address, perf);
      }
   }

   // The LLC, whose set the caller has locked, is going to write to a block at the request of a cache above.
   // With persist/mode = paced, the value of the committed epoch leaves first, if it is still here
   void beforeWrite(const IntPtr address, const SubsecondTime now)
   {
      if (m_draining.load(std::memory_order_relaxed))
         writePending(address, now);
   }

   // Whether the block of this address, whose set the caller has locked, is of a committed epoch and still to
   // be written. A cache above may only have it SHARED: a write has to come back to the LLC
   [[nodiscard]] bool isPending(IntPtr address);

   // The memory will have written, at this time, one of the blocks sent in the background
   void handleWriteAck(SubsecondTime answered);
   // The same, told by the memory controller itself: there is one commit controller that paces its writes
   static void handleWriteAnswer(SubsecondTime answered);

   // Ends the persistence if no pending block is left. Whoever took pending blocks out of the cache calls this
   // after the messages that wrote them, and before unlocking their set: until then nobody else ends it
   void finishIfDrained(const SubsecondTime now)
   {
      if (!m_draining.load(std::memory_order_relaxed))
         return;
      endReleases();
      finishDrain(now);
   }

   // The memory controller received the data of a PERSIST_REQ
   static void handlePersistReq(const Byte* data, UInt32 length, SubsecondTime persisted);

private:
   static inline CommitCntlr* s_paced = nullptr;

   // Follows the last write of an epoch
   struct PersistMarker
   {
      CommitCntlr* origin;
      UInt64 eid;
      UInt64 committed_fs;// the message is copied as bytes
   };

   ParametricDramDirectoryMSI::CacheCntlr& m_llc;
   EpochCntlr& m_epoch;
   const CacheState::cstate_t m_clean_state;
   const DirtyAwareSetFactory m_set_factory;
   std::vector<DirtyAwareCacheSet*> m_sets;

   const UInt32 m_threshold;// modified blocks in the LLC at which an insertion ends the epoch
   // The sum of the counters of the sets, each of which is protected by its own lock only
   std::atomic<UInt32> m_num_dirty{ 0 };

   // Of the commit in progress. Protected by the set locks
   bool m_committing = false;
   UInt32 m_first_set = 0;// the first one to be written; the others follow in sequence
   SubsecondTime m_time;

   UInt64 m_num_blocks    = 0;// written to the NVM
   UInt64 m_num_collected = 0;// of those, the ones whose newest value was in an L1 or L2

   // From each commit to when its epoch is persisted, added up
   SubsecondTime m_total_persist_latency = SubsecondTime::Zero();

   // Log regions (perf_model/nvm/log_regions): one per epoch, used in turns. An epoch may only end when the
   // region of the next one is free, that is, when the epoch that last used it is persisted
   UInt32 m_num_log_regions     = 0;// 0: not modelled
   UInt64 m_region_record_limit = 0;// records at which the epoch ends, before its region fills up
   std::mutex m_persisted_lock;
   UInt64 m_persisted_eid = 0;
   std::vector<SubsecondTime> m_persisted_at;// of the last epochs, by EID modulo the number of regions
   UInt64 m_awaited_eid = 0;                 // the commit came before the memory answered about this epoch
   SubsecondTime m_awaited_since;
   UInt64 m_num_region_waits              = 0;
   SubsecondTime m_total_region_wait_time = SubsecondTime::Zero();

   ShmemPerf m_dummy_shmem_perf;

   const bool m_log;
   // By set and way, the epoch of the record of each block: that in which it was read, or modified later.
   // Protected by the set locks
   std::vector<UInt64> m_block_eids;
   // Addresses asked to the directory and the epoch of the request, which is the one of the read of the
   // NVM unless a commit happens meanwhile (then the block only gets a record that it did not need)
   std::vector<std::pair<IntPtr, UInt64>> m_fills;
   std::mutex m_fills_lock;

   // Of the running epoch
   LogStrategy m_strategy = LogStrategy::LOR;
   // Blocks that Logging-on-Read records in it: read from the NVM, or modified after an earlier epoch
   std::atomic<UInt64> m_logged_on_read{ 0 };
   // With the hybrid policy
   std::unique_ptr<RegionCache> m_regions;
   std::unique_ptr<EpochPredictor> m_predictor;
   bool m_predicted        = false;// the running epoch has its region: the first one does not
   core_id_t m_trigger_core = 0;   // of the commit in progress

   // persist/mode = paced: the blocks of a committed epoch stay modified in the LLC ("pending") until
   // they are written. Null: they all leave in the commit
   std::unique_ptr<PersistOrder> m_order;
   UInt32 m_max_in_flight = 0;
   UInt32 m_in_flight     = 0;// writes whose answer has not arrived in simulated time
   // The times of the answers that are still to come in simulated time. Protected by m_drain_lock
   std::priority_queue<SubsecondTime, std::vector<SubsecondTime>, std::greater<>> m_answers;
   std::atomic<UInt64> m_next_answer_fs{ UINT64_MAX };// the earliest of them
   // By set and way, the address of the pending block, if there is one. The address, and not a mark: a block
   // that leaves the cache is not found by its tag anymore. Lock order: set locks, then m_drain_lock
   std::vector<IntPtr> m_pending;
   std::atomic<UInt32> m_num_pending{ 0 };
   UInt64 m_num_pending_stat = 0;// the same, for the statistics
   std::mutex m_drain_lock;
   // Pending blocks released whose messages with the data may not have been sent. Protected by m_drain_lock
   UInt32 m_num_releasing = 0;
   std::atomic<bool> m_draining{ false };
   UInt64 m_drain_eid = 0;
   SubsecondTime m_drain_committed;
   // A commit that waits for the previous epoch. Protected by m_persisted_lock
   UInt64 m_stalled_on = 0;// 0: none
   SubsecondTime m_stalled_since;
   UInt64 m_num_stalls              = 0;
   SubsecondTime m_total_stall_time = SubsecondTime::Zero();
   UInt64 m_num_forced    = 0;// sent by a commit that found them still here
   UInt64 m_num_rewritten = 0;// sent because the running epoch wrote to them
   UInt64 m_num_released   = 0;// written by the coherence protocol before their turn: evicted or invalidated

   void createDrain(const ParametricDramDirectoryMSI::CacheParameters& parameters);
   void startDrain(UInt64 eid);
   // Releases the places of the writes answered until this time, and sends the blocks that take them
   void handlePeriodic(UInt64 time_fs);
   // While there is a place in flight and a pending block. The caller holds no lock
   void fillPlaces(SubsecondTime now);
   // With m_drain_lock held: forgets the earliest answer and returns its time
   SubsecondTime takeAnswer();
   // Sends the pending block of this way. The set and m_drain_lock are held
   void sendPending(UInt32 set_index, UInt32 way, SubsecondTime now);
   // The next one of the order, which is of this set
   void sendNext(UInt32 set_index, SubsecondTime now);
   // All that is left. All the sets have to be locked
   void flushAll(SubsecondTime now);
   void writePending(IntPtr address, SubsecondTime now);
   void dropPending(IntPtr address);
   void finishDrain(SubsecondTime now);
   void endReleases();
   void clearPending(size_t index);
   [[nodiscard]] size_t getBlockIndex(UInt32 set_index, UInt32 way) const;
   // The way whose pending block has this address
   [[nodiscard]] std::optional<size_t> findPending(IntPtr address) const;
   void sendBlock(IntPtr address, SubsecondTime time);
   // Modified blocks of the running epoch
   [[nodiscard]] UInt32 getNumRunningDirty() const
   {
      return m_num_dirty.load(std::memory_order_relaxed) - m_num_pending.load(std::memory_order_relaxed);
   }

   void createPredictor();
   void createLogRegions();
   // Makes the cores wait, if the region of the epoch after eid is not free
   void awaitLogRegion(UInt64 eid);
   void waitForRegion(SubsecondTime since, SubsecondTime until);
   void epochPersisted(UInt64 eid, SubsecondTime time);
   [[nodiscard]] bool isLogRegionFull() const;

   static void checkConfiguration(const ParametricDramDirectoryMSI::CacheParameters& parameters);

   // Why the epoch has to end before an insertion in this set, if it has
   [[nodiscard]] std::optional<CheckpointReason> findReason(const DirtyAwareCacheSet& set) const;

   [[nodiscard]] UInt32 getSetIndex(IntPtr address) const;
   void updateNumDirty(IntPtr address, CacheState::cstate_t old_state, CacheState::cstate_t new_state);

   void lockSets();
   void unlockSets(IntPtr except_address);
   void unlockSets();

   // All the sets have to be locked
   void commit(const CommitRequest& request, UInt32 first_set, SubsecondTime now);
   void writeBlocks(UInt64 epoch);
   void collectBlock(IntPtr address);
   void sendPersistReq(UInt64 eid, SubsecondTime time, SubsecondTime committed);
   // Ends the epoch of the log: chooses the strategy of the next one and tells the memory
   void sendLogCheckpointReq();
   void send(PrL1PrL2DramDirectoryMSI::ShmemMsg& message, core_id_t receiver, SubsecondTime time) const;
   // The only tag directory of the system
   [[nodiscard]] core_id_t getDirectory() const;

   void addFill(IntPtr address);
   void endFill(IntPtr address);
   void logModification(IntPtr address, ShmemPerfModel& perf);
   [[nodiscard]] UInt64& getBlockEid(IntPtr address);

   void handleTimeout(UInt64 epoch);
};

}// namespace donuts
