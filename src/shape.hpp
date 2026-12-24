// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "archive.hpp"

namespace typhoon {

struct Vec3
{
  float x = 0, y = 0, z = 0;
};

/// The coordinate system is left-handed: x right, y up, z forward. Units are
/// meters, except for the cutscenes in scenes\, which use centimeters.
struct Vertex
{
  Vec3 position;
  Vec3 normal;
  std::uint32_t diffuse = 0xffffffff; ///< 0xAARRGGBB
  std::array<float, 2> uv{}; ///< from the top left of the image
  std::array<float, 2> uv2{};
};

/// Triangles that share a material, indices are relative to the vertex buffer
/// (in the file: to the first vertex of the submesh).
struct Submesh
{
  std::uint32_t material;
  std::vector<std::uint16_t> indices;
};

struct VertexBuffer
{
  std::uint32_t fvf; ///< Direct3D flexible vertex format
  std::vector<Vertex> vertices;
  std::vector<Submesh> submeshes;
};

/// *.fvf, the compiled form of *.bmf, which is what all other files refer to.
struct Mesh
{
  Vec3 box_min, box_max;
  Vec3 center;
  float radius_squared = 0;
  std::vector<std::string> materials;
  std::vector<VertexBuffer> buffers;

  std::size_t triangle_count() const;
};

Mesh parse_mesh(Bytes data);

/// mats\*
struct Material
{
  std::array<float, 4> diffuse{1, 1, 1, 1};
  std::array<float, 4> emissive{};
  std::uint32_t flags = 0;
  std::vector<std::string> textures; ///< one per texture stage, without path

  /// How a second texture is combined with the first one
  enum class Combine { none, add, modulate, modulate2x, blend };
  Combine combine = Combine::none;
  std::vector<std::array<float, 2>> scroll; ///< movement of each texture

  static constexpr std::uint32_t FLAG_UNLIT = 0x4;
  static constexpr std::uint32_t FLAG_NO_FOG = 0x10;
  static constexpr std::uint32_t FLAG_ADDITIVE = 0x20; ///< add to the background
  static constexpr std::uint32_t FLAG_BLEND = 0x40; ///< usual alpha blending
  static constexpr std::uint32_t FLAG_SPECULAR = 0x100;
  static constexpr std::uint32_t FLAG_NO_DEPTH_WRITE = 0x200;
  static constexpr std::uint32_t FLAG_ALPHA = 0x400; ///< use the alpha of the diffuse color
  static constexpr std::uint32_t FLAG_GLOW = 0x800; ///< the color goes into emissive

  bool lit() const { return (flags & (FLAG_UNLIT | FLAG_GLOW)) == 0; }
  bool additive() const { return (flags & FLAG_ADDITIVE) != 0; }
  float alpha() const { return (flags & FLAG_ALPHA) ? diffuse[3] : 1.0f; }
};

Material parse_material(Bytes data);

/// *.dmf, a list of meshes for different distances
struct LodModel
{
  struct Level
  {
    std::string mesh; ///< file name ending in .bmf, empty for nothing
    float distance; ///< the level is used from this distance on
  };
  std::string name;
  std::vector<Level> levels;
};

LodModel parse_dmf(Bytes data);

/// *.hmf, a tree of *.dmf models
struct Hierarchy
{
  struct Node
  {
    std::string name;
    std::string model; ///< file name ending in .dmf
    int parent; ///< index of the parent, -1 for the root
    Vec3 translation; ///< relative to the parent, always in centimeters
  };
  std::vector<Node> nodes; ///< in file order
};

Hierarchy parse_hmf(Bytes data);

/// *.ani, one list of keyframes for each animated node of a hierarchy
struct Animation
{
  struct Frame
  {
    std::array<float, 9> rotation; ///< row vectors, as in Direct3D
    Vec3 translation;
  };
  struct Track
  {
    std::string node;
    std::vector<Frame> frames;
  };
  std::string name;
  std::vector<Track> tracks;
};

Animation parse_ani(Bytes data);

/// *.dem, height map of a terrain tile
struct HeightMap
{
  std::uint32_t width, height;
  float cell_width, cell_height;
  std::vector<std::uint16_t> samples; ///< raw values
};

HeightMap parse_dem(Bytes data);

} // namespace typhoon
