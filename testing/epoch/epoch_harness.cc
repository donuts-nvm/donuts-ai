// Drives the epoch manager inside a real simulation. testing/test_epoch.py links this file into a
// copy of the simulator, where it replaces EpochManager::create() (ld --wrap), and checks the log.
//
// EPOCH_SCENARIO selects a toy mechanism with the epoch scheme of a published one; only the
// epochs are modelled, not the data. EPOCH_LOG is the output, one event per line:
//   G <domain> <core>...                          the cores of a domain
//   B <fs>                                        barrier, before any watchdog acts
//   I <domain> <icount>                           instruction check, before any watchdog acts
//   S|E|C|P|T <domain> <eid> <fs> <reason> <icount>   epoch start, end, committed, persisted, timeout
//   D <domain> <eid> <source> <source eid>        dependence
//   O <domain> <remote eid> <eid afterwards>      observe()
//   R <eid>                                       recoverable epoch
//   W <name> <trigger> <fs>, A <name> <fs>        event and (re)start of a separate watchdog
//   X <text>                                      a check of the harness itself failed
#include "clock_skew_minimization_object.h"
#include "core_manager.h"
#include "epoch_manager.h"
#include "hooks_manager.h"
#include "simulator.h"
#include "system_stats.h"
#include "watchdog.h"

#include <array>
#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <map>
#include <memory>
#include <random>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <unistd.h>

namespace
{

using Epoch = HooksManager::Epoch;

FILE* out;
std::string scenario;
EpochManager* manager;
std::mt19937 rng(1);

void print(const char* format, ...)
{
   char line[256];
   va_list args;
   va_start(args, format);
   vsnprintf(line, sizeof line, format, args);
   va_end(args);
   fprintf(out, "%s\n", line);// a single call is atomic among threads
}

#define CHECK(cond) do if (!(cond)) print("X %s:%d: %s", __FILE__, __LINE__, #cond); while (0)

EpochCntlr& domain(const UInt32 id) { return *manager->getEpochCntlrs()[id]; }
UInt32 numDomains() { return manager->getEpochCntlrs().size(); }
UInt64 now() { return Sim()->getClockSkewMinimizationServer()->getGlobalTime().getFS(); }

void checkSystemStats()
{
   auto* const core_manager = Sim()->getCoreManager();
   const auto total_cores   = Sim()->getConfig()->getTotalCores();
   CHECK(stats::getGlobalTime() == Sim()->getClockSkewMinimizationServer()->getGlobalTime());
   CHECK(stats::getTotalInstructions() == core_manager->getInstructionCount());
   CHECK(stats::getSimTime() == stats::getSimTime(0));
   CHECK(stats::getUserTime() == stats::getUserTime(0));
   CHECK(stats::getCycles() == stats::getCycles(0));
   CHECK(stats::getEpochId() == stats::getEpochId(0));
   CHECK(stats::getCoreInfo() == stats::getCoreInfo(0));

   const auto instructions = stats::getInstructionsPerCore();
   const auto core_infos   = stats::getCoreInfoPerCore();
   const auto sim_times    = stats::getSimTimePerCore();
   const auto user_times   = stats::getUserTimePerCore();
   const auto cycles       = stats::getCyclesPerCore();
   const auto epoch_ids    = stats::getEpochIdPerCore();
   const auto instr_summary = stats::getInstructionsSummary();
   const auto core_summary  = stats::getCoreInfoSummary();
   CHECK(instructions.size() == total_cores);
   CHECK(core_infos.size() == total_cores);
   CHECK(sim_times.size() == total_cores);
   CHECK(user_times.size() == total_cores);
   CHECK(cycles.size() == total_cores);
   CHECK(epoch_ids.size() == total_cores);
   CHECK(instr_summary.first == core_manager->getInstructionCount());
   CHECK(instr_summary.second == instructions);
   CHECK(core_summary.first == instr_summary.first);
   CHECK(core_summary.second == core_infos);

   const std::array selected_cores{ core_id_t{ 0 } };
   CHECK(stats::getTotalInstructions(selected_cores) == instructions.at(0));
   CHECK(stats::getInstructionsPerCore(selected_cores).size() == 1);
   CHECK(stats::getCoreInfoPerCore(selected_cores).size() == 1);

   UInt64 dram_reads  = 0;
   UInt64 dram_writes = 0;
   for (core_id_t id = 0; id < static_cast<core_id_t>(total_cores); ++id)
   {
      auto* const core = core_manager->getCoreFromID(id);
      CHECK(instructions.at(id) == core->getInstructionCount());
      CHECK(stats::getSimTime(id) == core->getShmemPerfModel()->getElapsedTime(ShmemPerfModel::_SIM_THREAD));
      CHECK(stats::getUserTime(id) == core->getShmemPerfModel()->getElapsedTime(ShmemPerfModel::_USER_THREAD));
      CHECK(sim_times.at(id) == stats::getSimTime(id));
      CHECK(user_times.at(id) == stats::getUserTime(id));
      CHECK(stats::getCycles(id) == SubsecondTime::divideRounded(
                                         stats::getGlobalTime(), core->getDvfsDomain()->getPeriod()));
      CHECK(cycles.at(id) == stats::getCycles(id));
      CHECK(core_infos.at(id).id == id);
      CHECK(core_infos.at(id).instructions == core->getInstructionCount());
      CHECK(core_infos.at(id).cycles == stats::getCycles(id));

      if (auto* const epoch_manager = Sim()->getEpochManager())
      {
         CHECK(stats::getEpochId(id) == epoch_manager->getEpochCntlr(id).getCurrentEID());
         CHECK(epoch_ids.at(id) == stats::getEpochId(id));
         CHECK(core_infos.at(id).epoch_id == stats::getEpochId(id));
      }
      else
      {
         CHECK(stats::getEpochId(id) == 0);
         CHECK(epoch_ids.at(id) == 0);
         CHECK(core_infos.at(id).epoch_id == 0);
      }

      if (auto* const metric = Sim()->getStatsManager()->getMetricObject("dram", id, "reads"))
         dram_reads += metric->recordMetric();
      if (auto* const metric = Sim()->getStatsManager()->getMetricObject("dram", id, "writes"))
         dram_writes += metric->recordMetric();
   }
   const auto dram_accesses = stats::getDramAccesses();
   const auto dram_summary  = stats::getDramAccessSummary();
   const auto dram_info     = stats::getDramInfo();
   CHECK(dram_accesses.at(DramCntlrInterface::READ) == dram_reads);
   CHECK(dram_accesses.at(DramCntlrInterface::WRITE) == dram_writes);
   CHECK(dram_summary.first == dram_reads + dram_writes);
   CHECK(dram_summary.second == dram_accesses);
   CHECK(stats::getDramAccesses(DramCntlrInterface::READ) == dram_reads);
   CHECK(stats::getDramAccesses(DramCntlrInterface::WRITE) == dram_writes);
   CHECK(dram_info.reads == dram_reads);
   CHECK(dram_info.writes == dram_writes);
   CHECK(dram_info.accesses == dram_reads + dram_writes);
}

// The actions of the scenario, called by the hooks after the event is logged
std::function<void()> on_barrier = [] {}, before_stats = [] {}, on_end = [] {};
std::function<void(const Epoch&)> on_start, on_epoch_end, on_committed, on_persisted, on_timeout;
UInt64 barriers;

template <char KIND, auto& ACTION>
SInt64 onEpoch(UInt64, const UInt64 arg)
{
   const auto& epoch = *reinterpret_cast<const Epoch*>(arg);
   print("%c %u %lu %lu %s %lu", KIND, epoch.domain_id, epoch.eid, epoch.time.m_time,
         epoch.request ? toString(epoch.request->reason) : "-",
         Sim()->getCoreManager()->getInstructionCount(domain(epoch.domain_id).getCoreIDs()));
   if (ACTION)
      ACTION(epoch);
   return -1;
}

bool timeoutCommit(const Epoch& epoch) { return domain(epoch.domain_id).commit(*epoch.request, epoch.eid); }

// PiCL: one epoch for the whole system; each one persists ACS-gap epochs later; output forces all of them
void picl()
{
   constexpr UInt64 ACS_GAP = 3;
   on_timeout   = [](const Epoch& e) { CHECK(timeoutCommit(e)); };
   on_committed = [](const Epoch& e) {
      if (e.eid > ACS_GAP)
         domain(0).notifyPersisted(e.eid - ACS_GAP);
   };
   on_barrier = [] {
      if (barriers % 150 == 0)
      {
         CHECK(domain(0).commit({ CheckpointReason::IO_BARRIER }));
         domain(0).notifyPersisted(domain(0).getCurrentEID() - 1);
         CHECK(domain(0).getNumPending() == 0);
      }
   };
}

// ThyNVM, JASS, NICO, Shadow, Dual-Page: at most one epoch persists while the next executes
void overlap()
{
   static UInt64 persist_at;
   on_timeout = [](const Epoch& e) {
      if (domain(0).getNumPending() == 0)
         CHECK(timeoutCommit(e));
   };
   // Takes sometimes less and sometimes more than an epoch
   on_committed = [](const Epoch&) { persist_at = barriers + 1 + rng() % 25; };
   on_barrier   = [] {
      if (barriers >= persist_at && domain(0).getNumPending() != 0)
         domain(0).notifyPersisted(domain(0).getCurrentEID() - 1);
   };
}

// SafetyNet: pipelined validation of at most four checkpoints, agreed by all nodes
void safetynet()
{
   on_timeout = [](const Epoch& e) {
      if (domain(e.domain_id).getNumPending() < 4)
         CHECK(timeoutCommit(e));
   };
   on_barrier = [] {
      for (UInt32 d = 0; d < numDomains(); ++d)
         if (rng() % 12 == 0 && domain(d).getNumPending() != 0)
            domain(d).notifyPersisted(domain(d).getPersistedEID() + 1);
      print("R %lu", manager->getRecoverableEID());
   };
}

// NVOverlay: epochs of groups of cores, related by a Lamport clock
void nvoverlay()
{
   on_timeout = [](const Epoch& e) { CHECK(timeoutCommit(e)); };
   on_barrier = [] {
      if (rng() % 4 == 0)// a coherence response carries the epoch of the line
      {
         const UInt32 d      = rng() % numDomains();
         const UInt64 remote = domain(rng() % numDomains()).getCurrentEID();
         domain(d).observe(remote);
         print("O %u %lu %lu", d, remote, domain(d).getCurrentEID());
      }
      if (const UInt32 d = rng() % numDomains(); rng() % 3 == 0)// its tag walker finishes
         domain(d).notifyPersisted(domain(d).getCurrentEID() - 1);
      print("R %lu", manager->getRecoverableEID());
   };
}

// HOPS, LB++, ASAP, DPO: short epochs of each core, delimited by software, with dependences among them
void persistBuffers()
{
   on_barrier = [] {
      for (int i = 0; i < 4; ++i)
      {
         const UInt32 d = rng() % numDomains(), source = rng() % numDomains();
         if (d != source && domain(source).getCurrentEID() > 1)
         {
            const UInt64 eid = domain(source).getCurrentEID() - 1;
            domain(d).depend(domain(source), eid);
            print("D %u %lu %u %lu", d, domain(d).getCurrentEID(), source, eid);
         }
         CHECK(domain(d).commit({ CheckpointReason::PERSIST_BARRIER, static_cast<core_id_t>(d), 0x400000ul + i }));
      }
      const UInt32 d = rng() % numDomains();
      for (UInt64 eid = domain(d).getCurrentEID() - 1; eid > domain(d).getPersistedEID(); --eid)
         if (domain(d).isPersistable(eid))
            domain(d).notifyPersisted(eid);
   };
   on_epoch_end = [](const Epoch& e) {
      CHECK(e.request->trigger_core == static_cast<core_id_t>(e.domain_id) && (e.request->trigger_pc & ~3) == 0x400000);
   };
}

// Rebound: the cores that communicated since their last checkpoint take the next one together
void interactionSets()
{
   static std::map<UInt32, std::set<UInt32>> producers;
   on_barrier = [] {
      if (rng() % 6 == 0)
         if (const UInt32 d = rng() % numDomains(), producer = rng() % numDomains(); d != producer)
            producers[d].insert(producer);
   };
   on_timeout = [](const Epoch& e) {
      std::set<UInt32> set{ e.domain_id };
      for (size_t size = 0; size != set.size();)
      {
         size = set.size();
         for (const UInt32 d: std::set(set))
            set.insert(producers[d].begin(), producers[d].end());
      }
      for (const UInt32 d: set)
      {
         CHECK(domain(d).commit(*e.request));
         producers[d].clear();
         domain(d).notifyPersisted(domain(d).getCurrentEID() - 1);
      }
   };
}

// Coordinated commit of all domains, e.g. before output in any scheme with several of them
void commitAll()
{
   on_barrier = [] {
      if (barriers % 50 == 0)
         manager->commit({ CheckpointReason::IO_BARRIER });
   };
}

// DONUTS: commits requested by the threads that access the cache, which hold no simulator lock,
// while the watchdog checks the epoch at the barriers
void concurrent()
{
   static std::atomic<bool> stop;
   static std::atomic<UInt64> accepted;
   static std::vector<std::thread> threads;
   on_timeout = [](const Epoch& e) {
      if (timeoutCommit(e))
         ++accepted;
   };
   for (int t = 0; t < 4; ++t)
      threads.emplace_back([t] {
         UInt64 last = 0;
         while (!stop)
         {
            const UInt64 eid = domain(0).getCurrentEID();
            CHECK(eid >= last);
            last = eid;
            if (domain(0).commit({ CheckpointReason::CACHE_THRESHOLD, t }, eid))
            {
               ++accepted;
               CHECK(domain(0).getCurrentEID() > eid);
            }
            // Long enough for some epochs to time out
            usleep(t == 0 ? 200 : 15000);
         }
      });
   on_barrier = [] { domain(0).notifyPersisted(domain(0).getCurrentEID() - 1); };
   before_stats = [] {
      stop = true;
      for (auto& thread: threads)
         thread.join();
      CHECK(accepted == domain(0).getCurrentEID() - 1);// exactly one thread ends each epoch
   };
}

// Requests from within the hooks of a commit
void nested()
{
   const auto refuse = [](const Epoch& e) {
      CHECK(!domain(e.domain_id).commit({ CheckpointReason::CACHE_THRESHOLD }));
      CHECK(!domain(e.domain_id).commit({ CheckpointReason::CACHE_THRESHOLD }, domain(e.domain_id).getCurrentEID()));
   };
   on_timeout   = [](const Epoch& e) { CHECK(timeoutCommit(e)); };
   on_epoch_end = [refuse](const Epoch& e) {
      CHECK(domain(e.domain_id).getCurrentEID() == e.eid);
      refuse(e);
      if (e.eid % 5 == 0)
         domain(e.domain_id).observe(e.eid + 3);// takes effect in this commit
   };
   on_committed = [refuse](const Epoch& e) {
      // See on_start: epoch 7n observed 7n + 2
      const UInt64 step = e.eid % 5 == 0 ? 3 : e.eid % 7 == 0 ? 2 : 1;
      CHECK(domain(e.domain_id).getCurrentEID() == e.eid + step);
      refuse(e);
      domain(e.domain_id).notifyPersisted(e.eid);
      CHECK(domain(e.domain_id).getPersistedEID() < e.eid);// deferred until everyone knows of the commit
   };
   on_start = [refuse](const Epoch& e) {
      CHECK(domain(e.domain_id).getCurrentEID() == e.eid);
      CHECK(domain(e.domain_id).getPersistedEID() == e.eid - 1);
      if (e.eid > 1)
         refuse(e);
      if (e.eid > 1 && e.eid % 7 == 0)
         domain(e.domain_id).observe(e.eid + 2);// takes effect right after this commit
   };
   on_persisted = [](const Epoch& e) { CHECK(domain(e.domain_id).getPersistedEID() >= e.eid); };
}

// Watchdogs other than the epoch's own, counted from each epoch event, e.g. for an asynchronous scan
// some time after a commit; and one created and destroyed by the events
void watchdogs()
{
   static std::map<std::string, std::unique_ptr<Watchdog>> dogs;
   static const auto add = [](const std::string& name, const UInt64 ns, const UInt64 instructions) {
      print("A %s %lu", name.c_str(), now());
      dogs[name] = std::make_unique<Watchdog>(
            [name](const Watchdog::Event& event) {
               print("W %s %c %lu", name.c_str(), event.trigger == Watchdog::Trigger::TIME ? 't' : 'i', event.time.getFS());
            },
            SubsecondTime::NS(ns), instructions);
   };
   static const auto restart = [](const std::string& name) {
      dogs.at(name)->restart();
      print("A %s %lu", name.c_str(), now());
   };
   for (const auto* name: { "start", "end", "committed", "persisted", "timeout" })
      add(name, 700, 0);
   add("free", 900, 30000);
   on_timeout   = [](const Epoch& e) { restart("timeout"); if (e.eid % 3 != 0 || rng() % 2) timeoutCommit(e); };
   on_start     = [](const Epoch& e) { if (e.eid > 1) restart("start"); };
   on_epoch_end = [](const Epoch&) { restart("end"); };
   on_committed = [](const Epoch& e) {
      restart("committed");
      if (e.eid % 4 == 1)
         add("temporary", 300, 0);
      else if (e.eid % 4 == 3 && dogs.erase("temporary"))
         print("A temporary -1");
   };
   on_barrier = [] {
      if (barriers % 17 == 0)
         domain(0).notifyPersisted(domain(0).getCurrentEID() - 1);
   };
   on_persisted = [](const Epoch&) { restart("persisted"); };
   on_end       = [] { dogs.clear(); };
}

// Misuse: each must end the simulation with an error
void misuse()
{
   on_barrier = [] {
      if (barriers != 5)
         return;
      if (scenario == "persist-current")
         domain(0).notifyPersisted(domain(0).getCurrentEID());
      else if (scenario == "depend-uncommitted")
         domain(0).depend(domain(1), domain(1).getCurrentEID());
      else if (scenario == "depend-itself")
      {
         domain(0).commit({ CheckpointReason::PERSIST_BARRIER });
         domain(0).depend(domain(0), 1);
      }
      else if (scenario == "persist-early")
      {
         domain(1).commit({ CheckpointReason::PERSIST_BARRIER });
         domain(0).depend(domain(1), 1);
         domain(0).commit({ CheckpointReason::PERSIST_BARRIER });
         domain(0).notifyPersisted(1);
      }
      else if (scenario == "start-twice")
         domain(0).start();
   };
}

const std::map<std::string, void (*)()> SCENARIOS = {
   { "idle", [] {} },          { "timeout-ignored", [] {} },
   { "picl", picl },           { "overlap", overlap },
   { "safetynet", safetynet }, { "nvoverlay", nvoverlay },
   { "persist-buffers", persistBuffers }, { "interaction-sets", interactionSets },
   { "commit-all", commitAll }, { "concurrent", concurrent },
   { "nested", nested },       { "watchdogs", watchdogs },
   { "commit", [] { on_timeout = [](const Epoch& e) { CHECK(timeoutCommit(e)); }; } },
   { "commit-before-start", [] { domain(0).commit({ CheckpointReason::CACHE_THRESHOLD }); } },
   { "persist-current", misuse }, { "depend-uncommitted", misuse }, { "depend-itself", misuse },
   { "persist-early", misuse },   { "start-twice", misuse },
};

}// namespace

std::unique_ptr<EpochManager> createForTest() __asm__("__wrap__ZN12EpochManager6createEv");
std::unique_ptr<EpochManager> createForTest()
{
   auto owner = std::make_unique<EpochManager>();
   manager    = owner.get();
   scenario   = getenv("EPOCH_SCENARIO");
   out        = fopen(getenv("EPOCH_LOG"), "w");
   setvbuf(out, nullptr, _IOFBF, 1 << 20);

   for (const auto& cntlr: manager->getEpochCntlrs())
   {
      std::string cores;
      for (const core_id_t core: cntlr->getCoreIDs())
      {
         cores += " " + std::to_string(core);
         CHECK(&manager->getEpochCntlr(core) == cntlr.get());
      }
      print("G %u%s", cntlr->getDomainID(), cores.c_str());
   }

   auto* hooks = Sim()->getHooksManager();
   if (scenario == "commit-before-start")
      SCENARIOS.at(scenario)();
   // After EpochManager's, i.e. with the domains started
   hooks->registerHook(HookType::HOOK_SIM_START, [](UInt64, UInt64) -> SInt64 {
      if (scenario != "commit-before-start")
         SCENARIOS.at(scenario)();
      return -1;
   }, 0, HooksManager::ORDER_NOTIFY_POST);
   hooks->registerHook(HookType::HOOK_PERIODIC, [](UInt64, const UInt64 time) -> SInt64 { print("B %lu", time); return -1; }, 0);
   hooks->registerHook(HookType::HOOK_PERIODIC, [](UInt64, UInt64) -> SInt64 { ++barriers; on_barrier(); return -1; },
                       0, HooksManager::ORDER_NOTIFY_POST);
   hooks->registerHook(HookType::HOOK_PERIODIC_INS, [](UInt64, UInt64) -> SInt64 {
      for (const auto& cntlr: manager->getEpochCntlrs())
         print("I %u %lu", cntlr->getDomainID(), Sim()->getCoreManager()->getInstructionCount(cntlr->getCoreIDs()));
      return -1;
   }, 0);
   hooks->registerHook(HookType::HOOK_EPOCH_START, onEpoch<'S', on_start>, 0);
   hooks->registerHook(HookType::HOOK_EPOCH_END, onEpoch<'E', on_epoch_end>, 0);
   hooks->registerHook(HookType::HOOK_EPOCH_COMMITTED, onEpoch<'C', on_committed>, 0);
   hooks->registerHook(HookType::HOOK_EPOCH_PERSISTED, onEpoch<'P', on_persisted>, 0);
   hooks->registerHook(HookType::HOOK_EPOCH_TIMEOUT, onEpoch<'T', on_timeout>, 0);
   hooks->registerHook(HookType::HOOK_PRE_STAT_WRITE, [](UInt64, const UInt64 prefix) -> SInt64 {
      if (std::string_view(reinterpret_cast<const char*>(prefix)) == "stop")
      {
         before_stats();
         checkSystemStats();
      }
      return -1;
   }, 0);
   hooks->registerHook(HookType::HOOK_SIM_END, [](UInt64, UInt64) -> SInt64 {
      on_end();
      print("Z %u", numDomains());
      fclose(out);
      return -1;
   }, 0);
   return owner;
}
