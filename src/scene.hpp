// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include "flight.hpp"
#include "model.hpp"
#include "render.hpp"
#include "world.hpp"

namespace typhoon {

/// A model that is ready to be drawn, in its rest pose
struct Shape
{
  Model model;
  std::unique_ptr<Renderable> renderable;
  std::vector<NodeTransform> pose;
  float radius = 0;
};

struct Camera
{
  static constexpr float FOV = SDL_PI_F / 3; ///< vertical

  Vector position;
  Vector right{1, 0, 0}, up{0, 1, 0}, forward{0, 0, 1};
  std::optional<Frustum> own_frustum = {}; ///< for headsets, instead of FOV

  Frustum frustum(int width, int height) const;

  /// For things relative to the position of the camera
  Matrix view_projection(int width, int height, float near, float far) const;
};

/// Places a model with its origin at the offset
Matrix to_matrix(Attitude const& attitude, Vector const& offset);

/// Draws the world with all objects, clouds and the sky
class Scene
{
public:
  /// Path of a .wld file. The renderer has to exist longer than the scene.
  Scene(Archive const& archive, std::string const& path, Renderer& renderer);

  World const& world() const { return m_world; }
  World::Weather const& weather() const { return m_world.weathers[m_weather]; }
  void set_weather(std::string const& name);
  void next_weather() { m_weather = (m_weather + 1) % m_world.weathers.size(); }

  Surface ground(double x, double z);
  void draw(Camera const& camera, int width, int height);

  /// Something that moves, updated from outside
  struct Mover
  {
    Shape const* shape;
    Vector position;
    Attitude attitude;
    bool standing = false; ///< on the ground, which never gets too close for draw()
  };
  std::vector<Mover> movers;

  /// Movers that are closer than this are left out by draw(), because it cannot
  /// show things right in front of the camera. Call draw_near() after it.
  static constexpr double NEAR = 1000;
  void draw_near(Camera const& camera, int width, int height);

  /// What draw() has used
  Matrix const& view_projection() const { return m_view_projection; }
  float near_plane() const { return m_near; }

  std::unique_ptr<Shape> make_shape(Model model);

  /// The scale is from the units of translations to meters
  Shape const* load(std::string const& path, float scale);
  ModelLoader const& loader() const { return m_loader; }
  TextureCache& textures() { return m_textures; }

  float range = 0; ///< how far to see in meters
  double closest = 1e9; ///< distance from the camera to standing movers
  double hour = 12;
  bool show_objects = true, show_clouds = true, wireframe = false;

private:
  struct Instance
  {
    Shape const* shape;
    std::vector<Matrix> nodes;
    double distance;
    bool on_ground;
    bool cloud;
  };

  Shape const* tile(int column, int row);
  Shape const* infill(int column, int row);
  bool on_ground_model(double x, double z) const;
  void add(std::vector<Instance>& instances, Camera const& camera, Shape const* shape, Vector const& position,
           Attitude const& attitude, bool on_ground, bool cloud = false, float scale = 1) const;
  void draw(Instance const& instance, bool blended);

  Archive const& m_archive;
  ModelLoader m_loader;
  World m_world;
  Renderer& m_renderer;
  TextureCache m_textures;
  std::unordered_map<std::string, std::unique_ptr<Shape>> m_shapes;
  std::vector<Shape const*> m_objects; ///< same order as in the world, may be null
  std::size_t m_weather = 0;
  Matrix m_view_projection{};
  float m_near = 1;
  Renderer::Color m_color{}; ///< of the light and the fog
};

} // namespace typhoon
