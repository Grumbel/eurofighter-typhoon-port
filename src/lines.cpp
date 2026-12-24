// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "lines.hpp"

#include <SDL3/SDL_stdinc.h>

#include <cmath>
#include <map>

namespace typhoon {

namespace {

// Strokes on a grid of 3 columns and 5 rows, from the top left
std::map<char, std::string> const GLYPHS{
  {'0', "0020 2024 2404 0400"}, {'1', "1014"}, {'2', "0020 2022 2202 0204 0424"},
  {'3', "0020 2024 2404 0222"}, {'4', "0002 0222 2024"}, {'5', "2000 0002 0222 2224 2404"},
  {'6', "2000 0004 0424 2422 2202"}, {'7', "0020 2014"}, {'8', "0020 2024 2404 0400 0222"},
  {'9', "2202 0200 0020 2024 2404"}, {'-', "0222"}, {'.', "1314"}, {'%', "2004 0001 2324"}, {':', "1011 1314"},
  {'A', "0401 0110 1021 2124 0222"}, {'B', "0004 0010 1021 2112 0212 1223 2314 1404"}, {'C', "2000 0004 0424"},
  {'D', "0004 0010 1021 2123 2314 1404"}, {'E', "2000 0004 0424 0212"}, {'F', "2000 0004 0212"},
  {'G', "2000 0004 0424 2422 2212"}, {'H', "0004 2024 0222"}, {'I', "1014"}, {'J', "2024 2404 0403"},
  {'K', "0004 2002 0224"}, {'L', "0004 0424"}, {'M', "0400 0012 1220 2024"}, {'N', "0400 0024 2420"},
  {'O', "0020 2024 2404 0400"}, {'P', "0400 0020 2022 2202"}, {'Q', "0020 2024 2404 0400 1324"},
  {'R', "0400 0020 2022 2202 1224"}, {'S', "2000 0002 0222 2224 2404"}, {'T', "0020 1014"},
  {'U', "0004 0424 2420"}, {'V', "0014 1420"}, {'W', "0004 0412 1224 2420"}, {'X', "0024 2004"},
  {'Y', "0012 2012 1214"}, {'Z', "0020 2004 0424"}};

} // namespace

void Lines::line(Point a, Point b)
{
  m_points.push_back(a);
  m_points.push_back(b);
}

void Lines::circle(Point center, float radius)
{
  constexpr int COUNT = 16;
  auto const point = [&](int i) {
    float const angle = static_cast<float>(i) * 2 * SDL_PI_F / COUNT;
    return Point{center[0] + radius * std::cos(angle), center[1] + radius * std::sin(angle)};
  };
  for (int i = 0; i < COUNT; ++i) { line(point(i), point(i + 1)); }
}

void Lines::text(Point position, std::string const& string, float height, float align)
{
  float const unit = height / 4;
  float x = position[0] - align * (static_cast<float>(string.size()) * 3 - 1) * unit;
  for (char const c : string) {
    if (auto const it = GLYPHS.find(c); it != GLYPHS.end()) {
      for (std::size_t i = 0; i + 3 < it->second.size(); i += 5) {
        auto const point = [&](std::size_t k) {
          return Point{x + static_cast<float>(it->second[k] - '0') * unit, position[1] + static_cast<float>(it->second[k + 1] - '0') * unit};
        };
        line(point(i), point(i + 2));
      }
    }
    x += 3 * unit;
  }
}

} // namespace typhoon
