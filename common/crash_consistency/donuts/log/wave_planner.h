#pragma once

#include "fixed_types.h"

#include <cstddef>
#include <span>
#include <vector>

namespace donuts
{

// The row of a bank that a write goes to
struct RowAddress
{
   UInt32 bank;
   UInt64 row;
};

// The writes of the next wave of Logging-on-Write (thesis, subsubsec:DonutsOndas): at most one row in
// each bank, so that all the rows of the wave can be open at once while their old values gather in the
// row buffer of the log. pending holds the writes of one epoch that wait in the write buffer, oldest
// first; the positions returned are in that order. The oldest write of a bank chooses its row.
[[nodiscard]] std::vector<size_t> selectWave(std::span<const RowAddress> pending);

}// namespace donuts
