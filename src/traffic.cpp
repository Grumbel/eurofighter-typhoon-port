// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "traffic.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <sstream>
#include <stdexcept>

namespace typhoon {

namespace {

constexpr double GRAVITY = 9.81;
constexpr double MAX_BANK = 55 * std::numbers::pi / 180;
constexpr double MAX_FOLLOWER_BANK = 70 * std::numbers::pi / 180; ///< has to be able to catch up

/// The highest mountain of the game has 3315 m
constexpr double LOWEST_PATH = 3600;

/// Place of the second aircraft of a flight: to the right, below and behind
constexpr double SLOT_RIGHT = 60, SLOT_DOWN = 5, SLOT_BEHIND = 60;

using Point = Campaign::Route::Point;

template<typename Function>
void for_each_line(Bytes data, Function function)
{
  std::istringstream lines(std::string(data.begin(), data.end()));
  for (std::string line; std::getline(lines, line);) {
    line.resize(std::min(line.size(), line.find(';')));
    std::istringstream words(line);
    std::vector<std::string> tokens;
    for (std::string word; words >> word;) { tokens.push_back(word); }
    if (!tokens.empty()) { function(tokens); }
  }
}

double number(std::vector<std::string> const& tokens, std::size_t index)
{
  try {
    return std::stod(tokens.at(index));
  } catch (std::logic_error const&) {
    throw std::runtime_error("invalid line: " + tokens[0]);
  }
}

/// Between -pi and pi
double wrap(double angle) { return std::remainder(angle, 2 * std::numbers::pi); }

double approach(double value, double target, double step)
{
  return value + std::clamp(target - value, -step, step);
}

} // namespace

void Campaign::parse_tasks(Bytes data)
{
  // WP_TASK name "description"
  // SUB_ROUTE points
  // POINT index x z height next command
  // WINGMAN index
  std::vector<Route>* routes = nullptr;
  for_each_line(data, [&](std::vector<std::string> const& tokens) {
    std::string const& key = tokens[0];
    if (key == "WP_TASK" && tokens.size() > 1) { routes = &tasks[tokens[1]]; }
    else if (key == "END_ROUTE") { routes = nullptr; }
    else if (key == "SUB_ROUTE" && routes) { routes->emplace_back(); }
    else if (key == "POINT" && routes && !routes->empty()) {
      double const next = number(tokens, 5);
      if (next < 0) { throw std::runtime_error("invalid route"); }
      routes->back().points.push_back({number(tokens, 2), number(tokens, 3), number(tokens, 4), static_cast<std::size_t>(next)});
    }
    else if (key == "WINGMAN" && routes && !routes->empty()) { ++routes->back().planes; }
  });
  for (auto const& [name, list] : tasks) {
    for (auto const& route : list) {
      for (auto const& point : route.points) {
        if (point.next >= route.points.size()) { throw std::runtime_error("invalid route in " + name); }
      }
    }
  }
}

void Campaign::parse_roles(Bytes data)
{
  // ROLE name
  // PLANE name number
  std::vector<std::string>* role = nullptr;
  for_each_line(data, [&](std::vector<std::string> const& tokens) {
    if (tokens[0] == "ROLE" && tokens.size() > 1) { role = &roles[tokens[1]]; }
    else if (tokens[0] == "END") { role = nullptr; }
    else if (tokens[0] == "PLANE" && tokens.size() > 1 && role) { role->push_back(tokens[1]); }
  });
}

void Campaign::parse_callsigns(Bytes data)
{
  // PLANE name western russian chinese arabian
  for_each_line(data, [&](std::vector<std::string> const& tokens) {
    if (tokens[0] != "PLANE" || tokens.size() < 4) { return; }
    bool const enemy = tokens[2] == "NONE";
    callsigns[tokens[1]] = {tokens[enemy ? 3 : 2], enemy};
  });
}

Campaign load_campaign(Archive const& archive)
{
  Campaign campaign;
  if (auto const data = archive.read("campaign\\wptasks.txt")) { campaign.parse_tasks(*data); }
  if (auto const data = archive.read("campaign\\pref.txt")) { campaign.parse_roles(*data); }
  if (auto const data = archive.read("campaign\\callsign.txt")) { campaign.parse_callsigns(*data); }
  return campaign;
}

AircraftType const* find_aircraft_type(std::string const& name)
{
  static std::vector<AircraftType> const types = [] {
    std::vector<AircraftType> result{
      {"TYPHOON", "typhoon\\hmf\\typhoon.hmf", "x_wheels", 0, "", 230},
      {"GRIPEN", "gripen\\hmf\\gripen.hmf", "grigear", 1, "", 220},
      {"VIGGEN", "viggen\\hmf\\viggen.hmf", "vigear", 1, "", 220},
      {"TORNADO", "tornado\\hmf\\tornado.hmf", "z_torn", 1, "", 220},
      {"HARRIER", "harrier\\hmf\\harrier.hmf", "harrier", 1, "", 200},
      {"SEA_HARRIER", "sea_harrier\\hmf\\sharrier.hmf", "sharrier", 1, "", 200},
      {"C17", "c17\\hmf\\z_c17.hmf", "z_c17", 1, "", 170},
      {"HERCULES", "c130\\hmf\\c130.hmf", "h_gear", 1, "h_prop", 140},
      {"LOOKING_GLASS", "looking_glass\\hmf\\lg1_hull.hmf", "lg1_gear", 1, "", 180},
      {"MIG27", "mig27\\hmf\\zm27.hmf", "zmwhl", 1, "", 220},
      {"MIG29", "mig29\\hmf\\mig29.hmf", "mig29", 1, "", 220},
      {"S37", "s37\\hmf\\s37.hmf", "s37whl", 1, "", 230},
      {"SU25", "su-25\\hmf\\r_su-25.hmf", "su-25gear", 1, "", 190},
      {"SU27M", "su-27m\\hmf\\r_su27.hmf", "r_su27ani", 1, "", 220},
      {"IL76", "il-76\\hmf\\r_il-76.hmf", "r_il-76ani", 1, "", 170},
      {"AN225", "an_225\\hmf\\an225hull.hmf", "wheels", 1, "", 170},
    };
    for (auto& type : result) { type.model = "obj\\aircraft\\" + type.model; }
    return result;
  }();
  auto const it = std::find_if(types.begin(), types.end(), [&](auto const& type) { return type.name == name; });
  return it == types.end() ? nullptr : &*it;
}

Attitude Traffic::Plane::attitude() const
{
  Attitude result = Attitude::from_angles(heading, climb);
  result.rotate(0, bank, 0);
  return result;
}

Traffic::Traffic(Campaign const& campaign, World const& world, double x, double z)
{
  // Airfields can have several runways
  std::vector<World::Runway const*> airfields;
  for (auto const& runway : world.runways) {
    if (std::none_of(airfields.begin(), airfields.end(), [&](auto const* other) { return other->airfield == runway.airfield; })) {
      airfields.push_back(&runway);
    }
  }
  auto const distance = [&](World::Runway const* runway) { return std::hypot(runway->x - x, runway->z - z); };
  std::stable_sort(airfields.begin(), airfields.end(), [&](auto const* a, auto const* b) { return distance(a) < distance(b); });

  // Take the aircraft of a role in turns
  std::map<std::pair<std::string, bool>, std::size_t> used;
  auto const choose = [&](std::string const& role, bool enemy) -> std::string {
    std::vector<std::string> usable;
    if (auto const it = campaign.roles.find(role); it != campaign.roles.end()) {
      for (auto const& name : it->second) {
        auto const sign = campaign.callsigns.find(name);
        if (sign != campaign.callsigns.end() && sign->second.enemy == enemy && find_aircraft_type(name)) { usable.push_back(name); }
      }
    }
    return usable.empty() ? "" : usable[used[{role, enemy}]++ % usable.size()];
  };
  auto const patrol = [&](std::string const& task, std::string const& type, World::Runway const& center, double height) {
    auto const it = campaign.tasks.find(task);
    if (it == campaign.tasks.end()) { return; }
    for (auto const& sub_route : it->second) {
      std::vector<Point> route = sub_route.points;
      for (auto& point : route) { point = {center.x + point.x, center.z + point.z, height + point.height, point.next}; }
      add_flight(campaign, type, route, sub_route.planes);
    }
  };

  for (std::size_t i = 0; i < airfields.size(); ++i) {
    bool const enemy = i % 2 == 1;
    // Not all at the same height
    double const height = LOWEST_PATH + static_cast<double>(i % 5) * 120;
    if (i % 3 == 2) {
      World::Runway const& a = *airfields[i];
      World::Runway const& b = *airfields[(i + airfields.size() / 2) % airfields.size()];
      add_flight(campaign, choose("TRANSPORT", enemy), {{a.x, a.z, height, 1}, {b.x, b.z, height, 0}}, 1);
    } else {
      patrol("CAP_1", choose("AIR_INTERCEPT", enemy), *airfields[i], height);
    }
  }
  if (!airfields.empty()) { patrol("AWACS_PATROL", "LOOKING_GLASS", *airfields[0], LOWEST_PATH + 550); }
}

void Traffic::add_flight(Campaign const& campaign, std::string const& type, std::vector<Point> const& route, int count)
{
  auto const sign = campaign.callsigns.find(type);
  AircraftType const* const found = find_aircraft_type(type);
  if (!found || sign == campaign.callsigns.end() || route.size() < 2) { return; }
  int const flight = ++m_flights[sign->second.name];
  std::size_t const leader = m_planes.size();
  for (int i = 0; i < count; ++i) {
    Plane plane;
    plane.type = found;
    plane.callsign = sign->second.name + " " + std::to_string(flight) + std::to_string(i + 1);
    plane.enemy = sign->second.enemy;
    plane.route = route;
    plane.target = route[0].next;
    Point const& target = route[plane.target];
    plane.heading = std::atan2(target.x - route[0].x, target.z - route[0].z);
    plane.position = {route[0].x, route[0].height, route[0].z};
    plane.speed = found->speed;
    if (i > 0) {
      plane.leader = leader;
      Attitude const a = Attitude::from_angles(plane.heading, 0);
      plane.position = plane.position + a.right * (SLOT_RIGHT * i) - a.up * (SLOT_DOWN * i) - a.forward * (SLOT_BEHIND * i);
    }
    m_planes.push_back(std::move(plane));
  }
}

bool Traffic::hit(std::size_t index, double damage)
{
  Plane& plane = m_planes.at(index);
  if (plane.state != Plane::State::flying) { return false; }
  plane.health -= damage;
  if (plane.health > 0) { return false; }
  plane.state = Plane::State::falling;
  // The next one of the flight takes over
  std::optional<std::size_t> leader;
  for (std::size_t i = 0; i < m_planes.size(); ++i) {
    Plane& other = m_planes[i];
    if (other.leader != index || other.state != Plane::State::flying) { continue; }
    other.leader = leader;
    if (!leader) {
      leader = i;
      other.route = plane.route;
      other.target = plane.target;
    }
  }
  return true;
}

void Traffic::step(double seconds)
{
  for (std::size_t i = 0; i < m_planes.size(); ++i) {
    Plane& plane = m_planes[i];
    if (plane.state == Plane::State::gone) { continue; }
    if (plane.state == Plane::State::falling) {
      plane.climb = approach(plane.climb, -1.2, 0.25 * seconds);
      plane.bank = wrap(plane.bank + 2.5 * seconds);
      plane.position = plane.position + plane.velocity() * seconds;
      continue;
    }
    double bank = 0;
    double speed = plane.type->speed;
    double height = 0;
    if (plane.leader) {
      // Do the same as the leader and correct the distance to the own place
      Plane const& leader = m_planes[*plane.leader];
      Attitude const a = Attitude::from_angles(leader.heading, 0);
      double const number = static_cast<double>(i - *plane.leader);
      Vector const slot = leader.position + a.right * (SLOT_RIGHT * number) - a.up * (SLOT_DOWN * number) - a.forward * (SLOT_BEHIND * number);
      double const heading = leader.heading + std::atan(dot(slot - plane.position, a.right) / 800);
      bank = leader.bank + wrap(heading - plane.heading) * 12;
      speed = leader.speed + std::clamp(dot(slot - plane.position, a.forward) * 0.2, -50.0, 50.0);
      height = slot.y;
    } else {
      Point const& target = plane.route[plane.target];
      double const distance = std::hypot(target.x - plane.position.x, target.z - plane.position.z);
      // Closer points can be impossible to reach, the plane would circle around them
      double const radius = plane.speed * plane.speed / (GRAVITY * std::tan(MAX_BANK));
      if (distance < 1.2 * radius) { plane.target = target.next; }
      Point const& next = plane.route[plane.target];
      bank = wrap(std::atan2(next.x - plane.position.x, next.z - plane.position.z) - plane.heading) * 2.5;
      height = next.height;
    }

    double const limit = plane.leader ? MAX_FOLLOWER_BANK : MAX_BANK;
    plane.bank = approach(plane.bank, std::clamp(bank, -limit, limit), (plane.leader ? 1.4 : 0.7) * seconds);
    plane.heading = wrap(plane.heading + GRAVITY * std::tan(plane.bank) / plane.speed * seconds);
    double const climb = std::clamp((height - plane.position.y) / (plane.speed * 5), -0.2, 0.2);
    plane.climb = approach(plane.climb, climb, 0.1 * seconds);
    plane.speed = approach(plane.speed, speed, 8 * seconds);
    plane.position = plane.position + plane.velocity() * seconds;
  }
}

} // namespace typhoon
