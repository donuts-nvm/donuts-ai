#include "wave_planner.h"

#include <algorithm>

std::vector<size_t>
donuts::selectWave(const std::span<const RowAddress> pending)
{
   std::vector<size_t> wave;
   std::vector<RowAddress> rows;// of the wave, one per bank: few, as many as the banks at most

   for (size_t i = 0; i < pending.size(); ++i)
   {
      const auto row = std::ranges::find(rows, pending[i].bank, &RowAddress::bank);
      if (row == rows.end())
         rows.push_back(pending[i]);
      else if (row->row != pending[i].row)
         continue;
      wave.push_back(i);
   }
   return wave;
}
