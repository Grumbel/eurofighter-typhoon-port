// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <map>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include "archive.hpp"
#include "image.hpp"
#include "shape.hpp"

namespace typhoon {

/// A model with everything it refers to, except for the materials of the game
struct Model
{
  struct Level
  {
    std::shared_ptr<Mesh const> mesh; ///< null for nothing
    float distance;
  };
  struct Node
  {
    std::string name;
    int parent;
    Vec3 translation;
    std::vector<Level> levels;
    std::array<float, 9> rotation{1, 0, 0, 0, 1, 0, 0, 0, 1}; ///< of the rest pose
  };

  std::string path;
  std::string base; ///< directory that contains bmf\, mats\ and textures\.
  float scale = 1; ///< from the units of translations to those of meshes
  std::vector<Node> nodes;
  std::vector<std::string> missing; ///< files that could not be loaded

  /// Only for models that are not from the game, their textures are paths of files
  std::map<std::string, Material> materials;

  /// All distances at which some part changes, starting with 0
  std::vector<float> distances() const;

  /// Mesh to use for the given distance in meters, may be null
  Mesh const* mesh(std::size_t node, float distance) const;
};

struct NodeTransform
{
  std::array<float, 9> rotation{1, 0, 0, 0, 1, 0, 0, 0, 1}; ///< row vectors
  Vec3 translation;

  Vec3 rotate(Vec3 v) const;
  Vec3 apply(Vec3 v) const;
};

/// World transform of all nodes. Frame counts from zero, animation may be null.
std::vector<NodeTransform> pose(Model const& model, Animation const* animation, std::size_t frame);

/// Move the nodes of the model to a position between the start (0) and the end
/// (1) of the animation. Animations of different nodes can be combined.
void apply(Model& model, Animation const& animation, double position);

class ModelLoader
{
public:
  explicit ModelLoader(Archive const& archive);

  /// Path of a .hmf, .dmf or .fvf file
  Model load(std::string const& path) const;

  std::optional<Material> material(std::string const& base, std::string const& name) const;
  std::optional<Image> texture(std::string const& base, std::string const& name) const;

  /// Animations that move at least one node of the model
  std::vector<Animation> animations(Model const& model) const;

private:
  void set_rest_pose(Model& model) const;
  std::optional<Bytes> find(std::string const& base, std::string const& file) const;

  Archive const& m_archive;
  std::unordered_map<std::string, std::string> m_fallback; ///< "mats\name" to full path
};

} // namespace typhoon
