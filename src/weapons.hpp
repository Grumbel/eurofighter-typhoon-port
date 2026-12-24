// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstddef>
#include <functional>
#include <optional>
#include <vector>

#include "flight.hpp"

namespace typhoon {

/// Something that can be hit
struct Target
{
  std::size_t id;
  Vector position, velocity;
  double radius;

  /// For things that are not round: where a line hits it, as a part of the
  /// line. The radius has to be large enough for all of it.
  std::function<std::optional<double>(Vector const& from, Vector const& to)> surface = {};
};

/// Cannon and missiles of the player. The numbers are rough published figures.
class Weapons
{
public:
  static constexpr double MUZZLE_SPEED = 1025;
  static constexpr double CANNON_DAMAGE = 2, MISSILE_DAMAGE = 60;
  static constexpr double SHORT_RANGE = 12000, LONG_RANGE = 60000;
  static constexpr int ROUNDS = 150, SHORT_MISSILES = 6, LONG_MISSILES = 8;

  struct Bullet
  {
    Vector position, velocity;
    double age = 0;
  };

  struct Missile
  {
    Vector position, velocity;
    std::optional<std::size_t> target;
    double age = 0;
  };

  struct Hit
  {
    std::optional<std::size_t> target; ///< none for the ground
    Vector position;
    double damage;
  };

  void rearm() { *this = {}; }

  /// Call it before each step as long as the trigger is pressed
  void fire_cannon(Vector const& muzzle, Vector const& forward, Vector const& velocity);

  /// Whether a missile is left that can reach the target, which has to be ahead
  bool can_launch(Vector const& position, Vector const& forward, Vector const& target) const;
  bool launch(Vector const& position, Vector const& forward, Vector const& velocity, Target const& target);

  /// Ground tells the height at a position
  std::vector<Hit> step(double seconds, std::vector<Target> const& targets, std::function<double(double, double)> const& ground);

  /// Direction in which the cannon will hit something that moves on like now
  static Vector aim(Vector const& position, Vector const& velocity, Vector const& forward, Target const& target);

  std::vector<Bullet> const& bullets() const { return m_bullets; }
  std::vector<Missile> const& missiles() const { return m_missiles; }
  int rounds() const { return m_rounds; }
  int short_missiles() const { return m_short; }
  int long_missiles() const { return m_long; }

private:
  std::vector<Bullet> m_bullets;
  std::vector<Missile> m_missiles;
  int m_rounds = ROUNDS, m_short = SHORT_MISSILES, m_long = LONG_MISSILES;
  double m_loading = 0; ///< time until the next round
};

} // namespace typhoon
