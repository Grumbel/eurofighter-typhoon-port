// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <functional>
#include <optional>
#include <vector>

#include "flight.hpp"
#include "model.hpp"
#include "weapons.hpp"

namespace typhoon {

/// A giant lizard that wanders around and does not like aircraft. Works with
/// any model, nodes with the names of data/models/kaiju.rig are animated.
class Monster
{
public:
  static constexpr double HEALTH = 600;
  static constexpr double SIGHT = 5000; ///< turns towards aircraft within this distance
  static constexpr double BREATH_RANGE = 2500;
  static constexpr double BREATH_RADIUS = 14;

  enum class Breath { ready, charging, firing, resting };

  Monster() = default;
  Monster(Model model, Vector const& home, double heading);

  /// Prey is where the aircraft is, if there is one
  void step(double seconds, std::optional<Vector> const& prey, std::function<Surface(double, double)> const& ground);
  void hit(double damage);

  /// Whether something at this position is in the breath
  bool burns(Vector const& position) const;

  Vector const& position() const { return m_position; }
  Attitude attitude() const;
  Vector center() const; ///< to aim at
  std::vector<NodeTransform> const& pose() const { return m_pose; }
  std::vector<Target> targets(std::size_t id) const;

  double health() const { return m_health; }
  bool dead() const { return m_health <= 0; }
  Breath breath() const { return m_breath; }
  double glow() const; ///< of the plates on its back, 0 to 1
  Vector mouth() const;
  Vector const& aim() const { return m_aim; } ///< direction of the breath
  double breath_length() const;

private:
  struct Ball
  {
    std::size_t node;
    Vec3 center;
    float radius;
  };

  void animate();
  Vector to_world(Vec3 const& position) const;

  Model m_model;
  std::vector<NodeTransform> m_pose;
  std::vector<Ball> m_balls; ///< what can be hit
  float m_height = 1;
  std::optional<std::size_t> m_head;
  Vec3 m_mouth; ///< relative to the head

  Vector m_home, m_position;
  double m_heading = 0, m_walk = 0, m_step = 0, m_time = 0;
  double m_health = HEALTH, m_fallen = 0, m_flinch = 0;
  int m_corner = 0; ///< of the square it walks around
  Breath m_breath = Breath::ready;
  double m_timer = 0;
  double m_look = 0, m_nod = 0; ///< of the head
  Vector m_aim{0, 0, 1};
};

} // namespace typhoon
