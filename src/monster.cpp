// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "monster.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace typhoon {

namespace {

constexpr double PI = std::numbers::pi;
constexpr double WALKING_SPEED = 12, STRIDE = 60;
constexpr double WANDERING = 700; ///< size of its territory
constexpr double DEPTH = 15; ///< how far it is in the water
constexpr double CHARGING_TIME = 2.5, FIRING_TIME = 3, RESTING_TIME = 7;
constexpr double AIMING_SPEED = 0.10; ///< in radians per second, so that one can escape

double wrap(double angle) { return std::remainder(angle, 2 * PI); }
double approach(double value, double target, double step) { return value + std::clamp(target - value, -step, step); }

/// First around X, which nods forward, then around Y, which turns to the right
std::array<float, 9> rotation(double nod, double turn)
{
  float const c = static_cast<float>(std::cos(nod)), s = static_cast<float>(std::sin(nod));
  float const d = static_cast<float>(std::cos(turn)), t = static_cast<float>(std::sin(turn));
  return {d, 0, -t, s * t, c, s * d, c * t, -s, c * d};
}

} // namespace

Monster::Monster(Model model, Vector const& home, double heading) :
  m_model(std::move(model)), m_home(home), m_position(home), m_heading(heading)
{
  for (std::size_t i = 0; i < m_model.nodes.size(); ++i) {
    Mesh const* mesh = m_model.mesh(i, 0);
    if (!mesh) { continue; }
    std::vector<Vec3> points;
    for (auto const& buffer : mesh->buffers) {
      for (auto const& vertex : buffer.vertices) { points.push_back(vertex.position); }
    }
    if (points.empty()) { continue; }
    if (m_model.nodes[i].name == "head") {
      m_head = i;
      Vec3 const front = *std::max_element(points.begin(), points.end(), [](auto const& a, auto const& b) { return a.z < b.z; });
      m_mouth = {0, front.y - 2, front.z};
    }
    // Several balls along the longest side fit better than one
    Vec3 const &low = mesh->box_min, &high = mesh->box_max;
    std::array<float, 3> const size{high.x - low.x, high.y - low.y, high.z - low.z};
    auto const axis = std::max_element(size.begin(), size.end()) - size.begin();
    auto const along = [&](Vec3 const& p) { return axis == 0 ? p.x - low.x : axis == 1 ? p.y - low.y : p.z - low.z; };
    constexpr int COUNT = 3;
    for (int k = 0; k < COUNT; ++k) {
      Vec3 from{1e9f, 1e9f, 1e9f}, to{-1e9f, -1e9f, -1e9f};
      for (auto const& p : points) {
        float const place = along(p) / std::max(size[static_cast<std::size_t>(axis)], 1e-3f) * COUNT;
        if (place < static_cast<float>(k) || place > static_cast<float>(k + 1)) { continue; }
        from = {std::min(from.x, p.x), std::min(from.y, p.y), std::min(from.z, p.z)};
        to = {std::max(to.x, p.x), std::max(to.y, p.y), std::max(to.z, p.z)};
      }
      if (from.x > to.x) { continue; }
      m_balls.push_back({i, {(from.x + to.x) / 2, (from.y + to.y) / 2, (from.z + to.z) / 2},
                         (to.x - from.x + to.y - from.y + to.z - from.z) / 6});
    }
  }
  m_pose = typhoon::pose(m_model, nullptr, 0);
  for (auto const& ball : m_balls) { m_height = std::max(m_height, m_pose[ball.node].apply(ball.center).y + ball.radius); }
  animate();
}

Attitude Monster::attitude() const
{
  // Falls on its face
  double const fall = m_fallen * m_fallen;
  return Attitude::from_angles(m_heading, -fall * 80 * PI / 180);
}

Vector Monster::to_world(Vec3 const& position) const
{
  Attitude const a = attitude();
  return m_position + a.right * static_cast<double>(position.x) + a.up * static_cast<double>(position.y) + a.forward * static_cast<double>(position.z);
}

Vector Monster::center() const { return m_position + attitude().up * (m_height * 0.55); }

Vector Monster::mouth() const
{
  return m_head ? to_world(m_pose[*m_head].apply(m_mouth)) : m_position + attitude().up * (m_height * 0.9);
}

std::vector<Target> Monster::targets(std::size_t id) const
{
  if (dead()) { return {}; }
  // The first one is what missiles fly to
  std::vector<Target> result{{id, center(), {}, m_height * 0.12}};
  for (auto const& ball : m_balls) { result.push_back({id, to_world(m_pose[ball.node].apply(ball.center)), {}, ball.radius}); }
  return result;
}

double Monster::glow() const
{
  switch (m_breath) {
    case Breath::charging: return m_timer / CHARGING_TIME;
    case Breath::firing: return 1;
    case Breath::resting: return std::max(1 - m_timer, 0.0);
    default: return 0;
  }
}

double Monster::breath_length() const
{
  // Ends on the ground
  double const height = mouth().y - m_position.y;
  return m_aim.y < 0 ? std::min(BREATH_RANGE, -height / m_aim.y) : BREATH_RANGE;
}

bool Monster::burns(Vector const& position) const
{
  if (m_breath != Breath::firing) { return false; }
  Vector const from = mouth();
  double const along = std::clamp(dot(position - from, m_aim), 0.0, breath_length());
  return length(position - from - m_aim * along) < BREATH_RADIUS;
}

void Monster::hit(double damage)
{
  if (dead()) { return; }
  m_health = std::max(m_health - damage, 0.0);
  if (damage > 10) { m_flinch = 1; }
  if (dead()) { m_breath = Breath::ready; }
}

void Monster::step(double seconds, std::optional<Vector> const& prey, std::function<Surface(double, double)> const& ground)
{
  m_time += seconds;
  m_flinch = std::max(m_flinch - seconds, 0.0);
  double speed = 0;
  if (dead()) {
    m_fallen = std::min(m_fallen + seconds / 4, 1.0);
  } else {
    Vector const offset = prey ? *prey - mouth() : Vector{};
    double const distance = prey ? length(offset) : 1e9;
    double direction = 0;
    if (distance < SIGHT) {
      direction = std::atan2(offset.x, offset.z);
    } else {
      double const x = m_home.x + (m_corner == 1 || m_corner == 2 ? WANDERING : 0);
      double const z = m_home.z + (m_corner >= 2 ? WANDERING : 0);
      if (std::hypot(x - m_position.x, z - m_position.z) < 60) { m_corner = (m_corner + 1) % 4; }
      direction = std::atan2(x - m_position.x, z - m_position.z);
      speed = WALKING_SPEED;
    }
    double const error = wrap(direction - m_heading);
    m_heading = wrap(m_heading + std::clamp(error, -0.2 * seconds, 0.2 * seconds));

    // The head turns faster than the body
    double const pitch = distance < SIGHT ? std::atan2(offset.y, std::hypot(offset.x, offset.z)) : 0;
    m_look = approach(m_look, distance < SIGHT ? std::clamp(error, -0.9, 0.9) : 0.3 * std::sin(m_time * 0.4), 0.8 * seconds);
    m_nod = approach(m_nod, std::clamp(-pitch, -0.7, 0.5), 0.6 * seconds);

    m_timer += seconds;
    bool const in_reach = distance < BREATH_RANGE && std::abs(error) < 1.0;
    switch (m_breath) {
      case Breath::ready:
        m_timer = 0;
        if (in_reach) { m_breath = Breath::charging; }
        break;
      case Breath::charging:
        if (m_timer < CHARGING_TIME) { break; }
        m_timer = 0;
        m_breath = in_reach ? Breath::firing : Breath::ready;
        m_aim = normalize(offset);
        break;
      case Breath::firing: {
        if (prey) {
          Vector const wanted = normalize(offset);
          double const angle = std::acos(std::clamp(dot(m_aim, wanted), -1.0, 1.0));
          m_aim = angle < 1e-6 ? wanted : normalize(m_aim + (wanted - m_aim) * std::min(AIMING_SPEED * seconds / angle, 1.0));
        }
        if (m_timer > FIRING_TIME) { m_timer = 0; m_breath = Breath::resting; }
        break;
      }
      case Breath::resting:
        if (m_timer > RESTING_TIME) { m_breath = Breath::ready; }
        break;
    }
  }

  m_walk = approach(m_walk, speed / WALKING_SPEED, seconds);
  m_step += m_walk * WALKING_SPEED / STRIDE * 2 * PI * seconds;
  m_position = m_position + attitude().forward * (dead() ? 0 : m_walk * WALKING_SPEED * seconds);
  Surface const surface = ground(m_position.x, m_position.z);
  double const height = surface.height - (surface.water ? DEPTH : 0);
  m_position.y = std::abs(height - m_position.y) > 100 ? height : approach(m_position.y, height, 10 * seconds);
  animate();
}

void Monster::animate()
{
  double const swing = std::sin(m_step) * m_walk;
  double const open = m_breath == Breath::firing ? 0.55 : m_breath == Breath::charging ? 0.35 * m_timer / CHARGING_TIME
    : m_flinch > 0 ? 0.5 * std::sin(m_flinch * PI) : 0.08 + 0.05 * std::sin(m_time * 1.3);
  for (auto& node : m_model.nodes) {
    std::string const& name = node.name;
    if (name == "leg_l") { node.rotation = rotation(swing * 0.4, 0); }
    else if (name == "leg_r") { node.rotation = rotation(-swing * 0.4, 0); }
    else if (name == "body") { node.rotation = rotation(0.04 * std::sin(m_time * 1.1) - 0.15 * std::sin(m_flinch * PI), 0.06 * swing); }
    else if (name == "head") { node.rotation = rotation(m_nod, m_look); }
    else if (name == "jaw") { node.rotation = rotation(open, 0); }
    else if (name == "arm_l") { node.rotation = rotation(-swing * 0.3 - 0.1 + 0.1 * std::sin(m_time * 0.9), 0); }
    else if (name == "arm_r") { node.rotation = rotation(swing * 0.3 - 0.1 + 0.1 * std::sin(m_time * 0.9 + 1), 0); }
    else if (name.starts_with("tail") && name.size() == 5) {
      double const number = name[4] - '1';
      // It stays on the ground when the rest falls forward
      double const drop = number == 0 ? -1.08 * m_fallen * m_fallen : 0;
      node.rotation = rotation(drop, 0.16 * std::sin(m_time * 0.9 - number * 0.7) * (dead() ? 1 - m_fallen : 1));
    }
  }
  m_pose = typhoon::pose(m_model, nullptr, 0);
}

} // namespace typhoon
