// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include <cmath>
#include <iostream>
#include <numbers>
#include <sstream>
#include <stdexcept>

#include "monster.hpp"
#include "obj.hpp"
#include "traffic.hpp"
#include "weapons.hpp"

using namespace typhoon;

namespace {

int failures = 0;

#define CHECK(condition) \
  do { if (!(condition)) { std::cerr << __LINE__ << ": " #condition "\n"; ++failures; } } while (false)

constexpr double STEP = 1.0 / 60;
double flat(double, double) { return 0; }

Model make_model()
{
  std::istringstream in("mtllib a.mtl\no body\nv 0 0 0\nv 10 0 0\nv 10 60 0\nv 0 60 10\nvt 0 0\nvt 1 0.25\nusemtl Red Skin\n"
                        "f 1/1 2/2 3/2 4/1\no head\nv -5 60 0\nv 5 60 0\nv 0 70 20\nf -3 -2 -1\n");
  return parse_obj(in);
}

void test_obj()
{
  Model model = make_model();
  CHECK(model.nodes.size() == 2 && model.nodes[0].name == "body" && model.nodes[1].name == "head");
  Mesh const& mesh = *model.nodes[0].levels[0].mesh;
  CHECK(mesh.materials.size() == 1 && mesh.materials[0] == "red skin");
  CHECK(mesh.triangle_count() == 2);
  // X is mirrored, V counts from the top
  CHECK(mesh.box_min.x == -10 && mesh.box_max.x == 0 && mesh.box_max.y == 60);
  CHECK(mesh.buffers[0].vertices[0].uv[1] == 1);

  std::istringstream materials("newmtl Red Skin\nKd 1 0 0\nmap_Kd skin\\red.png\nnewmtl lamp\nKe 1 1 0\nnewmtl glass\nKd 1 1 1\nd 0.5\n");
  parse_mtl(materials, "dir", model);
  CHECK(model.materials.at("red skin").diffuse[0] == 1 && model.materials.at("red skin").lit());
  CHECK(model.materials.at("red skin").textures.at(0) == "dir/skin/red.png");
  CHECK(!model.materials.at("lamp").lit() && model.materials.at("glass").alpha() == 0.5f);

  // The joint does not move anything as long as it is not turned
  std::istringstream rig("# comment\njoint body - 1 2 3\njoint head body 0 60 0\n");
  parse_rig(rig, model);
  CHECK(model.nodes[1].parent == 0);
  auto const pose = typhoon::pose(model, nullptr, 0);
  Vec3 const nose = pose[1].apply(model.nodes[1].levels[0].mesh->box_max);
  CHECK(std::abs(nose.x - 5) < 1e-4f && std::abs(nose.y - 70) < 1e-4f && std::abs(nose.z - 20) < 1e-4f);

  auto const throws = [](char const* text) {
    std::istringstream in(text);
    try { parse_obj(in); } catch (std::runtime_error const&) { return true; }
    return false;
  };
  CHECK(throws("v 0 0 0\nf 1 2 3\n") && throws("v 0 0\n") && throws("") && throws("v 0 0 0\nf 1 x 1\n") && throws("v 0 0 0\nf 0 1 1\n"));
}

void test_cannon()
{
  Weapons weapons;
  Vector const position{0, 1000, 0}, velocity{0, 0, 200};
  // Flies across, so aim ahead of it
  Target target{3, {0, 1000, 900}, {80, 0, 200}, 4};
  Vector forward{0, 0, 1};
  for (int i = 0; i < 20; ++i) {
    Vector const wanted = normalize(target.position - position);
    forward = normalize(forward + wanted - Weapons::aim(position, velocity, forward, target));
  }
  CHECK(forward.x > 0.05 && forward.y > 0);
  weapons.fire_cannon(position, forward, velocity);
  CHECK(weapons.rounds() == Weapons::ROUNDS - 1 && weapons.bullets().size() == 1);
  bool hit = false;
  for (int i = 0; i < 120 && !hit; ++i) {
    for (auto const& h : weapons.step(STEP, {target}, flat)) { hit = h.target == 3u; }
    target.position = target.position + target.velocity * STEP;
  }
  CHECK(hit && weapons.bullets().empty());

  // All of them within a bit more than five seconds
  double time = 0;
  while (weapons.rounds() > 0 && time < 60) {
    weapons.fire_cannon({0, 5000, 0}, {0, 0, 1}, velocity);
    weapons.step(STEP, {}, flat);
    time += STEP;
  }
  CHECK(time > 5 && time < 5.7);

  weapons.rearm();
  weapons.fire_cannon({0, 100, 0}, {0, -1, 0}, {});
  auto const hits = weapons.step(0.2, {}, flat);
  CHECK(hits.size() == 1 && !hits[0].target && hits[0].position.y == 0);
}

void test_missiles()
{
  Weapons weapons;
  Target target{7, {3000, 4000, 9000}, {-220, 0, 0}, 5};
  CHECK(!weapons.can_launch({0, 3000, 0}, {0, 0, -1}, target.position));
  CHECK(weapons.launch({0, 3000, 0}, {0, 0, 1}, {0, 0, 250}, target));
  CHECK(weapons.short_missiles() == Weapons::SHORT_MISSILES - 1 && weapons.long_missiles() == Weapons::LONG_MISSILES);
  bool hit = false;
  for (int i = 0; i < 60 * 40 && !hit; ++i) {
    // Tries to get away
    double const angle = i * STEP * 0.15;
    target.velocity = {-220 * std::cos(angle), 0, 220 * std::sin(angle)};
    target.position = target.position + target.velocity * STEP;
    for (auto const& h : weapons.step(STEP, {target}, flat)) { hit = h.target == 7u && h.damage == Weapons::MISSILE_DAMAGE; }
  }
  CHECK(hit);

  target.position = {0, 3000, 30000};
  CHECK(weapons.launch({0, 3000, 0}, {0, 0, 1}, {0, 0, 250}, target));
  CHECK(weapons.long_missiles() == Weapons::LONG_MISSILES - 1);
  // Flies on without its target
  weapons.step(STEP, {}, flat);
  CHECK(weapons.missiles().size() == 1 && !weapons.missiles()[0].target);
}

void test_monster()
{
  auto const land = [](double, double) { return Surface{20, {0, 1, 0}, false}; };
  Monster monster(make_model());
  monster.place({0, 20, 0}, 0);
  CHECK(std::abs(monster.size() - 70.0 / 97) < 1e-6);
  auto const run = [&](double seconds, std::optional<Vector> const& prey) {
    double burned = 0;
    for (double t = 0; t < seconds; t += STEP) {
      monster.step(STEP, prey, land);
      if (prey && monster.burns(*prey)) { burned += STEP; }
    }
    return burned;
  };
  // Walks around, but not away
  run(300, std::nullopt);
  CHECK(length(monster.position()) > 50 && length(monster.position()) < 1500 && monster.position().y == 20);
  CHECK(monster.breath() == Monster::Breath::ready);

  // Turns around and burns something that does not move
  Vector const prey = monster.position() - monster.attitude().forward * 1500 + Vector{0, 300, 0};
  double const burned = run(40, prey);
  CHECK(burned > 2.5);
  CHECK(dot(monster.attitude().forward, normalize(prey - monster.position())) > 0.9);

  // Something fast gets away
  double hit = 0;
  for (double t = 0; t < 60; t += STEP) {
    Vector const position = monster.position() + Vector{1500 * std::cos(t * 0.2), 400, 1500 * std::sin(t * 0.2)};
    monster.step(STEP, position, land);
    if (monster.burns(position)) { hit += STEP; }
  }
  CHECK(hit < 1);

  CHECK(monster.target(5) && monster.target(5)->id == 5);
  monster.hit(Monster::HEALTH - 1);
  CHECK(!monster.dead());
  monster.hit(5);
  run(10, prey);
  CHECK(monster.dead() && monster.health() == 0 && !monster.target(5) && !monster.burns(monster.mouth()));
  CHECK(monster.attitude().up.y < 0.3);
}

/// A wall, 100 m tall and 60 m wide
void test_surface()
{
  std::istringstream in("o wall\nv -30 0 0\nv 30 0 0\nv 30 100 0\nv -30 100 0\nf 1 2 3 4\n");
  Monster monster(parse_obj(in));
  monster.place({1000, 0, 2000}, 0);
  auto const t = monster.strike({1010, 50, 1900}, {1010, 50, 2100});
  CHECK(t && std::abs(*t - 0.5) < 1e-3);
  CHECK(!monster.strike({1010, 50, 1900}, {1010, 50, 1990}));
  CHECK(!monster.strike({1035, 50, 1900}, {1035, 50, 2100}));
  CHECK(!monster.strike({1010, 110, 1900}, {1010, 110, 2100}));
  // The closest corner counts
  CHECK(std::abs(monster.distance({1030, 100, 2040}) - 40) < 1e-3);

  // A bullet that misses its outline goes on, the other one does not
  for (double const x : {1035, 1010}) {
    Weapons weapons;
    weapons.fire_cannon({x, 50, 1900}, {0, 0, 1}, {});
    auto const hits = weapons.step(0.15, {*monster.target(5)}, flat);
    CHECK(hits.size() == (x == 1010 ? 1u : 0u));
    if (!hits.empty()) { CHECK(hits[0].target == 5u && std::abs(hits[0].position.z - 2000) < 1); }
  }
}

/// How long it burns someone who flies at a large one and turns away as soon as
/// it glows, with a load in g
double attack(double load, double angle)
{
  std::istringstream in("o wall\nv -300 0 0\nv 300 0 0\nv 300 970 0\nv -300 970 0\nf 1 2 3 4\n");
  Monster monster(parse_obj(in));
  monster.place({}, 0);
  auto const land = [](double, double) { return Surface{}; };
  double heading = angle + std::numbers::pi, burned = 0;
  Vector position{std::sin(angle) * 9000, 700, std::cos(angle) * 9000};
  for (double t = 0; t < 60 && length(position) > 800; t += STEP) {
    if (monster.breath() == Monster::Breath::charging || monster.breath() == Monster::Breath::firing) { heading += load * 9.81 / 230 * STEP; }
    position = position + Vector{std::sin(heading), 0, std::cos(heading)} * (230 * STEP);
    monster.step(STEP, position, land);
    if (monster.burns(position)) { burned += STEP; }
  }
  return burned;
}

void test_dodging()
{
  for (double const angle : {-0.5, 0.0, 0.5}) {
    CHECK(attack(0, angle) > 1);
    CHECK(attack(2, angle) == 0);
  }
}

void test_shooting_down()
{
  Campaign campaign;
  std::string const tasks = "WP_TASK CAP_1\nSUB_ROUTE 2\nPOINT 0 0 0 0 1 A\nPOINT 1 0 9000 0 0 A\nWINGMAN 0\nWINGMAN 1\n";
  std::string const roles = "ROLE AIR_INTERCEPT\nPLANE TYPHOON 2\nEND\n", signs = "PLANE TYPHOON TWISTER NONE NONE NONE\n";
  auto const bytes = [](std::string const& s) { return Bytes(reinterpret_cast<std::uint8_t const*>(s.data()), s.size()); };
  campaign.parse_tasks(bytes(tasks));
  campaign.parse_roles(bytes(roles));
  campaign.parse_callsigns(bytes(signs));
  World world;
  world.runways = {{"Home", 0, 0, 1, 1, 0}};
  Traffic traffic(campaign, world, 0, 0);
  CHECK(traffic.planes().size() == 2 && traffic.planes().at(1).leader == 0u);
  CHECK(!traffic.hit(0, 4) && traffic.hit(0, 100) && !traffic.hit(0, 100));
  // The other one goes on alone
  CHECK(!traffic.planes()[1].leader);
  for (int i = 0; i < 600; ++i) { traffic.step(0.1); }
  CHECK(traffic.planes()[0].position.y < 0 && std::abs(traffic.planes()[1].position.y - traffic.planes()[1].route[0].height) < 20);
  traffic.remove(0);
  CHECK(traffic.planes()[0].state == Traffic::Plane::State::gone);
}

} // namespace

int main()
{
  test_obj();
  test_cannon();
  test_missiles();
  test_monster();
  test_surface();
  test_dodging();
  test_shooting_down();
  if (failures == 0) { std::cout << "all tests passed\n"; }
  return failures == 0 ? 0 : 1;
}
