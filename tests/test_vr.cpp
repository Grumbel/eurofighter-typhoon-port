// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include <cmath>
#include <iostream>
#include <numbers>

#include "vr_math.hpp"

using namespace typhoon;

namespace {

int failures = 0;

#define CHECK(condition) \
  do { if (!(condition)) { std::cerr << __LINE__ << ": " #condition "\n"; ++failures; } } while (false)

bool same(Vector const& a, Vector const& b) { return length(a - b) < 1e-9; }
bool same(Attitude const& a, Attitude const& b) { return same(a.right, b.right) && same(a.up, b.up) && same(a.forward, b.forward); }

/// Around the axes of OpenXR, counterclockwise
Attitude turned(double x, double y, double z, double angle)
{
  double const s = std::sin(angle / 2);
  return from_openxr(x * s, y * s, z * s, std::cos(angle / 2));
}

} // namespace

int main()
{
  double const angle = 0.3;
  CHECK(same(from_openxr(0, 0, 0, 1), Attitude{}));
  CHECK(same(from_openxr(1, 2, -3), Vector{1, 2, 3}));
  // Left, up, and the right side up
  CHECK(same(turned(0, 1, 0, angle), Attitude::from_angles(-angle, 0)));
  CHECK(same(turned(1, 0, 0, angle), Attitude::from_angles(0, angle)));
  Attitude rolled;
  rolled.rotate(0, -angle, 0);
  CHECK(same(turned(0, 0, 1, angle), rolled));

  // A head that looks 0.2 further to the right than the seat
  Attitude const seat = Attitude::from_angles(1.1, 0), head = Attitude::from_angles(1.3, 0.4);
  Attitude const relative = to_inner(seat, head);
  CHECK(same(relative, Attitude::from_angles(0.2, 0.4)));
  CHECK(same(to_outer(seat, relative), head));
  CHECK(same(to_outer(seat, to_inner(seat, Vector{1, 2, 3})), Vector{1, 2, 3}));
  CHECK(same(to_inner(Attitude::from_angles(std::numbers::pi / 2, 0), Vector{5, 0, 0}), Vector{0, 0, 5}));

  if (failures == 0) { std::cout << "all tests passed\n"; }
  return failures == 0 ? 0 : 1;
}
