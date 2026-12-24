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

#include "archive.hpp"
#include "scene.hpp"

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
    m_renderer("typhoonworld", options.width, options.height_pixels, options.screenshot.empty()),
    m_scene(archive, options.path, m_renderer),
    m_world(m_scene.world()),
    m_yaw(options.yaw * SDL_PI_F / 180), m_pitch(options.pitch * SDL_PI_F / 180)
  {
    m_scene.set_weather(options.weather);
    m_scene.hour = options.hour;
    if (options.range) { m_scene.range = *options.range; }

    if (options.x && options.z) {
      m_x = *options.x;
      m_z = *options.z;
      m_y = m_scene.ground(m_x, m_z).height + options.height;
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
  /// Look at the place from a distance
  void go_to(std::size_t index, double height)
  {
    m_place = index;
    auto const& place = m_world.places[index];
    double const distance = height / std::tan(std::max(m_pitch, 0.1f));
    m_x = place.x - std::sin(m_yaw) * distance;
    m_z = place.z - std::cos(m_yaw) * distance;
    m_y = m_scene.ground(place.x, place.z).height + height;
    m_y = std::max(m_y, m_scene.ground(m_x, m_z).height + 20);
  }

  void update_title()
  {
    std::string const title = std::format("{} [{}/{}] - {:.1f} km east, {:.1f} km north, {:.0f} m high - {:.0f} m/s - {:02}:{:02} {}",
      m_world.places.empty() ? "" : m_world.places[m_place].name, m_place + 1, m_world.places.size(),
      m_x / 1000, m_z / 1000, m_y, m_speed,
      static_cast<int>(m_scene.hour), static_cast<int>(m_scene.hour * 60) % 60, m_scene.weather().name);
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
        case SDLK_PLUS: case SDLK_KP_PLUS: case SDLK_EQUALS: m_scene.range = std::min(m_scene.range * 1.25f, 400000.0f); break;
        case SDLK_MINUS: case SDLK_KP_MINUS: m_scene.range = std::max(m_scene.range / 1.25f, 5000.0f); break;
        case SDLK_X: m_scene.wireframe = !m_scene.wireframe; break;
        case SDLK_T: m_scene.hour = std::fmod(m_scene.hour + (event.key.mod & SDL_KMOD_SHIFT ? 23.5 : 0.5), 24); break;
        case SDLK_V: m_scene.next_weather(); break;
        case SDLK_C: m_scene.show_clouds = !m_scene.show_clouds; break;
        case SDLK_O: m_scene.show_objects = !m_scene.show_objects; break;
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
    m_y = std::max(m_y, m_scene.ground(m_x, m_z).height + 2);
  }

  void draw(int width, int height)
  {
    double const cy = std::cos(m_yaw), sy = std::sin(m_yaw), cp = std::cos(m_pitch), sp = std::sin(m_pitch);
    m_scene.draw({{m_x, m_y, m_z}, {cy, 0, -sy}, {sy * sp, cp, cy * sp}, {sy * cp, -sp, cy * cp}}, width, height);
  }

  Renderer m_renderer;
  Scene m_scene;
  World const& m_world;

  double m_x = 0, m_y = 0, m_z = 0;
  float m_yaw, m_pitch; ///< pitch is positive when looking down
  double m_speed = 300;
  std::size_t m_place = 0;
  std::string m_title;
  bool m_quit = false;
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
