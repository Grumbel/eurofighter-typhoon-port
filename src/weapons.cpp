// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "weapons.hpp"

#include <algorithm>
#include <cmath>

namespace typhoon {

namespace {

constexpr double GRAVITY = 9.81;
constexpr double ROUNDS_PER_SECOND = 28;
constexpr double BULLET_LIFE = 3, MISSILE_LIFE = 60;
constexpr double FUZE = 8; ///< a missile explodes at this distance
constexpr double MISSILE_SPEED = 1000, MISSILE_ACCELERATION = 250;
constexpr double MISSILE_TURN = 350; ///< m/s^2 sideways
constexpr double SEEKER = 0.7; ///< cosine of the angle in which it can be launched

/// When something at the offset with a relative velocity is within the radius
/// during the step, as a part of it
std::optional<double> meet(Vector const& offset, Vector const& motion, double radius)
{
  double const a = dot(motion, motion), b = dot(offset, motion), c = dot(offset, offset) - radius * radius;
  if (c <= 0) { return 0; }
  double const root = b * b - a * c;
  if (a <= 0 || root < 0) { return std::nullopt; }
  double const t = (-b - std::sqrt(root)) / a;
  return t >= 0 && t <= 1 ? std::optional(t) : std::nullopt;
}

} // namespace

void Weapons::fire_cannon(Vector const& muzzle, Vector const& forward, Vector const& velocity)
{
  while (m_loading <= 0 && m_rounds > 0) {
    Vector const speed = velocity + forward * MUZZLE_SPEED;
    // Those between two frames are a bit ahead already
    m_bullets.push_back({muzzle + forward * (MUZZLE_SPEED * -m_loading), speed});
    --m_rounds;
    m_loading += 1 / ROUNDS_PER_SECOND;
  }
}

bool Weapons::can_launch(Vector const& position, Vector const& forward, Vector const& target) const
{
  Vector const offset = target - position;
  double const distance = length(offset);
  double const range = m_long > 0 ? LONG_RANGE : m_short > 0 ? SHORT_RANGE : 0;
  return distance > 400 && distance < range && dot(offset, forward) > SEEKER * distance;
}

bool Weapons::launch(Vector const& position, Vector const& forward, Vector const& velocity, Target const& target)
{
  if (!can_launch(position, forward, target.position)) { return false; }
  // The short range ones are for what is close, as long as there are some
  bool const close = length(target.position - position) < SHORT_RANGE;
  int& count = m_short > 0 && (close || m_long == 0) ? m_short : m_long;
  --count;
  m_missiles.push_back({position, velocity, target.id});
  return true;
}

std::vector<Weapons::Hit> Weapons::step(double seconds, std::vector<Target> const& targets, std::function<double(double, double)> const& ground)
{
  std::vector<Hit> hits;
  // True if it is gone
  auto const move = [&](Vector& position, Vector const& velocity, double extra, double damage) {
    std::optional<double> first;
    Target const* hit = nullptr;
    for (auto const& target : targets) {
      auto t = meet(position - target.position, (velocity - target.velocity) * seconds, target.radius + extra);
      if (t && target.surface) { t = target.surface(position, position + (velocity - target.velocity) * seconds); }
      if (t && (!first || *t < *first)) { first = t; hit = &target; }
    }
    if (hit) {
      hits.push_back({hit->id, position + velocity * (seconds * *first), damage});
      return true;
    }
    position = position + velocity * seconds;
    double const height = ground(position.x, position.z);
    if (position.y > height) { return false; }
    hits.push_back({std::nullopt, {position.x, height, position.z}, damage});
    return true;
  };

  std::erase_if(m_bullets, [&](Bullet& bullet) {
    bullet.age += seconds;
    bullet.velocity.y -= GRAVITY * seconds;
    return move(bullet.position, bullet.velocity, 0, CANNON_DAMAGE) || bullet.age > BULLET_LIFE;
  });

  std::erase_if(m_missiles, [&](Missile& missile) {
    missile.age += seconds;
    double const speed = std::max(length(missile.velocity), 1.0);
    Vector direction = missile.velocity * (1 / speed);
    auto const target = std::find_if(targets.begin(), targets.end(), [&](auto const& t) { return t.id == missile.target; });
    if (target == targets.end()) { missile.target = std::nullopt; }
    else if (missile.age > 0.4) {
      // Fly to where the target is going to be
      Vector const offset = target->position - missile.position;
      double const time = length(offset) / std::max(speed, 300.0);
      Vector const wanted = normalize(offset + target->velocity * time);
      double const angle = std::acos(std::clamp(dot(direction, wanted), -1.0, 1.0));
      double const turn = MISSILE_TURN / speed * seconds;
      direction = angle <= turn ? wanted : normalize(direction * std::sin(angle - turn) + wanted * std::sin(turn));
    }
    missile.velocity = direction * std::min(speed + MISSILE_ACCELERATION * seconds, MISSILE_SPEED);
    return move(missile.position, missile.velocity, FUZE, MISSILE_DAMAGE) || missile.age > MISSILE_LIFE;
  });

  m_loading = std::max(m_loading - seconds, -seconds);
  return hits;
}

Vector Weapons::aim(Vector const& position, Vector const& velocity, Vector const& forward, Target const& target)
{
  // Where the round is compared to the target, seen from the shooter
  double const time = length(target.position - position) / MUZZLE_SPEED;
  return normalize(forward * (MUZZLE_SPEED * time) + (velocity - target.velocity) * time - Vector{0, GRAVITY * time * time / 2, 0});
}

} // namespace typhoon
