// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "flight.hpp"

#include <algorithm>
#include <numbers>

namespace typhoon {

namespace {

constexpr double MASS = 16000;
constexpr double WING_AREA = 51.2;
constexpr double DRY_THRUST = 120e3; // both engines at sea level
constexpr double REHEAT_THRUST = 180e3;

constexpr double LIFT_SLOPE = 3.4; // per radian
constexpr double STALL_ALPHA = 0.5;
constexpr double MAX_ALPHA = 0.45, MIN_ALPHA = -0.17; // limits of the control system
constexpr double MAX_LOAD = 9, MIN_LOAD = -3;

constexpr double degrees(double angle) { return angle * std::numbers::pi / 180; }

/// Standard atmosphere up to 20 km
struct Air
{
  double density, sound;

  explicit Air(double height)
  {
    height = std::clamp(height, 0.0, 20000.0);
    double const temperature = std::max(288.15 - 0.0065 * height, 216.65);
    density = height < 11000 ? 1.225 * std::pow(temperature / 288.15, 4.256)
                             : 0.3639 * std::exp(-(height - 11000) / 6342);
    sound = std::sqrt(1.4 * 287 * temperature);
  }
};

double lift_coefficient(double alpha)
{
  if (std::abs(alpha) <= STALL_ALPHA) { return LIFT_SLOPE * alpha; }
  // Falls to zero when flying sideways
  return LIFT_SLOPE * STALL_ALPHA * std::sin(2 * alpha) / std::sin(2 * STALL_ALPHA);
}

double drag_coefficient(double alpha, double lift, double mach)
{
  double const wave = 0.022 * std::clamp((mach - 0.9) / 0.2, 0.0, 1.0);
  double const sine = std::sin(alpha);
  return 0.018 + wave + std::max(0.14 * lift * lift, 1.5 * sine * sine);
}

double approach(double value, double target, double step)
{
  return value < target ? std::min(value + step, target) : std::max(value - step, target);
}

} // namespace

Attitude Attitude::from_angles(double heading, double pitch)
{
  double const ch = std::cos(heading), sh = std::sin(heading), cp = std::cos(pitch), sp = std::sin(pitch);
  return {{ch, 0, -sh}, {-sh * sp, cp, -ch * sp}, {sh * cp, sp, ch * cp}};
}

void Attitude::rotate(double pitch, double roll, double yaw)
{
  auto const turn = [](Vector& a, Vector& b, double angle) {
    Vector const old = a;
    a = a * std::cos(angle) + b * std::sin(angle);
    b = b * std::cos(angle) - old * std::sin(angle);
  };
  turn(forward, up, pitch);
  turn(up, right, roll);
  turn(forward, right, yaw);
  // Errors would add up otherwise
  forward = normalize(forward);
  up = normalize(up - forward * dot(up, forward));
  right = normalize(right - forward * dot(right, forward) - up * dot(right, up));
}

double Aircraft::mach() const { return speed() / Air(m_position.y).sound; }

void Aircraft::place_on_ground(double x, double z, double heading, Surface const& surface)
{
  *this = Aircraft(m_wheel_height);
  m_position = {x, surface.height + m_wheel_height, z};
  m_attitude = Attitude::from_angles(heading, 0);
  m_on_ground = true;
}

void Aircraft::place_in_air(Vector const& position, double heading, double speed)
{
  *this = Aircraft(m_wheel_height);
  m_position = position;
  // The angle of attack for level flight
  double const pressure = 0.5 * Air(position.y).density * speed * speed;
  m_alpha = std::clamp(MASS * GRAVITY / (pressure * WING_AREA * LIFT_SLOPE), 0.0, MAX_ALPHA);
  m_attitude = Attitude::from_angles(heading, m_alpha);
  m_velocity = Vector{std::sin(heading), 0, std::cos(heading)} * speed;
  m_gear = 0;
  m_thrust = 0.4;
}

void Aircraft::step(double seconds, Controls const& controls, Surface const& surface)
{
  if (m_crashed) { return; }

  m_gear = approach(m_gear, controls.gear || m_on_ground ? 1 : 0, seconds / 5);
  m_airbrake = approach(m_airbrake, controls.airbrake ? 1 : 0, seconds / 1.5);
  m_thrust = approach(m_thrust, std::clamp(controls.throttle, 0.0, 1.0), seconds / 3);

  Vector const& right = m_attitude.right;
  Vector const& up = m_attitude.up;
  Vector const& forward = m_attitude.forward;
  Air const air(m_position.y);
  double const v = speed();
  double const pressure = 0.5 * air.density * v * v;
  double const ahead = dot(m_velocity, forward), above = dot(m_velocity, up), aside = dot(m_velocity, right);
  m_alpha = v > 1 ? std::atan2(-above, ahead) : 0;
  double const beta = v > 1 ? std::atan2(aside, std::hypot(ahead, above)) : 0;

  Vector const path = normalize(m_velocity);
  Vector const lift_direction = v > 1 ? normalize(up - path * dot(up, path)) : up;
  double const flaps = 0.15 * m_gear;
  double const lift = lift_coefficient(m_alpha) + flaps;
  double const drag = drag_coefficient(m_alpha, lift, v / air.sound) + 0.02 * m_gear + 0.06 * m_airbrake;
  double const dry = std::min(m_thrust / REHEAT, 1.0) * DRY_THRUST;
  double const reheat = std::max(m_thrust - REHEAT, 0.0) / (1 - REHEAT) * (REHEAT_THRUST - DRY_THRUST);
  double const engines = (dry + reheat) * std::sqrt(air.density / 1.225) * (1 + 0.15 * std::min(v / air.sound, 2.0));

  Vector const force = lift_direction * (pressure * WING_AREA * lift) - path * (pressure * WING_AREA * drag)
    - right * (pressure * WING_AREA * 1.2 * beta) + forward * engines;
  Vector const push = force * (1 / MASS);
  Vector const acceleration = push - Vector{0, GRAVITY, 0};
  m_load = dot(push, up) / GRAVITY;

  // The control system: the stick selects a load, without input that of
  // straight flight. A part of it comes from the engines. Everything gets less
  // effective at low speed.
  double const authority = std::clamp(pressure / 3000, 0.0, 1.0);
  double const neutral = lift_direction.y;
  double const load = std::clamp(neutral + controls.pitch * (controls.pitch > 0 ? MAX_LOAD - neutral : neutral - MIN_LOAD), MIN_LOAD, MAX_LOAD);
  double const wanted_lift = (load * MASS * GRAVITY - engines * dot(forward, lift_direction)) / std::max(pressure * WING_AREA, 1.0);
  double const wanted_alpha = std::clamp((wanted_lift - flaps) / LIFT_SLOPE, MIN_ALPHA, MAX_ALPHA);
  double const wanted_beta = -controls.yaw * degrees(8);
  double const turning = std::max(v, 30.0);
  double const roll = controls.roll * authority * degrees(220);
  std::array<double, 3> const wanted{
    std::clamp(dot(acceleration, lift_direction) / turning + authority * 3 * (wanted_alpha - m_alpha), -1.0, 1.0),
    roll * std::cos(m_alpha),
    // Rolls around the direction of flight, not around the nose
    std::clamp(dot(acceleration, right) / turning + authority * 2 * (beta - wanted_beta), -1.0, 1.0) + roll * std::sin(m_alpha)};
  for (std::size_t i = 0; i < 3; ++i) { m_rates[i] += (wanted[i] - m_rates[i]) * std::min(seconds / 0.12, 1.0); }

  if (!m_on_ground) { m_attitude.rotate(m_rates[0] * seconds, m_rates[1] * seconds, m_rates[2] * seconds); }
  m_velocity = m_velocity + acceleration * seconds;
  m_position = m_position + m_velocity * seconds;
  touch(seconds, controls, surface);
}

void Aircraft::touch(double seconds, Controls const& controls, Surface const& surface)
{
  double const clearance = m_gear * m_wheel_height + (1 - m_gear) * 0.5 * m_wheel_height;
  double const height = m_position.y - clearance - surface.height;
  double const rate = dot(m_velocity, surface.normal);
  if (height > 0.01 || (m_on_ground && rate > 0.05)) {
    m_on_ground = false;
    return;
  }

  bool const steep = surface.normal.y < std::cos(degrees(8)) && length(m_velocity) > 5;
  if (surface.water || steep || m_gear < 1) { m_crashed = true; }
  if (!m_on_ground && (rate < -5 || m_attitude.up.y < std::cos(degrees(20)) || m_attitude.pitch() < degrees(-5))) { m_crashed = true; }
  if (m_crashed) {
    m_velocity = {};
    m_load = 1;
    m_position.y = std::max(m_position.y, surface.height + 0.5 * m_wheel_height);
    return;
  }

  m_on_ground = true;
  m_load = 1;
  m_position.y = surface.height + clearance;
  if (rate < 0) { m_velocity = m_velocity - surface.normal * rate; }

  // The nose can only be lifted by the air
  double const v = length(m_velocity);
  double const lifting = std::max(controls.pitch, 0.0) * std::clamp((v - 50) / 20, 0.0, 1.0);
  double const pitch = approach(m_attitude.pitch(), lifting * degrees(13), degrees(lifting > 0 ? 8 : 5) * seconds);
  double const steering = controls.yaw * std::min(v / 5, 1.0) * std::min(20 / std::max(v, 1.0), 1.0) * degrees(30);
  m_attitude = Attitude::from_angles(m_attitude.heading() + steering * seconds, pitch);
  m_rates = {};

  // Wheels roll forward but not sideways
  double const sideways = dot(m_velocity, m_attitude.right);
  m_velocity = m_velocity - m_attitude.right * (sideways * std::min(8 * seconds, 1.0));
  double const friction = GRAVITY * (controls.airbrake ? 0.45 : 0.02) * seconds;
  double const rolling = length(m_velocity);
  m_velocity = rolling > friction ? m_velocity * (1 - friction / rolling) : Vector{};
}

} // namespace typhoon
