// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "scene.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <optional>
#include <stdexcept>

namespace typhoon {

Matrix to_matrix(Attitude const& attitude, Vector const& offset)
{
  auto const f = [](double value) { return static_cast<float>(value); };
  auto const& [right, up, forward] = attitude;
  return {f(right.x), f(right.y), f(right.z), 0, f(up.x), f(up.y), f(up.z), 0,
          f(forward.x), f(forward.y), f(forward.z), 0, f(offset.x), f(offset.y), f(offset.z), 1};
}

Matrix Camera::view_projection(int width, int height, float near, float far) const
{
  auto const f = [](double value) { return static_cast<float>(value); };
  Matrix const rotate{f(right.x), f(up.x), f(forward.x), 0, f(right.y), f(up.y), f(forward.y), 0,
                      f(right.z), f(up.z), f(forward.z), 0, 0, 0, 0, 1};
  return rotate * perspective(frustum(width, height), near, far);
}

Frustum Camera::frustum(int width, int height) const
{
  if (own_frustum) { return *own_frustum; }
  float const y = std::tan(FOV / 2), x = y * static_cast<float>(width) / static_cast<float>(std::max(height, 1));
  return {-x, x, -y, y};
}

Scene::Scene(Archive const& archive, std::string const& path, Renderer& renderer) :
  m_archive(archive),
  m_loader(archive),
  m_world(load_world(archive, path)),
  m_renderer(renderer),
  m_textures(m_loader)
{
  std::unordered_map<std::string, std::string> files;
  for (auto const& [name, hash] : archive.paths()) {
    if (name.ends_with(".hmf")) { files.emplace(name.substr(name.rfind('\\') + 1), name); }
  }
  for (auto const& object : m_world.objects) {
    auto const it = files.find(object.model);
    m_objects.push_back(it == files.end() ? nullptr : load(it->second, object.scale));
  }
  if (m_world.weathers.empty()) { m_world.weathers.push_back({"none", 12000, 39000, {}, 0, {}, {}, {}}); }
  range = weather().fog_end;
}

void Scene::set_weather(std::string const& name)
{
  auto const it = std::find_if(m_world.weathers.begin(), m_world.weathers.end(), [&](auto const& w) { return w.name == name; });
  if (it == m_world.weathers.end()) { throw std::runtime_error("weather not found: " + name); }
  m_weather = static_cast<std::size_t>(it - m_world.weathers.begin());
}

std::unique_ptr<Shape> Scene::make_shape(Model model)
{
  auto shape = std::make_unique<Shape>();
  shape->model = std::move(model);
  shape->pose = typhoon::pose(shape->model, nullptr, 0);
  shape->renderable = std::make_unique<Renderable>(m_loader, m_textures, shape->model);
  for (std::size_t i = 0; i < shape->model.nodes.size(); ++i) {
    for (auto const& level : shape->model.nodes[i].levels) {
      if (!level.mesh) { continue; }
      for (auto const& buffer : level.mesh->buffers) {
        for (auto const& vertex : buffer.vertices) {
          Vec3 const p = shape->pose[i].apply(vertex.position);
          shape->radius = std::max(shape->radius, std::hypot(p.x, p.y, p.z));
        }
      }
    }
  }
  return shape;
}

Shape const* Scene::load(std::string const& path, float scale)
{
  auto const [it, is_new] = m_shapes.try_emplace(std::format("{} {}", path, scale));
  if (is_new) {
    Model model = m_loader.load(path);
    model.scale = scale;
    it->second = make_shape(std::move(model));
  }
  return it->second.get();
}

/// Null for the sea outside of the map
Shape const* Scene::tile(int column, int row)
{
  if (column >= 0 && row >= 0 && column < m_world.columns && row < m_world.rows) {
    std::string const path = m_world.tile_path(column, row);
    if (m_archive.find(path)) { return load(path, 1); }
  }
  return m_archive.find(m_world.default_tile) ? load(m_world.default_tile, 1) : nullptr;
}

/// Null for tiles without any ground models
Shape const* Scene::infill(int column, int row)
{
  if (column < 0 || row < 0 || column >= m_world.columns || row >= m_world.rows) { return nullptr; }
  std::string const path = m_world.infill_path(column, row);
  return m_archive.find(path) ? load(path, 1) : nullptr;
}

/// Look for the triangle of a mesh above or below a point
static std::optional<Surface> find_surface(Mesh const& mesh, float px, float pz)
{
  for (auto const& buffer : mesh.buffers) {
    for (auto const& submesh : buffer.submeshes) {
      for (std::size_t i = 0; i + 2 < submesh.indices.size(); i += 3) {
        Vec3 const a = buffer.vertices[submesh.indices[i]].position;
        Vec3 const b = buffer.vertices[submesh.indices[i + 1]].position;
        Vec3 const c = buffer.vertices[submesh.indices[i + 2]].position;
        float const area = (b.z - c.z) * (a.x - c.x) + (c.x - b.x) * (a.z - c.z);
        if (std::abs(area) < 1e-3f) { continue; }
        float const u = ((b.z - c.z) * (px - c.x) + (c.x - b.x) * (pz - c.z)) / area;
        float const v = ((c.z - a.z) * (px - c.x) + (a.x - c.x) * (pz - c.z)) / area;
        if (u < 0 || v < 0 || u + v > 1) { continue; }
        // Slopes in the direction of X and Z
        double const dx = ((b.z - c.z) * (a.y - c.y) + (c.z - a.z) * (b.y - c.y)) / area;
        double const dz = ((c.x - b.x) * (a.y - c.y) + (a.x - c.x) * (b.y - c.y)) / area;
        std::string const material = submesh.material < mesh.materials.size() ? normalize_path(mesh.materials[submesh.material]) : "";
        return Surface{u * a.y + v * b.y + (1 - u - v) * c.y, normalize({-dx, 1, -dz}),
                       material.starts_with("sea") || material.starts_with("lake")};
      }
    }
  }
  return std::nullopt;
}

Surface Scene::ground(double x, double z)
{
  int const column = static_cast<int>(std::floor(x / m_world.tile_width));
  int const row = static_cast<int>(std::floor(z / m_world.tile_depth));
  float const px = static_cast<float>(x - (column + 0.5) * m_world.tile_width);
  float const pz = static_cast<float>(z - (row + 0.5) * m_world.tile_depth);
  Surface result{0, {0, 1, 0}, true};
  for (Shape const* shape : {tile(column, row), infill(column, row)}) {
    if (!shape) { continue; }
    if (auto const found = find_surface(*shape->model.mesh(0, 0), px, pz)) {
      result = *found;
      break;
    }
  }
  if (result.water && on_ground_model(x, z)) { result.water = false; }
  return result;
}

/// Some airfields and towns are partly built on water
bool Scene::on_ground_model(double x, double z) const
{
  for (std::size_t i = 0; i < m_objects.size(); ++i) {
    auto const& object = m_world.objects[i];
    if (!object.ground || !m_objects[i] || std::hypot(object.x - x, object.z - z) > m_objects[i]->radius) { continue; }
    double const c = std::cos(object.heading), s = std::sin(object.heading), dx = x - object.x, dz = z - object.z;
    Shape const& shape = *m_objects[i];
    for (std::size_t node = 0; node < shape.model.nodes.size(); ++node) {
      Mesh const* mesh = shape.model.mesh(node, 0);
      Vec3 const& origin = shape.pose[node].translation;
      if (mesh && find_surface(*mesh, static_cast<float>(dx * c - dz * s) - origin.x, static_cast<float>(dx * s + dz * c) - origin.z)) { return true; }
    }
  }
  return false;
}

/// Add the shape unless it is too far away or behind the camera
void Scene::add(std::vector<Instance>& instances, Camera const& camera, Shape const* shape, Vector const& position,
                Attitude const& attitude, bool on_ground, bool cloud, float scale) const
{
  Vector const offset = position - camera.position;
  double const distance = length(offset);
  double const depth = dot(offset, camera.forward);
  float const radius = shape->radius * scale;
  if (distance - radius > range || depth < -radius) { return; }
  // Nobody can see something that is smaller than about a pixel
  if (radius * 1500 < distance) { return; }

  // Relative to the camera, floats are not precise enough for the whole world
  Matrix place = to_matrix(attitude, offset);
  for (std::size_t i = 0; i < 12; ++i) { place[i] *= scale; }
  Instance instance{shape, {}, distance, on_ground, cloud};
  for (auto const& transform : shape->pose) { instance.nodes.push_back(to_matrix(transform) * place); }
  instances.push_back(std::move(instance));
}

void Scene::draw(Camera const& camera, int width, int height)
{
  World::Weather const& current = weather();
  std::vector<Instance> instances;
  int const reach = static_cast<int>(std::ceil(range / m_world.tile_width));
  int const column = static_cast<int>(std::floor(camera.position.x / m_world.tile_width));
  int const row = static_cast<int>(std::floor(camera.position.z / m_world.tile_depth));
  for (int r = row - reach; r <= row + reach; ++r) {
    for (int c = column - reach; c <= column + reach; ++c) {
      if (Shape const* shape = tile(c, r)) {
        add(instances, camera, shape, {(c + 0.5) * m_world.tile_width, 0, (r + 0.5) * m_world.tile_depth}, {}, false);
      }
      if (Shape const* shape = infill(c, r)) {
        add(instances, camera, shape, {(c + 0.5) * m_world.tile_width, 0, (r + 0.5) * m_world.tile_depth}, {}, false);
      }
      if (show_clouds && m_archive.find(current.cover)) {
        add(instances, camera, load(current.cover, 1),
            {(c + 0.5) * m_world.tile_width, current.cover_height, (r + 0.5) * m_world.tile_depth}, {}, false, true);
      }
    }
  }
  if (show_objects) {
    for (std::size_t i = 0; i < m_objects.size(); ++i) {
      auto const& object = m_world.objects[i];
      if (m_objects[i]) { add(instances, camera, m_objects[i], {object.x, object.y, object.z}, Attitude::from_angles(object.heading, 0), object.ground); }
    }
  }
  if (show_clouds) {
    for (auto const& cloud : current.clouds) {
      add(instances, camera, load(cloud.mesh, 1), {cloud.x, cloud.y, cloud.z}, {}, false, true, cloud.scale);
    }
  }
  for (auto const& mover : movers) {
    if (mover.standing || length(mover.position - camera.position) >= NEAR) { add(instances, camera, mover.shape, mover.position, mover.attitude, false); }
  }
  std::sort(instances.begin(), instances.end(), [](auto const& a, auto const& b) { return a.distance < b.distance; });

  double const above = camera.position.y - ground(camera.position.x, camera.position.z).height;
  float const near = static_cast<float>(std::clamp(std::min(above, closest) * 0.1, 1.0, 100.0));
  m_near = near;
  m_view_projection = camera.view_projection(width, height, near, range * 1.5f);
  // The sun goes around once a day and is always at the same elevation
  float const heading = static_cast<float>(hour / 24 - 0.5) * 2 * SDL_PI_F;
  float const elevation = SDL_PI_F / 6;
  bool const above_cover = !current.cover.empty() && camera.position.y >= current.cover_height;
  m_color = current.color(hour, above_cover);
  Renderer::Environment environment;
  environment.light = m_color;
  environment.to_light = {-std::sin(heading) * std::cos(elevation), std::sin(elevation), -std::cos(heading) * std::cos(elevation)};
  environment.ambient = 0.25f;
  environment.fog = m_color;
  environment.fog_start = range * current.fog_start / current.fog_end;
  environment.fog_end = range;
  m_renderer.begin(width, height, m_view_projection, environment, wireframe, true);
  Matrix const directions{
    static_cast<float>(camera.right.x), static_cast<float>(camera.right.y), static_cast<float>(camera.right.z), 0,
    static_cast<float>(camera.up.x), static_cast<float>(camera.up.y), static_cast<float>(camera.up.z), 0,
    static_cast<float>(camera.forward.x), static_cast<float>(camera.forward.y), static_cast<float>(camera.forward.z), 0,
    0, 0, 0, 1};
  if (!wireframe) { m_renderer.draw_sky(directions, camera.frustum(width, height), above_cover || !show_clouds); }

  for (auto const& instance : instances) { draw(instance, false); }
  // From back to front
  for (auto it = instances.rbegin(); it != instances.rend(); ++it) { draw(*it, true); }
}

void Scene::draw_near(Camera const& camera, int width, int height)
{
  std::vector<Instance> instances;
  for (auto const& mover : movers) {
    if (!mover.standing && length(mover.position - camera.position) < NEAR) { add(instances, camera, mover.shape, mover.position, mover.attitude, false); }
  }
  if (instances.empty()) { return; }
  m_renderer.begin_foreground(camera.view_projection(width, height, 1, static_cast<float>(NEAR) * 1.2f));
  for (bool const blended : {false, true}) {
    for (auto const& instance : instances) { draw(instance, blended); }
  }
}

void Scene::draw(Instance const& instance, bool blended)
{
  m_renderer.draw(*instance.shape->renderable, instance.shape->model, instance.nodes,
                  static_cast<float>(instance.distance), blended, instance.on_ground,
                  instance.cloud ? std::optional(m_color) : std::nullopt);
}

} // namespace typhoon
