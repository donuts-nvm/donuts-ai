#include "hooks_manager.h"
#include "log.h"

const char* HookType::hook_type_names[] = {
   "HOOK_PERIODIC",
   "HOOK_PERIODIC_INS",
   "HOOK_SIM_START",
   "HOOK_SIM_END",
   "HOOK_ROI_BEGIN",
   "HOOK_ROI_END",
   "HOOK_CPUFREQ_CHANGE",
   "HOOK_MAGIC_MARKER",
   "HOOK_MAGIC_USER",
   "HOOK_INSTR_COUNT",
   "HOOK_THREAD_CREATE",
   "HOOK_THREAD_START",
   "HOOK_THREAD_EXIT",
   "HOOK_THREAD_STALL",
   "HOOK_THREAD_RESUME",
   "HOOK_THREAD_MIGRATE",
   "HOOK_INSTRUMENT_MODE",
   "HOOK_PRE_STAT_WRITE",
   "HOOK_SYSCALL_ENTER",
   "HOOK_SYSCALL_EXIT",
   "HOOK_APPLICATION_START",
   "HOOK_APPLICATION_EXIT",
   "HOOK_APPLICATION_ROI_BEGIN",
   "HOOK_APPLICATION_ROI_END",
   "HOOK_SIGUSR1",
   "HOOK_MIMICOS_EVENT",
   "HOOK_WATCHDOG_TIME",
   "HOOK_WATCHDOG_INS",
   "HOOK_EPOCH_START",
   "HOOK_EPOCH_END",
   "HOOK_EPOCH_COMMITTED",
   "HOOK_EPOCH_PERSISTED",
   "HOOK_EPOCH_TIMEOUT",
};
static_assert(HookType::HOOK_TYPES_MAX == sizeof(HookType::hook_type_names) / sizeof(HookType::hook_type_names[0]),
              "Not enough values in HookType::hook_type_names");

void HooksManager::registerHook(HookType::hook_type_t type, HookCallbackFunc func, UInt64 argument, HookCallbackOrder order)
{
   m_registry[type][order].push_back({func, argument});
}

void HooksManager::unregisterHook(HookType::hook_type_t type, HookCallbackFunc func, UInt64 argument)
{
   // Clear rather than erase: callHooks() may be iterating over these callbacks
   for (auto &callbacks : m_registry[type])
      for (auto &callback : callbacks)
         if (callback.func == func && callback.arg == argument)
            callback.func = nullptr;
}

SInt64 HooksManager::callHooks(HookType::hook_type_t type, UInt64 arg, bool expect_return)
{
   for (const auto &callbacks : m_registry[type])
   {
      // By index and by copy: a callback may register another one, which can move the vector
      for (size_t i = 0; i < callbacks.size(); ++i)
      {
         const HookCallback callback = callbacks[i];
         if (callback.func)
         {
            const SInt64 result = callback.func(callback.arg, arg);
            if (expect_return && result != -1)
               return result;
         }
      }
   }

   return -1;
}
