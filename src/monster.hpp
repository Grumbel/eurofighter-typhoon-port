// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <array>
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

  enum class Breath { ready, charging, firing, resting };

  Monster() = default;
  explicit Monster(Model model);

  void place(Vector const& home, double heading);

  /// Compared to one that is 97 m tall
  double size() const { return m_size; }
  /// Large animals move slower for their size, and reach further
  double pace() const { return m_pace; }
  double territory() const { return 700 * m_pace; } ///< width of the square in which it walks around
  double sight() const { return 4000 * m_pace; } ///< turns towards aircraft within this distance
  double breath_range() const { return 2000 * m_pace; }
  double breath_radius() const { return 8 * m_pace; }

  /// Prey is where the aircraft is, if there is one
  void step(double seconds, std::optional<Vector> const& prey, std::function<Surface(double, double)> const& ground);
  void hit(double damage);

  /// Whether something at this position is in the breath
  bool burns(Vector const& position) const;

  Vector const& position() const { return m_position; }
  Attitude attitude() const;
  Vector center() const; ///< to aim at
  std::vector<NodeTransform> const& pose() const { return m_pose; }

  /// Empty if it is dead. Only valid as long as the monster does not move.
  std::optional<Target> target(std::size_t id) const;

  /// Where a line enters it, as a part of the line
  std::optional<double> strike(Vector const& from, Vector const& to) const;

  /// Roughly how far something is from its skin
  double distance(Vector const& position) const;

  double health() const { return m_health; }
  bool dead() const { return m_health <= 0; }
  Breath breath() const { return m_breath; }
  double glow() const; ///< of the plates on its back, 0 to 1
  Vector mouth() const;
  Vector const& aim() const { return m_aim; } ///< direction of the breath
  double breath_length() const;

private:
  /// What belongs to a node, relative to it
  struct Part
  {
    std::size_t node;
    std::vector<Vec3> points;
    std::vector<std::array<std::size_t, 3>> triangles;
    Vec3 center;
    float radius;
  };

  void animate();
  Vector to_world(Vec3 const& position) const;
  Vec3 to_part(Part const& part, Vector const& position) const;

  Model m_model;
  std::vector<NodeTransform> m_pose;
  std::vector<Part> m_parts;
  float m_height = 1;
  double m_size = 1, m_pace = 1;
  double m_reach = 1; ///< from the center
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
