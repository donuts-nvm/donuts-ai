#include "watchdog.h"
#include "clock_skew_minimization_object.h"
#include "config.h"
#include "config.hpp"
#include "core_manager.h"
#include "hooks_manager.h"
#include "log.h"
#include "simulator.h"

#include <algorithm>
#include <utility>

namespace
{

constexpr auto TIME_KEY         = "watchdog/interval_time";
constexpr auto INSTRUCTIONS_KEY = "watchdog/interval_instructions";

// For the error messages: the other origin of the intervals
constexpr auto EPOCH_TIME_KEY         = "epoch/max_interval_time";
constexpr auto EPOCH_INSTRUCTIONS_KEY = "epoch/max_interval_instructions";

UInt64 loadInterval(const char* key, const UInt64 max)
{
   const SInt64 value = Sim()->getCfg()->hasKey(key) ? Sim()->getCfg()->getInt(key) : 0;
   LOG_ASSERT_ERROR(value >= 0 && static_cast<UInt64>(value) <= max,
                    "Invalid %s: %" PRId64 " (expected: 0 to %" PRIu64 ")", key, value, max);
   return static_cast<UInt64>(value);
}

// PeriodicDeadline: the checks (now) at which an event is due
static_assert([] {
   PeriodicDeadline deadline(10);
   const bool on_time  = !deadline.expire(9) && deadline.expire(10) && !deadline.expire(10);
   const bool no_drift = deadline.expire(27) && !deadline.expire(29) && deadline.expire(30);
   const bool skipped  = deadline.expire(75) && !deadline.expire(79) && deadline.expire(80);
   deadline.restart(83);
   return on_time && no_drift && skipped && !deadline.expire(92) && deadline.expire(93);
}());

}// namespace

Watchdog::Watchdog(Callback callback, const SubsecondTime interval_time, const UInt64 interval_instructions,
                   const std::span<const core_id_t> core_ids) :
    m_callback(std::move(callback)),
    m_core_ids(core_ids.begin(), core_ids.end()),
    m_time(interval_time.getFS()),
    m_instructions(interval_instructions)
{
   auto* config = Sim()->getConfig();

   LOG_ASSERT_ERROR(std::ranges::all_of(m_core_ids, [config](const core_id_t id) {
                       return id >= 0 && id < static_cast<core_id_t>(config->getTotalCores());
                    }), "Watchdog: core id out of range");

   // An interval shorter than the distance between two checks cannot be honoured
   if (m_time.isEnabled())
   {
      LOG_ASSERT_ERROR(config->getClockSkewMinimizationScheme() == ClockSkewMinimizationObject::BARRIER,
                       "A time interval (%s or %s) needs clock_skew_minimization/scheme = barrier", TIME_KEY, EPOCH_TIME_KEY);
      const auto quantum = Sim()->getClockSkewMinimizationServer()->getBarrierInterval();
      LOG_ASSERT_ERROR(interval_time >= quantum,
                       "The time interval (%s or %s) of %" PRIu64 " ns is shorter than clock_skew_minimization/barrier/quantum (%" PRIu64 " ns)",
                       TIME_KEY, EPOCH_TIME_KEY, interval_time.getNS(), quantum.getNS());
      Sim()->getHooksManager()->registerHook<&Watchdog::checkTime>(HookType::HOOK_PERIODIC, this, HooksManager::ORDER_ACTION);
   }

   if (m_instructions.isEnabled())
   {
      const auto min_interval = std::max(config->getHPIInstructionsGlobal(), config->getHPIInstructionsPerCore());
      LOG_ASSERT_ERROR(interval_instructions >= min_interval,
                       "The instruction interval (%s or %s) of %" PRIu64 " is shorter than core/hook_periodic_ins/ins_global or ins_per_core (%" PRIu64 ")",
                       INSTRUCTIONS_KEY, EPOCH_INSTRUCTIONS_KEY, interval_instructions, min_interval);
      Sim()->getHooksManager()->registerHook<&Watchdog::checkInstructions>(HookType::HOOK_PERIODIC_INS, this, HooksManager::ORDER_ACTION);
   }

   restart();
}

Watchdog::~Watchdog()
{
   auto* hooks = Sim()->getHooksManager();
   hooks->unregisterHook<&Watchdog::checkTime>(HookType::HOOK_PERIODIC, this);
   hooks->unregisterHook<&Watchdog::checkInstructions>(HookType::HOOK_PERIODIC_INS, this);
}

std::unique_ptr<Watchdog>
Watchdog::create()
{
   const auto interval_time         = SubsecondTime::NS(loadInterval(TIME_KEY, SubsecondTime::MaxTime().getNS() / 2));
   const auto interval_instructions = loadInterval(INSTRUCTIONS_KEY, INT64_MAX);

   if (interval_time == SubsecondTime::Zero() && interval_instructions == 0)
      return nullptr;

   return std::make_unique<Watchdog>(
         [](const Event& event) {
            if (event.trigger == Trigger::TIME)
               Sim()->getHooksManager()->callHooks(HookType::HOOK_WATCHDOG_TIME, event.time.getFS());
            else
               Sim()->getHooksManager()->callHooks(HookType::HOOK_WATCHDOG_INS, event.instructions);
         },
         interval_time, interval_instructions);
}

void Watchdog::restart()
{
   const ScopedLock lock(m_lock);
   m_time.restart(Sim()->getClockSkewMinimizationServer()->getGlobalTime().getFS());
   m_instructions.restart(getInstructionCount());
}

bool Watchdog::expire(PeriodicDeadline& deadline, const UInt64 now)
{
   const ScopedLock lock(m_lock);
   return deadline.expire(now);
}

void Watchdog::checkTime(const UInt64 time)
{
   if (expire(m_time, time))
      m_callback({ Trigger::TIME, SubsecondTime::FS(time), getInstructionCount() });
}

// The hook argument counts all cores and lags behind them, so it cannot be compared with
// the count of the watched cores taken by restart()
void Watchdog::checkInstructions(UInt64)
{
   if (const auto instructions = getInstructionCount(); expire(m_instructions, instructions))
      m_callback({ Trigger::INSTRUCTIONS, Sim()->getClockSkewMinimizationServer()->getGlobalTime(), instructions });
}

UInt64
Watchdog::getInstructionCount() const
{
   return Sim()->getCoreManager()->getInstructionCount(m_core_ids);
}
