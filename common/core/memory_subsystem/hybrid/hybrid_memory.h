#pragma once

#include "fixed_types.h"
#include "lock.h"

#include <memory>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <vector>

// Main memory made of DRAM and NVM side by side, each in its own range of physical addresses:
// the DRAM holds the frames of the physical memory allocator and the NVM those right after it.
//
// The software decides where its data goes. A program marks ranges of its address space with
// SimPlaceInNvm() and SimPlaceInDram() (sim_api.h) before it touches them; what it does not mark
// goes to perf_model/hybrid/default_memory. A page is placed once, when it is first touched.
// Instructions and page tables are always in the DRAM.
class HybridMemory
{
public:
   enum class Memory
   {
      DRAM,
      NVM
   };

   // Physical addresses
   struct Range
   {
      IntPtr begin;
      IntPtr end;

      [[nodiscard]] bool contains(const IntPtr address) const { return address >= begin && address < end; }
   };

   [[nodiscard]] static bool isEnabled();
   [[nodiscard]] static Range loadNvmRange();

   // nullptr unless perf_model/hybrid/enabled
   static std::unique_ptr<HybridMemory> create();

   // A later request for the same addresses replaces the earlier one
   void place(int app_id, IntPtr address, UInt64 size, Memory memory);

   // The NVM frame (physical page number) for a data page touched for the first time,
   // or nothing if the page belongs in the DRAM
   std::optional<UInt64> allocate(int app_id, IntPtr address);

private:
   struct Placement
   {
      Range range;// virtual addresses
      Memory memory;
   };

   struct Application
   {
      std::vector<Placement> placements;
      std::unordered_map<UInt64, Memory> pages;// where each page touched so far is
   };

   HybridMemory();

   const Range m_nvm;
   const Memory m_default_memory;
   IntPtr m_next_frame;
   std::unordered_map<int, Application> m_applications;
   UInt64 m_nvm_pages;
   UInt64 m_dram_pages;
   Lock m_lock;
};
