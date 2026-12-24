// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "flight.hpp"

namespace typhoon {

/// From the axes of a to those that a is given in, and back
inline Vector to_outer(Attitude const& a, Vector const& v) { return a.right * v.x + a.up * v.y + a.forward * v.z; }
inline Vector to_inner(Attitude const& a, Vector const& v) { return {dot(a.right, v), dot(a.up, v), dot(a.forward, v)}; }
inline Attitude to_outer(Attitude const& a, Attitude const& b)
{
  return {to_outer(a, b.right), to_outer(a, b.up), to_outer(a, b.forward)};
}
inline Attitude to_inner(Attitude const& a, Attitude const& b)
{
  return {to_inner(a, b.right), to_inner(a, b.up), to_inner(a, b.forward)};
}

/// OpenXR is right-handed, Z points backwards
inline Vector from_openxr(double x, double y, double z) { return {x, y, -z}; }

/// From a unit quaternion
inline Attitude from_openxr(double x, double y, double z, double w)
{
  return {from_openxr(1 - 2 * (y * y + z * z), 2 * (x * y + z * w), 2 * (x * z - y * w)),
          from_openxr(2 * (x * y - z * w), 1 - 2 * (x * x + z * z), 2 * (y * z + x * w)),
          from_openxr(-2 * (x * z + y * w), -2 * (y * z - x * w), -(1 - 2 * (x * x + y * y)))};
}

} // namespace typhoon
