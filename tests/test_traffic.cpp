// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include <algorithm>
#include <cmath>
#include <iostream>
#include <set>
#include <stdexcept>
#include <string_view>

#include "traffic.hpp"

using namespace typhoon;

namespace {

int failures = 0;

#define CHECK(condition) \
  do { if (!(condition)) { std::cerr << __LINE__ << ": " #condition "\n"; ++failures; } } while (false)

Bytes bytes(std::string_view string) { return {reinterpret_cast<std::uint8_t const*>(string.data()), string.size()}; }

Campaign make_campaign()
{
  Campaign campaign;
  campaign.parse_tasks(bytes(
    "NUM_WP_TASK_ROUTES 1\r\nWP_TASK CAP_1 \"A route; not a comment\"\r\nNUM_SUB_ROUTES 1\r\nSUB_ROUTE 5\r\n"
    "POINT 0 0 0 0 1 START_PATROL\r\nPOINT 1 1000 5000 0 2 PATROL\r\nPOINT 2 -1000 5000 0 3 PATROL\r\n"
    "POINT 3 -1000 -5000 0 4 PATROL\r\nPOINT 4 1000 -5000 0 1 PATROL\r\nWINGMAN 0\r\nWINGMAN 1\r\n;WINGMAN 2\r\nEND_ROUTE\r\n"));
  campaign.parse_roles(bytes("ROLE AIR_INTERCEPT\n PLANE TYPHOON 2\n; PLANE RAFALE 2\n PLANE UNKNOWN 2\n PLANE MIG29 2\nEND\n"
                             "ROLE TRANSPORT\n PLANE HERCULES 2\nEND\n"));
  campaign.parse_callsigns(bytes("CALLSIGNS\nPLANE TYPHOON TWISTER NONE NONE NONE\nPLANE HERCULES HERKY NONE NONE HERKY\n"
                                 "PLANE MIG29 NONE PETRAVICH NONE NONE\nEND_CALLSIGNS\n"));
  return campaign;
}

void test_tables()
{
  Campaign const campaign = make_campaign();
  auto const& routes = campaign.tasks.at("CAP_1");
  CHECK(routes.size() == 1 && routes[0].planes == 2 && routes[0].points.size() == 5);
  CHECK(routes[0].points[3].x == -1000 && routes[0].points[3].z == -5000 && routes[0].points[4].next == 1);
  CHECK(campaign.roles.at("AIR_INTERCEPT").size() == 3);
  CHECK(campaign.callsigns.at("MIG29").enemy && campaign.callsigns.at("MIG29").name == "PETRAVICH");
  CHECK(!campaign.callsigns.at("TYPHOON").enemy && campaign.callsigns.at("TYPHOON").name == "TWISTER");
  bool thrown = false;
  try { Campaign().parse_tasks(bytes("WP_TASK A\nSUB_ROUTE 1\nPOINT 0 0 0 0 7 PATROL\n")); }
  catch (std::runtime_error const&) { thrown = true; }
  CHECK(thrown);
}

void test_flying()
{
  World world;
  world.runways = {{"Far", 90000, 0, 1, 1, 0}, {"Home", 0, 0, 1, 1, 0}, {"Home", 50, 0, 1, 1, 0}, {"Near", 40000, 0, 1, 1, 0}};
  Traffic traffic(make_campaign(), world, 0, 0);
  // Two patrols and a transport
  CHECK(traffic.planes().size() == 5);
  CHECK(traffic.planes().at(0).callsign == "TWISTER 11" && traffic.planes().at(1).callsign == "TWISTER 12");
  CHECK(traffic.planes().at(2).enemy && traffic.planes().at(2).position.x == 40000);
  CHECK(traffic.planes().at(4).callsign == "HERKY 11");

  std::vector<std::set<std::size_t>> visited(traffic.planes().size());
  std::size_t last = 0;
  int changes = 0;
  for (int i = 0; i < 40 * 60 * 30; ++i) {
    traffic.step(1.0 / 30);
    if (traffic.planes()[0].target != last) { ++changes; }
    last = traffic.planes()[0].target;
    for (std::size_t k = 0; k < traffic.planes().size(); ++k) {
      auto const& plane = traffic.planes()[k];
      visited[k].insert(plane.target);
      CHECK(std::abs(plane.position.y - plane.route[0].height) < 20);
      if (k < 4) { CHECK(std::hypot(plane.position.x - plane.route[0].x, plane.position.z - plane.route[0].z) < 15000); }
      if (plane.leader) { CHECK(length(plane.position - traffic.planes()[*plane.leader].position) < 300); }
      if (failures > 5) { return; }
    }
  }
  // It takes about two minutes to fly around
  CHECK(changes > 50 && changes < 120);
  CHECK(visited[0].size() == 4 && visited[2].size() == 4 && visited[4].size() == 2);
}

} // namespace

int main()
{
  test_tables();
  test_flying();
  if (failures == 0) { std::cout << "all tests passed\n"; }
  return failures == 0 ? 0 : 1;
}
