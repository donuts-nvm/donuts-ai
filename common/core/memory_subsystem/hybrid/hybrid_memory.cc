#include "hybrid_memory.h"
#include "config.hpp"
#include "log.h"
#include "simulator.h"
#include "stats.h"

#include <algorithm>
#include <ranges>

namespace
{
constexpr UInt64 PAGE_SIZE = 4096;
constexpr UInt64 MB        = 1024 * 1024;

HybridMemory::Memory
loadDefaultMemory()
{
   constexpr auto key = "perf_model/hybrid/default_memory";
   const String value = Sim()->getCfg()->getString(key);
   LOG_ASSERT_ERROR(value == "dram" || value == "nvm", "Invalid %s: '%s' (expected: dram, nvm)", key, value.c_str());
   return value == "nvm" ? HybridMemory::Memory::NVM : HybridMemory::Memory::DRAM;
}

UInt64
loadMegabytes(const String& key)
{
   constexpr SInt64 max = 1L << 24;// 16 TB
   const SInt64 value   = Sim()->getCfg()->getInt(key);
   LOG_ASSERT_ERROR(value > 0 && value <= max, "Invalid %s: %" PRId64 " (expected: 1 to %" PRId64 " MB)", key.c_str(), value, max);
   return static_cast<UInt64>(value) * MB;
}

// Each of these maps pages, or reaches the memory, without asking HybridMemory
void
checkSupported()
{
   auto* cfg              = Sim()->getCfg();
   const String allocator = cfg->getString("perf_model/mimicos_host/memory_allocator_type");
   const String handler   = cfg->getString("general/exception_handler_type");

   LOG_ASSERT_ERROR(cfg->getBool("general/translation_enabled"), "perf_model/hybrid needs general/translation_enabled = true");
   LOG_ASSERT_ERROR(!cfg->getBool("general/virtualized_environment"), "perf_model/hybrid does not support general/virtualized_environment");
   LOG_ASSERT_ERROR(!cfg->getBool("general/enable_userspace_mimicos"), "perf_model/hybrid does not support general/enable_userspace_mimicos");
   LOG_ASSERT_ERROR(allocator == "baseline", "perf_model/hybrid needs memory_allocator_type = baseline, not '%s'", allocator.c_str());
   LOG_ASSERT_ERROR(handler == "default", "perf_model/hybrid needs general/exception_handler_type = default, not '%s'", handler.c_str());
   LOG_ASSERT_ERROR(!cfg->getBoolDefault("perf_model/hugetlbfs/enabled", false), "perf_model/hybrid does not support perf_model/hugetlbfs");
}
}

bool
HybridMemory::isEnabled()
{
   return Sim()->getCfg()->getBool("perf_model/hybrid/enabled");
}

HybridMemory::Range
HybridMemory::loadNvmRange()
{
   const String allocator = Sim()->getCfg()->getString("perf_model/mimicos_host/memory_allocator_name");
   const IntPtr begin     = loadMegabytes("perf_model/" + allocator + "/memory_size");
   return { begin, begin + loadMegabytes("perf_model/hybrid/nvm_size") };
}

std::unique_ptr<HybridMemory>
HybridMemory::create()
{
   if (!isEnabled())
      return nullptr;

   checkSupported();
   return std::unique_ptr<HybridMemory>(new HybridMemory);
}

HybridMemory::HybridMemory() :
    m_nvm(loadNvmRange()),
    m_default_memory(loadDefaultMemory()),
    m_next_frame(m_nvm.begin),
    m_nvm_pages(0),
    m_dram_pages(0)
{
   registerStatsMetric("hybrid-memory", 0, "nvm-pages", &m_nvm_pages);
   registerStatsMetric("hybrid-memory", 0, "dram-pages", &m_dram_pages);
}

void
HybridMemory::place(const int app_id, const IntPtr address, const UInt64 size, const Memory memory)
{
   LOG_ASSERT_ERROR(address % PAGE_SIZE == 0 && size % PAGE_SIZE == 0 && size > 0 && address + size > address,
                    "SimPlaceInDram/SimPlaceInNvm: address 0x%" PRIxPTR " and size %" PRIu64 " must be multiples of %" PRIu64 " bytes",
                    address, size, PAGE_SIZE);

   const ScopedLock lock(m_lock);
   auto& application = m_applications[app_id];
   application.placements.push_back({ { address, address + size }, memory });

   const auto misplaced = std::ranges::count_if(application.pages, [&](const auto& page) {
      return page.second != memory && application.placements.back().range.contains(page.first * PAGE_SIZE);
   });
   if (misplaced > 0)
      LOG_PRINT_WARNING("SimPlaceInDram/SimPlaceInNvm: %" PRId64 " pages at 0x%" PRIxPTR " were already in use and stay where they are: "
                        "mark a range before touching it", static_cast<SInt64>(misplaced), address);
}

std::optional<UInt64>
HybridMemory::allocate(const int app_id, const IntPtr address)
{
   const ScopedLock lock(m_lock);
   auto& application = m_applications[app_id];

   const auto latest   = application.placements | std::views::reverse;
   const auto found    = std::ranges::find_if(latest, [=](const Placement& placement) { return placement.range.contains(address); });
   const Memory memory = found == latest.end() ? m_default_memory : found->memory;
   application.pages[address / PAGE_SIZE] = memory;

   if (memory == Memory::DRAM)
   {
      ++m_dram_pages;
      return std::nullopt;
   }

   LOG_ASSERT_ERROR(m_nvm.contains(m_next_frame), "Out of NVM: all the %" PRIu64 " MB of perf_model/hybrid/nvm_size are in use",
                    (m_nvm.end - m_nvm.begin) / MB);
   ++m_nvm_pages;
   const IntPtr frame = m_next_frame;
   m_next_frame += PAGE_SIZE;
   return frame / PAGE_SIZE;
}
