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

void
extend(std::atomic<UInt64>& pause, const UInt64 time)
{
   UInt64 current = pause.load();
   while (current < time && !pause.compare_exchange_weak(current, time)) {}
}
}

void
core_pause::initialize(const UInt32 num_cores)
{
   if (pauses.size() != num_cores)
      pauses = std::vector<std::atomic<UInt64>>(num_cores);
}

void
core_pause::request(const SubsecondTime until)
{
   for (auto& pause: pauses)
      extend(pause, until.getFS());
}

void
core_pause::request(const core_id_t core_id, const SubsecondTime until)
{
   if (const auto id = static_cast<size_t>(core_id); id < pauses.size())
      extend(pauses[id], until.getFS());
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
