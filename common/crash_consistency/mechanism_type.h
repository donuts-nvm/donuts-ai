#pragma once

#include <expected>
#include <string>
#include <string_view>

namespace config { class Config; }

namespace crash_consistency
{

// The crash-consistency mechanism to simulate. NONE is the unmodified simulator.
enum class MechanismType
{
   NONE,
   DONUTS
};

// Translates a configuration value. The error is a message for the user.
[[nodiscard]] std::expected<MechanismType, std::string> parseMechanismType(std::string_view name);

// Reads crash_consistency/mechanism (NONE if absent); ends the simulation if it is invalid.
[[nodiscard]] MechanismType loadMechanismType(config::Config& cfg);

}// namespace crash_consistency
