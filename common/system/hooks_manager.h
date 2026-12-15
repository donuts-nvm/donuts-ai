#ifndef __HOOKS_MANAGER_H
#define __HOOKS_MANAGER_H

#include "fixed_types.h"
#include "subsecond_time.h"
#include "thread_manager.h"

#include <array>
#include <vector>

struct CommitRequest;

class HookType
{
public:
   enum hook_type_t {
      // Hook name              Parameter (cast from UInt64)         Description
      HOOK_PERIODIC,            // SubsecondTime current_time        Barrier was reached
      HOOK_PERIODIC_INS,        // UInt64 icount                     Instruction-based periodic callback
      HOOK_SIM_START,           // none                              Simulation start
      HOOK_SIM_END,             // none                              Simulation end
      HOOK_ROI_BEGIN,           // none                              ROI begin
      HOOK_ROI_END,             // none                              ROI end
      HOOK_CPUFREQ_CHANGE,      // UInt64 coreid                     CPU frequency was changed
      HOOK_MAGIC_MARKER,        // MagicServer::MagicMarkerType *    Magic marker (SimMarker) in application
      HOOK_MAGIC_USER,          // MagicServer::MagicMarkerType *    Magic user function (SimUser) in application
      HOOK_INSTR_COUNT,         // UInt64 coreid                     Core has executed a preset number of instructions
      HOOK_THREAD_CREATE,       // HooksManager::ThreadCreate        Thread creation
      HOOK_THREAD_START,        // HooksManager::ThreadTime          Thread start
      HOOK_THREAD_EXIT,         // HooksManager::ThreadTime          Thread end
      HOOK_THREAD_STALL,        // HooksManager::ThreadStall         Thread has entered stalled state
      HOOK_THREAD_RESUME,       // HooksManager::ThreadResume        Thread has entered running state
      HOOK_THREAD_MIGRATE,      // HooksManager::ThreadMigrate       Thread was moved to a different core
      HOOK_INSTRUMENT_MODE,     // UInt64 Instrument Mode            Simulation mode change (ex. detailed, ffwd)
      HOOK_PRE_STAT_WRITE,      // const char * prefix               Before statistics are written (update generated stats now!)
      HOOK_SYSCALL_ENTER,       // SyscallMdl::HookSyscallEnter      Thread enters a system call
      HOOK_SYSCALL_EXIT,        // SyscallMdl::HookSyscallExit       Thread exist from system call
      HOOK_APPLICATION_START,   // app_id_t                          Application (re)start
      HOOK_APPLICATION_EXIT,    // app_id_t                          Application exit
      HOOK_APPLICATION_ROI_BEGIN, // none                            ROI begin, always triggers
      HOOK_APPLICATION_ROI_END,   // none                            ROI end, always triggers
      HOOK_SIGUSR1,             // none                              Sniper process received SIGUSR1
      HOOK_MIMICOS_EVENT,       // HooksManager::MimicOSEvent        An event was posted to a core's MimicOS queue, or a kernel worker switched to an application thread
      HOOK_WATCHDOG_TIME,       // SubsecondTime current_time        Interval watchdog/interval_time elapsed
      HOOK_WATCHDOG_INS,        // UInt64 icount                     Interval watchdog/interval_instructions elapsed (icount: all cores)
      HOOK_EPOCH_START,         // HooksManager::Epoch               An epoch became the current one of its domain
      HOOK_EPOCH_END,           // HooksManager::Epoch               The current epoch is about to end
      HOOK_EPOCH_COMMITTED,     // HooksManager::Epoch               The epoch ended, but may not be in the NVM yet
      HOOK_EPOCH_PERSISTED,     // HooksManager::Epoch               The epoch and all the previous ones are in the NVM
      HOOK_EPOCH_TIMEOUT,       // HooksManager::Epoch               The current epoch reached (a multiple of) its maximum interval
      HOOK_TYPES_MAX
   };
   static const char* hook_type_names[];
};

class HooksManager
{
public:
   enum HookCallbackOrder {
      ORDER_NOTIFY_PRE,       // For callbacks that want to inspect state before any actions
      ORDER_ACTION,           // For callbacks that want to change simulator state based on the event
      ORDER_NOTIFY_POST,      // For callbacks that want to inspect state after any actions
      NUM_HOOK_ORDER,
   };

   typedef SInt64 (*HookCallbackFunc)(UInt64, UInt64);
   struct HookCallback {
      HookCallbackFunc func;
      UInt64 arg;
   };
   typedef struct {
      thread_id_t thread_id;
      thread_id_t creator_thread_id;
   } ThreadCreate;
   typedef struct {
      thread_id_t thread_id;
      subsecond_time_t time;
   } ThreadTime;
   typedef struct {
      thread_id_t thread_id;  // Thread stalling
      ThreadManager::stall_type_t reason; // Reason for thread stall
      subsecond_time_t time;  // Time at which the stall occurs (if known, else SubsecondTime::MaxTime())
   } ThreadStall;
   typedef struct {
      thread_id_t thread_id;  // Thread being woken up
      thread_id_t thread_by;  // Thread triggering the wakeup
      subsecond_time_t time;  // Time at which the wakeup occurs (if known, else SubsecondTime::MaxTime())
   } ThreadResume;
   typedef struct {
      thread_id_t thread_id;  // Thread being migrated
      core_id_t core_id;      // Core the thread is now running (or INVALID_CORE_ID == -1 for unscheduled)
      subsecond_time_t time;  // Current time
   } ThreadMigrate;
   typedef struct {
      core_id_t core_id;      // Core whose queue received the event, or whose worker switched
      UInt64 kind;            // MimicOSProtocol code (page_fault, new_thread, thread_exit, quantum_expired, shutdown) or MimicOS::EVENT_SWITCH_TO
      UInt64 arg;             // The event's first argument: app thread id, fault address, ...
      subsecond_time_t time;  // The core's time
   } MimicOSEvent;
   typedef struct {
      UInt32 domain_id;       // Versioned domain (group of cores) of the epoch
      UInt64 eid;             // Epoch number
      const CommitRequest *request; // What ends the epoch; null for HOOK_EPOCH_START and HOOK_EPOCH_PERSISTED
      subsecond_time_t time;  // Global time; the same for the commit of an epoch and the start of the next one
   } Epoch;

   void init();
   void fini();
   void registerHook(HookType::hook_type_t type, HookCallbackFunc func, UInt64 argument, HookCallbackOrder order = ORDER_NOTIFY_PRE);
   void unregisterHook(HookType::hook_type_t type, HookCallbackFunc func, UInt64 argument);
   SInt64 callHooks(HookType::hook_type_t type, UInt64 argument, bool expect_return = false);

   // Register a member function void(UInt64), as in registerHook<&Foo::bar>(type, this)
   template <auto Method, typename T>
   void registerHook(HookType::hook_type_t type, T *object, HookCallbackOrder order = ORDER_NOTIFY_PRE)
   {
      registerHook(type, &callMethod<Method, T>, reinterpret_cast<UInt64>(object), order);
   }
   template <auto Method, typename T>
   void unregisterHook(HookType::hook_type_t type, T *object)
   {
      unregisterHook(type, &callMethod<Method, T>, reinterpret_cast<UInt64>(object));
   }

private:
   // Callbacks by hook type and order, so that callHooks() visits only the ones it calls
   std::array<std::array<std::vector<HookCallback>, NUM_HOOK_ORDER>, HookType::HOOK_TYPES_MAX> m_registry;

   template <auto Method, typename T>
   static SInt64 callMethod(UInt64 object, UInt64 argument)
   {
      (reinterpret_cast<T*>(object)->*Method)(argument);
      return -1;
   }
};

#endif /* __HOOKS_MANAGER_H */
