// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <format>
#include <iostream>
#include <optional>
#include <unordered_map>

#include "archive.hpp"
#include "model.hpp"
#include "render.hpp"
#include "world.hpp"

using namespace typhoon;

namespace {

struct Options
{
  std::string archive;
  std::string names = TYPHOON_NAMES;
  std::string path = "worlds\\ice\\scripts\\800\\800.wld";
  std::string place = "_AF_Keflavik";
  std::string screenshot;
  std::optional<double> x, z;
  double height = 500; ///< above the ground
  float yaw = 0, pitch = 12;
  std::optional<float> range; ///< default: as in the game
  double hour = 12;
  std::string weather = "clear";
  int width = 1280, height_pixels = 800;
};

class Viewer
{
public:
  Viewer(Archive const& archive, Options const& options) :
    m_archive(archive),
    m_loader(archive),
    m_world(load_world(archive, options.path)),
    m_renderer("typhoonworld", options.width, options.height_pixels, options.screenshot.empty()),
    m_textures(m_loader),
    m_yaw(options.yaw * SDL_PI_F / 180), m_pitch(options.pitch * SDL_PI_F / 180), m_hour(options.hour)
  {
    std::unordered_map<std::string, std::string> files;
    for (auto const& [path, hash] : archive.paths()) {
      if (path.ends_with(".hmf")) { files.emplace(path.substr(path.rfind('\\') + 1), path); }
    }
    for (auto const& object : m_world.objects) {
      auto const it = files.find(object.model);
      m_objects.push_back(it == files.end() ? nullptr : load(it->second, object.scale));
    }

    if (m_world.weathers.empty()) { m_world.weathers.push_back({"none", 12000, 39000, {}, 0, {}, {}, {}}); }
    auto const weather = std::find_if(m_world.weathers.begin(), m_world.weathers.end(), [&](auto const& w) { return w.name == options.weather; });
    if (weather == m_world.weathers.end()) { throw std::runtime_error("weather not found: " + options.weather); }
    m_weather = static_cast<std::size_t>(weather - m_world.weathers.begin());
    m_range = options.range.value_or(weather->fog_end);

    if (options.x && options.z) {
      m_x = *options.x;
      m_z = *options.z;
      m_y = ground(m_x, m_z) + options.height;
    } else {
      std::string const name = normalize_path(options.place);
      auto const it = std::find_if(m_world.places.begin(), m_world.places.end(),
        [&](auto const& place) { return normalize_path(place.name).find(name) != std::string::npos; });
      if (it == m_world.places.end()) { throw std::runtime_error("place not found: " + options.place); }
      go_to(static_cast<std::size_t>(it - m_world.places.begin()), options.height);
    }
  }

  void run()
  {
    Uint64 last = SDL_GetTicks();
    while (!m_quit) {
      for (SDL_Event event; SDL_PollEvent(&event);) { handle(event); }
      Uint64 const now = SDL_GetTicks();
      move(std::min(0.1, static_cast<double>(now - last) / 1000));
      last = now;
      int width = 0, height = 0;
      SDL_GetWindowSizeInPixels(m_renderer.window(), &width, &height);
      m_renderer.set_time(static_cast<double>(now) / 1000);
      draw(width, height);
      SDL_GL_SwapWindow(m_renderer.window());
      update_title();
    }
  }

  void screenshot(std::string const& filename, int width, int height)
  {
    m_renderer.screenshot(filename, width, height, [&] { draw(width, height); });
    std::cout << std::format("{:.0f} {:.0f} {:.0f}\n", m_x, m_y, m_z);
  }

private:
  struct Shape
  {
    Model model;
    std::unique_ptr<Renderable> renderable;
    std::vector<NodeTransform> pose;
    float radius = 0;
  };

  struct Instance
  {
    Shape const* shape;
    std::vector<Matrix> nodes;
    double distance;
    bool on_ground;
    bool cloud;
  };

  Shape const* load(std::string const& path, float scale)
  {
    auto const [it, is_new] = m_shapes.try_emplace(std::format("{} {}", path, scale));
    if (is_new) {
      auto shape = std::make_unique<Shape>();
      shape->model = m_loader.load(path);
      shape->model.scale = scale;
      shape->pose = pose(shape->model, nullptr, 0);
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
      it->second = std::move(shape);
    }
    return it->second.get();
  }

  /// Null for the sea outside of the map
  Shape const* tile(int column, int row)
  {
    if (column >= 0 && row >= 0 && column < m_world.columns && row < m_world.rows) {
      std::string const path = m_world.tile_path(column, row);
      if (m_archive.find(path)) { return load(path, 1); }
    }
    return m_archive.find(m_world.default_tile) ? load(m_world.default_tile, 1) : nullptr;
  }

  /// Null for tiles without any ground models
  Shape const* infill(int column, int row)
  {
    if (column < 0 || row < 0 || column >= m_world.columns || row >= m_world.rows) { return nullptr; }
    std::string const path = m_world.infill_path(column, row);
    return m_archive.find(path) ? load(path, 1) : nullptr;
  }

  /// Height of the terrain
  double ground(double x, double z)
  {
    int const column = static_cast<int>(std::floor(x / m_world.tile_width));
    int const row = static_cast<int>(std::floor(z / m_world.tile_depth));
    float const px = static_cast<float>(x - (column + 0.5) * m_world.tile_width);
    float const pz = static_cast<float>(z - (row + 0.5) * m_world.tile_depth);
    for (Shape const* shape : {tile(column, row), infill(column, row)}) {
      if (!shape) { continue; }
      Mesh const* mesh = shape->model.mesh(0, 0);
      for (auto const& buffer : mesh->buffers) {
        for (auto const& submesh : buffer.submeshes) {
          for (std::size_t i = 0; i + 2 < submesh.indices.size(); i += 3) {
            Vec3 const a = buffer.vertices[submesh.indices[i]].position;
            Vec3 const b = buffer.vertices[submesh.indices[i + 1]].position;
            Vec3 const c = buffer.vertices[submesh.indices[i + 2]].position;
            float const area = (b.z - c.z) * (a.x - c.x) + (c.x - b.x) * (a.z - c.z);
            if (std::abs(area) < 1e-3f) { continue; }
            float const u = ((b.z - c.z) * (px - c.x) + (c.x - b.x) * (pz - c.z)) / area;
            float const v = ((c.z - a.z) * (px - c.x) + (a.x - c.x) * (pz - c.z)) / area;
            if (u >= 0 && v >= 0 && u + v <= 1) { return u * a.y + v * b.y + (1 - u - v) * c.y; }
          }
        }
      }
    }
    return 0;
  }

  /// Look at the place from a distance
  void go_to(std::size_t index, double height)
  {
    m_place = index;
    auto const& place = m_world.places[index];
    double const distance = height / std::tan(std::max(m_pitch, 0.1f));
    m_x = place.x - std::sin(m_yaw) * distance;
    m_z = place.z - std::cos(m_yaw) * distance;
    m_y = ground(place.x, place.z) + height;
    m_y = std::max(m_y, ground(m_x, m_z) + 20);
  }

  void update_title()
  {
    std::string const title = std::format("{} [{}/{}] - {:.1f} km east, {:.1f} km north, {:.0f} m high - {:.0f} m/s - {:02}:{:02} {}",
      m_world.places.empty() ? "" : m_world.places[m_place].name, m_place + 1, m_world.places.size(),
      m_x / 1000, m_z / 1000, m_y, m_speed,
      static_cast<int>(m_hour), static_cast<int>(m_hour * 60) % 60, m_world.weathers[m_weather].name);
    if (title != m_title) { SDL_SetWindowTitle(m_renderer.window(), title.c_str()); }
    m_title = title;
  }

  void handle(SDL_Event const& event)
  {
    if (event.type == SDL_EVENT_QUIT) {
      m_quit = true;
    } else if (event.type == SDL_EVENT_MOUSE_MOTION && (event.motion.state & SDL_BUTTON_LMASK)) {
      m_yaw += event.motion.xrel * 0.004f;
      m_pitch = std::clamp(m_pitch + event.motion.yrel * 0.004f, -1.5f, 1.5f);
    } else if (event.type == SDL_EVENT_MOUSE_WHEEL) {
      m_speed = std::clamp(m_speed * std::pow(1.25, event.wheel.y), 5.0, 20000.0);
    } else if (event.type == SDL_EVENT_KEY_DOWN) {
      std::size_t const count = m_world.places.size();
      switch (event.key.key) {
        case SDLK_ESCAPE: m_quit = true; break;
        case SDLK_PAGEDOWN: if (count > 0) { go_to((m_place + 1) % count, 500); } break;
        case SDLK_PAGEUP: if (count > 0) { go_to((m_place + count - 1) % count, 500); } break;
        case SDLK_PLUS: case SDLK_KP_PLUS: case SDLK_EQUALS: m_range = std::min(m_range * 1.25f, 400000.0f); break;
        case SDLK_MINUS: case SDLK_KP_MINUS: m_range = std::max(m_range / 1.25f, 5000.0f); break;
        case SDLK_X: m_wireframe = !m_wireframe; break;
        case SDLK_T: m_hour = std::fmod(m_hour + (event.key.mod & SDL_KMOD_SHIFT ? 23.5 : 0.5), 24); break;
        case SDLK_V: m_weather = (m_weather + 1) % m_world.weathers.size(); break;
        case SDLK_C: m_show_clouds = !m_show_clouds; break;
        case SDLK_O: m_show_objects = !m_show_objects; break;
        default: break;
      }
    }
  }

  void move(double seconds)
  {
    bool const* const keys = SDL_GetKeyboardState(nullptr);
    auto const axis = [&](SDL_Scancode plus, SDL_Scancode plus2, SDL_Scancode minus, SDL_Scancode minus2) {
      return static_cast<int>(keys[plus] || keys[plus2]) - static_cast<int>(keys[minus] || keys[minus2]);
    };
    int const forward = axis(SDL_SCANCODE_W, SDL_SCANCODE_UP, SDL_SCANCODE_S, SDL_SCANCODE_DOWN);
    int const right = axis(SDL_SCANCODE_D, SDL_SCANCODE_RIGHT, SDL_SCANCODE_A, SDL_SCANCODE_LEFT);
    int const up = axis(SDL_SCANCODE_E, SDL_SCANCODE_R, SDL_SCANCODE_Q, SDL_SCANCODE_F);
    if (forward == 0 && right == 0 && up == 0) { return; }
    double const step = m_speed * seconds * (keys[SDL_SCANCODE_LSHIFT] || keys[SDL_SCANCODE_RSHIFT] ? 10 : 1);
    m_x += step * (forward * std::sin(m_yaw) * std::cos(m_pitch) + right * std::cos(m_yaw));
    m_z += step * (forward * std::cos(m_yaw) * std::cos(m_pitch) - right * std::sin(m_yaw));
    m_y += step * (up - forward * std::sin(m_pitch));
    m_y = std::max(m_y, ground(m_x, m_z) + 2);
  }

  /// Add the shape unless it is too far away or behind the camera
  void add(std::vector<Instance>& instances, Shape const* shape, double x, double y, double z,
           float heading, bool on_ground, bool cloud = false, float scale = 1) const
  {
    double const dx = x - m_x, dy = y - m_y, dz = z - m_z;
    double const distance = std::hypot(dx, dy, dz);
    double const depth = dx * std::sin(m_yaw) * std::cos(m_pitch) - dy * std::sin(m_pitch) + dz * std::cos(m_yaw) * std::cos(m_pitch);
    float const radius = shape->radius * scale;
    if (distance - radius > m_range || depth < -radius) { return; }
    // Nobody can see something that is smaller than about a pixel
    if (radius * 1500 < distance) { return; }

    // Relative to the camera, floats are not precise enough for the whole world
    float const c = std::cos(heading) * scale, s = std::sin(heading) * scale;
    Matrix const place{c, 0, -s, 0, 0, 1, 0, 0, s, 0, c, 0,
                       static_cast<float>(dx), static_cast<float>(dy), static_cast<float>(dz), 1};
    Instance instance{shape, {}, distance, on_ground, cloud};
    for (auto const& transform : shape->pose) { instance.nodes.push_back(to_matrix(transform) * place); }
    instances.push_back(std::move(instance));
  }

  void draw(int width, int height)
  {
    World::Weather const& weather = m_world.weathers[m_weather];
    std::vector<Instance> instances;
    int const reach = static_cast<int>(std::ceil(m_range / m_world.tile_width));
    int const column = static_cast<int>(std::floor(m_x / m_world.tile_width));
    int const row = static_cast<int>(std::floor(m_z / m_world.tile_depth));
    for (int r = row - reach; r <= row + reach; ++r) {
      for (int c = column - reach; c <= column + reach; ++c) {
        if (Shape const* shape = tile(c, r)) {
          add(instances, shape, (c + 0.5) * m_world.tile_width, 0, (r + 0.5) * m_world.tile_depth, 0, false);
        }
        if (Shape const* shape = infill(c, r)) {
          add(instances, shape, (c + 0.5) * m_world.tile_width, 0, (r + 0.5) * m_world.tile_depth, 0, false);
        }
        if (m_show_clouds && m_archive.find(weather.cover)) {
          add(instances, load(weather.cover, 1), (c + 0.5) * m_world.tile_width, weather.cover_height,
              (r + 0.5) * m_world.tile_depth, 0, false, true);
        }
      }
    }
    if (m_show_objects) {
      for (std::size_t i = 0; i < m_objects.size(); ++i) {
        auto const& object = m_world.objects[i];
        if (m_objects[i]) { add(instances, m_objects[i], object.x, object.y, object.z, object.heading, object.ground); }
      }
    }
    if (m_show_clouds) {
      for (auto const& cloud : weather.clouds) {
        add(instances, load(cloud.mesh, 1), cloud.x, cloud.y, cloud.z, 0, false, true, cloud.scale);
      }
    }
    std::sort(instances.begin(), instances.end(), [](auto const& a, auto const& b) { return a.distance < b.distance; });

    float const cy = std::cos(m_yaw), sy = std::sin(m_yaw), cp = std::cos(m_pitch), sp = std::sin(m_pitch);
    Matrix const rotate{cy, sy * sp, sy * cp, 0, 0, cp, -sp, 0, -sy, cy * sp, cy * cp, 0, 0, 0, 0, 1};
    float const aspect = static_cast<float>(width) / static_cast<float>(std::max(height, 1));
    double const above = m_y - ground(m_x, m_z);
    float const near = static_cast<float>(std::clamp(above * 0.1, 1.0, 100.0));
    // The sun goes around once a day and is always at the same elevation
    float const heading = static_cast<float>(m_hour / 24 - 0.5) * 2 * SDL_PI_F;
    float const elevation = SDL_PI_F / 6;
    bool const above_cover = !weather.cover.empty() && m_y >= weather.cover_height;
    m_color = weather.color(m_hour, above_cover);
    Renderer::Environment environment;
    environment.light = m_color;
    environment.to_light = {-std::sin(heading) * std::cos(elevation), std::sin(elevation), -std::cos(heading) * std::cos(elevation)};
    environment.ambient = 0.25f;
    environment.fog = m_color;
    environment.fog_start = m_range * weather.fog_start / weather.fog_end;
    environment.fog_end = m_range;
    m_renderer.begin(width, height, rotate * perspective(FOV, aspect, near, m_range * 1.5f), environment, m_wireframe, true);
    // The inverse of the rotation
    Matrix const camera{cy, 0, -sy, 0, sy * sp, cp, cy * sp, 0, sy * cp, -sp, cy * cp, 0, 0, 0, 0, 1};
    if (!m_wireframe) { m_renderer.draw_sky(camera, FOV, aspect, above_cover || !m_show_clouds); }

    for (auto const& instance : instances) { draw(instance, false); }
    // From back to front
    for (auto it = instances.rbegin(); it != instances.rend(); ++it) { draw(*it, true); }
  }

  void draw(Instance const& instance, bool blended)
  {
    m_renderer.draw(*instance.shape->renderable, instance.shape->model, instance.nodes,
                    static_cast<float>(instance.distance), blended, instance.on_ground,
                    instance.cloud ? std::optional(m_color) : std::nullopt);
  }

  static constexpr float FOV = SDL_PI_F / 3;

  Archive const& m_archive;
  ModelLoader m_loader;
  World m_world;
  Renderer m_renderer;
  TextureCache m_textures;
  std::unordered_map<std::string, std::unique_ptr<Shape>> m_shapes;
  std::vector<Shape const*> m_objects; ///< same order as in the world, may be null

  double m_x = 0, m_y = 0, m_z = 0;
  float m_yaw, m_pitch; ///< pitch is positive when looking down
  float m_range = 0;
  double m_hour;
  std::size_t m_weather = 0;
  Renderer::Color m_color{}; ///< of the light and the fog
  double m_speed = 300;
  std::size_t m_place = 0;
  std::string m_title;
  bool m_wireframe = false, m_show_objects = true, m_show_clouds = true, m_quit = false;
};

void usage()
{
  std::cout <<
    "Usage: typhoonworld [OPTION]... [WORLD]\n"
    "\n"
    "Fly over the terrain of the game, WORLD is a .wld file in typhoon.dat.\n"
    "\n"
    "  --archive FILE       typhoon.dat (default: search Steam libraries)\n"
    "  --names FILE         List of known paths (default: " TYPHOON_NAMES ")\n"
    "  --place NAME         Start here, part of a name is enough (default: Keflavik)\n"
    "  --list               List all places and exit\n"
    "  --at X,Z             Start at this position in meters\n"
    "  --height METERS      Height above the ground (default: 500)\n"
    "  --yaw, --pitch DEG   Direction to look at, 0 is north and level\n"
    "  --range METERS       How far to see (default: as in the game, 39000)\n"
    "  --time HH[:MM]       Time of the day (default: 12:00)\n"
    "  --weather NAME       clear or cloudy (default: clear)\n"
    "  --size WxH           Window size (default: 1280x800)\n"
    "  --screenshot FILE    Write a PNG and exit\n"
    "\n"
    "W, A, S, D, arrows   Fly              E/Q, R/F       Up/down\n"
    "Shift                10x faster       Wheel          Change speed\n"
    "Left drag            Look around      Page Up/Down   Previous/next place\n"
    "+, -                 How far to see   O              Objects\n"
    "C                    Clouds           X              Wireframe\n"
    "T, Shift+T           Later, earlier   V              Weather\n"
    "Escape               Quit\n";
}

int run(std::vector<std::string> const& args)
{
  Options options;
  bool list = false;
  for (std::size_t i = 0; i < args.size(); ++i) {
    auto const value = [&] {
      if (i + 1 >= args.size()) { throw std::runtime_error(args[i] + " needs an argument"); }
      return args[++i];
    };
    std::string const& arg = args[i];
    if (arg == "--help" || arg == "-h") { usage(); return 0; }
    else if (arg == "--list") { list = true; }
    else if (arg == "--archive") { options.archive = value(); }
    else if (arg == "--names") { options.names = value(); }
    else if (arg == "--place") { options.place = value(); }
    else if (arg == "--height") { options.height = std::stod(value()); }
    else if (arg == "--yaw") { options.yaw = std::stof(value()); }
    else if (arg == "--pitch") { options.pitch = std::stof(value()); }
    else if (arg == "--range") { options.range = std::clamp(std::stof(value()), 5000.0f, 400000.0f); }
    else if (arg == "--weather") { options.weather = value(); }
    else if (arg == "--time") {
      std::string const time = value();
      int hour = 0, minute = 0;
      if (std::sscanf(time.c_str(), "%d:%d", &hour, &minute) < 1 || hour < 0 || hour > 23 || minute < 0 || minute > 59) {
        throw std::runtime_error("invalid time " + time);
      }
      options.hour = hour + minute / 60.0;
    }
    else if (arg == "--screenshot") { options.screenshot = value(); }
    else if (arg == "--at") {
      std::string const position = value();
      double x = 0, z = 0;
      if (std::sscanf(position.c_str(), "%lf,%lf", &x, &z) != 2) { throw std::runtime_error("invalid position " + position); }
      options.x = x;
      options.z = z;
    }
    else if (arg == "--size") {
      std::string const size = value();
      if (std::sscanf(size.c_str(), "%dx%d", &options.width, &options.height_pixels) != 2 ||
          options.width < 1 || options.height_pixels < 1) { throw std::runtime_error("invalid size " + size); }
    }
    else if (arg.starts_with("-")) { throw std::runtime_error("unknown option " + arg); }
    else { options.path = arg; }
  }
  if (options.archive.empty()) { options.archive = find_archive(); }
  if (options.archive.empty()) { throw std::runtime_error("typhoon.dat not found, use --archive"); }

  Archive archive{std::filesystem::path(options.archive)};
  archive.add_paths(std::filesystem::path(options.names));
  if (list) {
    for (auto const& place : load_world(archive, options.path).places) {
      std::cout << std::format("{:<24} {:.0f},{:.0f}\n", place.name, place.x, place.z);
    }
    return 0;
  }
  Viewer viewer(archive, options);
  if (options.screenshot.empty()) { viewer.run(); }
  else { viewer.screenshot(options.screenshot, options.width, options.height_pixels); }
  return 0;
}

} // namespace

int main(int argc, char** argv)
{
  try {
    return run({argv + 1, argv + argc});
  } catch (std::exception const& error) {
    std::cerr << "typhoonworld: " << error.what() << "\n";
    return 1;
  }
}
