// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <format>
#include <iostream>

#include "archive.hpp"
#include "model.hpp"
#include "obj.hpp"
#include "render.hpp"

using namespace typhoon;

namespace {

struct Options
{
  std::string archive;
  std::string names = TYPHOON_NAMES;
  std::string path;
  std::string screenshot;
  std::string animation;
  std::size_t frame = 0;
  float distance = 0;
  float yaw = 215, pitch = 20;
  int width = 1280, height = 800;
};

class Viewer
{
public:
  Viewer(Archive const& archive, Options const& options) :
    m_loader(archive),
    m_renderer("typhoonview", options.width, options.height, options.screenshot.empty()),
    m_yaw(options.yaw), m_pitch(options.pitch)
  {
    // Whole models first, followed by parts that can only be reached from here
    for (std::string const extension : {".hmf", ".dmf", ".fvf"}) {
      for (auto const& [path, hash] : archive.paths()) {
        if (path.ends_with(extension)) { m_paths.push_back(path); }
      }
    }
    if (m_paths.empty()) { throw std::runtime_error("no models found, is the list of names missing?"); }

    load(options.path.empty() ? "obj\\aircraft\\typhoon\\hmf\\typhoon.hmf" : options.path.ends_with(".obj") ? options.path : normalize_path(options.path));
    m_distance = options.distance;
    if (!options.animation.empty()) {
      auto const it = std::find_if(m_animations.begin(), m_animations.end(), [&](auto const& a) { return a.name == options.animation; });
      if (it == m_animations.end()) { throw std::runtime_error("animation not found: " + options.animation); }
      m_animation = it - m_animations.begin();
      m_frame = static_cast<double>(options.frame);
    }
  }

  Viewer(Viewer const&) = delete;
  Viewer& operator=(Viewer const&) = delete;

  void run()
  {
    Uint64 last = SDL_GetTicks();
    while (!m_quit) {
      for (SDL_Event event; SDL_PollEvent(&event);) { handle(event); }
      Uint64 const now = SDL_GetTicks();
      // The game uses 10 frames per second for vehicles, cutscenes have their
      // own setting, which is 30 for most of them
      double const speed = m_model.path.starts_with("scenes\\") ? 0.03 : 0.01;
      if (!m_paused) { m_frame += static_cast<double>(now - last) * speed; }
      last = now;
      int width = 0, height = 0;
      SDL_GetWindowSizeInPixels(m_renderer.window(), &width, &height);
      draw(width, height);
      SDL_GL_SwapWindow(m_renderer.window());
    }
  }

  void screenshot(std::string const& filename, int width, int height)
  {
    m_renderer.screenshot(filename, width, height, [&] { draw(width, height); });
  }

private:
  void load(std::string const& path)
  {
    Model model = path.ends_with(".obj") ? load_obj(path) : m_loader.load(path);
    m_renderable.reset();
    m_model = std::move(model);
    m_textures = std::make_unique<TextureCache>(m_loader);
    m_renderable = std::make_unique<Renderable>(m_loader, *m_textures, m_model);
    m_animations = m_loader.animations(m_model);
    m_animation = -1;
    m_frame = 0;
    m_distance = 0;
    auto const it = std::find(m_paths.begin(), m_paths.end(), m_model.path);
    if (it != m_paths.end()) { m_index = static_cast<std::size_t>(it - m_paths.begin()); }
    for (auto const& file : m_model.missing) { std::cerr << "missing: " << file << "\n"; }
    reset_view();
    update_title();
  }

  void step(std::ptrdiff_t offset)
  {
    auto const count = static_cast<std::ptrdiff_t>(m_paths.size());
    auto const index = ((static_cast<std::ptrdiff_t>(m_index) + offset) % count + count) % count;
    m_index = static_cast<std::size_t>(index);
    try {
      load(m_paths[m_index]);
    } catch (std::exception const& error) {
      std::cerr << m_paths[m_index] << ": " << error.what() << "\n";
    }
  }

  void reset_view()
  {
    Vec3 low{1e9f, 1e9f, 1e9f}, high{-1e9f, -1e9f, -1e9f};
    auto const transforms = pose(m_model, nullptr, 0);
    for (std::size_t i = 0; i < m_model.nodes.size(); ++i) {
      Mesh const* mesh = m_model.mesh(i, 0);
      if (!mesh) { continue; }
      for (auto const& buffer : mesh->buffers) {
        for (auto const& vertex : buffer.vertices) {
          Vec3 const p = transforms[i].apply(vertex.position);
          low = {std::min(low.x, p.x), std::min(low.y, p.y), std::min(low.z, p.z)};
          high = {std::max(high.x, p.x), std::max(high.y, p.y), std::max(high.z, p.z)};
        }
      }
    }
    if (low.x > high.x) { low = high = {}; }
    m_center = {(low.x + high.x) / 2, (low.y + high.y) / 2, (low.z + high.z) / 2};
    m_radius = std::max(1.0f, std::hypot(high.x - low.x, high.y - low.y, high.z - low.z) / 2);
    m_zoom = 2.4f;
  }

  void update_title()
  {
    std::size_t triangles = 0;
    for (std::size_t i = 0; i < m_model.nodes.size(); ++i) {
      if (Mesh const* mesh = m_model.mesh(i, m_distance)) { triangles += mesh->triangle_count(); }
    }
    std::string const title = std::format("{} [{}/{}] - {} triangles from {} m - {}", m_model.path, m_index + 1, m_paths.size(),
      triangles, m_distance, m_animation < 0 ? std::format("{} animations", m_animations.size())
                                             : m_animations[static_cast<std::size_t>(m_animation)].name);
    SDL_SetWindowTitle(m_renderer.window(), title.c_str());
  }

  void handle(SDL_Event const& event)
  {
    if (event.type == SDL_EVENT_QUIT) {
      m_quit = true;
    } else if (event.type == SDL_EVENT_MOUSE_MOTION && (event.motion.state & SDL_BUTTON_LMASK)) {
      m_yaw += event.motion.xrel * 0.4f;
      m_pitch = std::clamp(m_pitch + event.motion.yrel * 0.4f, -89.0f, 89.0f);
    } else if (event.type == SDL_EVENT_MOUSE_MOTION && (event.motion.state & SDL_BUTTON_RMASK)) {
      float const scale = m_radius * m_zoom * 0.0012f, yaw = m_yaw * SDL_PI_F / 180;
      m_center.x -= std::cos(yaw) * event.motion.xrel * scale;
      m_center.z += std::sin(yaw) * event.motion.xrel * scale;
      m_center.y += event.motion.yrel * scale;
    } else if (event.type == SDL_EVENT_MOUSE_WHEEL) {
      m_zoom = std::clamp(m_zoom * std::pow(0.9f, event.wheel.y), 0.05f, 50.0f);
    } else if (event.type == SDL_EVENT_KEY_DOWN) {
      bool const shift = (event.key.mod & SDL_KMOD_SHIFT) != 0;
      switch (event.key.key) {
        case SDLK_ESCAPE: case SDLK_Q: m_quit = true; break;
        case SDLK_RIGHT: step(1); break;
        case SDLK_LEFT: step(-1); break;
        case SDLK_PAGEDOWN: step(20); break;
        case SDLK_PAGEUP: step(-20); break;
        case SDLK_A: step_animation(shift ? -1 : 1); break;
        case SDLK_L: step_distance(shift); break;
        case SDLK_SPACE: m_paused = !m_paused; break;
        case SDLK_W: m_wireframe = !m_wireframe; break;
        case SDLK_C: m_cull = !m_cull; break;
        case SDLK_R: reset_view(); break;
        default: break;
      }
      update_title();
    }
  }

  void step_animation(int offset)
  {
    auto const count = static_cast<std::ptrdiff_t>(m_animations.size()) + 1;
    m_animation = (m_animation + 1 + offset + count) % count - 1;
    m_frame = 0;
  }

  void step_distance(bool back)
  {
    auto const distances = m_model.distances();
    auto it = std::find(distances.begin(), distances.end(), m_distance);
    if (back) { it = it == distances.begin() ? distances.end() - 1 : it - 1; }
    else if (it == distances.end() || ++it == distances.end()) { it = distances.begin(); }
    m_distance = *it;
  }

  void draw(int width, int height)
  {
    float const yaw = m_yaw * SDL_PI_F / 180, pitch = m_pitch * SDL_PI_F / 180;
    float const cy = std::cos(yaw), sy = std::sin(yaw), cp = std::cos(pitch), sp = std::sin(pitch);
    // Columns are the axes of the camera: right, up, forward
    Matrix const translate{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, -m_center.x, -m_center.y, -m_center.z, 1};
    float const distance = m_radius * m_zoom;
    Matrix const rotate{cy, sy * sp, sy * cp, 0, 0, cp, -sp, 0, -sy, cy * sp, cy * cp, 0, 0, 0, distance, 1};
    float const aspect = static_cast<float>(width) / static_cast<float>(std::max(height, 1));
    Matrix const view_projection = translate * rotate *
      perspective(SDL_PI_F / 4, aspect, std::max(distance - 1.5f * m_radius, distance * 0.01f), distance + 1.5f * m_radius);

    m_renderer.begin(width, height, view_projection, {}, m_wireframe, m_cull);

    std::vector<Matrix> matrices;
    Animation const* animation = m_animation < 0 ? nullptr : &m_animations[static_cast<std::size_t>(m_animation)];
    std::size_t length = 1;
    if (animation) {
      for (auto const& track : animation->tracks) { length = std::max(length, track.frames.size()); }
    }
    for (auto const& transform : pose(m_model, animation, static_cast<std::size_t>(m_frame) % length)) {
      matrices.push_back(to_matrix(transform));
    }

    m_renderer.draw(*m_renderable, m_model, matrices, m_distance, false);
    m_renderer.draw(*m_renderable, m_model, matrices, m_distance, true);
  }

  ModelLoader m_loader;
  std::vector<std::string> m_paths;
  std::size_t m_index = 0;

  Renderer m_renderer;

  Model m_model;
  std::unique_ptr<TextureCache> m_textures;
  std::unique_ptr<Renderable> m_renderable;
  std::vector<Animation> m_animations;
  std::ptrdiff_t m_animation = -1;
  double m_frame = 0;
  float m_distance = 0; ///< for the level of detail, in meters

  Vec3 m_center;
  float m_radius = 1, m_zoom = 1, m_yaw, m_pitch;
  bool m_paused = false, m_wireframe = false, m_cull = true, m_quit = false;
};

void usage()
{
  std::cout <<
    "Usage: typhoonview [OPTION]... [PATH]\n"
    "\n"
    "Show a .hmf, .dmf or .fvf model from typhoon.dat or an .obj file, use 'typhoondat list' to\n"
    "find out about their paths.\n"
    "\n"
    "  --archive FILE       typhoon.dat (default: search Steam libraries)\n"
    "  --names FILE         List of known paths (default: " TYPHOON_NAMES ")\n"
    "  --distance METERS    Level of detail (default: 0, the best one)\n"
    "  --animation NAME     Play an animation, e.g. x_wheels.ani\n"
    "  --frame N            Start with this frame of the animation\n"
    "  --yaw, --pitch DEG   Camera angles\n"
    "  --size WxH           Window size (default: 1280x800)\n"
    "  --screenshot FILE    Write a PNG and exit\n"
    "\n"
    "Left/Right     Previous/next model      Page Up/Down   Skip 20 models\n"
    "Left drag      Rotate                   Right drag     Move\n"
    "Wheel          Zoom                     R              Reset view\n"
    "A, Shift+A     Next/previous animation  Space          Pause animation\n"
    "L, Shift+L     Level of detail          W              Wireframe\n"
    "C              Back faces               Q, Escape      Quit\n";
}

int run(std::vector<std::string> const& args)
{
  Options options;
  for (std::size_t i = 0; i < args.size(); ++i) {
    auto const value = [&] {
      if (i + 1 >= args.size()) { throw std::runtime_error(args[i] + " needs an argument"); }
      return args[++i];
    };
    std::string const& arg = args[i];
    if (arg == "--help" || arg == "-h") { usage(); return 0; }
    else if (arg == "--archive") { options.archive = value(); }
    else if (arg == "--names") { options.names = value(); }
    else if (arg == "--distance") { options.distance = std::stof(value()); }
    else if (arg == "--animation") { options.animation = value(); }
    else if (arg == "--frame") { options.frame = std::stoul(value()); }
    else if (arg == "--yaw") { options.yaw = std::stof(value()); }
    else if (arg == "--pitch") { options.pitch = std::stof(value()); }
    else if (arg == "--screenshot") { options.screenshot = value(); }
    else if (arg == "--size") {
      std::string const size = value();
      if (std::sscanf(size.c_str(), "%dx%d", &options.width, &options.height) != 2 ||
          options.width < 1 || options.height < 1) { throw std::runtime_error("invalid size " + size); }
    }
    else if (arg.starts_with("-")) { throw std::runtime_error("unknown option " + arg); }
    else { options.path = arg; }
  }
  if (options.archive.empty()) { options.archive = find_archive(); }
  if (options.archive.empty()) { throw std::runtime_error("typhoon.dat not found, use --archive"); }

  Archive archive{std::filesystem::path(options.archive)};
  archive.add_paths(std::filesystem::path(options.names));
  Viewer viewer(archive, options);
  if (options.screenshot.empty()) { viewer.run(); }
  else { viewer.screenshot(options.screenshot, options.width, options.height); }
  return 0;
}

} // namespace

int main(int argc, char** argv)
{
  try {
    return run({argv + 1, argv + argc});
  } catch (std::exception const& error) {
    std::cerr << "typhoonview: " << error.what() << "\n";
    return 1;
  }
}
