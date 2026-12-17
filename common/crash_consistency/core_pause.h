#pragma once

#include "fixed_types.h"
#include "subsecond_time.h"

class Core;

// Stops the cores until a given time, for what a crash-consistency mechanism makes them wait for. The request
// may come from any thread; each core applies it by itself, at its next access to the data cache, so that
// nothing touches the clock of another core. A core that makes no access meanwhile does not wait.
namespace core_pause
{
// Before any request; without it apply() does nothing
void initialize(UInt32 num_cores);
// All the cores wait until this time
void request(SubsecondTime until);
// The same for one core
void request(core_id_t core_id, SubsecondTime until);
// Called by a core, in its own thread
void apply(Core& core);
}
