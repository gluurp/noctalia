#pragma once

#include "cli/schema.h"

#include <array>
#include <string_view>

namespace noctalia::cli {

  inline constexpr std::array kProfileOfflineFlags{
      Flag{"--offline", {}, {}, "Apply without the running Noctalia daemon", {}, {}, false, false},
  };
  inline constexpr std::array kProfileUsePositionals{
      Positional{"name", "Profile slug to activate", {}, true, false, false},
  };
  inline constexpr std::array<Positional, 0> kProfileRollbackPositionals{};
  inline constexpr std::array kProfileCreateFlags{
      Flag{"--from", {}, "<source>", "Source profile to clone (default: default)", {}, {}, false, false},
      Flag{"--capture", {}, {}, "Capture sanitized runtime-equivalent config as config.toml", {}, {}, false, false},
  };
  inline constexpr std::array kProfileCreatePositionals{
      Positional{"name", "New profile slug", {}, true, false, false},
  };
  inline constexpr std::array kProfileRenamePositionals{
      Positional{"old", "Existing profile slug", {}, true, false, false},
      Positional{"new", "New profile slug", {}, true, false, false},
  };
  inline constexpr std::array kProfileDeletePositionals{
      Positional{"name", "Profile slug to delete", {}, true, false, false},
  };

  inline constexpr Command kProfileListCmd{
      "list", "List profiles", "Columns: active marker, name, has Hyprland profile, description", {}, {}, {}, {}, false,
  };
  inline constexpr Command kProfileCurrentCmd{
      "current", "Print the active profile name", {}, {}, {}, {}, {}, false,
  };
  inline constexpr Command kProfileUseCmd{
      "use",
      "Switch the active profile",
      "Validates the Noctalia profile, its versioned layers and the matching\n"
      "Hyprland profile, then atomically switches the shared active pointer.",
      {},
      kProfileOfflineFlags,
      kProfileUsePositionals,
      {},
      false,
  };
  inline constexpr Command kProfileRollbackCmd{
      "rollback",
      "Switch back to the last-profile target",
      "Swaps the active pointer and last-profile after validating both.",
      {},
      kProfileOfflineFlags,
      kProfileRollbackPositionals,
      {},
      false,
  };
  inline constexpr Command kProfileCreateCmd{
      "create",
      "Create a new profile",
      "Clones a source profile's declarative files and matching Hyprland profile\n"
      "(or config.default). With --capture, writes a sanitized flattened config.toml.",
      {},
      kProfileCreateFlags,
      kProfileCreatePositionals,
      {},
      false,
  };
  inline constexpr Command kProfileRenameCmd{
      "rename", "Rename a profile", "Renames the profile and matching Hyprland directories; updates pointer if active.",
      {},  {},                 kProfileRenamePositionals, {}, false,
  };
  inline constexpr Command kProfileDeleteCmd{
      "delete",
      "Delete a profile",
      "Refuses to delete the active profile or the last-profile rollback target.",
      {},
      {},
      kProfileDeletePositionals,
      {},
      false,
  };

  inline constexpr std::array kProfileSubcommands{
      kProfileListCmd, kProfileCurrentCmd, kProfileUseCmd, kProfileRollbackCmd,
      kProfileCreateCmd, kProfileRenameCmd, kProfileDeleteCmd,
  };
  inline constexpr Command kProfileCmd{
      "profile", "Manage desktop profiles", {}, {}, {}, {}, kProfileSubcommands, false,
  };

} // namespace noctalia::cli
