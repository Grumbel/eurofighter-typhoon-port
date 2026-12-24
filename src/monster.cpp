// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "monster.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace typhoon {

namespace {

constexpr double PI = std::numbers::pi;
// For one that is 97 m tall
constexpr double WALKING_SPEED = 12, STRIDE = 60;
constexpr double DEPTH = 15; ///< how far it is in the water
constexpr double FOOTPRINT = 13;

// It has to be possible to escape from the breath. Its aim is fixed for a moment
// before it starts, and can hardly follow after that.
constexpr double CHARGING_TIME = 4, FIRING_TIME = 3, RESTING_TIME = 10;
constexpr double WARNING_TIME = 1; ///< at the end of charging
constexpr double AIMING_SPEED = 0.005; ///< in radians per second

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

Monster::Monster(Model model) : m_model(std::move(model))
{
  for (std::size_t i = 0; i < m_model.nodes.size(); ++i) {
    Mesh const* mesh = m_model.mesh(i, 0);
    if (!mesh) { continue; }
    Part part{i, {}, {}, {}, 0};
    for (auto const& buffer : mesh->buffers) {
      std::size_t const base = part.points.size();
      for (auto const& vertex : buffer.vertices) { part.points.push_back(vertex.position); }
      for (auto const& submesh : buffer.submeshes) {
        for (std::size_t k = 0; k + 2 < submesh.indices.size(); k += 3) {
          part.triangles.push_back({base + submesh.indices[k], base + submesh.indices[k + 1], base + submesh.indices[k + 2]});
        }
      }
    }
    if (part.points.empty()) { continue; }
    if (m_model.nodes[i].name == "head") {
      m_head = i;
      m_mouth = *std::max_element(part.points.begin(), part.points.end(), [](auto const& a, auto const& b) { return a.z < b.z; });
      m_mouth.x = 0;
    }
    Vec3 const &low = mesh->box_min, &high = mesh->box_max;
    part.center = {(low.x + high.x) / 2, (low.y + high.y) / 2, (low.z + high.z) / 2};
    for (auto const& p : part.points) {
      part.radius = std::max(part.radius, std::hypot(p.x - part.center.x, p.y - part.center.y, p.z - part.center.z));
    }
    m_parts.push_back(std::move(part));
  }
  m_pose = typhoon::pose(m_model, nullptr, 0);
  for (auto const& part : m_parts) {
    for (auto const& point : part.points) { m_height = std::max(m_height, m_pose[part.node].apply(point).y); }
  }
  m_size = m_height / 97;
  m_pace = std::sqrt(m_size);
  m_mouth.y -= static_cast<float>(2 * m_size);
  // A bit more, because the parts move
  for (auto const& part : m_parts) {
    m_reach = std::max(m_reach, (length(to_world(m_pose[part.node].apply(part.center)) - center()) + part.radius) * 1.3);
  }
  animate();
}

void Monster::place(Vector const& home, double heading)
{
  m_home = m_position = home;
  m_heading = heading;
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

std::optional<Target> Monster::target(std::size_t id) const
{
  if (dead()) { return std::nullopt; }
  return Target{id, center(), {}, m_reach, [this](Vector const& from, Vector const& to) { return strike(from, to); }};
}

Vec3 Monster::to_part(Part const& part, Vector const& position) const
{
  Attitude const a = attitude();
  Vector const offset = position - m_position;
  auto const& [r, origin] = m_pose[part.node];
  float const x = static_cast<float>(dot(offset, a.right)) - origin.x, y = static_cast<float>(dot(offset, a.up)) - origin.y,
              z = static_cast<float>(dot(offset, a.forward)) - origin.z;
  return {x * r[0] + y * r[1] + z * r[2], x * r[3] + y * r[4] + z * r[5], x * r[6] + y * r[7] + z * r[8]};
}

std::optional<double> Monster::strike(Vector const& from, Vector const& to) const
{
  auto const minus = [](Vec3 const& a, Vec3 const& b) { return Vec3{a.x - b.x, a.y - b.y, a.z - b.z}; };
  auto const times = [](Vec3 const& a, Vec3 const& b) { return a.x * b.x + a.y * b.y + a.z * b.z; };
  auto const cross = [](Vec3 const& a, Vec3 const& b) { return Vec3{a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; };
  std::optional<double> first;
  for (auto const& part : m_parts) {
    Vec3 const start = to_part(part, from), way = minus(to_part(part, to), start);
    Vec3 const offset = minus(part.center, start);
    float const t = std::clamp(times(offset, way) / std::max(times(way, way), 1e-9f), 0.0f, 1.0f);
    if (std::hypot(offset.x - way.x * t, offset.y - way.y * t, offset.z - way.z * t) > part.radius) { continue; }
    for (auto const& [i, j, k] : part.triangles) {
      Vec3 const a = part.points[i], e = minus(part.points[j], a), f = minus(part.points[k], a);
      Vec3 const p = cross(way, f), q = minus(start, a);
      float const area = times(e, p);
      if (area == 0) { continue; }
      float const u = times(q, p) / area;
      if (u < 0 || u > 1) { continue; }
      Vec3 const n = cross(q, e);
      float const v = times(way, n) / area, along = times(f, n) / area;
      if (v < 0 || u + v > 1 || along < 0 || along > 1) { continue; }
      if (!first || along < *first) { first = along; }
    }
  }
  return first;
}

double Monster::distance(Vector const& position) const
{
  float closest = 1e9f;
  for (auto const& part : m_parts) {
    Vec3 const p = to_part(part, position);
    if (std::hypot(p.x - part.center.x, p.y - part.center.y, p.z - part.center.z) - part.radius > closest) { continue; }
    for (auto const& point : part.points) { closest = std::min(closest, std::hypot(p.x - point.x, p.y - point.y, p.z - point.z)); }
  }
  return static_cast<double>(closest);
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
  return m_aim.y < 0 ? std::min(breath_range(), -height / m_aim.y) : breath_range();
}

bool Monster::burns(Vector const& position) const
{
  if (m_breath != Breath::firing) { return false; }
  Vector const from = mouth();
  double const along = std::clamp(dot(position - from, m_aim), 0.0, breath_length());
  return length(position - from - m_aim * along) < breath_radius();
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
  double const slow = seconds / m_pace; ///< for everything that moves
  m_time += slow;
  m_flinch = std::max(m_flinch - slow, 0.0);
  double speed = 0;
  if (dead()) {
    m_fallen = std::min(m_fallen + slow / 4, 1.0);
  } else {
    Vector const offset = prey ? *prey - mouth() : Vector{};
    double const distance = prey ? length(offset) : 1e9;
    double direction = 0;
    if (distance < sight()) {
      direction = std::atan2(offset.x, offset.z);
    } else {
      double const x = m_home.x + (m_corner == 1 || m_corner == 2 ? territory() : 0);
      double const z = m_home.z + (m_corner >= 2 ? territory() : 0);
      if (std::hypot(x - m_position.x, z - m_position.z) < 60 * m_size) { m_corner = (m_corner + 1) % 4; }
      direction = std::atan2(x - m_position.x, z - m_position.z);
      speed = WALKING_SPEED;
    }
    double const error = wrap(direction - m_heading);
    m_heading = wrap(m_heading + std::clamp(error, -0.2 * slow, 0.2 * slow));

    // The head turns faster than the body
    double const pitch = distance < sight() ? std::atan2(offset.y, std::hypot(offset.x, offset.z)) : 0;
    m_look = approach(m_look, distance < sight() ? std::clamp(error, -0.9, 0.9) : 0.3 * std::sin(m_time * 0.4), 0.8 * slow);
    m_nod = approach(m_nod, std::clamp(-pitch, -0.7, 0.5), 0.6 * slow);

    m_timer += seconds;
    bool const in_reach = distance < breath_range() && std::abs(error) < 1.0;
    switch (m_breath) {
      case Breath::ready:
        m_timer = 0;
        if (in_reach) { m_breath = Breath::charging; }
        break;
      case Breath::charging:
        if (m_timer < CHARGING_TIME - WARNING_TIME) { m_aim = normalize(offset); }
        if (m_timer < CHARGING_TIME) { break; }
        m_timer = 0;
        m_breath = in_reach ? Breath::firing : Breath::ready;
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

  m_walk = approach(m_walk, speed / WALKING_SPEED, slow);
  m_step += m_walk * WALKING_SPEED / STRIDE * 2 * PI * slow;
  m_position = m_position + Vector{std::sin(m_heading), 0, std::cos(m_heading)} * (dead() ? 0 : m_walk * WALKING_SPEED * m_pace * seconds);
  // The feet do not follow the ground, but rather sink in than hover
  double height = 1e9;
  for (auto const& [x, z] : {std::pair{0, 0}, {-1, -1}, {-1, 1}, {1, -1}, {1, 1}}) {
    Surface const surface = ground(m_position.x + x * FOOTPRINT * m_size, m_position.z + z * FOOTPRINT * m_size);
    height = std::min(height, surface.height - (surface.water ? DEPTH * m_size : 0));
  }
  m_position.y = std::abs(height - m_position.y) > 100 * m_size ? height : approach(m_position.y, height, 10 * m_pace * seconds);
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
