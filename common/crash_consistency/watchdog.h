#pragma once

#include "fixed_types.h"
#include "lock.h"
#include "subsecond_time.h"

#include <functional>
#include <memory>
#include <span>
#include <vector>

// The deadlines k * interval counted from an origin. They are absolute, so a late check does
// not delay the following ones.
class PeriodicDeadline
{
public:
   // An interval of 0 disables it
   constexpr explicit PeriodicDeadline(const UInt64 interval) : m_interval(interval), m_next(interval) {}

   [[nodiscard]] constexpr bool isEnabled() const { return m_interval != 0; }

   constexpr void restart(const UInt64 now) { m_next = now + m_interval; }

   // True once per deadline reached; deadlines skipped by a single check count as one
   [[nodiscard]] constexpr bool expire(const UInt64 now)
   {
      if (now < m_next)
         return false;
      m_next += ((now - m_next) / m_interval + 1) * m_interval;
      return true;
   }

private:
   UInt64 m_interval;
   UInt64 m_next;
};

// Calls back every interval of simulated time and/or of instructions executed by a set of cores.
//
// Deadlines are checked where the simulator makes periodic callbacks: time at each barrier
// (clock_skew_minimization/barrier/quantum) and instructions at each HOOK_PERIODIC_INS
// (core/hook_periodic_ins). An event therefore comes at the first check at or after its deadline.
// Both callbacks hold the thread manager lock, so events never run concurrently. Create and destroy
// watchdogs during simulator start-up and shutdown or from a hook that holds that lock; restart()
// may be called by any thread.
class Watchdog
{
public:
   enum class Trigger
   {
      TIME,
      INSTRUCTIONS
   };

   struct Event
   {
      Trigger trigger;
      SubsecondTime time; // current global time
      UInt64 instructions;// instructions executed so far by the watched cores
   };

   using Callback = std::move_only_function<void(const Event&)>;

   // An interval of 0 disables that trigger; an empty core_ids watches all cores
   Watchdog(Callback callback, SubsecondTime interval_time, UInt64 interval_instructions,
            std::span<const core_id_t> core_ids = {});
   ~Watchdog();

   Watchdog(const Watchdog&)            = delete;
   Watchdog& operator=(const Watchdog&) = delete;

   // The watchdog of the [watchdog] configuration section, which raises HOOK_WATCHDOG_TIME and
   // HOOK_WATCHDOG_INS; null if both intervals are 0
   [[nodiscard]] static std::unique_ptr<Watchdog> create();

   // Counts both intervals from now, e.g. when the watched period ended for another reason
   void restart();

private:
   Callback m_callback;
   std::vector<core_id_t> m_core_ids;
   Lock m_lock;// protects the deadlines; not held during the callback
   PeriodicDeadline m_time;
   PeriodicDeadline m_instructions;

   [[nodiscard]] bool expire(PeriodicDeadline& deadline, UInt64 now);
   void checkTime(UInt64 time);
   void checkInstructions(UInt64 icount);

   [[nodiscard]] UInt64 getInstructionCount() const;
};
