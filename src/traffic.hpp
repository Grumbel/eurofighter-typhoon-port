// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstddef>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "archive.hpp"
#include "flight.hpp"
#include "world.hpp"

namespace typhoon {

/// Tables from which the game makes up its missions
struct Campaign
{
  struct Route
  {
    struct Point
    {
      double x, z, height; ///< relative to where the task takes place
      std::size_t next;
    };
    std::vector<Point> points;
    int planes = 0; ///< how many fly together
  };

  struct Callsign
  {
    std::string name;
    bool enemy;
  };

  std::map<std::string, std::vector<Route>> tasks; ///< campaign\wptasks.txt
  std::map<std::string, std::vector<std::string>> roles; ///< campaign\pref.txt, aircraft in order of preference
  std::map<std::string, Callsign> callsigns; ///< campaign\callsign.txt, by aircraft

  void parse_tasks(Bytes data);
  void parse_roles(Bytes data);
  void parse_callsigns(Bytes data);
};

Campaign load_campaign(Archive const& archive);

/// What the tables do not tell about an aircraft
struct AircraftType
{
  std::string name; ///< as in the tables
  std::string model; ///< path of the .hmf
  std::string gear; ///< animation, empty if there is none
  double retracted; ///< position of the gear animation
  std::string propeller; ///< animation, empty if there is none
  double speed; ///< in m/s when cruising, not from the game
};

/// Null for helicopters and everything else that cannot be used yet
AircraftType const* find_aircraft_type(std::string const& name);

/// All other aircraft. The game calculates its missions while playing, this only
/// has patrols above airfields and transports between them. They follow their
/// routes and nothing else.
class Traffic
{
public:
  struct Plane
  {
    AircraftType const* type;
    std::string callsign;
    bool enemy;
    std::optional<std::size_t> leader; ///< the one to follow
    std::vector<Campaign::Route::Point> route; ///< in world coordinates
    std::size_t target = 0; ///< point of the route

    Vector position;
    double heading = 0, climb = 0, bank = 0; ///< in radians
    double speed = 0;

    enum class State { flying, falling, gone };
    State state = State::flying;
    double health = 10;

    Attitude attitude() const;
    Vector velocity() const { return attitude().forward * speed; }
  };

  Traffic() = default;

  /// Deterministic, the first patrol is above the airfield next to the position
  Traffic(Campaign const& campaign, World const& world, double x, double z);

  void step(double seconds);
  std::vector<Plane> const& planes() const { return m_planes; }

  /// Returns whether this was enough to make it fall
  bool hit(std::size_t index, double damage);

  /// Remove one that has reached the ground
  void remove(std::size_t index) { m_planes.at(index).state = Plane::State::gone; }

private:
  void add_flight(Campaign const& campaign, std::string const& type, std::vector<Campaign::Route::Point> const& route, int count);

  std::vector<Plane> m_planes;
  std::map<std::string, int> m_flights; ///< number of flights for each callsign
};

} // namespace typhoon
