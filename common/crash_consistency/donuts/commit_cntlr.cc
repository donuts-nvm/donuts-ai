#include "commit_cntlr.h"
#include "cache.h"
#include "cache_cntlr.h"
#include "config.hpp"
#include "core_manager.h"
#include "epoch_manager.h"
#include "hooks_manager.h"
#include "hybrid_memory.h"
#include "log.h"
#include "log_nvm_cntlr.h"
#include "parametric_dram_directory_msi/memory_manager.h"
#include "network.h"
#include "nvm_perf_model.h"
#include "shmem_perf_model.h"
#include "simulator.h"
#include "stats.h"

#include <algorithm>
#include <cstring>
#include <memory>

using PrL1PrL2DramDirectoryMSI::ShmemMsg;

namespace donuts
{

namespace
{
constexpr double DEFAULT_THRESHOLD = 0.75;

CacheState::cstate_t
loadCleanState()
{
   // The directory validates the name of the protocol
   return Sim()->getCfg()->getString("caching_protocol/variant") == "msi" ? CacheState::SHARED : CacheState::EXCLUSIVE;
}
}

CommitCntlr::CommitCntlr(ParametricDramDirectoryMSI::CacheCntlr& llc, const String& name,
                         const ParametricDramDirectoryMSI::CacheParameters& parameters) :
    m_llc(llc),
    m_epoch(Sim()->getEpochManager()->getEpochCntlr(llc.m_core_id_master)),
    m_clean_state(loadCleanState()),
    m_set_factory(name, "perf_model/" + parameters.configName, llc.m_core_id_master, CacheBase::SHARED_CACHE,
                  parameters.associativity, llc.m_cache_block_size),
    m_threshold(DirtyAwareSetFactory::loadThreshold("perf_model/" + parameters.configName + "/cache_threshold", llc.m_core_id_master,
                                                    parameters.num_sets * parameters.associativity, DEFAULT_THRESHOLD)),
    m_log(loadLogParameters(llc.m_cache_block_size).has_value())
{
   checkConfiguration(parameters);

   m_sets.reserve(parameters.num_sets);
   if (m_log)
      m_block_eids.resize(static_cast<size_t>(parameters.num_sets) * parameters.associativity);
   m_dummy_shmem_perf.disable();

   registerStatsMetric("commit", llc.m_core_id_master, "blocks", &m_num_blocks);
   registerStatsMetric("commit", llc.m_core_id_master, "blocks-collected", &m_num_collected);

   Sim()->getHooksManager()->registerHook<&CommitCntlr::writeBlocks>(HookType::HOOK_EPOCH_END, this, HooksManager::ORDER_ACTION);
   Sim()->getHooksManager()->registerHook<&CommitCntlr::handleTimeout>(HookType::HOOK_EPOCH_TIMEOUT, this, HooksManager::ORDER_ACTION);
}

CommitCntlr::~CommitCntlr()
{
   Sim()->getHooksManager()->unregisterHook<&CommitCntlr::writeBlocks>(HookType::HOOK_EPOCH_END, this);
   Sim()->getHooksManager()->unregisterHook<&CommitCntlr::handleTimeout>(HookType::HOOK_EPOCH_TIMEOUT, this);
}

void
CommitCntlr::checkConfiguration(const ParametricDramDirectoryMSI::CacheParameters& parameters)
{
   auto* const cfg        = Sim()->getCfg();
   const UInt32 num_cores = Sim()->getConfig()->getTotalCores();

   LOG_ASSERT_ERROR(NvmPerfModel::loadTechnology().has_value(),
                    "DONUTS needs an NVM as main memory (-c memory_organizations/nvm, or perf_model/dram/technology)");
   LOG_ASSERT_ERROR(!HybridMemory::isEnabled(), "DONUTS does not support perf_model/hybrid yet");
   LOG_ASSERT_ERROR(!cfg->getBool("perf_model/dram/direct_access"), "DONUTS does not support perf_model/dram/direct_access");
   for (UInt32 core_id = 0; core_id < num_cores; ++core_id)
   {
      LOG_ASSERT_ERROR(!cfg->getBoolArray("perf_model/dram/cache/enabled", core_id),
                       "DONUTS does not support perf_model/dram/cache: its data would not be persistent");
      LOG_ASSERT_ERROR(!cfg->getBoolArray("perf_model/nuca/enabled", core_id),
                       "DONUTS does not support perf_model/nuca: its data would not be persistent");
   }
   LOG_ASSERT_ERROR(!parameters.writethrough && !parameters.perfect,
                    "DONUTS needs a last-level cache that is write-back and not perfect (perf_model/%s)", parameters.configName.c_str());
   LOG_ASSERT_ERROR(parameters.shared_cores >= num_cores,
                    "DONUTS needs a single last-level cache: perf_model/%s is shared by %u of the %u cores",
                    parameters.configName.c_str(), parameters.shared_cores, num_cores);
   LOG_ASSERT_ERROR(Sim()->getEpochManager()->getEpochCntlrs().size() == 1,
                    "DONUTS needs a single epoch domain: set epoch/shared_cores = 0 and epoch/similar_to_level = 0");
}

CacheSet*
CommitCntlr::createCacheSet(const UInt32 set_index)
{
   LOG_ASSERT_ERROR(set_index == m_sets.size(), "Cache set %u created out of order", set_index);
   auto set = m_set_factory.create(set_index);
   m_sets.push_back(set.get());
   return set.release();
}

UInt32
CommitCntlr::getSetIndex(const IntPtr address) const
{
   IntPtr tag;
   UInt32 set_index;
   m_llc.getCache()->splitAddress(address, tag, set_index);
   return set_index;
}

void
CommitCntlr::updateNumDirty(const IntPtr address, const CacheState::cstate_t old_state, const CacheState::cstate_t new_state)
{
   m_sets[getSetIndex(address)]->trackState(old_state, new_state);
   if (DirtyAwareCacheSet::isDirty(new_state))
      m_num_dirty.fetch_add(1, std::memory_order_relaxed);
   else
      m_num_dirty.fetch_sub(1, std::memory_order_relaxed);
}

std::optional<CheckpointReason>
CommitCntlr::findReason(const DirtyAwareCacheSet& set) const
{
   if (set.needsCommit())
      return CheckpointReason::CACHE_SET_THRESHOLD;
   if (m_num_dirty.load(std::memory_order_relaxed) >= m_threshold)
      return CheckpointReason::CACHE_THRESHOLD;
   return std::nullopt;
}

void
CommitCntlr::lockSets()
{
   // Always in the same order. Whoever waits here holds no set lock, so two commits cannot block each other
   for (auto& lock: m_llc.m_master->m_setlocks)
      lock.acquire_exclusive();
}

void
CommitCntlr::unlockSets(const IntPtr except_address)
{
   const auto* const except = m_llc.m_master->getSetLock(except_address);
   for (auto& lock: m_llc.m_master->m_setlocks)
   {
      if (&lock != except)
         lock.release_exclusive();
   }
}

void
CommitCntlr::unlockSets()
{
   for (auto& lock: m_llc.m_master->m_setlocks)
      lock.release_exclusive();
}

void
CommitCntlr::prepareInsertion(const IntPtr address, const core_id_t requester, const SubsecondTime now)
{
   const UInt32 set_index = getSetIndex(address);
   const auto& set        = *m_sets[set_index];

   if (!findReason(set))
      return;

   m_llc.m_master->getSetLock(address)->release_exclusive();
   lockSets();
   // Another thread may have committed while the set was unlocked
   if (const auto reason = findReason(set))
      commit({ .reason = *reason, .trigger_core = requester }, set_index, now);
   unlockSets(address);
}

void
CommitCntlr::handleTimeout(const UInt64 epoch)
{
   const auto& timeout = *reinterpret_cast<const HooksManager::Epoch*>(epoch);
   lockSets();
   // Another thread may have committed the epoch that timed out
   if (m_epoch.getCurrentEID() == timeout.eid)
      commit(*timeout.request, 0, timeout.time);
   unlockSets();
}

void
CommitCntlr::commit(const CommitRequest& request, const UInt32 first_set, const SubsecondTime now)
{
   const UInt64 eid = m_epoch.getCurrentEID();

   m_time       = now;
   m_first_set  = first_set;
   m_committing = true;
   // Calls writeBlocks(), between the end of the epoch and the start of the next one
   const bool committed = m_epoch.commit(request, eid);
   m_committing         = false;
   LOG_ASSERT_ERROR(committed, "Epoch %" PRIu64 " was being committed by another mechanism", eid);

   sendPersistReq(eid);
}

void
CommitCntlr::writeBlocks(UInt64)
{
   LOG_ASSERT_ERROR(m_committing, "The epochs of DONUTS can only be committed by its CommitCntlr, which locks the caches");

   // Ahead of the writes, on the same path: the records reach the cells first
   if (m_log)
      sendLogCheckpointReq();

   auto& cache = *m_llc.getCache();
   for (size_t i = 0; i < m_sets.size(); ++i)
   {
      auto* const set = m_sets[(m_first_set + i) % m_sets.size()];
      for (UInt32 way = 0; way < set->getAssociativity(); ++way)
      {
         const auto* block = set->peekBlock(way);
         if (block->getCState() == CacheState::MODIFIED)
            writeBlock(cache.tagToAddress(block->getTag()));
      }
      // All the ways were seen, so this means that some change of state was not reported to trackState()
      LOG_ASSERT_ERROR(set->getNumDirty() == 0, "Set %zu of the last-level cache is clean, but counts %u modified blocks",
                       (m_first_set + i) % m_sets.size(), set->getNumDirty());
   }
   LOG_ASSERT_ERROR(m_num_dirty == 0, "The last-level cache is clean, but counts %u modified blocks", m_num_dirty.load());
}

void
CommitCntlr::writeBlock(const IntPtr address)
{
   using ParametricDramDirectoryMSI::Transition;

   // The LLC has the state of the block, but its newest value may be in an L1 or L2, which then writes it here
   bool collected = false;
   for (auto* cntlr: m_llc.m_master->m_prev_cache_cntlrs)
      collected |= cntlr->updateCacheBlock(address, CacheState::SHARED, Transition::COHERENCY, nullptr, ShmemPerfModel::_SIM_THREAD).second;

   Byte data[m_llc.getCacheBlockSize()];
   m_llc.retrieveCacheBlock(address, data, ShmemPerfModel::_SIM_THREAD, false);
   auto* const block = m_llc.setCacheState(address, m_clean_state);

   ShmemMsg message(ShmemMsg::COMMIT_REQ, MemComponent::LAST_LEVEL_CACHE, MemComponent::TAG_DIR, m_llc.m_core_id_master,
                    address, data, sizeof(data), &m_dummy_shmem_perf, block->getBlockType());
   send(message, m_llc.getHome(address), m_time);

   ++m_num_blocks;
   m_num_collected += collected;
}

core_id_t
CommitCntlr::getDirectory() const
{
   const auto& directories = m_llc.m_tag_directory_home_lookup->getCoreList();
   const auto& controllers = m_llc.getMemoryManager()->getDramControllerHomeLookup()->getCoreList();
   LOG_ASSERT_ERROR(directories.size() == 1 && controllers.size() == 1,
                    "DONUTS needs a single tag directory and memory controller, as a system with one LLC has, not %zu and %zu",
                    directories.size(), controllers.size());
   return directories.front();
}

// Messages between two nodes keep their order and there is a single path to the NVM, so this one arrives after
// all the writes of the epoch, including those of blocks that had already left the LLC
void
CommitCntlr::sendPersistReq(const UInt64 eid)
{
   PersistMarker marker{ this, eid };
   ShmemMsg message(ShmemMsg::PERSIST_REQ, MemComponent::LAST_LEVEL_CACHE, MemComponent::TAG_DIR, m_llc.m_core_id_master,
                    0, reinterpret_cast<Byte*>(&marker), sizeof(marker), &m_dummy_shmem_perf, CacheBlockInfo::DATA);
   send(message, getDirectory(), m_time);
}

void
CommitCntlr::sendLogCheckpointReq()
{
   ShmemMsg message(ShmemMsg::LOG_CHECKPOINT_REQ, MemComponent::LAST_LEVEL_CACHE, MemComponent::TAG_DIR,
                    m_llc.m_core_id_master, 0, nullptr, 0, &m_dummy_shmem_perf, CacheBlockInfo::DATA);
   send(message, getDirectory(), m_time);
}

void
CommitCntlr::addFill(const IntPtr address)
{
   const std::lock_guard guard(m_fills_lock);
   m_fills.emplace_back(address, m_epoch.getCurrentEID());
}

void
CommitCntlr::endFill(const IntPtr address)
{
   UInt64 eid = m_epoch.getCurrentEID();
   {
      const std::lock_guard guard(m_fills_lock);
      // The oldest request for this address, if the block was asked for more than once
      const auto fill = std::ranges::find(m_fills, address, &std::pair<IntPtr, UInt64>::first);
      if (fill != m_fills.end())
      {
         eid = fill->second;
         std::erase_if(m_fills, [=](const auto& entry) { return entry.first == address; });
      }
   }
   getBlockEid(address) = eid;
}

UInt64&
CommitCntlr::getBlockEid(const IntPtr address)
{
   IntPtr tag;
   UInt32 set_index, way = 0;
   m_llc.getCache()->splitAddress(address, tag, set_index);
   const auto* const block = m_sets[set_index]->find(tag, &way);
   LOG_ASSERT_ERROR(block, "Address %" PRIxPTR " is not in the last-level cache", address);
   return m_block_eids[static_cast<size_t>(set_index) * m_sets[set_index]->getAssociativity() + way];
}

// The block goes from clean to modified, which is the first time in the current epoch: it was clean after
// the last commit. The value that the NVM has is that of the end of the previous epoch
void
CommitCntlr::logModification(const IntPtr address, ShmemPerfModel& perf)
{
   UInt64& eid          = getBlockEid(address);
   const UInt64 current = m_epoch.getCurrentEID();
   if (eid == current)
      return;
   eid = current;

   const auto thread = Sim()->getCoreManager()->amiUserThread() ? ShmemPerfModel::_USER_THREAD : ShmemPerfModel::_SIM_THREAD;
   ShmemMsg message(ShmemMsg::LOG_REQ, MemComponent::LAST_LEVEL_CACHE, MemComponent::TAG_DIR, m_llc.m_core_id_master,
                    address, nullptr, 0, &m_dummy_shmem_perf, CacheBlockInfo::DATA);
   send(message, m_llc.getHome(address), perf.getElapsedTime(thread));
}

// As MemoryManager::sendMsg(), which takes the time from the clock of a thread. A commit has its own time:
// the clock of a core does not belong to the thread that commits because of a timeout
void
CommitCntlr::send(ShmemMsg& message, const core_id_t receiver, const SubsecondTime time) const
{
   const std::unique_ptr<Byte[]> buffer(message.makeMsgBuf());
   NetPacket packet(time, SHARED_MEM_1, m_llc.m_core_id_master, receiver, message.getMsgLen(), buffer.get());
   Sim()->getCoreManager()->getCoreFromID(m_llc.m_core_id_master)->getNetwork()->netSend(packet);
}

void
CommitCntlr::handlePersistReq(const Byte* data, const UInt32 length)
{
   PersistMarker marker;
   LOG_ASSERT_ERROR(length == sizeof(marker), "Invalid PERSIST_REQ: %u bytes", length);
   std::memcpy(&marker, data, sizeof(marker));
   marker.origin->m_epoch.notifyPersisted(marker.eid);
}

}// namespace donuts
