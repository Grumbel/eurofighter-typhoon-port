// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "world.hpp"

#include <algorithm>
#include <format>
#include <numbers>
#include <sstream>
#include <stdexcept>

namespace typhoon {

namespace {

/// Words of each line, commas and quotes count as space
template<typename Function>
void for_each_line(Bytes data, Function function)
{
  std::istringstream lines(std::string(data.begin(), data.end()));
  for (std::string line; std::getline(lines, line);) {
    line.resize(std::min({line.size(), line.find(';'), line.find("//")}));
    std::replace_if(line.begin(), line.end(), [](char c) { return c == ',' || c == '"'; }, ' ');
    std::istringstream words(line);
    std::vector<std::string> tokens;
    for (std::string word; words >> word;) { tokens.push_back(word); }
    if (!tokens.empty()) { function(tokens); }
  }
}

double number(std::vector<std::string> const& tokens, std::size_t index)
{
  if (index >= tokens.size()) { throw std::runtime_error("incomplete line: " + tokens[0]); }
  try {
    return std::stod(tokens[index]);
  } catch (std::logic_error const&) {
    throw std::runtime_error("not a number: " + tokens[index]);
  }
}

} // namespace

std::string World::tile_path(int column, int row) const
{
  return std::format("{}bmf\\{}{:04}.fvf", base, prefix, row * columns + column);
}

std::string World::infill_path(int column, int row) const
{
  return std::format("{}bmf\\burn{:04}.fvf", base, row * columns + column);
}

void World::parse_world(Bytes data)
{
  for_each_line(data, [&](std::vector<std::string> const& tokens) {
    std::string const& key = tokens[0];
    if (key == "LANDSCAPE") {
      columns = static_cast<int>(number(tokens, 3));
      rows = static_cast<int>(number(tokens, 4));
      tile_width = number(tokens, 5);
      tile_depth = number(tokens, 6);
      prefix = normalize_path(tokens[2]);
    } else if (key == "DEFAULT_TILE" && tokens.size() > 1) {
      std::string const name = normalize_path(tokens[1]);
      default_tile = base + "bmf\\" + name.substr(0, name.rfind('.')) + ".fvf";
    } else if (key == "ENV" && tokens.size() > 1) {
      environments.push_back(normalize_path(tokens[1]));
    }
  });
  if (columns <= 0 || rows <= 0 || tile_width <= 0 || tile_depth <= 0) { throw std::runtime_error("world without landscape"); }
}

void World::parse_environment(Bytes data)
{
  // ADDOBJ model SCALE s AT x y z ROT x y z NAME name INDEX i GROUP name INDEX i
  // START_GROUP name number AT x z
  for_each_line(data, [&](std::vector<std::string> const& tokens) {
    if (tokens[0] == "ADDOBJ") {
      double const turn = 2 * std::numbers::pi / 65536;
      double const heading = number(tokens, 10) * turn;
      objects.push_back({normalize_path(tokens[1]), static_cast<float>(number(tokens, 3)),
                         number(tokens, 5), number(tokens, 6), number(tokens, 7),
                         number(tokens, 3) == 1, static_cast<float>(heading)});
    } else if (tokens[0] == "START_GROUP") {
      double const x = number(tokens, 4), z = number(tokens, 5);
      places.push_back({tokens[1], x, z});
    }
  });
}

World load_world(Archive const& archive, std::string const& path)
{
  std::string const file = normalize_path(path);
  auto const data = archive.read(file);
  if (!data) { throw std::runtime_error("file not found: " + file); }
  std::size_t const scripts = file.find("scripts\\");
  if (scripts == std::string::npos) { throw std::runtime_error("not inside of a world: " + file); }

  World world;
  world.base = file.substr(0, scripts);
  world.parse_world(*data);
  for (auto const& name : world.environments) {
    auto const environment = archive.read(world.base + "environments\\" + name + ".env");
    if (!environment) { throw std::runtime_error("environment not found: " + name); }
    world.parse_environment(*environment);
  }
  return world;
}

} // namespace typhoon
