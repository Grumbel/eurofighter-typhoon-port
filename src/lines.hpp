// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <array>
#include <string>
#include <vector>

namespace typhoon {

/// Text and symbols out of lines, for Renderer::draw_lines()
class Lines
{
public:
  using Point = std::array<float, 2>;

  void line(Point a, Point b);
  void circle(Point center, float radius);

  /// Upper case only. Align is 0 for left, 0.5 for centered, 1 for right.
  void text(Point position, std::string const& string, float height, float align = 0);

  std::vector<Point> const& points() const { return m_points; }

private:
  std::vector<Point> m_points;
};

} // namespace typhoon
