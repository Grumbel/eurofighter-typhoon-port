// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "cockpit.hpp"

#include <algorithm>
#include <cmath>
#include <format>

#include "lines.hpp"

namespace typhoon {

namespace {

std::string const DIRECTORY = "obj\\aircraft\\cockpit\\";
constexpr std::array<char const*, 3> SCREENS{"x_cptmfd", "x_cptmfd2", "x_cptmfd3"};

// The screens are square, everything on them is in these units
constexpr float SIZE = Renderer::Screen::SIZE;
constexpr float MIDDLE = SIZE / 2;
constexpr float TEXT = SIZE / 16;
constexpr Renderer::Color GREEN{0.3f, 1.0f, 0.4f};

constexpr double DEGREE = SDL_PI_D / 180;
constexpr double KNOT = 0.514444;
constexpr double FOOT = 0.3048;
constexpr double NAUTICAL_MILE = 1852;
constexpr double MAP_RANGE = 40 * NAUTICAL_MILE; ///< radius of the map

float f(double value) { return static_cast<float>(value); }

/// Around the origin, which is the eye. Angles as in Direct3D.
Matrix rotation_x(double angle)
{
  float const c = f(std::cos(angle)), s = f(std::sin(angle));
  return {1, 0, 0, 0, 0, c, s, 0, 0, -s, c, 0, 0, 0, 0, 1};
}

Matrix rotation_z(double angle)
{
  float const c = f(std::cos(angle)), s = f(std::sin(angle));
  return {c, s, 0, 0, -s, c, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
}

/// The aircraft in the middle, its heading is up
Lines draw_map(World const& world, Aircraft const& aircraft, Traffic const& traffic, std::optional<Vector> const& monster)
{
  Lines lines;
  double const heading = aircraft.attitude().heading();
  double const scale = MIDDLE * 0.9 / MAP_RANGE;
  auto const project = [&](double x, double z) {
    double const east = x - aircraft.position().x, north = z - aircraft.position().z;
    double const right = east * std::cos(heading) - north * std::sin(heading);
    double const ahead = east * std::sin(heading) + north * std::cos(heading);
    return Lines::Point{MIDDLE + f(right * scale), MIDDLE - f(ahead * scale)};
  };

  lines.circle({MIDDLE, MIDDLE}, MIDDLE * 0.9f);
  lines.circle({MIDDLE, MIDDLE}, MIDDLE * 0.45f);
  for (auto const& [name, angle] : {std::pair{"N", 0}, {"E", 90}, {"S", 180}, {"W", 270}}) {
    double const direction = angle * DEGREE - heading;
    lines.text({MIDDLE + f(std::sin(direction)) * MIDDLE * 0.8f, MIDDLE - f(std::cos(direction)) * MIDDLE * 0.8f - TEXT / 2}, name, TEXT, 0.5f);
  }
  // The aircraft
  lines.line({MIDDLE, MIDDLE - TEXT * 0.7f}, {MIDDLE, MIDDLE + TEXT * 0.7f});
  lines.line({MIDDLE - TEXT * 0.6f, MIDDLE + TEXT * 0.2f}, {MIDDLE + TEXT * 0.6f, MIDDLE + TEXT * 0.2f});

  // Friends are circles, enemies are triangles, both with their direction
  for (auto const& plane : traffic.planes()) {
    if (plane.state == Traffic::Plane::State::gone) { continue; }
    if (std::hypot(plane.position.x - aircraft.position().x, plane.position.z - aircraft.position().z) > MAP_RANGE * 0.95) { continue; }
    auto const [x, y] = project(plane.position.x, plane.position.z);
    float const size = TEXT * 0.3f;
    if (plane.enemy) {
      lines.line({x - size, y + size}, {x + size, y + size});
      lines.line({x + size, y + size}, {x, y - size});
      lines.line({x, y - size}, {x - size, y + size});
    } else {
      lines.circle({x, y}, size);
    }
    double const direction = plane.heading - heading;
    lines.line({x, y}, {x + f(std::sin(direction)) * TEXT, y - f(std::cos(direction)) * TEXT});
  }

  if (monster && std::hypot(monster->x - aircraft.position().x, monster->z - aircraft.position().z) < MAP_RANGE * 0.95) {
    auto const [x, y] = project(monster->x, monster->z);
    float const size = TEXT * 0.4f;
    lines.line({x - size, y - size}, {x + size, y + size});
    lines.line({x - size, y + size}, {x + size, y - size});
  }

  World::Runway const* nearest = nullptr;
  double distance = 0;
  for (auto const& runway : world.runways) {
    double const d = std::hypot(runway.x - aircraft.position().x, runway.z - aircraft.position().z);
    if (!nearest || d < distance) { nearest = &runway; distance = d; }
    if (d > MAP_RANGE * 0.95) { continue; }
    // Too small to be seen in its real size
    double const x = std::sin(runway.heading) * NAUTICAL_MILE * 1.5, z = std::cos(runway.heading) * NAUTICAL_MILE * 1.5;
    lines.line(project(runway.x - x, runway.z - z), project(runway.x + x, runway.z + z));
  }
  if (nearest) {
    std::string name = nearest->airfield;
    std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c) { return c == '_' ? ' ' : static_cast<char>(std::toupper(c)); });
    lines.text({0, SIZE - TEXT * 1.1f}, name.substr(0, 12), TEXT);
    lines.text({SIZE - 5, SIZE - TEXT * 1.1f}, std::format("{:.0f}", distance / NAUTICAL_MILE), TEXT, 1);
  }
  return lines;
}

Lines draw_systems(Aircraft const& aircraft, Controls const& controls)
{
  Lines lines;
  auto const bar = [&](float y, char const* name, double value) {
    float const left = SIZE * 0.42f, right = SIZE * 0.96f, bottom = y + TEXT;
    lines.text({SIZE * 0.04f, y}, name, TEXT);
    lines.line({left, y}, {right, y});
    lines.line({right, y}, {right, bottom});
    lines.line({right, bottom}, {left, bottom});
    lines.line({left, bottom}, {left, y});
    float const end = left + (right - left) * f(std::clamp(value, 0.0, 1.0));
    for (float x = left; x < end; x += 3) { lines.line({x, y + 3}, {x, bottom - 3}); }
  };
  double const thrust = aircraft.thrust();
  float const row = SIZE / 6;
  bar(row * 0.4f, "THRUST", thrust / Aircraft::REHEAT);
  bar(row * 1.4f, "REHEAT", (thrust - Aircraft::REHEAT) / (1 - Aircraft::REHEAT));
  bar(row * 2.4f, "AIRBRK", aircraft.airbrake());
  auto const state = [&](float y, char const* name, char const* value) {
    lines.text({SIZE * 0.04f, y}, name, TEXT);
    lines.text({SIZE * 0.42f, y}, value, TEXT);
  };
  state(row * 3.4f, "GEAR", aircraft.gear() == 0 ? "UP" : aircraft.gear() == 1 ? "DOWN" : "MOVING");
  state(row * 4.4f, "BRAKES", controls.airbrake ? "ON" : "OFF");
  return lines;
}

Lines draw_attitude(Aircraft const& aircraft)
{
  Lines lines;
  Attitude const& a = aircraft.attitude();
  Attitude const level = Attitude::from_angles(a.heading(), 0);
  // Directions of the horizon on the screen
  double x = dot(level.right, a.right), y = dot(level.right, a.up);
  double const norm = std::max(std::hypot(x, y), 1e-6);
  x /= norm;
  y /= norm;
  double const pitch = a.pitch() / DEGREE;
  float const scale = SIZE / 60; // per degree
  for (int angle = -90; angle <= 90; angle += 10) {
    double const above = (angle - pitch) * scale;
    if (std::abs(above) > MIDDLE * 0.65f) { continue; }
    auto const at = [&](double side) { return Lines::Point{MIDDLE + f(x * side - y * above), MIDDLE - f(y * side + x * above)}; };
    double const outer = angle == 0 ? MIDDLE * 0.7 : MIDDLE * 0.25;
    lines.line(at(-outer), at(outer));
    if (angle != 0) {
      auto const [u, v] = at(outer + TEXT);
      lines.text({u, v - TEXT * 0.35f}, std::to_string(std::abs(angle)), TEXT * 0.7f, 0.5f);
    }
  }
  lines.circle({MIDDLE, MIDDLE}, TEXT * 0.3f);
  lines.line({MIDDLE - TEXT * 2, MIDDLE}, {MIDDLE - TEXT * 0.3f, MIDDLE});
  lines.line({MIDDLE + TEXT * 0.3f, MIDDLE}, {MIDDLE + TEXT * 2, MIDDLE});

  int const heading = static_cast<int>(std::lround(a.heading() / DEGREE) + 360) % 360;
  lines.text({MIDDLE, 0}, std::format("{:03}", heading), TEXT, 0.5f);
  lines.text({0, SIZE - TEXT * 1.1f}, std::format("{:.0f}", aircraft.speed() / KNOT), TEXT);
  lines.text({SIZE - 5, SIZE - TEXT * 1.1f}, std::format("{:.0f}", aircraft.position().y / FOOT), TEXT, 1);
  return lines;
}

} // namespace

Cockpit::Part::Part(Scene& scene, std::string const& path) :
  model(scene.loader().load(path)),
  renderable(scene.loader(), scene.textures(), model)
{
}

Cockpit::Cockpit(Scene& scene, Renderer& renderer) :
  m_scene(scene),
  m_renderer(renderer),
  m_cockpit(scene, DIRECTORY + "hmf\\cpt_tst.hmf"),
  m_left_arm(scene, DIRECTORY + "dmf\\larm.dmf"),
  m_right_arm(scene, DIRECTORY + "dmf\\rarm.dmf")
{
  for (int i = 0; i < 9; ++i) {
    m_gauges[0].push_back(std::make_unique<Part>(scene, DIRECTORY + std::format("bmf\\d{}.fvf", i + 1)));
    m_gauges[1].push_back(std::make_unique<Part>(scene, DIRECTORY + std::format("bmf\\d0{}.fvf", i + 10)));
  }
  for (std::size_t i = 0; i < SCREENS.size(); ++i) {
    // The texture has a picture of the frame with its buttons around the screen
    auto const material = scene.loader().material(DIRECTORY, SCREENS[i]).value_or(Material{});
    std::optional<Image> image;
    if (!material.textures.empty()) { image = scene.loader().texture(DIRECTORY, material.textures.front()); }
    m_screens[i] = renderer.create_screen(image.value_or(Image{1, 1, false, false, {0, 0, 0, 255}}));
    for (auto& call : m_cockpit.renderable.calls()) {
      if (call.material == SCREENS[i]) { call.texture = m_screens[i].texture; call.lit = false; }
    }
  }
}

void Cockpit::draw_screens(Aircraft const& aircraft, Controls const& controls, Traffic const& traffic, std::optional<Vector> const& monster)
{
  m_renderer.draw_screen(m_screens[0], draw_map(m_scene.world(), aircraft, traffic, monster).points(), GREEN);
  m_renderer.draw_screen(m_screens[1], draw_systems(aircraft, controls).points(), GREEN);
  m_renderer.draw_screen(m_screens[2], draw_attitude(aircraft).points(), GREEN);
}

void Cockpit::set_lamp(std::string const& material, bool on)
{
  float const brightness = on ? 1.0f : 0.12f;
  for (auto& call : m_cockpit.renderable.calls()) {
    if (call.material == material) { call.diffuse = {brightness, brightness, brightness, 1}; }
  }
}

void Cockpit::draw(Aircraft const& aircraft, Controls const& controls, bool warning, Vector const& offset)
{
  for (char const* name : {"x_apilot", "x_bfuel", "x_ecm", "x_irlock", "x_lengine", "x_rengine", "x_mlaunch", "x_nflare",
                           "x_nochaff", "x_rlock", "x_wcdead", "x_blank1", "x_blank2", "x_blank3", "x_blank4", "x_blank5",
                           "x_blank6", "x_blank7", "x_blank8", "x_blank9", "x_blank010"}) { set_lamp(name, false); }
  set_lamp("x_abrake", aircraft.airbrake() > 0.05);
  set_lamp("x_wbrake", controls.airbrake && aircraft.on_ground());
  set_lamp("x_aburn", aircraft.thrust() > Aircraft::REHEAT);
  set_lamp("x_gup", aircraft.gear() == 0);
  set_lamp("x_lwarn", warning);
  set_lamp("x_rwarn", warning);

  Attitude const& a = aircraft.attitude();
  Matrix const place = to_matrix(a, offset);
  std::vector<Matrix> nodes;
  auto const transforms = pose(m_cockpit.model, nullptr, 0);
  for (std::size_t i = 0; i < transforms.size(); ++i) {
    Matrix node = to_matrix(transforms[i]);
    if (normalize_path(m_cockpit.model.nodes[i].name) == "x_horz") {
      // The pilot sees the rear of the ball, so it has to turn against the
      // pitch to show the ground when the nose is down. Rows are the axes of
      // the ball as seen from the aircraft.
      Attitude const level = Attitude::from_angles(a.heading(), 0);
      Attitude reversed = Attitude::from_angles(a.heading(), -a.pitch());
      reversed.rotate(0, a.bank(), 0);
      std::size_t row = 0;
      for (Vector const& axis : {level.right, level.up, level.forward}) {
        node[row++] = f(dot(axis, reversed.right));
        node[row++] = f(dot(axis, reversed.up));
        node[row++] = f(dot(axis, reversed.forward));
        ++row;
      }
    }
    nodes.push_back(node * place);
  }

  // Angles are from the game
  double const throttle = controls.throttle;
  double const pitch = (controls.pitch + 1) / 2, roll = (controls.roll + 1) / 2;
  Matrix const left_arm = rotation_x((throttle * 8 - 4) * 0.01) * place;
  Matrix const right_arm = rotation_x((pitch * 2 - 4.1) * 0.01) * rotation_z(((1 - roll) * 2 - 14.269) * 0.01) * place;
  auto const stage = static_cast<std::size_t>(std::clamp(aircraft.thrust(), 0.0, 1.0) * 8.9);

  for (bool const blended : {false, true}) {
    m_renderer.draw(m_left_arm.renderable, m_left_arm.model, {left_arm}, 0, blended);
    m_renderer.draw(m_right_arm.renderable, m_right_arm.model, {right_arm}, 0, blended);
    for (auto const& gauge : m_gauges) { m_renderer.draw(gauge[stage]->renderable, gauge[stage]->model, {place}, 0, blended); }
    m_renderer.draw(m_cockpit.renderable, m_cockpit.model, nodes, 0, blended);
  }
}

} // namespace typhoon
