// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <format>
#include <iostream>
#include <map>
#include <optional>

#include "archive.hpp"
#include "flight.hpp"
#include "scene.hpp"

using namespace typhoon;

namespace {

constexpr double DEGREE = SDL_PI_D / 180;
constexpr double KNOT = 0.514444;
constexpr double FOOT = 0.3048;
constexpr double STEP = 1.0 / 120;
constexpr Renderer::Color GREEN{0.3f, 1.0f, 0.4f};

enum class View { cockpit, chase, tower };

struct Options
{
  std::string archive;
  std::string names = TYPHOON_NAMES;
  std::string world = "worlds\\ice\\scripts\\800\\800.wld";
  std::string airfield = "Keflavik";
  std::string screenshot;
  std::string weather = "clear";
  std::optional<double> altitude; ///< start in the air
  double hour = 12;
  double seconds = 0; ///< to simulate before a screenshot
  View view = View::chase;
  int width = 1280, height = 800;
};

/// Text and symbols out of lines
class Lines
{
public:
  using Point = std::array<float, 2>;

  void line(Point a, Point b)
  {
    m_points.push_back(a);
    m_points.push_back(b);
  }

  void circle(Point center, float radius)
  {
    constexpr int COUNT = 16;
    auto const point = [&](int i) {
      float const angle = static_cast<float>(i) * 2 * SDL_PI_F / COUNT;
      return Point{center[0] + radius * std::cos(angle), center[1] + radius * std::sin(angle)};
    };
    for (int i = 0; i < COUNT; ++i) { line(point(i), point(i + 1)); }
  }

  /// Align is 0 for left, 0.5 for centered, 1 for right
  void text(Point position, std::string const& string, float height, float align = 0)
  {
    float const unit = height / 4;
    float x = position[0] - align * (static_cast<float>(string.size()) * 3 - 1) * unit;
    for (char const c : string) {
      // Strokes on a grid of 3 columns and 5 rows, from the top left
      static std::map<char, std::string> const glyphs{
        {'0', "0020 2024 2404 0400"}, {'1', "1014"}, {'2', "0020 2022 2202 0204 0424"},
        {'3', "0020 2024 2404 0222"}, {'4', "0002 0222 2024"}, {'5', "2000 0002 0222 2224 2404"},
        {'6', "2000 0004 0424 2422 2202"}, {'7', "0020 2014"}, {'8', "0020 2024 2404 0400 0222"},
        {'9', "2202 0200 0020 2024 2404"}, {'-', "0222"}, {'.', "1314"}, {'%', "2004 0001 2324"}, {':', "1011 1314"},
        {'A', "0401 0110 1021 2124 0222"}, {'B', "0004 0010 1021 2112 0212 1223 2314 1404"}, {'C', "2000 0004 0424"},
        {'D', "0004 0010 1021 2123 2314 1404"}, {'E', "2000 0004 0424 0212"}, {'F', "2000 0004 0212"},
        {'G', "2000 0004 0424 2422 2212"}, {'H', "0004 2024 0222"}, {'I', "1014"}, {'J', "2024 2404 0403"},
        {'K', "0004 2002 0224"}, {'L', "0004 0424"}, {'M', "0400 0012 1220 2024"}, {'N', "0400 0024 2420"},
        {'O', "0020 2024 2404 0400"}, {'P', "0400 0020 2022 2202"}, {'Q', "0020 2024 2404 0400 1324"},
        {'R', "0400 0020 2022 2202 1224"}, {'S', "2000 0002 0222 2224 2404"}, {'T', "0020 1014"},
        {'U', "0004 0424 2420"}, {'V', "0014 1420"}, {'W', "0004 0412 1224 2420"}, {'X', "0024 2004"},
        {'Y', "0012 2012 1214"}, {'Z', "0020 2004 0424"}};
      if (auto const it = glyphs.find(c); it != glyphs.end()) {
        for (std::size_t i = 0; i + 3 < it->second.size(); i += 5) {
          auto const point = [&](std::size_t k) {
            return Point{x + static_cast<float>(it->second[k] - '0') * unit, position[1] + static_cast<float>(it->second[k + 1] - '0') * unit};
          };
          line(point(i), point(i + 2));
        }
      }
      x += 3 * unit;
    }
  }

  std::vector<Point> const& points() const { return m_points; }

private:
  std::vector<Point> m_points;
};

class Game
{
public:
  Game(Archive const& archive, Options const& options) :
    m_renderer("Eurofighter Typhoon", options.width, options.height, options.screenshot.empty()),
    m_scene(archive, options.world, m_renderer),
    m_model(m_scene.loader().load("obj\\aircraft\\typhoon\\hmf\\typhoon.hmf")),
    m_renderable(m_scene.loader(), m_scene.textures(), m_model),
    m_altitude(options.altitude),
    m_view(options.view)
  {
    for (auto& animation : m_scene.loader().animations(m_model)) {
      std::string const name = animation.name.substr(0, animation.name.rfind('.'));
      m_animations.emplace(name, std::move(animation));
    }
    m_scene.set_weather(options.weather);
    m_scene.hour = options.hour;

    std::string const name = normalize_path(options.airfield);
    auto const& runways = m_scene.world().runways;
    auto const it = std::find_if(runways.begin(), runways.end(),
      [&](auto const& runway) { return normalize_path(runway.airfield).find(name) != std::string::npos; });
    if (it == runways.end()) { throw std::runtime_error("airfield not found: " + options.airfield); }
    m_runway = &*it;

    animate(1);
    m_aircraft = Aircraft(wheel_height());
    restart();

    if (!options.screenshot.empty()) { return; }
    // The game can be played without one
    if (!SDL_InitSubSystem(SDL_INIT_GAMEPAD)) { std::cerr << "no gamepads: " << SDL_GetError() << "\n"; }
  }

  ~Game()
  {
    if (m_gamepad) { SDL_CloseGamepad(m_gamepad); }
  }

  Game(Game const&) = delete;
  Game& operator=(Game const&) = delete;

  void run()
  {
    Uint64 last = SDL_GetTicksNS();
    while (!m_quit) {
      for (SDL_Event event; SDL_PollEvent(&event);) { handle(event); }
      Uint64 const now = SDL_GetTicksNS();
      double const seconds = std::min(0.1, static_cast<double>(now - last) / 1e9);
      last = now;
      if (!m_paused) {
        read_controls(seconds);
        advance(seconds);
      }
      int width = 0, height = 0;
      SDL_GetWindowSizeInPixels(m_renderer.window(), &width, &height);
      draw(width, height);
      SDL_GL_SwapWindow(m_renderer.window());
    }
  }

  void screenshot(std::string const& filename, int width, int height, double seconds)
  {
    for (double t = 0; t < seconds; t += 1.0 / 60) { advance(1.0 / 60); }
    m_renderer.screenshot(filename, width, height, [&] { draw(width, height); });
  }

private:
  void restart()
  {
    auto const& runway = *m_runway;
    Vector const direction{std::sin(runway.heading), 0, std::cos(runway.heading)};
    Vector const start = Vector{runway.x, 0, runway.z} - direction * (runway.length / 2 - 60);
    Surface const surface = m_scene.ground(start.x, start.z);
    m_controls = {};
    m_stick = {};
    if (m_altitude) {
      m_aircraft.place_in_air({start.x, surface.height + *m_altitude, start.z}, runway.heading, 200);
      m_controls.gear = false;
      m_controls.throttle = 0.4;
    } else {
      m_aircraft.place_on_ground(start.x, start.z, runway.heading, surface);
      m_controls.airbrake = true;
    }
    m_camera = m_aircraft.attitude();
    m_pending = 0;
    m_look = {};
    place_tower();
  }

  /// A position next to the path of the aircraft
  void place_tower()
  {
    Vector const& forward = m_aircraft.attitude().forward;
    Vector const& velocity = m_aircraft.velocity();
    Vector const side = normalize(Vector{forward.z, 0, -forward.x});
    m_tower = m_aircraft.position() + velocity * 3 + side * 60 + Vector{0, 10, 0};
    m_tower.y = std::max(m_tower.y, m_scene.ground(m_tower.x, m_tower.z).height + 3);
  }

  void handle(SDL_Event const& event)
  {
    switch (event.type) {
      case SDL_EVENT_QUIT: m_quit = true; break;
      case SDL_EVENT_KEY_DOWN:
        if (event.key.repeat) { break; }
        switch (event.key.key) {
          case SDLK_ESCAPE: m_quit = true; break;
          case SDLK_F1: m_view = View::cockpit; break;
          case SDLK_F2: m_view = View::chase; break;
          case SDLK_F3: m_view = View::tower; place_tower(); break;
          case SDLK_U: case SDLK_G: toggle_gear(); break;
          case SDLK_B: m_controls.airbrake = !m_controls.airbrake; break;
          case SDLK_P: m_paused = !m_paused; break;
          case SDLK_R: restart(); break;
          case SDLK_T: m_scene.hour = std::fmod(m_scene.hour + (event.key.mod & SDL_KMOD_SHIFT ? 23.5 : 0.5), 24); break;
          case SDLK_V: m_scene.next_weather(); break;
          default: break;
        }
        break;
      case SDL_EVENT_MOUSE_MOTION:
        if (event.motion.state & SDL_BUTTON_LMASK) {
          m_look[0] += event.motion.xrel * 0.005;
          m_look[1] = std::clamp(m_look[1] - event.motion.yrel * 0.005, -1.5, 1.5);
        }
        break;
      case SDL_EVENT_MOUSE_BUTTON_DOWN:
        if (event.button.button == SDL_BUTTON_RIGHT) { m_look = {}; }
        break;
      case SDL_EVENT_GAMEPAD_ADDED:
        if (!m_gamepad) { m_gamepad = SDL_OpenGamepad(event.gdevice.which); }
        break;
      case SDL_EVENT_GAMEPAD_REMOVED:
        if (m_gamepad && SDL_GetGamepadID(m_gamepad) == event.gdevice.which) {
          SDL_CloseGamepad(m_gamepad);
          m_gamepad = nullptr;
        }
        break;
      case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
        switch (event.gbutton.button) {
          case SDL_GAMEPAD_BUTTON_NORTH: toggle_gear(); break;
          case SDL_GAMEPAD_BUTTON_EAST: m_controls.airbrake = !m_controls.airbrake; break;
          case SDL_GAMEPAD_BUTTON_START: m_paused = !m_paused; break;
          case SDL_GAMEPAD_BUTTON_BACK:
            m_view = m_view == View::cockpit ? View::chase : m_view == View::chase ? View::tower : View::cockpit;
            place_tower();
            break;
          case SDL_GAMEPAD_BUTTON_SOUTH: if (m_aircraft.crashed()) { restart(); } break;
          default: break;
        }
        break;
      default: break;
    }
  }

  void toggle_gear()
  {
    if (!m_aircraft.on_ground()) { m_controls.gear = !m_controls.gear; }
  }

  void read_controls(double seconds)
  {
    bool const* const keys = SDL_GetKeyboardState(nullptr);
    auto const pressed = [&](SDL_Scancode plus, SDL_Scancode minus) { return static_cast<double>(keys[plus]) - static_cast<double>(keys[minus]); };
    auto const axis = [&](SDL_GamepadAxis which) {
      double const value = m_gamepad ? SDL_GetGamepadAxis(m_gamepad, which) / 32767.0 : 0;
      double const beyond = std::max(std::abs(value) - 0.12, 0.0) / 0.88;
      return std::copysign(std::pow(beyond, 1.6), value);
    };
    auto const button = [&](SDL_GamepadButton which) { return m_gamepad && SDL_GetGamepadButton(m_gamepad, which) ? 1.0 : 0.0; };

    // Keys move the stick gradually. Up pushes the nose down, as in the game.
    std::array<double, 3> const keyboard{pressed(SDL_SCANCODE_DOWN, SDL_SCANCODE_UP), pressed(SDL_SCANCODE_RIGHT, SDL_SCANCODE_LEFT),
                                         pressed(SDL_SCANCODE_D, SDL_SCANCODE_A)};
    for (std::size_t i = 0; i < 3; ++i) {
      double const step = (keyboard[i] == 0 ? 6 : 2.5) * seconds;
      m_stick[i] += std::clamp(keyboard[i] - m_stick[i], -step, step);
    }
    m_controls.pitch = std::clamp(m_stick[0] + axis(SDL_GAMEPAD_AXIS_LEFTY), -1.0, 1.0);
    m_controls.roll = std::clamp(m_stick[1] + axis(SDL_GAMEPAD_AXIS_LEFTX), -1.0, 1.0);
    m_controls.yaw = std::clamp(m_stick[2] + button(SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER) - button(SDL_GAMEPAD_BUTTON_LEFT_SHOULDER), -1.0, 1.0);

    double const throttle = pressed(SDL_SCANCODE_EQUALS, SDL_SCANCODE_MINUS) + pressed(SDL_SCANCODE_W, SDL_SCANCODE_S)
      + axis(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) - axis(SDL_GAMEPAD_AXIS_LEFT_TRIGGER);
    m_controls.throttle = std::clamp(m_controls.throttle + throttle * 0.5 * seconds, 0.0, 1.0);

    m_look[0] += axis(SDL_GAMEPAD_AXIS_RIGHTX) * 2 * seconds;
    m_look[1] = std::clamp(m_look[1] - axis(SDL_GAMEPAD_AXIS_RIGHTY) * 2 * seconds, -1.5, 1.5);
  }

  void advance(double seconds)
  {
    m_time += seconds;
    m_renderer.set_time(m_time);
    m_pending += seconds;
    for (; m_pending >= STEP; m_pending -= STEP) {
      m_aircraft.step(STEP, m_controls, m_scene.ground(m_aircraft.position().x, m_aircraft.position().z));
    }

    // The camera follows with a delay
    double const follow = 1 - std::exp(-seconds * 4);
    Attitude const& target = m_aircraft.attitude();
    m_camera.forward = normalize(m_camera.forward + (target.forward - m_camera.forward) * follow);
    m_camera.up = m_camera.up + (target.up - m_camera.up) * follow;
    m_camera.up = normalize(m_camera.up - m_camera.forward * dot(m_camera.up, m_camera.forward));
    m_camera.right = cross(m_camera.up, m_camera.forward);

    if (m_view == View::tower && length(m_aircraft.position() - m_tower) > 1200) { place_tower(); }
  }

  static Vector cross(Vector const& a, Vector const& b)
  {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
  }

  /// Move all parts of the aircraft to where they belong
  void animate(double gear)
  {
    auto const set = [&](char const* name, double position) {
      if (auto const it = m_animations.find(name); it != m_animations.end()) { apply(m_model, it->second, position); }
    };
    // Trailing edges are up at the end of the animations. The foreplanes do
    // the opposite of the elevons.
    double const pitch = m_controls.pitch * 0.35, roll = m_controls.roll * 0.35;
    for (char const* name : {"elevon_li", "elevon_lo"}) { set(name, 0.5 + pitch - roll); }
    for (char const* name : {"elevon_ri", "elevon_ro"}) { set(name, 0.5 + pitch + roll); }
    set("foreplanes", 0.5 - pitch);
    set("rudder", 0.5 + m_controls.yaw * 0.4);
    set("le_flaps", std::clamp(m_aircraft.alpha() / 0.35, 0.0, 1.0));
    set("air_brake", m_aircraft.airbrake() * 0.5);
    set("x_wheels", gear);
  }

  /// Distance from the origin of the model to the lowest point of the wheels
  double wheel_height() const
  {
    auto const transforms = pose(m_model, nullptr, 0);
    float lowest = 0;
    for (std::size_t i = 0; i < m_model.nodes.size(); ++i) {
      if (!normalize_path(m_model.nodes[i].name).starts_with("ucleg")) { continue; }
      if (Mesh const* mesh = m_model.mesh(i, 0)) {
        for (auto const& buffer : mesh->buffers) {
          for (auto const& vertex : buffer.vertices) { lowest = std::min(lowest, transforms[i].apply(vertex.position).y); }
        }
      }
    }
    return lowest < 0 ? -lowest : 2;
  }

  Camera camera()
  {
    Vector const position = m_aircraft.position();
    Camera result;
    if (m_view == View::tower) {
      Vector const forward = normalize(position - m_tower);
      Vector const right = normalize(cross({0, 1, 0}, forward));
      return {m_tower, right, cross(forward, right), forward};
    }
    Attitude attitude = m_view == View::cockpit ? m_aircraft.attitude() : m_camera;
    attitude.rotate(0, 0, m_look[0]);
    attitude.rotate(m_look[1], 0, 0);
    result.right = attitude.right;
    result.up = attitude.up;
    result.forward = attitude.forward;
    if (m_view == View::cockpit) {
      Attitude const& a = m_aircraft.attitude();
      result.position = position + a.forward * 5 + a.up * 1.2;
    } else {
      result.position = position - result.forward * 24 + result.up * 5;
      result.position.y = std::max(result.position.y, m_scene.ground(result.position.x, result.position.z).height + 1.5);
    }
    return result;
  }

  void draw(int width, int height)
  {
    Camera const view = camera();
    m_scene.draw(view, width, height);

    if (m_view != View::cockpit) {
      animate(m_aircraft.gear());
      Attitude const& a = m_aircraft.attitude();
      Vector const offset = m_aircraft.position() - view.position;
      auto const f = [](double value) { return static_cast<float>(value); };
      Matrix const place{f(a.right.x), f(a.right.y), f(a.right.z), 0, f(a.up.x), f(a.up.y), f(a.up.z), 0,
                         f(a.forward.x), f(a.forward.y), f(a.forward.z), 0, f(offset.x), f(offset.y), f(offset.z), 1};
      std::vector<Matrix> nodes;
      for (auto const& transform : pose(m_model, nullptr, 0)) { nodes.push_back(to_matrix(transform) * place); }
      m_renderer.begin_foreground(view.view_projection(width, height, 0.5f, 3000));
      for (bool const blended : {false, true}) { m_renderer.draw(m_renderable, m_model, nodes, f(length(offset)), blended); }
    }
    draw_hud(view, width, height);
  }

  void draw_hud(Camera const& view, int width, int height)
  {
    Lines lines;
    float const w = static_cast<float>(width), h = static_cast<float>(height);
    float const size = std::max(h / 50, 10.0f);
    float const focus = h / 2 / std::tan(Camera::FOV / 2);
    auto const project = [&](Vector const& direction) -> std::optional<Lines::Point> {
      double const depth = dot(direction, view.forward);
      if (depth < 0.2) { return std::nullopt; }
      return Lines::Point{w / 2 + focus * static_cast<float>(dot(direction, view.right) / depth),
                          h / 2 - focus * static_cast<float>(dot(direction, view.up) / depth)};
    };
    auto const visible = [&](Lines::Point const& p) { return std::abs(p[0] - w / 2) < w * 0.25f && std::abs(p[1] - h / 2) < h * 0.36f; };

    Attitude const& a = m_aircraft.attitude();
    if (m_view != View::tower) {
      // Pitch ladder, around the heading of the nose
      double const heading = a.heading();
      for (int angle = -80; angle <= 80; angle += 10) {
        auto const at = [&](double side, double lower) {
          Attitude const rung = Attitude::from_angles(heading, (angle - lower) * DEGREE);
          return project(rung.forward + rung.right * side);
        };
        double const outer = angle == 0 ? 0.25 : 0.14;
        for (double const side : {-1.0, 1.0}) {
          auto const p = at(side * 0.06, 0), q = at(side * outer, 0);
          if (!p || !q || !visible(*p) || !visible(*q)) { continue; }
          lines.line(*p, *q);
          if (angle == 0) { continue; }
          if (auto const end = at(side * outer, angle > 0 ? 0.8 : -0.8)) { lines.line(*q, *end); }
          if (auto const label = at(side * (outer + 0.025), -0.4)) { lines.text(*label, std::to_string(std::abs(angle)), size * 0.7f, 0.5f); }
        }
      }
      if (auto const nose = project(a.forward)) {
        auto const [x, y] = *nose;
        lines.line({x - size * 0.6f, y}, {x - size * 0.2f, y});
        lines.line({x + size * 0.2f, y}, {x + size * 0.6f, y});
        lines.line({x, y - size * 0.6f}, {x, y - size * 0.2f});
      }
      // Where the aircraft is really going to
      if (m_aircraft.speed() > 15) {
        if (auto const path = project(normalize(m_aircraft.velocity()))) {
          auto const [x, y] = *path;
          lines.circle(*path, size * 0.4f);
          lines.line({x - size * 1.2f, y}, {x - size * 0.4f, y});
          lines.line({x + size * 0.4f, y}, {x + size * 1.2f, y});
          lines.line({x, y - size * 0.9f}, {x, y - size * 0.4f});
        }
      }
    }

    float const left = w * 0.16f, right = w * 0.84f, middle = h / 2;
    double const degrees = a.heading() / DEGREE;
    int const heading = static_cast<int>(std::lround(degrees < 0 ? degrees + 360 : degrees)) % 360;
    lines.text({w / 2, h * 0.06f}, std::format("{:03}", heading), size * 1.2f, 0.5f);
    lines.text({left, middle - size}, std::format("{:.0f}", m_aircraft.speed() / KNOT), size * 1.4f, 1);
    lines.text({left, middle + size}, std::format("M {:.2f}", m_aircraft.mach()), size * 0.8f, 1);
    lines.text({left, middle + size * 2.4f}, std::format("G {:.1f}", m_aircraft.load()), size * 0.8f, 1);
    lines.text({left, middle + size * 3.8f}, std::format("AOA {:.0f}", m_aircraft.speed() > 15 ? m_aircraft.alpha() / DEGREE : 0.0), size * 0.8f, 1);
    lines.text({right, middle - size}, std::format("{:.0f}", m_aircraft.position().y / FOOT), size * 1.4f);
    lines.text({right, middle + size}, std::format("VS {:.0f}", m_aircraft.velocity().y / FOOT * 60), size * 0.8f);
    double const ground = m_aircraft.position().y - m_scene.ground(m_aircraft.position().x, m_aircraft.position().z).height;
    if (ground < 1500) { lines.text({right, middle + size * 2.4f}, std::format("R {:.0f}", ground / FOOT), size * 0.8f); }

    double const throttle = m_controls.throttle;
    std::string const thrust = throttle > Aircraft::REHEAT
      ? std::format("REHEAT {:.0f}%", (throttle - Aircraft::REHEAT) / (1 - Aircraft::REHEAT) * 100)
      : std::format("THR {:.0f}%", throttle / Aircraft::REHEAT * 100);
    lines.text({left, h * 0.88f}, thrust, size * 0.8f, 1);
    std::string state = m_aircraft.gear() == 1 ? "GEAR" : m_aircraft.gear() > 0 ? "GEAR MOVING" : "";
    if (m_controls.airbrake) { state += state.empty() ? "BRAKE" : " BRAKE"; }
    lines.text({right, h * 0.88f}, state, size * 0.8f);
    if (m_aircraft.crashed()) { lines.text({w / 2, h * 0.3f}, "CRASHED - R TO RESTART", size * 1.4f, 0.5f); }
    else if (m_paused) { lines.text({w / 2, h * 0.3f}, "PAUSED", size * 1.4f, 0.5f); }

    m_renderer.draw_lines(lines.points(), GREEN, width, height);
  }

  Renderer m_renderer;
  Scene m_scene;
  Model m_model;
  Renderable m_renderable;
  std::map<std::string, Animation> m_animations; ///< by name without extension
  SDL_Gamepad* m_gamepad = nullptr;

  World::Runway const* m_runway = nullptr;
  std::optional<double> m_altitude; ///< to start at
  Aircraft m_aircraft;
  Controls m_controls;
  std::array<double, 3> m_stick{}; ///< pitch, roll and yaw of the keyboard
  double m_pending = 0; ///< time that is not simulated yet
  double m_time = 0;

  View m_view;
  Attitude m_camera; ///< of the chase view
  std::array<double, 2> m_look{}; ///< to the right and up, in radians
  Vector m_tower;
  bool m_paused = false, m_quit = false;
};

void usage()
{
  std::cout <<
    "Usage: typhoonfly [OPTION]...\n"
    "\n"
    "Fly the Eurofighter Typhoon over the Iceland of the original game.\n"
    "\n"
    "  --archive FILE       typhoon.dat (default: search Steam libraries)\n"
    "  --names FILE         List of known paths (default: " TYPHOON_NAMES ")\n"
    "  --airfield NAME      Start here, part of a name is enough (default: Keflavik)\n"
    "  --list               List all airfields and exit\n"
    "  --altitude METERS    Start in the air above the airfield\n"
    "  --view NAME          cockpit, chase or tower (default: chase)\n"
    "  --time HH[:MM]       Time of the day (default: 12:00)\n"
    "  --weather NAME       clear or cloudy (default: clear)\n"
    "  --size WxH           Window size (default: 1280x800)\n"
    "  --screenshot FILE    Write a PNG and exit\n"
    "  --seconds SECONDS    Fly without input before the screenshot\n"
    "\n"
    "                       Keyboard         Gamepad\n"
    "Pitch, roll            Arrow keys       Left stick\n"
    "Rudder, steering       A, D             Shoulder buttons\n"
    "Throttle               W/S or =/-       Triggers\n"
    "Landing gear           U or G           Y\n"
    "Air and wheel brakes   B                B\n"
    "Look around            Left drag        Right stick\n"
    "View                   F1, F2, F3       Back\n"
    "Pause                  P                Start\n"
    "Restart                R                A after a crash\n"
    "\n"
    "T, Shift+T changes the time of the day, V the weather, a right click looks\n"
    "ahead again and Escape quits. To take off release the brakes with B, open the\n"
    "throttle and pull at 150 knots.\n";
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
    else if (arg == "--airfield") { options.airfield = value(); }
    else if (arg == "--altitude") { options.altitude = std::clamp(std::stod(value()), 50.0, 15000.0); }
    else if (arg == "--weather") { options.weather = value(); }
    else if (arg == "--screenshot") { options.screenshot = value(); }
    else if (arg == "--seconds") { options.seconds = std::stod(value()); }
    else if (arg == "--view") {
      std::string const view = value();
      if (view == "cockpit") { options.view = View::cockpit; }
      else if (view == "chase") { options.view = View::chase; }
      else if (view == "tower") { options.view = View::tower; }
      else { throw std::runtime_error("invalid view " + view); }
    }
    else if (arg == "--time") {
      std::string const time = value();
      int hour = 0, minute = 0;
      if (std::sscanf(time.c_str(), "%d:%d", &hour, &minute) < 1 || hour < 0 || hour > 23 || minute < 0 || minute > 59) {
        throw std::runtime_error("invalid time " + time);
      }
      options.hour = hour + minute / 60.0;
    }
    else if (arg == "--size") {
      std::string const size = value();
      if (std::sscanf(size.c_str(), "%dx%d", &options.width, &options.height) != 2 ||
          options.width < 1 || options.height < 1) { throw std::runtime_error("invalid size " + size); }
    }
    else { throw std::runtime_error("unknown option " + arg); }
  }
  if (options.archive.empty()) { options.archive = find_archive(); }
  if (options.archive.empty()) { throw std::runtime_error("typhoon.dat not found, use --archive"); }

  Archive archive{std::filesystem::path(options.archive)};
  archive.add_paths(std::filesystem::path(options.names));
  if (list) {
    for (auto const& runway : load_world(archive, options.world).runways) {
      std::cout << std::format("{:<20} {:.0f} m, heading {:03.0f}\n", runway.airfield, runway.length, runway.heading / DEGREE);
    }
    return 0;
  }
  Game game(archive, options);
  if (options.screenshot.empty()) { game.run(); }
  else { game.screenshot(options.screenshot, options.width, options.height, options.seconds); }
  return 0;
}

} // namespace

int main(int argc, char** argv)
{
  try {
    return run({argv + 1, argv + argc});
  } catch (std::exception const& error) {
    std::cerr << "typhoonfly: " << error.what() << "\n";
    return 1;
  }
}
