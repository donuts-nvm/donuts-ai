#pragma once

#include "cache_state.h"
#include "dirty_aware_set_factory.h"
#include "epoch_cntlr.h"
#include "fixed_types.h"
#include "shmem_perf.h"
#include "subsecond_time.h"

#include <atomic>
#include <mutex>
#include <optional>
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
// A commit is atomic: it holds the locks of all the sets, which stops every access to the caches. Hence a
// thread that commits can hold no other set lock, and a callback of the epoch hooks, which runs in the middle
// of a commit, can neither access the memory hierarchy nor wait for a thread that does.
//
// With a log (perf_model/nvm/log_policy = lor, see donuts::LogNvmCntlr), a commit first tells the memory
// to close the log row buffer, and the first modification in an epoch of a block that the LLC has had
// since an earlier one asks the memory to record its value. The LLC keeps the epoch of each block for that.
//
// Not modelled: recovery, the write buffer, and the pause of the cores. The collection of the values from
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
         updateNumDirty(address, old_state, new_state);
         if (m_log && DirtyAwareCacheSet::isDirty(new_state))
            logModification(address, perf);
      }
   }

   // The memory controller received the data of a PERSIST_REQ
   static void handlePersistReq(const Byte* data, UInt32 length);

private:
   // Follows the last write of an epoch
   struct PersistMarker
   {
      CommitCntlr* origin;
      UInt64 eid;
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

   ShmemPerf m_dummy_shmem_perf;

   const bool m_log;
   // By set and way, the epoch of the record of each block: that in which it was read, or modified later.
   // Protected by the set locks
   std::vector<UInt64> m_block_eids;
   // Addresses asked to the directory and the epoch of the request, which is the one of the read of the
   // NVM unless a commit happens meanwhile (then the block only gets a record that it did not need)
   std::vector<std::pair<IntPtr, UInt64>> m_fills;
   std::mutex m_fills_lock;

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
   void writeBlock(IntPtr address);
   void sendPersistReq(UInt64 eid);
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
