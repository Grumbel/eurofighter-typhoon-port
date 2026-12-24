// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include <algorithm>
#include <cmath>
#include <iostream>
#include <numbers>

#include "flight.hpp"

using namespace typhoon;

namespace {

int failures = 0;

#define CHECK(condition) \
  do { if (!(condition)) { std::cerr << __LINE__ << ": " #condition "\n"; ++failures; } } while (false)

constexpr double STEP = 1.0 / 120;
constexpr double DEGREE = std::numbers::pi / 180;
Surface const RUNWAY{40, {0, 1, 0}, false};
Surface const SEA{0, {0, 1, 0}, true};

void fly(Aircraft& aircraft, Controls const& controls, double seconds, Surface const& surface = SEA)
{
  for (double t = 0; t < seconds; t += STEP) { aircraft.step(STEP, controls, surface); }
}

Aircraft in_air(double height, double speed)
{
  Aircraft aircraft;
  aircraft.place_in_air({0, height, 0}, 0, speed);
  return aircraft;
}

void test_attitude()
{
  Attitude a;
  a.rotate(0.1, 0, 0);
  CHECK(std::abs(a.pitch() - 0.1) < 1e-9);
  a = {};
  a.rotate(0, 0.2, 0);
  CHECK(std::abs(a.bank() - 0.2) < 1e-9 && a.right.y < 0);
  a = {};
  a.rotate(0, 0, 0.3);
  CHECK(std::abs(a.heading() - 0.3) < 1e-9);
  a = Attitude::from_angles(1, 0.5);
  CHECK(std::abs(a.heading() - 1) < 1e-9 && std::abs(a.pitch() - 0.5) < 1e-9 && std::abs(a.bank()) < 1e-9);
  CHECK(std::abs(dot(a.up, a.forward)) < 1e-9 && std::abs(dot(a.up, a.right)) < 1e-9);
}

void test_level_flight()
{
  Aircraft aircraft = in_air(3000, 200);
  Controls controls;
  controls.gear = false;
  controls.throttle = 0.35;
  fly(aircraft, controls, 60);
  CHECK(!aircraft.crashed());
  CHECK(std::abs(aircraft.position().y - 3000) < 100);
  CHECK(std::abs(aircraft.load() - 1) < 0.1);
  CHECK(std::abs(aircraft.position().x) < 1);
}

void test_controls()
{
  Controls controls;
  controls.gear = false;
  controls.throttle = 0.8;

  Aircraft aircraft = in_air(3000, 250);
  controls.roll = 1;
  fly(aircraft, controls, 0.4);
  CHECK(aircraft.attitude().bank() > 40 * DEGREE && aircraft.attitude().bank() < 100 * DEGREE);

  controls.roll = 0;
  controls.pitch = 0.6;
  fly(aircraft, controls, 3);
  CHECK(aircraft.velocity().x > 100); // turned to the east
  CHECK(aircraft.load() > 3);

  aircraft = in_air(3000, 250);
  controls.pitch = 1;
  double highest = 0;
  for (int i = 0; i < 1200; ++i) {
    aircraft.step(STEP, controls, SEA);
    highest = std::fmax(highest, aircraft.load());
  }
  CHECK(highest > 7.5 && highest < 9.8);

  aircraft = in_air(3000, 250);
  controls.pitch = -0.5;
  fly(aircraft, controls, 1);
  CHECK(aircraft.velocity().y < -10);

  aircraft = in_air(3000, 200);
  controls = {};
  controls.gear = false;
  controls.yaw = 1;
  fly(aircraft, controls, 2);
  CHECK(aircraft.attitude().heading() > 3 * DEGREE);
}

void test_loop()
{
  Aircraft aircraft = in_air(2000, 280);
  Controls controls;
  controls.gear = false;
  controls.throttle = 1;
  controls.pitch = 0.6;
  bool inverted = false, upright = false;
  for (double t = 0; t < 40; t += STEP) {
    aircraft.step(STEP, controls, SEA);
    inverted = inverted || aircraft.attitude().up.y < -0.9;
    upright = upright || (inverted && aircraft.attitude().up.y > 0.9);
  }
  CHECK(inverted && upright && !aircraft.crashed());
}

void test_speed()
{
  Controls controls;
  controls.gear = false;
  controls.throttle = 1;
  Aircraft low = in_air(100, 250);
  fly(low, controls, 180);
  std::cout << "Mach at sea level " << low.mach() << "\n";
  CHECK(low.mach() > 1.05 && low.mach() < 1.4);
  Aircraft high = in_air(11000, 300);
  fly(high, controls, 400);
  std::cout << "Mach at 11 km " << high.mach() << "\n";
  CHECK(high.mach() > 1.6 && high.mach() < 2.2);

  Aircraft braking = in_air(3000, 250), gliding = in_air(3000, 250);
  controls.throttle = 0;
  fly(gliding, controls, 10);
  controls.airbrake = true;
  fly(braking, controls, 10);
  CHECK(braking.speed() < gliding.speed() - 20);
}

void test_stall()
{
  Aircraft aircraft = in_air(4000, 120);
  Controls controls;
  controls.gear = false;
  controls.pitch = 1;
  fly(aircraft, controls, 20);
  CHECK(aircraft.velocity().y < -20 && aircraft.speed() < 100); // climbs first, then falls
  CHECK(aircraft.alpha() < 40 * DEGREE);
  // Letting go and full thrust bring it back
  controls.pitch = 0;
  controls.throttle = 1;
  fly(aircraft, controls, 15);
  CHECK(!aircraft.crashed() && aircraft.speed() > 120 && aircraft.alpha() < 15 * DEGREE);
}

void test_takeoff_and_landing()
{
  Aircraft aircraft(2.2);
  aircraft.place_on_ground(10, 20, 90 * DEGREE, RUNWAY);
  Controls controls;
  fly(aircraft, controls, 5, RUNWAY);
  CHECK(aircraft.on_ground() && aircraft.speed() == 0 && aircraft.position().x == 10);
  CHECK(aircraft.position().y == 42.2 && aircraft.load() == 1);

  controls.throttle = 1;
  while (aircraft.speed() < 75 && aircraft.position().x < 5000) { aircraft.step(STEP, controls, RUNWAY); }
  controls.pitch = 0.5;
  while (aircraft.on_ground() && aircraft.position().x < 5000) { aircraft.step(STEP, controls, RUNWAY); }
  std::cout << "Takeoff after " << aircraft.position().x - 10 << " m at " << aircraft.speed() << " m/s\n";
  CHECK(aircraft.position().x < 1000 && std::abs(aircraft.position().z - 20) < 1);
  while (aircraft.position().y < 60 && aircraft.position().x < 5000) { aircraft.step(STEP, controls, RUNWAY); }
  controls.pitch = 0;
  controls.gear = false;
  fly(aircraft, controls, 10, RUNWAY);
  CHECK(!aircraft.crashed() && aircraft.position().y > 60 && aircraft.gear() == 0);

  // Down with 2.5 m/s, the stick only holds the rate
  aircraft = Aircraft(2.2);
  aircraft.place_in_air({0, 80, 0}, 0, 85);
  controls = {};
  for (int i = 0; i < 60 * 120 && !(aircraft.on_ground() && aircraft.speed() == 0) && !aircraft.crashed(); ++i) {
    if (aircraft.on_ground()) {
      controls.pitch = 0;
      controls.throttle = 0;
      controls.airbrake = true;
    } else {
      controls.pitch = std::clamp((-2.5 - aircraft.velocity().y) * 0.05, -0.3, 0.3);
      controls.throttle = std::clamp(0.35 + (75 - aircraft.speed()) * 0.1, 0.0, 0.8);
    }
    aircraft.step(STEP, controls, RUNWAY);
  }
  CHECK(!aircraft.crashed() && aircraft.on_ground() && aircraft.speed() == 0);
  CHECK(std::abs(aircraft.attitude().pitch()) < 0.01);
}

void test_crash()
{
  Controls controls;
  Aircraft aircraft = in_air(300, 200);
  controls.pitch = -0.5;
  fly(aircraft, controls, 10, RUNWAY);
  CHECK(aircraft.crashed() && aircraft.speed() == 0 && aircraft.position().y >= 40);

  // Without wheels
  aircraft = in_air(44, 90);
  controls = {};
  controls.gear = false;
  controls.pitch = -0.05;
  fly(aircraft, controls, 20, RUNWAY);
  CHECK(aircraft.crashed());
}

} // namespace

int main()
{
  test_attitude();
  test_level_flight();
  test_controls();
  test_loop();
  test_speed();
  test_stall();
  test_takeoff_and_landing();
  test_crash();
  if (failures == 0) { std::cout << "all tests passed\n"; }
  return failures == 0 ? 0 : 1;
}
