#include "commit_cntlr.h"
#include "core_pause.h"
#include "write_buffer.h"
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
#include <bit>
#include <cstring>
#include <limits>
#include <memory>
#include <utility>

using PrL1PrL2DramDirectoryMSI::ShmemMsg;

namespace donuts
{

namespace
{
constexpr double DEFAULT_THRESHOLD = 0.75;
constexpr UInt64 NEVER            = std::numeric_limits<UInt64>::max();
constexpr IntPtr NOT_PENDING      = std::numeric_limits<IntPtr>::max();
thread_local UInt32 t_num_releasing = 0;// those of this thread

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
    m_log(loadLogPolicy() != LogPolicy::NONE)
{
   checkConfiguration(parameters);

   m_sets.reserve(parameters.num_sets);
   if (m_log)
   {
      m_block_eids.resize(static_cast<size_t>(parameters.num_sets) * parameters.associativity);
      const LogPolicy policy = loadLogPolicy();
      m_strategy             = policy == LogPolicy::LOR ? LogStrategy::LOR : LogStrategy::LOW;
      if (policy == LogPolicy::HYBRID)
         createPredictor();
   }
   m_dummy_shmem_perf.disable();

   registerStatsMetric("commit", llc.m_core_id_master, "blocks", &m_num_blocks);
   registerStatsMetric("commit", llc.m_core_id_master, "blocks-collected", &m_num_collected);
   registerStatsMetric("commit", llc.m_core_id_master, "total-persist-latency", &m_total_persist_latency);
   core_pause::initialize(Config::getSingleton()->getApplicationCores());
   if (Sim()->getCfg()->getBool("perf_model/nvm/log_regions/enabled"))
      createLogRegions();
   const String mode = Sim()->getCfg()->getString("crash_consistency/donuts/persist/mode");
   LOG_ASSERT_ERROR(mode == "burst" || mode == "paced",
                    "Invalid crash_consistency/donuts/persist/mode: '%s' (expected: burst, paced)", mode.c_str());
   if (mode == "paced")
      createDrain(parameters);

   Sim()->getHooksManager()->registerHook<&CommitCntlr::writeBlocks>(HookType::HOOK_EPOCH_END, this, HooksManager::ORDER_ACTION);
   Sim()->getHooksManager()->registerHook<&CommitCntlr::handleTimeout>(HookType::HOOK_EPOCH_TIMEOUT, this, HooksManager::ORDER_ACTION);
}

CommitCntlr::~CommitCntlr()
{
   if (s_paced == this)
      s_paced = nullptr;
   if (m_order)
      Sim()->getHooksManager()->unregisterHook<&CommitCntlr::handlePeriodic>(HookType::HOOK_PERIODIC, this);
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
   if (getNumRunningDirty() >= m_threshold)
      return CheckpointReason::CACHE_THRESHOLD;
   if (isLogRegionFull())
      return CheckpointReason::LOG_SPACE;
   return std::nullopt;
}

void
CommitCntlr::lockSets()
{
   // Always in the same order. Whoever waits here holds no set lock, so two commits cannot block each other
   const auto& serving = m_llc.m_master->m_serving_replies;
   while (true)
   {
      for (auto& lock: m_llc.m_master->m_setlocks)
         lock.acquire_exclusive();
      // Between two waiters of a reply, a lock may be free: a block granted to the next one must not be committed
      // before that one has used it
      const UInt32 num_serving = serving.load();
      if (num_serving == 0)
         return;
      unlockSets();
      serving.wait(num_serving);
   }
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
   // One epoch is persisted at a time. The cores wait until the memory persists the previous one
   if (m_draining)
   {
      {
         const std::lock_guard guard(m_persisted_lock);
         if (!m_stalled_on)
            m_stalled_since = now;
         m_stalled_on = m_drain_eid;
      }
      ++m_num_stalls;
      flushAll(now);
      LOG_ASSERT_ERROR(!m_draining, "Epoch %" PRIu64 " is still being persisted: a released block is on its way", m_drain_eid);
   }
   const UInt64 eid = m_epoch.getCurrentEID();

   m_time         = now;
   m_trigger_core = request.trigger_core;
   m_first_set  = first_set;
   if (m_num_log_regions)
      awaitLogRegion(eid);
   m_committing = true;
   // Calls writeBlocks(), between the end of the epoch and the start of the next one
   const bool committed = m_epoch.commit(request, eid);
   m_committing         = false;
   LOG_ASSERT_ERROR(committed, "Epoch %" PRIu64 " was being committed by another mechanism", eid);

   if (m_order)
      startDrain(eid);
   else
      sendPersistReq(eid, m_time, m_time);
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
         if (block->getCState() != CacheState::MODIFIED)
            continue;
         const IntPtr address = cache.tagToAddress(block->getTag());
         collectBlock(address);
         if (m_order)
         {
            m_pending[getBlockIndex((m_first_set + i) % m_sets.size(), way)] = address;
            set->setPending(way, true);
            ++m_num_pending;
            ++m_num_pending_stat;
         }
         else
            sendBlock(address, m_time);
      }
      if (m_order)
         continue;
      // All the ways were seen, so this means that some change of state was not reported to trackState()
      LOG_ASSERT_ERROR(set->getNumDirty() == 0, "Set %zu of the last-level cache is clean, but counts %u modified blocks",
                       (m_first_set + i) % m_sets.size(), set->getNumDirty());
   }
   LOG_ASSERT_ERROR(m_order || m_num_dirty == 0, "The last-level cache is clean, but counts %u modified blocks", m_num_dirty.load());
}

// The LLC has the state of the block, but its newest value may be in an L1 or L2, which then writes it here
void
CommitCntlr::collectBlock(const IntPtr address)
{
   using ParametricDramDirectoryMSI::Transition;

   bool collected = false;
   for (auto* cntlr: m_llc.m_master->m_prev_cache_cntlrs)
      collected |= cntlr->updateCacheBlock(address, CacheState::SHARED, Transition::COHERENCY, nullptr, ShmemPerfModel::_SIM_THREAD).second;
   m_num_collected += collected;
}

void
CommitCntlr::sendBlock(const IntPtr address, const SubsecondTime time)
{
   Byte data[m_llc.getCacheBlockSize()];
   m_llc.retrieveCacheBlock(address, data, ShmemPerfModel::_SIM_THREAD, false);
   auto* const block = m_llc.setCacheState(address, m_clean_state);

   ShmemMsg message(m_order ? ShmemMsg::COMMIT_ACK_REQ : ShmemMsg::COMMIT_REQ, MemComponent::LAST_LEVEL_CACHE,
                    MemComponent::TAG_DIR, m_llc.m_core_id_master,
                    address, data, sizeof(data), &m_dummy_shmem_perf, block->getBlockType());
   send(message, m_llc.getHome(address), time);
   ++m_num_blocks;

   // The write takes a place in the write buffer of the last-level cache, as an evicted block does
   auto* const write_buffer = m_llc.getWriteBuffer();
   if (!write_buffer)
      return;
   if (m_order)// nobody waits; the answer to the write frees the place (handleWriteAck)
   {
      const ScopedLock sl(m_llc.getLock());
      write_buffer->reserve(time, false);
   }
   else if (const SubsecondTime wait = m_llc.sendToWriteBuffer(address, time, INVALID_CORE_ID); wait > SubsecondTime::Zero())
      core_pause::request(time + wait);// the commit does not end before all its blocks left the cache
}

size_t
CommitCntlr::getBlockIndex(const UInt32 set_index, const UInt32 way) const
{
   return static_cast<size_t>(set_index) * m_sets[set_index]->getAssociativity() + way;
}

void
CommitCntlr::createDrain(const ParametricDramDirectoryMSI::CacheParameters& parameters)
{
   auto* const cfg      = Sim()->getCfg();
   const String section = "crash_consistency/donuts/persist/";
   const String order   = cfg->getString(section + "order");
   const double share   = cfg->getFloat(section + "max_occupancy");

   LOG_ASSERT_ERROR(order == "sequential" || order == "fullest_first" || order == "balanced",
                    "Invalid %sorder: '%s' (expected: sequential, fullest_first, balanced)", section.c_str(), order.c_str());
   LOG_ASSERT_ERROR(share > 0 && share <= 1, "Invalid %smax_occupancy: %g (expected: in (0, 1])", section.c_str(), share);
   LOG_ASSERT_ERROR(cfg->getBool("perf_model/dram/write_queue/enabled"),
                    "%smode = paced needs perf_model/dram/write_queue/enabled = true", section.c_str());
   const LogPolicy policy = loadLogPolicy();
   LOG_ASSERT_ERROR((policy != LogPolicy::LOW && policy != LogPolicy::HYBRID) || !cfg->getBool("perf_model/nvm/low/waves"),
                    "%smode = paced does not support the waves of Logging-on-Write yet (perf_model/nvm/low/waves)",
                    section.c_str());

   LOG_ASSERT_ERROR(m_llc.m_mem_component != MemComponent::L1_DCACHE,
                    "%smode = paced needs a last-level cache below the L1", section.c_str());

   // The paced writes take places of the write queue of the memory and, if there is one, of the write buffer of the
   // last-level cache. The share is of the smaller, so both keep places for the other writes
   const auto* const write_buffer = m_llc.getWriteBuffer();
   auto entries                   = static_cast<UInt32>(cfg->getInt("perf_model/dram/write_queue/num_entries"));
   if (write_buffer && write_buffer->getNumEntries() != 0)
      entries = std::min(entries, write_buffer->getNumEntries());
   s_paced            = this;
   m_max_in_flight    = std::max(1U, static_cast<UInt32>(share * static_cast<double>(entries)));
   const UInt32 associativity = parameters.associativity;
   const UInt32 num_sets      = parameters.num_sets;// the cache does not exist yet
   m_order = std::make_unique<PersistOrder>(order == "sequential"      ? PersistPolicy::SEQUENTIAL
                                            : order == "fullest_first" ? PersistPolicy::FULLEST_FIRST
                                                                       : PersistPolicy::BALANCED,
                                            num_sets, associativity);
   m_pending.assign(static_cast<size_t>(num_sets) * associativity, NOT_PENDING);

   const core_id_t core_id = m_llc.m_core_id_master;
   registerStatsMetric("commit", core_id, "blocks-pending", &m_num_pending_stat);
   registerStatsMetric("commit", core_id, "blocks-forced", &m_num_forced);
   registerStatsMetric("commit", core_id, "blocks-rewritten", &m_num_rewritten);
   registerStatsMetric("commit", core_id, "blocks-released", &m_num_released);
   registerStatsMetric("commit", core_id, "stalls", &m_num_stalls);
   registerStatsMetric("commit", core_id, "stall-time", &m_total_stall_time);
   Sim()->getHooksManager()->registerHook<&CommitCntlr::handlePeriodic>(HookType::HOOK_PERIODIC, this, HooksManager::ORDER_ACTION);
}

// All the sets are locked, and writeBlocks() marked the blocks of the epoch
void
CommitCntlr::startDrain(const UInt64 eid)
{
   std::vector<UInt32> blocks(m_sets.size(), 0);
   for (UInt32 set = 0; set < m_sets.size(); ++set)
      blocks[set] = m_sets[set]->getNumPending();

   const std::lock_guard guard(m_drain_lock);
   m_order->start(blocks, m_first_set);
   m_drain_eid       = eid;
   m_drain_committed = m_time;
   m_draining        = true;
   while (!m_answers.empty() && m_answers.top() <= m_time)
      takeAnswer();
   while (m_in_flight < m_max_in_flight)
   {
      const auto set = m_order->peek();
      if (!set)
         break;
      sendNext(*set, m_time);
   }
   if (!m_order->size())
   {
      m_draining = false;
      sendPersistReq(eid, m_time, m_time);
   }
}

void
CommitCntlr::sendNext(const UInt32 set_index, const SubsecondTime now)
{
   const auto set = m_order->next();
   LOG_ASSERT_ERROR(set && *set == set_index, "The order of persistence changed while set %u was being written", set_index);
   UInt32 way = 0;
   while (m_pending[getBlockIndex(set_index, way)] == NOT_PENDING)
      ++way;
   sendPending(set_index, way, now);
}

void
CommitCntlr::sendPending(const UInt32 set_index, const UInt32 way, const SubsecondTime now)
{
   const size_t index   = getBlockIndex(set_index, way);
   const IntPtr address = m_pending[index];
   clearPending(index);// before the change of state, which is reported
   ++m_in_flight;
   sendBlock(address, now);
}

void
CommitCntlr::clearPending(const size_t index)
{
   const size_t associativity = m_sets.front()->getAssociativity();
   m_pending[index]           = NOT_PENDING;
   m_sets[index / associativity]->setPending(index % associativity, false);
   --m_num_pending;
   --m_num_pending_stat;
}

// The answer arrives now, but it is of a later simulated time: only remember it
void
CommitCntlr::handleWriteAnswer(const SubsecondTime answered)
{
   LOG_ASSERT_ERROR(s_paced, "A write of a commit answered without a commit controller that paces");
   s_paced->handleWriteAck(answered);
}

void
CommitCntlr::handleWriteAck(const SubsecondTime answered)
{
   if (auto* const write_buffer = m_llc.getWriteBuffer())
   {
      SubsecondTime until;
      {
         const ScopedLock sl(m_llc.getLock());
         until = write_buffer->complete(answered);
      }
      // An eviction that found the buffer full, and did not know until when
      if (until > SubsecondTime::Zero())
         core_pause::request(until);
   }

   const std::lock_guard guard(m_drain_lock);
   m_answers.push(answered);
   m_next_answer_fs = m_answers.top().getFS();
}

SubsecondTime
CommitCntlr::takeAnswer()
{
   LOG_ASSERT_ERROR(m_in_flight > 0, "The memory answered a write that was not sent");
   const SubsecondTime answered = m_answers.top();
   m_answers.pop();
   m_next_answer_fs = m_answers.empty() ? UINT64_MAX : m_answers.top().getFS();
   --m_in_flight;
   return answered;
}

void
CommitCntlr::handlePeriodic(const UInt64 time_fs)
{
   while (m_next_answer_fs.load(std::memory_order_relaxed) <= time_fs)
   {
      SubsecondTime free_since;
      {
         const std::lock_guard guard(m_drain_lock);
         if (m_answers.empty() || m_answers.top().getFS() > time_fs)
            return;
         free_since = std::max(takeAnswer(), m_drain_committed);
      }
      // The write leaves when the place was freed, at most one barrier quantum ago
      fillPlaces(free_since);
   }
}

// The set of a block is locked before m_drain_lock, so the choice is confirmed afterwards
void
CommitCntlr::fillPlaces(const SubsecondTime now)
{
   while (true)
   {
      UInt32 set_index;
      IntPtr address;
      {
         const std::lock_guard guard(m_drain_lock);
         if (!m_draining || m_in_flight >= m_max_in_flight)
            return;
         const auto set = m_order->peek();
         if (!set)
            break;
         set_index  = *set;
         UInt32 way = 0;
         while (m_pending[getBlockIndex(set_index, way)] == NOT_PENDING)
            ++way;
         address = m_pending[getBlockIndex(set_index, way)];
      }
      auto* const set_lock = m_llc.m_master->getSetLock(address);
      set_lock->acquire_exclusive();
      {
         const std::lock_guard guard(m_drain_lock);
         if (m_draining && m_in_flight < m_max_in_flight && m_order->peek() == set_index)
            sendNext(set_index, now);
      }
      set_lock->release_exclusive();
   }
   finishDrain(now);
}

void
CommitCntlr::finishDrain(const SubsecondTime now)
{
   const std::lock_guard guard(m_drain_lock);
   if (!m_draining || m_order->size() || m_num_releasing)
      return;
   m_draining = false;
   sendPersistReq(m_drain_eid, now, m_drain_committed);
}

bool
CommitCntlr::isPending(const IntPtr address)
{
   if (!m_draining.load(std::memory_order_relaxed))
      return false;
   const std::lock_guard guard(m_drain_lock);
   return findPending(address).has_value();
}

std::optional<size_t>
CommitCntlr::findPending(const IntPtr address) const
{
   const UInt32 set_index = getSetIndex(address);
   for (UInt32 way = 0; way < m_sets[set_index]->getAssociativity(); ++way)
      if (m_pending[getBlockIndex(set_index, way)] == address)
         return getBlockIndex(set_index, way);
   return std::nullopt;
}

// The set of the address is locked. The old value takes a place in the write queue before the block changes,
// even above max_occupancy, which is what the rest of the queue is for
void
CommitCntlr::writePending(const IntPtr address, const SubsecondTime now)
{
   {
      const std::lock_guard guard(m_drain_lock);
      const auto index = findPending(address);
      if (!index)
         return;
      const UInt32 set_index = getSetIndex(address);
      m_order->take(set_index);
      ++m_num_rewritten;
      sendPending(set_index, *index - getBlockIndex(set_index, 0), now);// the copies above are still SHARED
   }
   finishDrain(now);
}

void
CommitCntlr::endReleases()
{
   if (!t_num_releasing)
      return;
   const std::lock_guard guard(m_drain_lock);
   m_num_releasing -= t_num_releasing;
   t_num_releasing = 0;
}

// The set of the address is locked. The pending block is leaving the cache or becoming clean by the way of the
// coherence protocol, which writes it; finishIfDrained() comes after the message
void
CommitCntlr::dropPending(const IntPtr address)
{
   // Without m_drain_lock: the pending blocks of a set only change with that set locked. Whoever sends one holds
   // m_drain_lock and unmarks it before changing its state, so it ends up here and must not wait for the lock
   const auto index = findPending(address);
   if (!index)
      return;
   const std::lock_guard guard(m_drain_lock);
   clearPending(*index);
   m_order->take(getSetIndex(address));
   ++m_num_released;
   ++m_num_releasing;
   ++t_num_releasing;
}

// All the sets are locked
void
CommitCntlr::flushAll(const SubsecondTime now)
{
   {
      const std::lock_guard guard(m_drain_lock);
      while (const auto set = m_order->peek())
      {
         sendNext(*set, now);
         ++m_num_forced;
      }
   }
   finishDrain(now);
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
CommitCntlr::sendPersistReq(const UInt64 eid, const SubsecondTime time, const SubsecondTime committed)
{
   PersistMarker marker{ this, eid, committed.getFS() };
   ShmemMsg message(ShmemMsg::PERSIST_REQ, MemComponent::LAST_LEVEL_CACHE, MemComponent::TAG_DIR, m_llc.m_core_id_master,
                    0, reinterpret_cast<Byte*>(&marker), sizeof(marker), &m_dummy_shmem_perf, CacheBlockInfo::DATA);
   send(message, getDirectory(), time);
}

void
CommitCntlr::sendLogCheckpointReq()
{
   const LogStrategy ending = m_strategy;
   if (m_predictor)
   {
      if (m_predicted)
         m_predictor->endEpoch(m_num_dirty.load(std::memory_order_relaxed), m_logged_on_read.load());
      const auto* const core = Sim()->getCoreManager()->getCoreFromID(m_trigger_core);
      m_strategy             = m_predictor->startEpoch(core->getLastMemoryEip());
      m_predicted            = true;
   }
   m_logged_on_read = 0;

   ShmemMsg message(ShmemMsg::LOG_CHECKPOINT_REQ, MemComponent::LAST_LEVEL_CACHE, MemComponent::TAG_DIR,
                    m_llc.m_core_id_master, encodeStrategies(ending, m_strategy), nullptr, 0, &m_dummy_shmem_perf, CacheBlockInfo::DATA);
   send(message, getDirectory(), m_time);
}

void
CommitCntlr::createLogRegions()
{
   auto* const cfg      = Sim()->getCfg();
   const String section = "perf_model/nvm/log_regions/";
   const SInt64 count   = cfg->getInt(section + "count");
   const SInt64 size    = cfg->getInt(section + "size");
   const SInt64 record  = cfg->getInt("perf_model/nvm/log_row_buffer/record_size");
   const double early   = cfg->getFloat(section + "early_commit_fraction");

   LOG_ASSERT_ERROR(m_log, "perf_model/nvm/log_regions needs a log (perf_model/nvm/log_policy)");
   LOG_ASSERT_ERROR(cfg->getBool("crash_consistency/donuts/persist_at_cells"),
                    "perf_model/nvm/log_regions needs crash_consistency/donuts/persist_at_cells = true: a region is "
                    "free when the cells hold its epoch");
   LOG_ASSERT_ERROR(count >= 2 && count <= 1024, "Invalid perf_model/nvm/log_regions/count: %" PRId64 " (expected: 2 to 1024)", count);
   LOG_ASSERT_ERROR(early > 0 && early <= 1, "Invalid perf_model/nvm/log_regions/early_commit_fraction: %g (expected: in (0, 1])", early);
   const auto limit = static_cast<SInt64>(early * static_cast<double>(size / record));
   LOG_ASSERT_ERROR(limit >= 1, "Invalid perf_model/nvm/log_regions/size: %" PRId64 " (less than one record)", size);

   m_num_log_regions     = count;
   m_region_record_limit = limit;
   m_persisted_at.assign(count, SubsecondTime::Zero());
   registerStatsMetric("commit", m_llc.m_core_id_master, "region-waits", &m_num_region_waits);
   registerStatsMetric("commit", m_llc.m_core_id_master, "region-wait-time", &m_total_region_wait_time);
}

void
CommitCntlr::awaitLogRegion(const UInt64 eid)
{
   // The next epoch takes the region that epoch eid + 1 - count used
   if (eid < m_num_log_regions)
      return;
   const UInt64 needed = eid + 1 - m_num_log_regions;

   const std::lock_guard guard(m_persisted_lock);
   if (m_persisted_eid < needed)
   {
      m_awaited_eid   = needed;
      m_awaited_since = m_time;
      return;
   }
   const SubsecondTime free_at = m_persisted_at[needed % m_num_log_regions];
   if (free_at > m_time)
   {
      waitForRegion(m_time, free_at);
      m_time = free_at;// the epoch ends then
   }
}

void
CommitCntlr::waitForRegion(const SubsecondTime since, const SubsecondTime until)
{
   ++m_num_region_waits;
   m_total_region_wait_time += until - since;
   core_pause::request(until);
}

void
CommitCntlr::epochPersisted(const UInt64 eid, const SubsecondTime time)
{
   const std::lock_guard guard(m_persisted_lock);
   if (m_stalled_on && eid >= m_stalled_on)
   {
      m_stalled_on = 0;
      if (time > m_stalled_since)
      {
         m_total_stall_time += time - m_stalled_since;
         core_pause::request(time);
      }
   }
   if (!m_num_log_regions)
      return;
   m_persisted_eid                       = eid;
   m_persisted_at[eid % m_num_log_regions] = time;
   if (m_awaited_eid && eid >= m_awaited_eid)
   {
      m_awaited_eid = 0;
      if (time > m_awaited_since)
         waitForRegion(m_awaited_since, time);
   }
}

bool
CommitCntlr::isLogRegionFull() const
{
   if (!m_num_log_regions)
      return false;
   // LoR records what is read and modified during the epoch; LoW, what it writes after its commit
   const UInt64 records = m_strategy == LogStrategy::LOR ? m_logged_on_read.load(std::memory_order_relaxed)
                                                        : getNumRunningDirty();
   return records >= m_region_record_limit;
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
   ++m_logged_on_read;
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
   ++m_logged_on_read;
   if (m_strategy != LogStrategy::LOR)
      return;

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
CommitCntlr::handlePersistReq(const Byte* data, const UInt32 length, const SubsecondTime persisted)
{
   PersistMarker marker;
   LOG_ASSERT_ERROR(length == sizeof(marker), "Invalid PERSIST_REQ: %u bytes", length);
   std::memcpy(&marker, data, sizeof(marker));
   marker.origin->m_total_persist_latency += persisted - SubsecondTime::FS(marker.committed_fs);
   marker.origin->epochPersisted(marker.eid, persisted);
   marker.origin->m_epoch.notifyPersisted(marker.eid, persisted);
}

void
CommitCntlr::createPredictor()
{
   auto* const cfg      = Sim()->getCfg();
   const String section = "perf_model/epoch_predictor/";
   for (const char* key: { "size", "associativity" })
      LOG_ASSERT_ERROR(cfg->hasKey(section + key), "Missing perf_model/epoch_predictor/%s", key);

   const SInt64 size          = cfg->getInt(section + "size");
   const SInt64 associativity = cfg->getInt(section + "associativity");
   const SInt64 region_size   = cfg->getInt(section + "region_size");
   const double threshold     = cfg->getFloat(section + "threshold");
   LOG_ASSERT_ERROR(size > 0 && size <= 1 << 20 && associativity > 0, "Invalid perf_model/epoch_predictor/size or associativity");
   LOG_ASSERT_ERROR(region_size > 0 && std::has_single_bit(static_cast<UInt64>(region_size)),
                    "Invalid perf_model/epoch_predictor/region_size: %" PRId64 " (expected: a power of two, in bytes)", region_size);
   LOG_ASSERT_ERROR(threshold > 0 && threshold <= 1, "Invalid perf_model/epoch_predictor/threshold: %g (expected: in (0, 1])",
                    threshold);

   m_regions   = std::make_unique<SimRegionCache>("predictor-cache", m_llc.m_core_id_master, size, associativity,
                                                cfg->getString(section + "replacement_policy"));
   m_predictor = std::make_unique<EpochPredictor>(
      EpochPredictor::Parameters{ .region_size      = static_cast<UInt64>(region_size),
                                  .threshold        = threshold,
                                  .default_strategy = loadDefaultStrategy() },
      *m_regions);
   m_strategy = loadDefaultStrategy();

   auto& statistics = m_predictor->getStatistics();
   const core_id_t core_id = m_llc.m_core_id_master;
   registerStatsMetric("predictor", core_id, "epochs-lor", &statistics.epochs_lor);
   registerStatsMetric("predictor", core_id, "epochs-low", &statistics.epochs_low);
   registerStatsMetric("predictor", core_id, "hits", &statistics.hits);
   registerStatsMetric("predictor", core_id, "wrong-lor", &statistics.wrong_lor);
   registerStatsMetric("predictor", core_id, "wrong-low", &statistics.wrong_low);
   registerStatsMetric("predictor", core_id, "insertions", &statistics.insertions);
   registerStatsMetric("predictor", core_id, "removals", &statistics.removals);
   registerStatsMetric("predictor", core_id, "replacements", &statistics.replacements);
}

}// namespace donuts
