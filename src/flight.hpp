// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <array>
#include <cmath>

namespace typhoon {

/// For things in the world, for which floats are not precise enough
struct Vector
{
  double x = 0, y = 0, z = 0;
};

inline Vector operator+(Vector const& a, Vector const& b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline Vector operator-(Vector const& a, Vector const& b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline Vector operator*(Vector const& a, double s) { return {a.x * s, a.y * s, a.z * s}; }
inline double dot(Vector const& a, Vector const& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline double length(Vector const& a) { return std::sqrt(dot(a, a)); }

/// Zero stays zero
inline Vector normalize(Vector const& a)
{
  double const l = length(a);
  return l > 0 ? a * (1 / l) : a;
}

/// The ground or the sea below a position
struct Surface
{
  double height = 0;
  Vector normal{0, 1, 0};
  bool water = false;
};

/// Orthogonal directions. X is right, Y is up, Z is forward.
struct Attitude
{
  Vector right{1, 0, 0}, up{0, 1, 0}, forward{0, 0, 1};

  static Attitude from_angles(double heading, double pitch);

  /// Angles in radians: nose up, right wing down, nose to the right
  void rotate(double pitch, double roll, double yaw);

  double heading() const { return std::atan2(forward.x, forward.z); } ///< clockwise from north
  double pitch() const { return std::asin(std::fmin(std::fmax(forward.y, -1), 1)); }
  double bank() const { return std::atan2(-right.y, up.y); } ///< positive to the right
};

struct Controls
{
  double pitch = 0; ///< -1 to 1, positive pulls the nose up
  double roll = 0; ///< positive to the right
  double yaw = 0; ///< positive to the right
  double throttle = 0; ///< 0 to 1, reheat above Aircraft::REHEAT
  bool gear = true;
  bool airbrake = false; ///< also applies the wheel brakes
};

/// A simple flight model of a Eurofighter Typhoon with a flight control system
/// that limits load and angle of attack. The one of the original game is not
/// known, this one is based on published figures: mass, wing area and thrust.
/// All units are SI.
class Aircraft
{
public:
  static constexpr double GRAVITY = 9.81;
  static constexpr double REHEAT = 0.8;

  /// Height of the origin above the ground when standing on its wheels
  explicit Aircraft(double wheel_height = 2.0) : m_wheel_height(wheel_height) {}

  void place_on_ground(double x, double z, double heading, Surface const& surface);
  void place_in_air(Vector const& position, double heading, double speed);

  /// Use steps of 1/60 seconds or less. The surface is the one below the aircraft.
  void step(double seconds, Controls const& controls, Surface const& surface);

  Vector const& position() const { return m_position; }
  Vector const& velocity() const { return m_velocity; }
  Attitude const& attitude() const { return m_attitude; }
  double speed() const { return length(m_velocity); }
  double mach() const;
  double alpha() const { return m_alpha; } ///< angle of attack in radians
  double load() const { return m_load; } ///< in g
  double thrust() const { return m_thrust; } ///< of the engines, 0 to 1, follows the throttle
  double gear() const { return m_gear; } ///< 0 is retracted, 1 is down
  double airbrake() const { return m_airbrake; }
  bool on_ground() const { return m_on_ground; }
  bool crashed() const { return m_crashed; }
  void crash() { m_crashed = true; m_velocity = {}; } ///< for example when hit

private:
  void touch(double seconds, Controls const& controls, Surface const& surface);

  double m_wheel_height;
  Vector m_position, m_velocity;
  Attitude m_attitude;
  std::array<double, 3> m_rates{}; ///< pitch, roll, yaw in radians per second
  double m_alpha = 0, m_load = 1, m_thrust = 0, m_gear = 1, m_airbrake = 0;
  bool m_on_ground = false, m_crashed = false;
};

} // namespace typhoon
