#pragma once

// Global pointer position in compositor layout coordinates (logical pixels).
// Backends that cannot query it return std::nullopt; callers must not assume it.
struct PointerPosition {
  double x = 0.0;
  double y = 0.0;
};
