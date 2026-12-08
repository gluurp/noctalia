#pragma once

#include "config/config_types.h"

#include <array>
#include <string_view>

// Every surface that can carry its own corner roundness. `id` is both the TOML table name under
// `[shell.corner_overrides]` and the key of the shared `Style::cornerScaleSource`.
struct CornerOverrideSurface {
  std::string_view id;
  SurfaceCornerOverride CornerOverridesConfig::* member;
};

inline constexpr std::array<CornerOverrideSurface, 12> kCornerOverrideSurfaces{{
    {"notification", &CornerOverridesConfig::notification},
    {"osd", &CornerOverridesConfig::osd},
    {"settings", &CornerOverridesConfig::settings},
    {"control_center", &CornerOverridesConfig::controlCenter},
    {"panels", &CornerOverridesConfig::panels},
    {"dock", &CornerOverridesConfig::dock},
    {"tooltip", &CornerOverridesConfig::tooltip},
    {"menus", &CornerOverridesConfig::menus},
    {"dialogs", &CornerOverridesConfig::dialogs},
    {"lockscreen", &CornerOverridesConfig::lockscreen},
    {"desktop", &CornerOverridesConfig::desktop},
    {"switcher", &CornerOverridesConfig::switcher},
}};
