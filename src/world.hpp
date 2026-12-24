// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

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

  /// Path of the mesh, whether it exists or not
  std::string tile_path(int column, int row) const;

  /// The part of the tile below ground models, which is not in the tile itself
  std::string infill_path(int column, int row) const;

  void parse_world(Bytes data);
  void parse_environment(Bytes data);
};

/// Path of a .wld file, which is in BASE\scripts\NAME\.
World load_world(Archive const& archive, std::string const& path);

} // namespace typhoon
