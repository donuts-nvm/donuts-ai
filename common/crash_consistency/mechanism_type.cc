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

   // Running without the mechanism would produce baseline results labelled as DONUTS.
   // Return MechanismType::DONUTS here once its components exist.
   if (name == "donuts")
      return std::unexpected(std::format("{}: 'donuts' is not implemented yet", MECHANISM_KEY));

   return std::unexpected(std::format("Invalid {}: '{}' (expected: none, donuts)", MECHANISM_KEY, name));
}

MechanismType
loadMechanismType(config::Config& cfg)
{
   LOG_ASSERT_ERROR(!cfg.hasKey(DEPRECATED_KEY), "%s was replaced by %s (none, donuts)", DEPRECATED_KEY, MECHANISM_KEY);

   const String value = cfg.hasKey(MECHANISM_KEY) ? cfg.getString(MECHANISM_KEY) : "none";
   const auto type    = parseMechanismType({ value.data(), value.size() });
   LOG_ASSERT_ERROR(type.has_value(), "%s", type.error().c_str());

   return *type;
}

}// namespace crash_consistency
