// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "world.hpp"

#include "image.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <numbers>
#include <sstream>
#include <stdexcept>

namespace typhoon {

namespace {

constexpr double FOOT = 0.3048;

/// Meters per step of gray in the height maps of clouds
constexpr double CLOUD_HEIGHT = 100 * FOOT;

/// Scripts name the source files of meshes
std::string mesh_path(std::string const& base, std::string const& name)
{
  std::string const file = normalize_path(name);
  return base + "bmf\\" + file.substr(0, file.rfind('.')) + ".fvf";
}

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

void World::parse_airbases(Bytes data)
{
  // AIRBASE_TYPE name
  // RUNWAY x z length width heading connections...
  Place const* place = nullptr;
  for_each_line(data, [&](std::vector<std::string> const& tokens) {
    if (tokens[0] == "AIRBASE_TYPE" && tokens.size() > 1) {
      std::string const name = normalize_path("_AF_" + tokens[1]);
      auto const it = std::find_if(places.begin(), places.end(), [&](auto const& p) { return normalize_path(p.name) == name; });
      place = it == places.end() ? nullptr : &*it;
    } else if (tokens[0] == "RUNWAY" && place) {
      runways.push_back({place->name.substr(4), place->x + number(tokens, 1), place->z + number(tokens, 2),
                         number(tokens, 3), number(tokens, 4), number(tokens, 5) * 2 * std::numbers::pi / 65536});
    }
  });
}

World::Color World::Weather::color(double hour, bool above_cover) const
{
  auto const& table = above_cover ? above : below;
  double const wrapped = hour - std::floor(hour / 24) * 24;
  std::size_t const index = std::min<std::size_t>(static_cast<std::size_t>(wrapped), 23);
  float const t = static_cast<float>(wrapped - static_cast<double>(index));
  Color result{};
  for (std::size_t i = 0; i < 3; ++i) { result[i] = std::lerp(table[index][i], table[(index + 1) % 24][i], t); }
  return result;
}

World::Weather World::load_weather(Archive const& archive, std::string const& path) const
{
  std::string const file = normalize_path(path);
  auto const data = archive.read(file);
  if (!data) { throw std::runtime_error("file not found: " + file); }

  Weather weather;
  std::size_t const name = file.rfind('\\') + 1;
  weather.name = file.substr(name, file.rfind('.') - name);
  weather.below.fill({1, 1, 1});
  weather.above.fill({1, 1, 1});
  // Values can be separated by a comma without any spaces
  std::vector<std::uint8_t> text(data->begin(), data->end());
  std::replace(text.begin(), text.end(), std::uint8_t{','}, std::uint8_t{' '});
  for_each_line(text, [&](std::vector<std::string> const& tokens) {
    if (tokens[0] == "FOG_RANGE") {
      weather.fog_start = static_cast<float>(number(tokens, 1));
      weather.fog_end = static_cast<float>(number(tokens, 2));
    } else if (tokens[0] == "CLOUDTILE") {
      weather.cover = mesh_path(base, tokens.at(1));
      weather.cover_height = number(tokens, 2) * FOOT;
    } else if (tokens[0] == "CLOUDDEF") {
      load_clouds(weather, archive, file.substr(0, name) + tokens.at(1));
    }
    // FOG_COLOUR is replaced by the color of the hour, the game does not know SKY_*
  });
  return weather;
}

void World::load_clouds(Weather& weather, Archive const& archive, std::string const& path) const
{
  std::string const file = normalize_path(path);
  std::string const directory = file.substr(0, file.rfind('\\') + 1);
  auto const data = archive.read(file);
  if (!data) { throw std::runtime_error("file not found: " + file); }

  struct Kind { std::string mesh; std::array<double, 3> color; };
  std::vector<Image> maps, heights;
  std::vector<Kind> kinds;
  std::string tod;
  for_each_line(*data, [&](std::vector<std::string> const& tokens) {
    if (tokens.size() == 2 && (tokens[0] == "CLOUDMAP" || tokens[0] == "HEIGHTMAP")) {
      auto const image = archive.read(directory + normalize_path(tokens[1]));
      if (!image) { throw std::runtime_error("file not found: " + directory + tokens[1]); }
      (tokens[0] == "CLOUDMAP" ? maps : heights).push_back(parse_bmp(*image));
    } else if (tokens[0] == "CLOUDTOD") {
      tod = normalize_path(tokens.at(1));
    } else if (tokens[0] == "CLOUD") {
      kinds.push_back({mesh_path(base, tokens.at(1)),
                       {number(tokens, 2), number(tokens, 3), number(tokens, 4)}});
    }
  });

  for (auto const& [suffix, table] : {std::pair{"_bot.raw", &weather.below}, std::pair{"_top.raw", &weather.above}}) {
    if (tod.empty()) { break; }
    auto const colors = archive.read(directory + tod + suffix);
    if (!colors) { continue; }
    if (colors->size() < 72) { throw std::runtime_error("file too short: " + directory + tod + suffix); }
    for (std::size_t i = 0; i < 72; ++i) { (*table)[i / 3][i % 3] = static_cast<float>((*colors)[i]) / 255; }
  }

  // One pixel per tile, the color is the kind of cloud. Black is none.
  for (std::size_t layer = 0; layer < std::min(maps.size(), heights.size()); ++layer) {
    Image const& map = maps[layer];
    if (map.width != heights[layer].width || map.height != heights[layer].height) { throw std::runtime_error("cloud maps differ in size"); }
    for (std::uint32_t y = 0; y < map.height; ++y) {
      for (std::uint32_t x = 0; x < map.width; ++x) {
        std::size_t const pixel = (std::size_t{y} * map.width + x) * 4;
        for (auto const& kind : kinds) {
          if (map.rgba[pixel] != kind.color[0] || map.rgba[pixel + 1] != kind.color[1] || map.rgba[pixel + 2] != kind.color[2]) { continue; }
          // North is at the top of the image
          weather.clouds.push_back({kind.mesh, (x + 0.5) * tile_width, heights[layer].rgba[pixel] * CLOUD_HEIGHT,
                            (map.height - y - 0.5) * tile_depth, layer == 0 ? 3.0f : 5.0f});
        }
      }
    }
  }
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
  if (auto const airbases = archive.read("campaign\\airbase.dat")) { world.parse_airbases(*airbases); }
  for (std::string const name : {"clear", "cloudy"}) {
    std::string const weather = file.substr(0, file.rfind('\\') + 1) + name + ".atm";
    if (archive.find(weather)) { world.weathers.push_back(world.load_weather(archive, weather)); }
  }
  return world;
}

} // namespace typhoon
