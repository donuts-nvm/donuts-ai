// Tests the commit of the epochs of DONUTS on the real caches, directory and memory controllers, with the
// values of the data (fault_injection/type = toggle, without an injector, makes the simulator keep them).
// testing/test_commit.py links this file into a copy of the simulator, where it wraps EpochManager::create()
// (ld --wrap), and ends the process. COMMIT_CASE selects the case; COMMIT_LOG is the output.
//
// The harness plays the cores: it accesses their L1-D directly. Every commit, of any case, is checked by
// Observer while the caches are stopped.
#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <format>
#include <fstream>
#include <functional>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <random>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include <boost/tuple/tuple.hpp>
#include <unistd.h>

// To inspect the caches, their locks, the directory and the contents of the memory
#define private public
#define protected public
#include "region_cache.h"
#include "nvm_row_device.h"
#include "shmem_perf.h"
#include "cache_cntlr.h"
#include "config.hpp"
#include "core_manager.h"
#include "core.h"
#include "dram_cntlr.h"
#include "dram_directory_cntlr.h"
#include "epoch_manager.h"
#include "hooks_manager.h"
#include "parametric_dram_directory_msi/memory_manager.h"
#include "simulator.h"
#include "stats.h"
#undef private
#undef protected

namespace ParametricDramDirectoryMSI { char CStateString(CacheState::cstate_t cstate); }// cache_cntlr.cc

namespace
{

using ParametricDramDirectoryMSI::CStateString;
using ParametricDramDirectoryMSI::MemoryManager;
using CacheCntlr = ParametricDramDirectoryMSI::CacheCntlr;

FILE* out;

[[noreturn]] void finish(const std::string& result)
{
   static std::atomic_flag finished;
   if (finished.test_and_set())
      pause();
   fprintf(out, "%s\n", result.c_str());
   fclose(out);
   _exit(0);
}

#define CHECK(cond, ...) do if (!(cond)) finish("FAIL " + std::format("line {}: " #cond ": ", __LINE__) + std::format(__VA_ARGS__)); while (0)

constexpr UInt32 BLOCK_SIZE = 64;

UInt32 numCores() { return Sim()->getConfig()->getTotalCores(); }
MemoryManager& memory(const core_id_t core) { return *static_cast<MemoryManager*>(Sim()->getCoreManager()->getCoreFromID(core)->getMemoryManager()); }
CacheCntlr& cache(const core_id_t core, const MemComponent::component_t level) { return *memory(core).getCacheCntlrAt(core, level); }
CacheCntlr& llc() { return cache(0, memory(0).m_last_level_cache); }
EpochCntlr& epoch() { return Sim()->getEpochManager()->getEpochCntlr(0); }
bool isMsi() { return Sim()->getCfg()->getString("caching_protocol/variant") == "msi"; }
CacheState::cstate_t cleanState() { return isMsi() ? CacheState::SHARED : CacheState::EXCLUSIVE; }

UInt64 stat(const String& object, const String& name)
{
   auto* const metric = Sim()->getStatsManager()->getMetricObject(object, 0, name);
   CHECK(metric, "no metric {}.{}", object.c_str(), name.c_str());
   return metric->recordMetric();
}

// ---- Accesses

// One 8-byte word. Each core has its own clock, which advances to make the accesses of a core ordered in time
UInt64 access(const core_id_t core, const Core::mem_op_t type, const IntPtr address, UInt64 value = 0)
{
   auto* const model = Sim()->getCoreManager()->getCoreFromID(core)->getShmemPerfModel();
   const auto now    = model->getElapsedTime(ShmemPerfModel::_USER_THREAD) + SubsecondTime::NS(1);
   model->setElapsedTime(ShmemPerfModel::_USER_THREAD, now);
   const IntPtr block = address & ~static_cast<IntPtr>(BLOCK_SIZE - 1);
   cache(core, MemComponent::L1_DCACHE).processMemOpFromCore(0, Core::NONE, type, block, address - block, reinterpret_cast<Byte*>(&value),
                                                             sizeof(value), true, true, CacheBlockInfo::DATA, now);
   if (llc().m_master->m_commit_cntlr->m_order)
      llc().m_master->m_commit_cntlr->handlePeriodic(now.getFS());
   return value;
}
void write(const core_id_t core, const IntPtr address, const UInt64 value) { access(core, Core::WRITE, address, value); }
UInt64 read(const core_id_t core, const IntPtr address) { return access(core, Core::READ, address); }

CacheState::cstate_t state(CacheCntlr& cntlr, const IntPtr address) { return cntlr.getCacheState(address); }
CacheState::cstate_t l1(const IntPtr address, const core_id_t core = 0) { return state(cache(core, MemComponent::L1_DCACHE), address); }
CacheState::cstate_t l2(const IntPtr address, const core_id_t core = 0) { return state(cache(core, MemComponent::L2_CACHE), address); }
CacheState::cstate_t l3(const IntPtr address) { return state(llc(), address); }

DirectoryState::dstate_t directory(const IntPtr address)
{
   auto* const cntlr = memory(llc().getHome(address)).m_dram_directory_cntlr;
   auto* const entry = cntlr->m_dram_directory_cache->getDirectoryEntry(address);
   return entry ? entry->getDirectoryBlockInfo()->getDState() : DirectoryState::UNCACHED;
}

// The word that a crash would leave in the NVM
UInt64 nvm(const IntPtr address)
{
   auto* const cntlr = dynamic_cast<PrL1PrL2DramDirectoryMSI::DramCntlr*>(memory(memory(0).getDramControllerHomeLookup()->getHome(address)).m_dram_cntlr);
   const auto block  = cntlr->m_data_map.find(address & ~static_cast<IntPtr>(BLOCK_SIZE - 1));
   UInt64 value      = 0;
   if (block != cntlr->m_data_map.end())
      memcpy(&value, block->second + address % BLOCK_SIZE, sizeof(value));
   return value;
}

// ---- Commits

void commit(const UInt64 eid = epoch().getCurrentEID())// as the watchdog does it
{
   const CommitRequest request{ CheckpointReason::PERIODIC_TIME };
   HooksManager::Epoch timeout{ 0, eid, &request, SubsecondTime::Zero() };
   Sim()->getHooksManager()->callHooks(HookType::HOOK_EPOCH_TIMEOUT, reinterpret_cast<UInt64>(&timeout));
}

// The counter of a set against its blocks. The set has to be locked
UInt32 checkCounter(const UInt32 index)
{
   auto& set    = *llc().m_master->m_commit_cntlr->m_sets[index];
   UInt32 count    = 0;
   for (UInt32 way = 0; way < set.getAssociativity(); ++way)
      count += set.peekBlock(way)->getCState() == CacheState::MODIFIED;
   CHECK(set.getNumDirty() == count, "set {}: {} modified blocks, {} counted", index, count, set.getNumDirty());
   return count;
}
// The caches have to be stopped
UInt32 checkCounters()
{
   UInt32 count = 0;
   for (UInt32 index = 0; index < llc().getCache()->getNumSets(); ++index)
      count += checkCounter(index);
   const UInt32 counted = llc().m_master->m_commit_cntlr->m_num_dirty;
   CHECK(counted == count, "{} modified blocks in the cache, {} counted", count, counted);
   return count;
}

donuts::CommitCntlr& committer() { return *llc().m_master->m_commit_cntlr; }
// With persist/mode = paced, the blocks of a committed epoch that are still to be written; else zero
UInt32 numPending() { return committer().m_num_pending; }

// What has to hold in every commit
struct Observer
{
   struct Block { CacheState::cstate_t state; std::array<Byte, BLOCK_SIZE> data; bool upper; };
   std::map<IntPtr, Block> before;
   UInt64 blocks = 0, collected = 0;
   UInt64 total_blocks = 0, commits = 0, max_collected = 0;
   std::atomic<UInt64> persisted{ 0 };

   static std::vector<CacheCntlr*> getUpper()
   {
      std::vector<CacheCntlr*> cntlrs;
      for (UInt32 core = 0; core < numCores(); ++core)
         for (const auto level: { MemComponent::L1_DCACHE, MemComponent::L1_ICACHE, MemComponent::L2_CACHE })
            cntlrs.push_back(&cache(core, level));
      return cntlrs;
   }

   // The lock is free only if nobody stopped the caches
   static void checkStopped()
   {
      for (auto& lock: llc().m_master->m_setlocks)
         for (auto& core_lock: lock.m_locks)
            CHECK(pthread_mutex_trylock(&core_lock._mutx) == EBUSY, "a set is not locked");
   }

   void end(UInt64)
   {
      checkStopped();
      before.clear();
      blocks = collected = 0;
      const auto upper = getUpper();
      forEachBlock(llc(), [&](const IntPtr address, const CacheState::cstate_t state) {
         Block block{ state, {}, false };
         llc().retrieveCacheBlock(address, block.data.data(), ShmemPerfModel::_SIM_THREAD, false);
         for (auto* cntlr: upper)
         {
            if (::state(*cntlr, address) != CacheState::MODIFIED)
               continue;
            // There is at most one modified copy in each level; the L1s come first and have the newest value
            const bool is_l1 = cntlr->m_mem_component != MemComponent::L2_CACHE;
            CHECK(state == CacheState::MODIFIED, "{:x} is modified only above the LLC", address);
            if (is_l1 || !block.upper)
               cntlr->retrieveCacheBlock(address, block.data.data(), ShmemPerfModel::_SIM_THREAD, false);
            block.upper |= is_l1;
            ++(is_l1 ? l1_copies : l2_copies)[address];
         }
         blocks += state == CacheState::MODIFIED;
         collected += l1_copies.contains(address) || l2_copies.contains(address);
         before.emplace(address, block);
      });
      for (const auto& copies: { l1_copies, l2_copies })
         for (const auto& [address, count]: copies)
            CHECK(count == 1, "{:x} has {} modified copies in a level", address, count);
      l1_copies.clear();
      l2_copies.clear();
      CHECK(checkCounters() == blocks, "{} modified blocks", blocks);
      blocks_stat    = stat("commit", "blocks");
      collected_stat = stat("commit", "blocks-collected");
   }

   void committed(const UInt64 argument)
   {
      checkStopped();
      const UInt32 pending = numPending();
      CHECK(checkCounters() == pending, "the cache still has modified blocks that are not pending: {} are", pending);
      for (auto* cntlr: getUpper())
         forEachBlock(*cntlr, [&](const IntPtr address, const CacheState::cstate_t state) {
            const auto block = before.find(address);
            CHECK(block != before.end(), "{:x} is above the LLC, but not in it", address);
            CHECK(state != CacheState::MODIFIED, "{:x} is still modified above the LLC", address);
            CHECK(block->second.state != CacheState::MODIFIED || state == CacheState::SHARED, "{:x} is {} above the LLC", address, CStateString(state));
         });
      UInt64 valid = 0;
      forEachBlock(llc(), [&](const IntPtr address, const CacheState::cstate_t state) {
         ++valid;
         const auto& block   = before.at(address);
         const bool is_pending = state == CacheState::MODIFIED && committer().findPending(address).has_value();
         const auto expected   = block.state != CacheState::MODIFIED ? block.state : is_pending ? CacheState::MODIFIED : cleanState();
         CHECK(state == expected, "{:x}: {} became {}", address, CStateString(block.state), CStateString(state));
         std::array<Byte, BLOCK_SIZE> data;
         llc().retrieveCacheBlock(address, data.data(), ShmemPerfModel::_SIM_THREAD, false);
         CHECK(data == block.data, "{:x} does not have the newest value", address);
      });
      CHECK(valid == before.size(), "{} blocks of {} left", valid, before.size());
      CHECK(stat("commit", "blocks") + pending == blocks_stat + blocks, "{} blocks, {} pending", blocks, pending);
      CHECK(stat("commit", "blocks-collected") == collected_stat + collected, "{} collected, expected {}", stat("commit", "blocks-collected") - collected_stat, collected);
      total_blocks += blocks;
      max_collected = std::max(max_collected, collected);
      ++commits;
      const std::lock_guard guard(writes_lock);
      writes_until[reinterpret_cast<const HooksManager::Epoch*>(argument)->eid] = total_blocks;
   }

   void persist(const UInt64 argument)
   {
      const UInt64 eid = reinterpret_cast<const HooksManager::Epoch*>(argument)->eid;
      CHECK(persisted.exchange(eid) == eid - 1, "epoch {} persisted out of order", eid);
      // The controller runs this, so nobody writes meanwhile. The directory may have written other blocks too
      const std::lock_guard guard(writes_lock);
      const UInt64 writes = stat("dram", "writes"), expected = writes_until.at(eid);
      CHECK(writes >= expected, "epoch {} persisted after {} of the {} writes", eid, writes, expected);
   }

private:
   std::map<IntPtr, int> l1_copies, l2_copies;
   UInt64 blocks_stat = 0, collected_stat = 0;
   std::mutex writes_lock;
   std::map<UInt64, UInt64> writes_until;// by epoch, the writes of all the commits up to its own

   static void forEachBlock(CacheCntlr& cntlr, const std::function<void(IntPtr, CacheState::cstate_t)>& visit)
   {
      auto& cache = *cntlr.getCache();
      for (UInt32 set = 0; set < cache.getNumSets(); ++set)
         for (UInt32 way = 0; way < cache.getAssociativity(); ++way)
            if (const auto* block = cache.peekBlock(set, way); block->isValid())
               visit(cache.tagToAddress(block->getTag()), block->getCState());
   }
} observer;

void waitPersisted()
{
   const auto limit = std::chrono::steady_clock::now() + std::chrono::seconds(60);
   while (observer.persisted + 1 != epoch().getCurrentEID())
   {
      CHECK(std::chrono::steady_clock::now() < limit, "epoch {} of {} persisted", observer.persisted.load(), epoch().getCurrentEID());
      if (committer().m_order)
         Sim()->getHooksManager()->callHooks(HookType::HOOK_PERIODIC, SubsecondTime::MaxTime().getFS());// time goes by while nothing runs
      std::this_thread::yield();
   }
   CHECK(epoch().getPersistedEID() == observer.persisted, "{}", epoch().getPersistedEID());
}

// ---- Cases

constexpr IntPtr BASE = 0x1000000;

// The address of block number `block` of a set of the LLC, hence of one set of every cache
IntPtr inSet(const UInt32 set, const UInt32 block) { return BASE + (static_cast<IntPtr>(block) * llc().getCache()->getNumSets() + set) * BLOCK_SIZE; }

void expectStates(const IntPtr address, const CacheState::cstate_t first, const CacheState::cstate_t second, const CacheState::cstate_t last, const char* when)
{
   CHECK(l1(address) == first && l2(address) == second && l3(address) == last, "{}: L1 {}, L2 {}, LLC {}", when,
         CStateString(l1(address)), CStateString(l2(address)), CStateString(l3(address)));
}

// One block with its newest value in each level, one that was only read, and the next epoch
void testStates()
{
   constexpr auto I = CacheState::INVALID, S = CacheState::SHARED, M = CacheState::MODIFIED;
   const IntPtr in_l3 = inSet(0, 0), in_l2 = inSet(1, 0), in_l1 = inSet(2, 0), clean = inSet(3, 0);
   const auto l1_ways = cache(0, MemComponent::L1_DCACHE).getCache()->getAssociativity();
   const auto l2_ways = cache(0, MemComponent::L2_CACHE).getCache()->getAssociativity();

   write(0, in_l3, 33);
   for (UInt32 block = 1; block <= l2_ways; ++block)
      read(0, inSet(0, block));
   write(0, in_l2, 22);
   // Same set of the L1, another one of the L2, which has twice as many sets
   for (UInt32 block = 0; block < l1_ways; ++block)
      read(0, in_l2 + (2 * block + 1) * cache(0, MemComponent::L1_DCACHE).getCache()->getNumSets() * BLOCK_SIZE);
   write(0, in_l1, 11);
   read(0, clean);
   const auto clean_l1 = l1(clean), clean_l2 = l2(clean), clean_l3 = l3(clean);

   expectStates(in_l3, I, I, M, "before the commit");
   expectStates(in_l2, I, M, M, "before the commit");
   expectStates(in_l1, M, M, M, "before the commit");
   CHECK(nvm(in_l3) == 0 && nvm(in_l2) == 0 && nvm(in_l1) == 0, "written before the commit");
   const UInt64 reads = stat("dram", "reads"), writes = stat("dram", "writes");

   commit();
   waitPersisted();
   expectStates(in_l3, I, I, cleanState(), "after the commit");
   expectStates(in_l2, I, S, cleanState(), "after the commit");
   expectStates(in_l1, S, S, cleanState(), "after the commit");
   expectStates(clean, clean_l1, clean_l2, clean_l3, "a clean block");
   CHECK(nvm(in_l3) == 33 && nvm(in_l2) == 22 && nvm(in_l1) == 11, "{} {} {}", nvm(in_l3), nvm(in_l2), nvm(in_l1));
   CHECK(observer.blocks == 3 && observer.collected == 2, "{} blocks, {} collected", observer.blocks, observer.collected);
   CHECK(stat("dram", "writes") == writes + 3, "{} writes", stat("dram", "writes") - writes);
   const auto clean_directory = isMsi() ? DirectoryState::SHARED : DirectoryState::EXCLUSIVE;
   for (const IntPtr address: { in_l3, in_l2, in_l1 })
      CHECK(directory(address) == clean_directory, "{:x}: directory in state {}", address, static_cast<int>(directory(address)));

   // The blocks are still in the caches
   CHECK(read(0, in_l1) == 11 && read(0, in_l2) == 22 && read(0, in_l3) == 33, "wrong values");
   CHECK(stat("dram", "reads") == reads, "a block was read from the NVM again");

   // The LLC knows of the first write of the next epoch, and an unchanged block is not written twice
   write(0, in_l1, 12);
   expectStates(in_l1, M, M, M, "in the next epoch");
   CHECK(nvm(in_l1) == 11, "{}", nvm(in_l1));
   commit();
   waitPersisted();
   CHECK(observer.blocks == 1 && nvm(in_l1) == 12 && nvm(in_l2) == 22, "{} blocks", observer.blocks);

   // Nothing to write
   commit();
   waitPersisted();
   CHECK(observer.blocks == 0 && stat("dram", "writes") == writes + 4, "{} blocks", observer.blocks);
   CHECK(stat("dram", "reads") == reads, "a block was read from the NVM again");
}

// The newest value goes from core to core
void testTwoCores()
{
   const IntPtr address = inSet(5, 0);
   write(0, address, 1);
   CHECK(read(1, address) == 1, "core 1 read {}", read(1, address));
   commit();
   waitPersisted();
   CHECK(nvm(address) == 1, "{}", nvm(address));

   write(1, address, 2);
   CHECK(l1(address, 0) == CacheState::INVALID && l1(address, 1) == CacheState::MODIFIED, "core 0 {}, core 1 {}",
         CStateString(l1(address, 0)), CStateString(l1(address, 1)));
   commit();
   waitPersisted();
   CHECK(nvm(address) == 2, "{}", nvm(address));
   CHECK(read(0, address) == 2, "core 0 read {}", read(0, address));
   write(0, address + 8, 3);
   CHECK(read(1, address) == 2 && read(1, address + 8) == 3, "core 1 read the previous epoch");
   commit();
   waitPersisted();
   CHECK(nvm(address) == 2 && nvm(address + 8) == 3, "{} {}", nvm(address), nvm(address + 8));
}

// The epoch ends when the set needs a victim and has reached the threshold, not before
void testThreshold()
{
   const UInt32 ways      = llc().getCache()->getAssociativity();
   const UInt32 threshold = ways / 2;// perf_model/l3_cache/cache_set_threshold = 0.5
   for (UInt32 block = 0; block < threshold - 1; ++block)
      write(0, inSet(0, block), block + 1);
   for (UInt32 block = threshold - 1; block < 3 * ways; ++block)
      read(0, inSet(0, block));
   CHECK(observer.commits == 0, "a commit below the threshold");
   for (UInt32 block = 0; block < threshold - 1; ++block)
      CHECK(l3(inSet(0, block)) == CacheState::MODIFIED, "block {} was evicted", block);

   write(0, inSet(0, 3 * ways - 1), 99);
   CHECK(observer.commits == 0, "a hit ended the epoch");
   write(0, inSet(1, 0), 77);// another set takes part in the commit
   read(0, inSet(0, 3 * ways));
   CHECK(observer.commits == 1 && observer.blocks == threshold + 1, "{} commits, {} blocks", observer.commits, observer.blocks);
   CHECK(stat("epoch", "commits-cache_set_threshold") == 1, "{}", stat("epoch", "commits-cache_set_threshold"));
   CHECK(l3(inSet(0, 3 * ways)) != CacheState::INVALID, "the block that caused the commit was not inserted");
   waitPersisted();
   CHECK(nvm(inSet(0, 0)) == 1 && nvm(inSet(0, 3 * ways - 1)) == 99 && nvm(inSet(1, 0)) == 77, "wrong values");
}

bool isLocked(SetLock& set_lock)
{
   auto* const mutex = &set_lock.m_locks.front()._mutx;
   if (pthread_mutex_trylock(mutex) == EBUSY)
      return true;
   pthread_mutex_unlock(mutex);
   return false;
}

// With persist/mode = paced, a write only follows another when the simulated time of the answer of the
// memory has come: without accesses and with the clock stopped, no more than the writes in flight may leave
void testPacing()
{
   constexpr UInt32 BLOCKS = 8, IN_FLIGHT = 3;// 0.8 of the 4 entries of the queue, rounded down
   for (UInt32 set = 0; set < BLOCKS; ++set)
      write(0, inSet(set, 0), set + 1);
   const UInt64 writes = stat("dram", "writes");
   commit();
   // The messages go on their own: give the answers time to arrive and to send more, if they would
   std::this_thread::sleep_for(std::chrono::seconds(2));
   CHECK(stat("dram", "writes") == writes + IN_FLIGHT, "{} writes with the clock stopped, expected {}", stat("dram", "writes") - writes, IN_FLIGHT);
   waitPersisted();
   CHECK(stat("dram", "writes") == writes + BLOCKS, "{} writes", stat("dram", "writes") - writes);
}

// A commit that finds the previous epoch being written stalls the cores until the memory has it. The write queue
// takes one block at a time and has 4 entries, so the memory only has all the blocks when the fifth of the last
// ones finds a place: at least (BLOCKS - 4) writes after the first of them
void testStall()
{
   constexpr UInt32 BLOCKS = 40, ENTRIES = 4;
   const SubsecondTime write_latency = SubsecondTime::NS(Sim()->getCfg()->getInt("perf_model/pcm/write_latency"));
   // Without this the memory takes no time, as before the region of interest
   for (UInt32 core = 0; core < numCores(); ++core)
      Sim()->getCoreManager()->getCoreFromID(core)->enablePerformanceModels();
   for (UInt32 set = 0; set < BLOCKS; ++set)
      write(0, inSet(set, 0), set + 1);
   commit();
   CHECK(numPending() > 0, "nothing is pending");
   write(0, inSet(0, 1), 7);
   commit();
   CHECK(stat("commit", "stalls") == 1, "{} stalls", stat("commit", "stalls"));
   waitPersisted();
   const UInt64 minimum = (BLOCKS - ENTRIES - 1) * write_latency.getFS(), stalled = stat("commit", "stall-time");
   fprintf(out, "INFO stalled %lu ns, expected at least %lu ns\n", stalled / 1000000, minimum / 1000000);
   CHECK(stalled >= minimum, "stalled {} fs, expected at least {}", stalled, minimum);
}

void testLocks()
{
   auto& cntlr            = *llc().m_master->m_commit_cntlr;
   auto& locks            = llc().m_master->m_setlocks;
   const auto fill        = [](const UInt32 set) {
      for (UInt32 block = 0; block < llc().getCache()->getAssociativity(); ++block)
         write(0, inSet(set, block), 1);
   };
   const auto prepare = [&](const UInt32 set) { cntlr.prepareInsertion(inSet(set, 99), 0, SubsecondTime::NS(1)); };
   const auto lockOf  = [](const UInt32 set) -> SetLock& { return *llc().m_master->getSetLock(inSet(set, 99)); };

   // Whoever inserts still has its set, and only it, locked after a commit
   fill(2);
   lockOf(2).acquire_exclusive();
   prepare(2);
   CHECK(observer.commits == 1, "{} commits", observer.commits);
   for (auto& lock: locks)
      CHECK(isLocked(lock) == (&lock == &lockOf(2)), "lock {} is {}", &lock - &locks.front(), isLocked(lock) ? "held" : "free");
   lockOf(2).release_exclusive();

   // Two sets are full. The first commit, whoever does it, is enough for both
   fill(0);
   fill(5);
   CHECK(observer.commits == 1, "{} commits", observer.commits);
   lockOf(0).acquire_exclusive();
   std::atomic<bool> started{ false };
   std::thread other([&] {
      lockOf(5).acquire_exclusive();
      started = true;
      prepare(5);
      CHECK(isLocked(lockOf(5)), "the set was unlocked");
      lockOf(5).release_exclusive();
   });
   while (!started || isLocked(lockOf(5)))// until it decided to commit and waits for set 0
      std::this_thread::yield();
   prepare(0);
   lockOf(0).release_exclusive();
   other.join();
   CHECK(observer.commits == 2, "{} commits", observer.commits);

   // The limit of an epoch that somebody committed in the meantime
   const UInt64 old = epoch().getCurrentEID();
   commit(old);
   commit(old);
   CHECK(observer.commits == 3 && epoch().getCurrentEID() == old + 1, "{} commits", observer.commits);
   for (auto& lock: locks)
      CHECK(!isLocked(lock), "lock {} is held", &lock - &locks.front());
   waitPersisted();
}

// Takes the place of the model of the NVM, to see the order of the writes
struct WriteRecorder : DramPerfModel
{
   DramPerfModel*& place;
   DramPerfModel* const model;
   std::vector<IntPtr> addresses;
   SubsecondTime first = SubsecondTime::MaxTime();// of the writes

   WriteRecorder() :
       DramPerfModel(0, BLOCK_SIZE), place(memory(memory(0).getDramControllerHomeLookup()->getHome(0)).m_dram_cntlr->m_dram_perf_model), model(place) { place = this; }
   ~WriteRecorder() override { place = model; }

   SubsecondTime getAccessLatency(SubsecondTime time, UInt64 size, core_id_t requester, IntPtr address, DramCntlrInterface::access_t type, ShmemPerf* perf, bool is_metadata) override
   {
      if (type == DramCntlrInterface::WRITE)
      {
         addresses.push_back(address);
         first = std::min(first, time);
      }
      return model->getAccessLatency(time, size, requester, address, type, perf, is_metadata);
   }
};

// The commit starts at the set that reached the threshold, and goes around the cache
void testOrder()
{
   const UInt32 ways = llc().getCache()->getAssociativity(), sets = llc().getCache()->getNumSets();
   const UInt32 full = sets / 2;
   for (const UInt32 set: { 0u, 1u, full - 1, full + 1, sets - 1 })
      write(0, inSet(set, 0), 1);
   for (UInt32 block = 0; block < ways; ++block)
      write(0, inSet(full, block), 1);
   CHECK(observer.commits == 0, "a commit before the insertion");

   WriteRecorder recorder;
   const auto now = Sim()->getCoreManager()->getCoreFromID(0)->getShmemPerfModel()->getElapsedTime(ShmemPerfModel::_USER_THREAD);
   read(0, inSet(full, ways));
   waitPersisted();
   CHECK(recorder.first > now, "written at {} ns, but the commit came after {} ns", recorder.first.getNS(), now.getNS());
   std::vector<UInt32> order;
   for (const IntPtr address: recorder.addresses)
      if (const UInt32 set = (address - BASE) / BLOCK_SIZE % sets; order.empty() || order.back() != set)
         order.push_back(set);
   CHECK(recorder.addresses.size() == ways + 5, "{} writes", recorder.addresses.size());
   const std::vector<UInt32> expected{ full, full + 1, sets - 1, 0, 1, full - 1 };
   CHECK(order == expected, "it started at set {}, not {}", order.front(), full);
}

// The epoch ends when the cache, not a set, has too many modified blocks: here, 768 of 1024
void testCacheThreshold()
{
   const UInt32 sets = llc().getCache()->getNumSets(), ways = llc().getCache()->getAssociativity();
   const UInt32 threshold = sets * ways * 3 / 4;
   const auto address     = [=](const UInt32 block) { return inSet(block % sets, block / sets); };
   UInt64 value           = 0;
   const auto check       = [&](const UInt64 by_cache) {
      CHECK(observer.commits == by_cache && stat("epoch", "commits-cache_threshold") == by_cache, "{} commits, {} by the cache, expected {}",
            observer.commits, stat("epoch", "commits-cache_threshold"), by_cache);
   };

   // Blocks that were only read do not count, nor does a second write to the same block
   for (UInt32 block = 0; block < threshold - 1; ++block)
      write(0, address(block), ++value);
   for (UInt32 block = 0; block < threshold - 1; ++block)
      write(0, address(block), ++value);
   for (UInt32 block = threshold; block < threshold + sets; ++block)
      read(0, address(block));
   check(0);

   // The block that reaches the threshold does not end the epoch: the next allocation does, although its set has free ways
   write(0, address(threshold - 1), ++value);
   write(0, address(0), ++value);
   check(0);
   const UInt32 last = sets / 2 + 1;
   {
      WriteRecorder recorder;
      read(0, inSet(last, ways - 1));
      waitPersisted();
      check(1);
      CHECK(recorder.addresses.size() == threshold, "{} writes", recorder.addresses.size());
      CHECK(recorder.addresses.front() == inSet(last, 0), "it started at {:x}", recorder.addresses.front());
   }
   CHECK(observer.blocks == threshold && nvm(address(0)) == value, "{} blocks", observer.blocks);

   // The next epoch counts from zero the blocks that the cache kept
   for (UInt32 block = 0; block < threshold - 1; ++block)
      write(0, address(block), ++value);
   read(0, inSet(last + 1, ways - 1));
   check(1);
   write(0, address(threshold - 1), ++value);
   read(0, inSet(last + 2, ways - 1));
   check(2);
   CHECK(observer.blocks == threshold, "{} blocks", observer.blocks);
   waitPersisted();
}

// One full set reaches both thresholds
void testBothThresholds()
{
   const UInt32 ways = llc().getCache()->getAssociativity();
   const auto fill   = [=](const UInt32 set) {
      for (UInt32 block = 0; block < ways; ++block)
         write(0, inSet(set, block), 1);
   };
   fill(0);
   read(0, inSet(0, ways));
   CHECK(observer.commits == 1 && stat("epoch", "commits-cache_set_threshold") == 1, "{} commits, {} by a set", observer.commits, stat("epoch", "commits-cache_set_threshold"));
   fill(1);
   read(0, inSet(2, 0));
   CHECK(observer.commits == 2 && stat("epoch", "commits-cache_threshold") == 1, "{} commits, {} by the cache", observer.commits, stat("epoch", "commits-cache_threshold"));
   waitPersisted();
}

// Every kind of access, in any order, and the counters after each one. Two thirds of the blocks fit in the LLC
void testCounters()
{
   auto& cntlr             = *llc().m_master->m_commit_cntlr;
   const UInt32 num_blocks = llc().getCache()->getNumSets() * llc().getCache()->getAssociativity() * 3 / 2;
   std::mt19937 rng(1);
   UInt32 max_dirty = 0;
   for (UInt32 step = 0; step < 60000; ++step)
   {
      const core_id_t core = rng() % numCores();
      const IntPtr address = BASE + (rng() % 2 ? rng() % num_blocks : rng() % 256) * BLOCK_SIZE + core * 8;
      switch (rng() % 8)
      {
         case 0: case 1: case 2: write(core, address, step); break;
         case 3: access(core, Core::READ_EX, address); break;
         default: read(core, address); break;
      }
      if (rng() % 5000 == 0)
         commit();
      // The directory may still be working, because of an eviction
      cntlr.lockSets();
      max_dirty = std::max(max_dirty, checkCounters());
      cntlr.unlockSets();
   }
   commit();
   waitPersisted();
   const UInt64 by_set = stat("epoch", "commits-cache_set_threshold"), by_cache = stat("epoch", "commits-cache_threshold");
   const UInt64 flushes = stat("directory", "evict-M") + stat("directory", "evict-E");
   CHECK(by_set > 5 && by_cache > 5 && stat("epoch", "commits-periodic_time") > 5, "{} commits by a set, {} by the cache", by_set, by_cache);
   const bool small_directory = Sim()->getCfg()->getInt("perf_model/dram_directory/total_entries") < static_cast<SInt64>(num_blocks);
   CHECK(small_directory == (flushes > 100), "{} blocks taken by the directory", flushes);
   fprintf(out, "INFO %lu commits by a set, %lu by the cache, up to %u modified blocks, %lu blocks taken by the directory\n", by_set, by_cache, max_dirty, flushes);
}

// All the cores, a timeout at any moment, and commits of several sets at the same time. Each core writes its
// own word of every block, so it knows what it has to read and what has to be in the NVM at the end
constexpr UInt32 TIMEOUT_STEPS = 2000;
void testStress(const bool timeouts, const String& reason = "cache_set_threshold")
{
   const UInt32 cores       = numCores();
   const UInt32 num_blocks  = 2 * llc().getCache()->getNumSets() * llc().getCache()->getAssociativity();
   const UInt32 steps       = 400000 / cores;
   std::vector<std::vector<UInt64>> expected(cores, std::vector<UInt64>(num_blocks, 0));
   std::atomic<UInt32> running{ cores }, done{ 0 };

   std::vector<std::thread> threads;
   for (UInt32 core = 0; core < cores; ++core)
      threads.emplace_back([&, core] {
         std::mt19937 rng(core + 1);
         for (UInt32 step = 1; step <= steps; ++step)
         {
            // Half of the accesses go to a few blocks, which the cores thus share
            const UInt32 block   = rng() % 2 ? rng() % num_blocks : rng() % 64;
            ++done;
            const IntPtr address = BASE + block * BLOCK_SIZE + core * 8;
            if (rng() % 2)
               write(core, address, expected[core][block] = static_cast<UInt64>(core + 1) << 32 | step);
            else
            {
               const UInt64 value = read(core, address);
               CHECK(value == expected[core][block], "core {}, block {}: read {:x}, expected {:x}", core, block, value, expected[core][block]);
            }
            if (step % 16 == 0)
            {
               auto& lock = *llc().m_master->getSetLock(address);
               lock.acquire_exclusive();
               checkCounter(llc().m_master->m_commit_cntlr->getSetIndex(address));
               lock.release_exclusive();
            }
         }
         --running;
      });
   // Paced by the accesses: by the clock of the host, its load would decide how many epochs fill a set
   for (UInt32 next = TIMEOUT_STEPS; timeouts && running > 0;)
   {
      if (done < next)
      {
         std::this_thread::yield();
         continue;
      }
      commit();
      next = done + TIMEOUT_STEPS;
   }
   for (auto& thread: threads)
      thread.join();

   commit();
   waitPersisted();
   for (UInt32 core = 0; core < cores; ++core)
      for (UInt32 block = 0; block < num_blocks; ++block)
         CHECK(nvm(BASE + block * BLOCK_SIZE + core * 8) == expected[core][block], "core {}, block {}: {:x} in the NVM, expected {:x}", core, block,
               nvm(BASE + block * BLOCK_SIZE + core * 8), expected[core][block]);

   const UInt64 by_threshold = stat("epoch", "commits-" + reason), writes = stat("dram", "writes");
   const UInt64 flushes = stat("directory", "evict-M") + stat("directory", "evict-E");
   CHECK(by_threshold > 100, "only {} commits by {}", by_threshold, reason.c_str());
   CHECK(!timeouts || stat("epoch", "commits-periodic_time") > 20, "only {} commits by a timeout", stat("epoch", "commits-periodic_time"));
   CHECK(observer.max_collected > 0, "no value was collected");
   // A modified block reaches the NVM in a commit, or because the directory evicted its entry
   CHECK(writes >= observer.total_blocks && writes <= observer.total_blocks + flushes, "{} writes, {} blocks, {} flushes", writes, observer.total_blocks, flushes);
   // Only a block of a committed epoch that was not written yet may leave the cache while modified. The
   // directory may also take such a block, which is not an eviction
   const UInt64 evicted = stat("L3", "evict-M"), released = committer().m_num_released;
   if (committer().m_order)
      CHECK(evicted <= released && released <= evicted + flushes, "{} modified blocks evicted, {} released, {} flushes", evicted, released, flushes);
   else
      CHECK(evicted == 0, "{} modified blocks evicted", evicted);
   const bool small_directory = Sim()->getCfg()->getInt("perf_model/dram_directory/total_entries") < static_cast<SInt64>(num_blocks);
   CHECK(small_directory == (flushes > 100), "{} entries evicted by the directory", flushes);
   fprintf(out, "INFO %lu commits (%lu by %s), %lu blocks, up to %lu collected, %lu writes\n",
           observer.commits, by_threshold, reason.c_str(), observer.total_blocks, observer.max_collected, writes);
   if (committer().m_order)
      fprintf(out, "INFO write buffer: %lu stalls, %lu forced, %lu rewritten, %lu released\n", committer().m_num_stalls,
              committer().m_num_forced, committer().m_num_rewritten, committer().m_num_released);
}

// With LoR (testing/test_log.py): a block gets a record when the NVM is read, and again at its first
// modification in each later epoch, if it stayed in the cache. The sets hold up to half of modified blocks
void testLog()
{
   const IntPtr a = inSet(0, 0), only_read = inSet(1, 0), only_written = inSet(2, 0);
   // Nobody waits for a LOG_REQ, so wait for it to arrive. One that should not exist is caught by the check
   // after the next commit, whose PERSIST_REQ follows it on the same path
   const auto expect = [](const UInt64 requests, const char* when) {
      const auto limit = std::chrono::steady_clock::now() + std::chrono::seconds(60);
      while (stat("log", "requests") < requests && std::chrono::steady_clock::now() < limit)
         std::this_thread::yield();
      CHECK(stat("log", "requests") == requests, "{}: {} requests, expected {}", when, stat("log", "requests"), requests);
      CHECK(stat("log", "records") == stat("dram", "reads") + requests, "{}: {} records, {} reads", when,
            stat("log", "records"), stat("dram", "reads"));
   };

   read(0, a);
   write(0, a, 1);
   read(0, only_read);
   write(0, only_written, 1);
   expect(0, "modified in the epoch of the read");

   commit();
   waitPersisted();
   CHECK(stat("log", "flushes-checkpoint") == 1, "{} flushes at the commit", stat("log", "flushes-checkpoint"));
   expect(0, "after the commit");
   write(0, a, 2);
   expect(1, "first modification in a later epoch");
   write(0, a, 3);
   write(0, a + 8, 4);
   expect(1, "modified again in the same epoch");

   commit();
   waitPersisted();
   expect(1, "after the commit of the second epoch");
   commit();
   waitPersisted();
   write(0, only_read, 5);
   expect(2, "read two epochs ago");
   write(0, a, 6);
   expect(3, "once per epoch");

   // A write miss that ends the epoch: the NVM was read, and the record made, before the commit
   commit();
   waitPersisted();
   const UInt32 ways = llc().getCache()->getAssociativity();
   for (UInt32 block = 0; block < ways / 2; ++block)
      write(0, inSet(3, block), 1);
   for (UInt32 block = ways / 2; block < ways; ++block)// no free way is left
      read(0, inSet(3, block));
   const UInt64 eid = epoch().getCurrentEID(), requests = stat("log", "requests");
   write(0, inSet(3, ways), 1);
   CHECK(epoch().getCurrentEID() == eid + 1, "the set did not end the epoch");
   waitPersisted();
   expect(requests + 1, "inserted after the commit of the epoch that read it");
   commit();
   waitPersisted();
   expect(requests + 1, "after the last commit");
}

// Misuse: the caches are not locked. The mechanism has to notice it, not the observer, which would come first
void testForeignCommit()
{
   Sim()->getHooksManager()->unregisterHook<&Observer::end>(HookType::HOOK_EPOCH_END, &observer);
   Sim()->getEpochManager()->commit({ CheckpointReason::PERSIST_BARRIER });
}

// The MMU would modify the L2 without telling the LLC
// The regions of the EpochPredictor in a cache of the simulator (testing/test_log.py)
// A bank of the NVM keeps one row open: another row has to wait for it to be closed, which writes it to
// the cells if it was modified, however long the bank has been idle
void testRows()
{
   NvmRowDevice device(1, BLOCK_SIZE, memory(0).getDramControllerHomeLookup(), "rows-test");
   constexpr IntPtr row = 0, same_row = 64, other_row = 64 * 64 * 32;// 64 blocks in a row, 32 banks
   CHECK(device.locate(row).bank == device.locate(other_row).bank && device.locate(row).row != device.locate(other_row).row,
         "not two rows of a bank");

   ShmemPerf perf;
   const auto write = [&](const IntPtr address, const UInt64 at_ns) {
      return device.getAccessLatency(SubsecondTime::NS(at_ns), BLOCK_SIZE, 0, address,
                                     DramCntlrInterface::WRITE, &perf, false).getNS();
   };
   write(row, 1000);
   const UInt64 hit      = write(same_row, 100000);
   const UInt64 conflict = write(other_row, 200000);
   CHECK(hit < 135, "a write to the open row took {} ns", hit);
   // A request from the past, when the first row was the open one: the bank holds the other row now
   const UInt64 late     = write(row, 150000);
   CHECK(conflict >= 380 + 135, "a write to another row of an idle bank took {} ns, without closing the row", conflict);
   CHECK(late >= 380 + 135, "a late write to a row that is not open anymore took {} ns", late);

   // The end of an epoch writes the modified rows: an access that arrives during it waits for the bank
   const UInt64 done = device.closeRows(SubsecondTime::NS(300000)).getNS();
   CHECK(done >= 300380, "the rows were written at {} ns", done);
   const UInt64 during = write(row, 300010);
   CHECK(during >= done - 300010, "an access during the write of the row took {} ns, and the bank is busy until {} ns",
         during, done);
}

void testPredictor()
{
   // One set of two ways. With lru, the region used least recently leaves
   donuts::SimRegionCache lru("predictor-lru", 0, 2, 2, "lru");
   CHECK(!lru.access(1), "a region in an empty cache");
   CHECK(!lru.insert(1) && !lru.insert(2), "a region left a set with room");
   CHECK(lru.access(1) && lru.access(2) && lru.access(1), "a region is not there");
   CHECK(lru.insert(3), "no region left a full set");
   CHECK(lru.access(1) && lru.access(3) && !lru.access(2), "not the least recently used one left");
   lru.erase(1);
   CHECK(!lru.access(1) && !lru.insert(4), "an erased region keeps its room");
   CHECK(lru.access(3) && lru.access(4), "a region is not there");

   // Two sets: a region only competes with those of its set
   donuts::SimRegionCache two_sets("predictor-sets", 0, 2, 1, "lru");
   CHECK(!two_sets.insert(1) && !two_sets.insert(2), "regions of different sets competed");
   CHECK(two_sets.insert(3) && !two_sets.access(1) && two_sets.access(2), "a region left the wrong set");

   // Any other policy: a new region enters, and one of the others leaves
   donuts::SimRegionCache random("predictor-random", 0, 4, 4, "random");
   for (UInt64 region = 1; region <= 100; ++region)
   {
      CHECK(random.insert(region) == (region > 4), "region {}", region);
      CHECK(random.access(region), "region {} is not there", region);
   }
   UInt64 present = 0;
   for (UInt64 region = 1; region <= 100; ++region)
      present += random.access(region);
   CHECK(present == 4, "{} regions in a cache of 4", present);
}

void testPayload()
{
   read(0, BASE);
   cache(0, MemComponent::L2_CACHE).markMMUPayloadDirty(BASE);
}

void run(UInt64)
{
   const std::map<std::string, std::function<void()>> cases{
      { "states", testStates }, { "two-cores", testTwoCores }, { "threshold", testThreshold }, { "order", testOrder }, { "locks", testLocks }, { "pacing", testPacing }, { "stall", testStall }, { "stress", [] { testStress(false); } },
      { "stress-timeouts", [] { testStress(true); } },
      { "stress-cache", [] { testStress(true, "cache_threshold"); } }, { "cache-threshold", testCacheThreshold }, { "both-thresholds", testBothThresholds }, { "counters", testCounters },
      { "foreign-commit", testForeignCommit }, { "payload", testPayload }, { "log", testLog }, { "predictor", testPredictor }, { "rows", testRows }
   };
   cases.at(getenv("COMMIT_CASE"))();
   finish("PASS");
}

struct Runner { void run(const UInt64 argument) { ::run(argument); } } runner;

}// namespace

std::unique_ptr<EpochManager> createForTest() __asm__("__wrap__ZN12EpochManager6createEv");
std::unique_ptr<EpochManager> createOriginal() __asm__("__real__ZN12EpochManager6createEv");
std::unique_ptr<EpochManager> createForTest()
{
   if (!(out = fopen(getenv("COMMIT_LOG"), "w")))
      abort();
   auto* const hooks = Sim()->getHooksManager();
   hooks->registerHook<&Observer::end>(HookType::HOOK_EPOCH_END, &observer, HooksManager::ORDER_NOTIFY_PRE);
   hooks->registerHook<&Observer::committed>(HookType::HOOK_EPOCH_COMMITTED, &observer, HooksManager::ORDER_NOTIFY_POST);
   hooks->registerHook<&Observer::persist>(HookType::HOOK_EPOCH_PERSISTED, &observer, HooksManager::ORDER_NOTIFY_POST);
   hooks->registerHook<&Runner::run>(HookType::HOOK_SIM_START, &runner, HooksManager::ORDER_NOTIFY_POST);
   return createOriginal();
}
