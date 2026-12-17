#include "core_pause.h"
#include "core.h"
#include "instruction.h"
#include "performance_model.h"

#include <atomic>
#include <vector>

namespace
{
// Femtoseconds, by core; 0: nothing to wait for
std::vector<std::atomic<UInt64>> pauses;
}

void
core_pause::initialize(const UInt32 num_cores)
{
   pauses = std::vector<std::atomic<UInt64>>(num_cores);
}

void
core_pause::request(const SubsecondTime until)
{
   const UInt64 time = until.getFS();
   for (auto& pause: pauses)
   {
      UInt64 current = pause.load();
      while (current < time && !pause.compare_exchange_weak(current, time)) {}
   }
}

void
core_pause::apply(Core& core)
{
   const auto id = static_cast<size_t>(core.getId());
   if (id >= pauses.size() || pauses[id].load(std::memory_order_relaxed) == 0)
      return;
   // The time is absolute: a core that is already past it loses nothing
   if (const UInt64 until = pauses[id].exchange(0))
      core.getPerformanceModel()->queuePseudoInstruction(new SyncInstruction(SubsecondTime::FS(until), SyncInstruction::PAUSE));
}
