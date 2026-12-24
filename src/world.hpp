// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <array>
#include <string>
#include <vector>

#include "archive.hpp"
#include "shape.hpp"

namespace typhoon {

/// Terrain tiles and the objects on them. X is east, Z is north, in meters.
struct World
{
  struct Object
  {
    std::string model; ///< file name of a .hmf
    float scale; ///< from the units of translations in the .hmf to meters
    double x, y, z; ///< y is above sea level
    bool ground; ///< lies flat on the terrain: airfields, towns and fields
    float heading; ///< in radians, clockwise when seen from above
  };
  struct Cloud
  {
    std::string mesh; ///< path
    double x, y, z;
    float scale; ///< horizontally
  };
  struct Runway
  {
    std::string airfield;
    double x, z; ///< center
    double length, width;
    double heading; ///< in radians, clockwise from north
  };

  using Color = std::array<float, 3>; ///< 0 to 1

  /// Sky, light and clouds, from a .atm file and the files it refers to
  struct Weather
  {
    std::string name;
    float fog_start = 0, fog_end = 0; ///< distance in meters
    std::string cover; ///< mesh of a closed layer of clouds, one per tile
    double cover_height = 0;
    std::vector<Cloud> clouds; ///< below the cover

    /// Color for each hour of the day, for the light, the fog and the clouds
    std::array<Color, 24> below; ///< when the camera is below the cover
    std::array<Color, 24> above;

    /// Color at a time of the day in hours
    Color color(double hour, bool above_cover) const;
  };
  struct Place
  {
    std::string name;
    double x, z;
  };

  std::string base; ///< directory such as worlds\ice\.
  std::string prefix; ///< of the names of tiles
  std::string default_tile; ///< used where there is no other, i.e. the sea
  int columns = 0, rows = 0;
  double tile_width = 0, tile_depth = 0;
  std::vector<std::string> environments;
  std::vector<Object> objects;
  std::vector<Place> places;
  std::vector<Weather> weathers;
  std::vector<Runway> runways;

  /// Path of the mesh, whether it exists or not
  std::string tile_path(int column, int row) const;

  /// The part of the tile below ground models, which is not in the tile itself
  std::string infill_path(int column, int row) const;

  void parse_world(Bytes data);
  void parse_environment(Bytes data);

  /// campaign\airbase.dat, needs the places from the environments
  void parse_airbases(Bytes data);

  /// Read a .atm file and what it refers to
  Weather load_weather(Archive const& archive, std::string const& path) const;

private:
  void load_clouds(Weather& weather, Archive const& archive, std::string const& path) const;
};

/// Path of a .wld file, which is in BASE\scripts\NAME\.
World load_world(Archive const& archive, std::string const& path);

} // namespace typhoon
