#include "mechanism_type.h"
#include "config.hpp"
#include "log.h"

#include <format>

namespace crash_consistency
{

namespace
{
constexpr auto MECHANISM_KEY  = "crash_consistency/mechanism";
constexpr auto DEPRECATED_KEY = "general/project_type";// used by the forks based on Sniper 7.4 and 8.1
}

std::expected<MechanismType, std::string>
parseMechanismType(const std::string_view name)
{
   if (name == "none")
      return MechanismType::NONE;

   if (name == "donuts")
      return MechanismType::DONUTS;

   return std::unexpected(std::format("Invalid {}: '{}' (expected: none, donuts)", MECHANISM_KEY, name));
}

MechanismType
loadMechanismType(config::Config& cfg)
{
   LOG_ASSERT_ERROR(!cfg.hasKey(DEPRECATED_KEY), "%s was replaced by %s (none, donuts)", DEPRECATED_KEY, MECHANISM_KEY);

   const String value = cfg.hasKey(MECHANISM_KEY) ? cfg.getString(MECHANISM_KEY) : "none";
   const auto type    = parseMechanismType({ value.data(), value.size() });
   LOG_ASSERT_ERROR(type.has_value(), "%s", type.error().c_str());

   // Remove once the mechanism is complete: until then its results are optimistic
   if (*type == MechanismType::DONUTS)
      LOG_PRINT_WARNING("%s = donuts: recovery and the pause of the cores are not modelled, and there is no log unless perf_model/nvm/log_policy chooses one",
                        MECHANISM_KEY);

   return *type;
}

}// namespace crash_consistency
