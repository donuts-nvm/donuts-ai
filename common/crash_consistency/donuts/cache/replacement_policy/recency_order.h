#pragma once

#include "fixed_types.h"
#include "log.h"

#include <numeric>
#include <vector>

namespace donuts
{

// The order in which the ways of a set were last used: 0 is the most recent
class RecencyOrder
{
public:
   explicit RecencyOrder(const UInt32 associativity) :
       m_positions(associativity)
   {
      LOG_ASSERT_ERROR(associativity <= 256, "Associativity %u is too large (maximum: 256)", associativity);
      std::iota(m_positions.begin(), m_positions.end(), 0);
   }

   void touch(const UInt32 way)
   {
      const UInt8 previous = m_positions[way];
      for (UInt8& position: m_positions)
         position += position < previous;
      m_positions[way] = 0;
   }

   [[nodiscard]] UInt8 operator[](const UInt32 way) const { return m_positions[way]; }

private:
   std::vector<UInt8> m_positions;
};

}// namespace donuts
