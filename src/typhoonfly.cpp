// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <format>
#include <functional>
#include <iostream>
#include <map>
#include <memory>
#include <optional>

#include "archive.hpp"
#include "cockpit.hpp"
#include "effects.hpp"
#include "flight.hpp"
#include "headset.hpp"
#include "lines.hpp"
#include "monster.hpp"
#include "obj.hpp"
#include "scene.hpp"
#include "traffic.hpp"
#include "vr_math.hpp"
#include "weapons.hpp"

using namespace typhoon;

namespace {

constexpr double DEGREE = SDL_PI_D / 180;
constexpr double KNOT = 0.514444;
constexpr double FOOT = 0.3048;
constexpr double STEP = 1.0 / 120;
constexpr Renderer::Color GREEN{0.3f, 1.0f, 0.4f};

enum class View { cockpit, chase, tower, other, monster };

struct Options
{
  std::string archive;
  std::string names = TYPHOON_NAMES;
  std::string world = "worlds\\ice\\scripts\\800\\800.wld";
  std::string airfield = "Keflavik";
  std::string screenshot;
  std::string monster = TYPHOON_MODELS "/kaiju.obj"; ///< empty for none
  std::string weather = "clear";
  std::optional<double> altitude; ///< start in the air
  double hour = 12;
  double seconds = 0; ///< to simulate before a screenshot
  std::optional<View> view;
  bool vr = false;
  std::optional<Headset::Pose> simulated_head; ///< without a real headset
  bool other = false; ///< look at the closest other aircraft
  int width = 1280, height = 800;
};

/// The flame behind an engine: a bright core and a longer cone around it, both
/// one meter long and pointing backwards
Model flame_model()
{
  auto mesh = std::make_shared<Mesh>();
  mesh->materials = {"flame"};
  VertexBuffer buffer{0, {}, {{0, {}}}};
  auto const cone = [&](float radius, float length, std::uint32_t start, std::uint32_t middle) {
    constexpr int COUNT = 16;
    struct Ring { float z, radius; std::uint32_t color; };
    std::array<Ring, 3> const rings{{{0, radius, start}, {-0.35f * length, radius * 0.9f, middle}, {-length, 0, middle & 0xffffff}}};
    auto const base = static_cast<std::uint16_t>(buffer.vertices.size());
    for (auto const& ring : rings) {
      for (int i = 0; i <= COUNT; ++i) {
        float const angle = static_cast<float>(i) * 2 * SDL_PI_F / COUNT;
        Vertex vertex;
        vertex.position = {ring.radius * std::cos(angle), ring.radius * std::sin(angle), ring.z};
        vertex.diffuse = ring.color;
        buffer.vertices.push_back(vertex);
      }
    }
    for (int ring = 0; ring < 2; ++ring) {
      for (int i = 0; i < COUNT; ++i) {
        int const a = base + ring * (COUNT + 1) + i, b = a + COUNT + 1;
        for (int const index : {a, a + 1, b, a + 1, b + 1, b}) { buffer.submeshes[0].indices.push_back(static_cast<std::uint16_t>(index)); }
      }
    }
  };
  cone(0.30f, 0.55f, 0xe0d8e8ff, 0xb0ffd890);
  cone(0.42f, 1.0f, 0x90ffb060, 0x70ff7828);
  mesh->buffers.push_back(std::move(buffer));
  Model model;
  model.nodes.push_back({"flame", -1, {}, {{mesh, 0}}});
  return model;
}

class Game
{
public:
  Game(Archive const& archive, Options const& options) :
    m_renderer("Eurofighter Typhoon", options.width, options.height, options.screenshot.empty()),
    m_scene(archive, options.world, m_renderer),
    m_model(m_scene.loader().load("obj\\aircraft\\typhoon\\hmf\\typhoon.hmf")),
    m_renderable(m_scene.loader(), m_scene.textures(), m_model),
    m_flame(flame_model()),
    m_flame_renderable(m_scene.loader(), m_scene.textures(), m_flame),
    m_cockpit(m_scene, m_renderer),
    m_altitude(options.altitude),
    m_view(!options.view ? (options.vr ? View::cockpit : View::chase) : *options.view == View::monster ? View::chase : *options.view)
  {
    for (auto& animation : m_scene.loader().animations(m_model)) {
      std::string const name = animation.name.substr(0, animation.name.rfind('.'));
      m_animations.emplace(name, std::move(animation));
    }
    for (auto& call : m_flame_renderable.calls()) {
      call.lit = false;
      call.blend = true;
      call.depth_write = false;
    }
    m_scene.set_weather(options.weather);
    m_scene.hour = options.hour;

    std::string const name = normalize_path(options.airfield);
    auto const& runways = m_scene.world().runways;
    auto const it = std::find_if(runways.begin(), runways.end(),
      [&](auto const& runway) { return normalize_path(runway.airfield).find(name) != std::string::npos; });
    if (it == runways.end()) { throw std::runtime_error("airfield not found: " + options.airfield); }
    m_runway = &*it;

    m_campaign = load_campaign(archive);
    m_traffic = Traffic(m_campaign, m_scene.world(), m_runway->x, m_runway->z);
    load_traffic();
    m_missile = m_scene.load("obj\\weapons\\meteor\\bmf\\meteor.fvf", 1);
    if (!options.monster.empty()) {
      m_monster_shape = m_scene.make_shape(load_obj(options.monster));
      for (auto const& file : m_monster_shape->model.missing) { std::cerr << "missing: " << file << "\n"; }
    }

    animate(1);
    m_aircraft = Aircraft(wheel_height());
    restart();

    if (options.vr) {
      m_headset = std::make_unique<Headset>(options.simulated_head);
      std::cerr << "headset: " << m_headset->description() << "\n";
    }

    if (!options.screenshot.empty()) { return; }
    // The game can be played without one
    if (!SDL_InitSubSystem(SDL_INIT_GAMEPAD)) { std::cerr << "no gamepads: " << SDL_GetError() << "\n"; }
  }

  ~Game()
  {
    if (m_gamepad) { SDL_CloseGamepad(m_gamepad); }
  }

  Game(Game const&) = delete;
  Game& operator=(Game const&) = delete;

  void run()
  {
    Uint64 last = SDL_GetTicksNS();
    while (!m_quit) {
      for (SDL_Event event; SDL_PollEvent(&event);) { handle(event); }
      Uint64 const now = SDL_GetTicksNS();
      double const seconds = std::min(0.1, static_cast<double>(now - last) / 1e9);
      last = now;
      if (!m_paused) {
        read_controls(seconds);
        advance(seconds);
      }
      int width = 0, height = 0;
      SDL_GetWindowSizeInPixels(m_renderer.window(), &width, &height);
      draw(width, height);
      SDL_GL_SwapWindow(m_renderer.window());
      if (m_headset && m_headset->exit_requested()) { m_quit = true; }
    }
  }

  void look_at_others() { next_other(); }
  void look_at_monster() { if (m_monster) { m_view = View::monster; } }

  void screenshot(std::string const& filename, int width, int height, double seconds)
  {
    for (double t = 0; t < seconds; t += 1.0 / 60) { advance(1.0 / 60); }
    move_traffic(0);
    fight(0);
    m_renderer.screenshot(filename, width, height, [&] { draw(width, height); });
  }

private:
  void restart()
  {
    auto const& runway = *m_runway;
    Vector const direction{std::sin(runway.heading), 0, std::cos(runway.heading)};
    Vector const start = Vector{runway.x, 0, runway.z} - direction * (runway.length / 2 - 60);
    Surface const surface = m_scene.ground(start.x, start.z);
    m_controls = {};
    m_stick = {};
    m_weapons.rearm();
    m_effects.clear();
    m_traffic = Traffic(m_campaign, m_scene.world(), runway.x, runway.z);
    m_damage = 0;
    m_exploded = false;
    m_fate = "ROASTED";
    m_message_time = 0;
    m_target = std::nullopt;
    if (m_monster_shape) {
      place_monster(start);
      m_target = m_traffic.planes().size();
    }
    if (m_altitude) {
      m_aircraft.place_in_air({start.x, surface.height + *m_altitude, start.z}, runway.heading, 200);
      m_controls.gear = false;
      m_controls.throttle = 0.4;
    } else {
      m_aircraft.place_on_ground(start.x, start.z, runway.heading, surface);
      m_controls.airbrake = true;
    }
    m_camera = m_aircraft.attitude();
    m_pending = 0;
    m_look = {};
    m_last = m_aircraft.position();
    m_level = m_aircraft.attitude().heading();
    place_tower();
  }

  /// Somewhere on land in front of the runway
  void place_monster(Vector const& start)
  {
    m_monster.emplace(m_monster_shape->model);
    // Large ones need more room
    double const away = 5500 + 450 * m_monster->size(), wide = m_monster->territory();
    std::optional<Vector> place;
    for (double const factor : {1.0, 0.85, 1.15, 1.3}) {
      for (double const angle : {0.15, -0.15, 0.4, -0.4, 0.7, -0.7, 1.1, -1.1, 1.6, -1.6, 2.2, -2.2, 3.0}) {
        double const direction = m_runway->heading + angle;
        Vector const position = start + Vector{std::sin(direction), 0, std::cos(direction)} * (away * factor);
        bool dry = true;
        for (auto const& [x, z] : {std::pair{0, 0}, {1, 0}, {1, 1}, {0, 1}}) {
          Surface const surface = m_scene.ground(position.x + x * wide, position.z + z * wide);
          dry = dry && !surface.water && surface.normal.y > 0.9;
        }
        if (!place || dry) { place = position; }
        if (dry) { break; }
      }
      Surface const surface = m_scene.ground(place->x, place->z);
      if (!surface.water) { break; }
    }
    place->y = m_scene.ground(place->x, place->z).height;
    m_monster->place(*place, std::atan2(start.x - place->x, start.z - place->z));
  }

  bool gone(std::size_t plane) const { return m_traffic.planes()[plane].state == Traffic::Plane::State::gone; }

  /// Everything that can be hit. The id is the number of the plane, the monster
  /// comes after them.
  std::vector<Target> targets() const
  {
    std::vector<Target> result;
    auto const& planes = m_traffic.planes();
    for (std::size_t i = 0; i < planes.size(); ++i) {
      if (planes[i].state != Traffic::Plane::State::flying) { continue; }
      result.push_back({i, planes[i].position, planes[i].velocity(), m_visitors.at(planes[i].type).shape->radius * 0.6});
    }
    if (m_monster) {
      if (auto const target = m_monster->target(planes.size())) { result.push_back(*target); }
    }
    return result;
  }

  std::optional<Target> selected() const
  {
    auto const all = targets();
    auto const it = std::find_if(all.begin(), all.end(), [&](auto const& target) { return target.id == m_target; });
    return it == all.end() ? std::nullopt : std::optional(*it);
  }

  /// Go through all enemies that are not too far away, the closest one first
  void next_target(int step)
  {
    std::vector<std::pair<double, std::size_t>> list;
    for (auto const& target : targets()) {
      double const distance = length(target.position - m_aircraft.position());
      bool const enemy = target.id == m_traffic.planes().size() || m_traffic.planes()[target.id].enemy;
      bool const known = std::any_of(list.begin(), list.end(), [&](auto const& entry) { return entry.second == target.id; });
      if (enemy && !known && distance < 80000) { list.emplace_back(distance, target.id); }
    }
    if (list.empty()) { m_target = std::nullopt; return; }
    std::sort(list.begin(), list.end());
    auto const count = static_cast<std::ptrdiff_t>(list.size());
    auto const it = std::find_if(list.begin(), list.end(), [&](auto const& entry) { return entry.second == m_target; });
    std::ptrdiff_t const index = it == list.end() ? 0 : ((it - list.begin()) + step + count) % count;
    m_target = list[static_cast<std::size_t>(index)].second;
  }

  void launch()
  {
    auto const target = selected();
    if (!target || m_aircraft.crashed() || m_aircraft.on_ground()) { return; }
    Attitude const& a = m_aircraft.attitude();
    m_side = -m_side;
    m_weapons.launch(m_aircraft.position() + a.right * (2.5 * m_side) - a.up * 1.5, a.forward, m_aircraft.velocity(), *target);
  }

  /// Tell the pilot something for a few seconds
  void show(std::string message)
  {
    m_message = std::move(message);
    m_message_time = 4;
  }

  void fight(double seconds)
  {
    auto const ground = [&](double x, double z) { return m_scene.ground(x, z); };
    if (m_monster) {
      std::optional<Vector> prey;
      if (!m_aircraft.crashed() && !m_aircraft.on_ground()) { prey = m_aircraft.position(); }
      m_monster->step(seconds, prey, ground);
      if (prey && m_monster->burns(*prey)) { m_damage += 25 * seconds; }
      if (m_monster->breath() == Monster::Breath::firing) {
        m_effects.smoke(m_monster->mouth() + m_monster->aim() * m_monster->breath_length(), 25 * m_monster->pace(), 0.5f, 1.5);
      }
      Vector const now = m_aircraft.position();
      if (!m_aircraft.crashed() && !m_aircraft.on_ground() && m_monster->strike(m_last, now)) {
        m_aircraft.crash();
        m_damage = 100;
        m_fate = "SQUASHED";
      }
      m_last = now;
    }

    Attitude const& a = m_aircraft.attitude();
    if (m_trigger && !m_aircraft.crashed()) { m_weapons.fire_cannon(m_aircraft.position() + a.forward * 6 + a.right, a.forward, m_aircraft.velocity()); }
    for (auto const& hit : m_weapons.step(seconds, targets(), [&](double x, double z) { return m_scene.ground(x, z).height; })) {
      bool const monster = m_monster && hit.target == m_traffic.planes().size();
      double const size = monster ? m_monster->pace() : 1; // or nobody would see it
      if (hit.damage > 10) { m_effects.explosion(hit.position, 18 * size); }
      else { m_effects.sparks(hit.position, static_cast<float>(size)); }
      if (!hit.target) { continue; }
      if (*hit.target < m_traffic.planes().size()) {
        if (m_traffic.hit(*hit.target, hit.damage)) {
          auto const& plane = m_traffic.planes()[*hit.target];
          show(plane.type->name + " DESTROYED");
          m_effects.explosion(plane.position, 14, plane.velocity() * 0.7);
          if (m_target == hit.target) { next_target(0); }
        }
      } else if (m_monster) {
        bool const alive = !m_monster->dead();
        m_monster->hit(hit.damage);
        if (alive && m_monster->dead()) {
          show("KAIJU DEAD");
          for (int i = 0; i < 4; ++i) { m_effects.explosion(m_monster->center() + Vector{0, (-30.0 + 20 * i) * m_monster->size(), 0}, 35 * m_monster->pace() * 1.5); }
        }
      }
    }
    for (auto const& missile : m_weapons.missiles()) {
      // Without gaps
      double const distance = length(missile.velocity) * seconds;
      Vector const direction = normalize(missile.velocity);
      for (double d = 0; d < distance; d += 10) { m_effects.smoke(missile.position - direction * (4 + d), 1.5, 0.8f, 5); }
    }

    auto const& planes = m_traffic.planes();
    for (std::size_t i = 0; i < planes.size(); ++i) {
      if (planes[i].state != Traffic::Plane::State::falling) { continue; }
      m_effects.smoke(planes[i].position, 5, 0.12f, 5);
      Vector const position = planes[i].position;
      if (position.y < m_scene.ground(position.x, position.z).height) {
        m_effects.explosion(position, 30);
        m_traffic.remove(i);
      }
    }

    if (m_damage >= 100) { m_aircraft.crash(); }
    if (m_aircraft.crashed() && !m_exploded) {
      m_exploded = true;
      m_effects.explosion(m_aircraft.position(), 20);
    }
    // New weapons and repairs for those who come back
    if (m_aircraft.on_ground() && m_aircraft.speed() < 0.1) {
      m_weapons.rearm();
      m_damage = 0;
    }
    m_effects.step(seconds);
    m_message_time = std::max(m_message_time - seconds, 0.0);

    for (auto const& missile : m_weapons.missiles()) {
      Vector const d = normalize(missile.velocity);
      m_scene.movers.push_back({m_missile, missile.position, Attitude::from_angles(std::atan2(d.x, d.z), std::asin(std::clamp(d.y, -1.0, 1.0)))});
    }
    if (m_monster) {
      m_monster_shape->pose = m_monster->pose();
      auto const plate = m_monster_shape->model.materials.find("plate");
      auto const glow = static_cast<float>(m_monster->glow());
      for (auto& call : m_monster_shape->renderable->calls()) {
        if (call.material != "plate" || plate == m_monster_shape->model.materials.end()) { continue; }
        std::array<float, 3> const blue{0.45f, 0.85f, 1.3f};
        for (std::size_t i = 0; i < 3; ++i) { call.diffuse[i] = plate->second.diffuse[i] * (1 - glow) + blue[i] * glow; }
        call.lit = plate->second.lit() && glow == 0;
      }
      m_scene.movers.push_back({m_monster_shape.get(), m_monster->position(), m_monster->attitude(), true});
    }
  }

  void draw_effects(Camera const& view, int width, int height)
  {
    auto const f = [](double value) { return static_cast<float>(value); };
    auto const convert = [&](Vector const& v) { return Vec3{f(v.x), f(v.y), f(v.z)}; };
    std::vector<Renderer::Glow> glows;
    m_effects.draw(view.position, glows);
    for (auto const& bullet : m_weapons.bullets()) {
      Vector const offset = bullet.position - view.position;
      // Always at least about a pixel wide
      glows.push_back({convert(offset), convert(offset - bullet.velocity * 0.015), std::max(0.25f, f(length(offset)) * 0.0015f), {1, 0.75f, 0.35f, 1}, true});
    }
    for (auto const& missile : m_weapons.missiles()) {
      Vec3 const tail = convert(missile.position - normalize(missile.velocity) * 3 - view.position);
      glows.push_back({tail, tail, 1.5f, {1, 0.8f, 0.5f, 1}, true});
    }
    if (m_monster && m_monster->glow() > 0) {
      Vector const mouth = m_monster->mouth() - view.position;
      float const glow = f(m_monster->glow());
      float const flicker = 1 + 0.15f * f(std::sin(m_time * 60));
      glows.push_back({convert(mouth), convert(mouth), 14 * f(m_monster->size()) * glow * flicker, {0.2f, 0.5f, 1, 0.7f * glow}, false});
      glows.push_back({convert(mouth), convert(mouth), 8 * f(m_monster->size()) * glow * flicker, {0.6f, 0.8f, 1, glow}, true});
      if (m_monster->breath() == Monster::Breath::firing) {
        // In pieces, so that they can be sorted
        double const length = m_monster->breath_length();
        constexpr int PIECES = 24;
        for (int i = 0; i < PIECES; ++i) {
          Vec3 const from = convert(mouth + m_monster->aim() * (length * i / PIECES)), to = convert(mouth + m_monster->aim() * (length * (i + 1) / PIECES));
          float const width_here = 2 * f(m_monster->breath_radius()) * (0.4f + 0.6f * std::min(f(i) / 6, 1.0f));
          glows.push_back({from, to, width_here * flicker, {0.1f, 0.4f, 1, 0.85f}, false}); // light alone is invisible in front of a bright sky
          glows.push_back({from, to, width_here * 0.4f * flicker, {0.8f, 0.95f, 1, 1}, true});
        }
      }
    }
    auto const middle = [](Renderer::Glow const& glow) {
      return std::hypot(glow.from.x + glow.to.x, glow.from.y + glow.to.y, glow.from.z + glow.to.z) / 2;
    };
    std::stable_sort(glows.begin(), glows.end(), [&](auto const& a, auto const& b) { return middle(a) > middle(b); });
    float const near = m_scene.near_plane() * 1.5f;
    auto const close = std::find_if(glows.begin(), glows.end(), [&](auto const& glow) { return middle(glow) < near; });
    Vec3 const right = convert(view.right), up = convert(view.up);
    m_renderer.draw_glows({glows.begin(), close}, m_scene.view_projection(), right, up, true);
    m_scene.draw_near(view, width, height);
    m_renderer.draw_glows({close, glows.end()}, view.view_projection(width, height, 0.5f, 3000), right, up, false);
  }

  /// Shapes for all types of aircraft that are around
  void load_traffic()
  {
    for (auto const& plane : m_traffic.planes()) {
      auto& visitor = m_visitors[plane.type];
      if (visitor.shape) { continue; }
      Model model = m_scene.loader().load(plane.type->model);
      for (auto& animation : m_scene.loader().animations(model)) {
        std::string const name = animation.name.substr(0, animation.name.rfind('.'));
        if (name == plane.type->gear) { apply(model, animation, plane.type->retracted); }
        if (name == plane.type->propeller) { visitor.propeller = std::move(animation); }
      }
      visitor.shape = m_scene.make_shape(std::move(model));
    }
  }

  void move_traffic(double seconds)
  {
    m_traffic.step(seconds);
    for (auto& [type, visitor] : m_visitors) {
      if (!visitor.propeller) { continue; }
      apply(visitor.shape->model, *visitor.propeller, std::fmod(m_time * 5, 1));
      visitor.shape->pose = pose(visitor.shape->model, nullptr, 0);
    }
    m_scene.movers.clear();
    for (auto const& plane : m_traffic.planes()) {
      if (plane.state == Traffic::Plane::State::gone) { continue; }
      m_scene.movers.push_back({m_visitors.at(plane.type).shape.get(), plane.position, plane.attitude()});
    }
  }

  /// Look at the next aircraft, starting with the closest one
  void next_other()
  {
    auto const& planes = m_traffic.planes();
    if (planes.empty()) { return; }
    if (m_view != View::other) {
      auto const distance = [&](auto const& plane) {
        return plane.state == Traffic::Plane::State::gone ? 1e9 : length(plane.position - m_aircraft.position());
      };
      m_other = static_cast<std::size_t>(std::min_element(planes.begin(), planes.end(),
        [&](auto const& a, auto const& b) { return distance(a) < distance(b); }) - planes.begin());
      m_view = View::other;
    } else {
      for (std::size_t i = 0; i < planes.size(); ++i) {
        m_other = (m_other + 1) % planes.size();
        if (!gone(m_other)) { break; }
      }
    }
  }

  /// A position next to the path of the aircraft
  void place_tower()
  {
    Vector const& forward = m_aircraft.attitude().forward;
    Vector const& velocity = m_aircraft.velocity();
    Vector const side = normalize(Vector{forward.z, 0, -forward.x});
    m_tower = m_aircraft.position() + velocity * 3 + side * 60 + Vector{0, 10, 0};
    m_tower.y = std::max(m_tower.y, m_scene.ground(m_tower.x, m_tower.z).height + 3);
  }

  void handle(SDL_Event const& event)
  {
    switch (event.type) {
      case SDL_EVENT_QUIT: m_quit = true; break;
      case SDL_EVENT_KEY_DOWN:
        if (event.key.repeat) { break; }
        switch (event.key.key) {
          case SDLK_ESCAPE: m_quit = true; break;
          case SDLK_F1: m_view = View::cockpit; break;
          case SDLK_F2: m_view = View::chase; break;
          case SDLK_F3: m_view = View::tower; place_tower(); break;
          case SDLK_F4: next_other(); break;
          case SDLK_F5: if (m_monster) { m_view = View::monster; } break;
          case SDLK_M: launch(); break;
          case SDLK_X: next_target(1); break;
          case SDLK_Z: next_target(-1); break;
          case SDLK_U: case SDLK_G: toggle_gear(); break;
          case SDLK_B: m_controls.airbrake = !m_controls.airbrake; break;
          case SDLK_C: if (m_headset) { m_headset->recenter(); } break;
          case SDLK_P: m_paused = !m_paused; break;
          case SDLK_R: restart(); break;
          case SDLK_T: m_scene.hour = std::fmod(m_scene.hour + (event.key.mod & SDL_KMOD_SHIFT ? 23.5 : 0.5), 24); break;
          case SDLK_V: m_scene.next_weather(); break;
          default: break;
        }
        break;
      case SDL_EVENT_MOUSE_MOTION:
        if (event.motion.state & SDL_BUTTON_LMASK) {
          m_look[0] += event.motion.xrel * 0.005;
          m_look[1] = std::clamp(m_look[1] - event.motion.yrel * 0.005, -1.5, 1.5);
        }
        break;
      case SDL_EVENT_MOUSE_BUTTON_DOWN:
        if (event.button.button == SDL_BUTTON_RIGHT) { m_look = {}; }
        break;
      case SDL_EVENT_GAMEPAD_ADDED:
        if (!m_gamepad) { m_gamepad = SDL_OpenGamepad(event.gdevice.which); }
        break;
      case SDL_EVENT_GAMEPAD_REMOVED:
        if (m_gamepad && SDL_GetGamepadID(m_gamepad) == event.gdevice.which) {
          SDL_CloseGamepad(m_gamepad);
          m_gamepad = nullptr;
        }
        break;
      case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
        switch (event.gbutton.button) {
          case SDL_GAMEPAD_BUTTON_NORTH: toggle_gear(); break;
          case SDL_GAMEPAD_BUTTON_EAST: m_controls.airbrake = !m_controls.airbrake; break;
          case SDL_GAMEPAD_BUTTON_START: m_paused = !m_paused; break;
          case SDL_GAMEPAD_BUTTON_BACK:
            if (m_view == View::tower) { next_other(); break; }
            m_view = m_view == View::cockpit ? View::chase : m_view == View::chase ? View::tower : View::cockpit;
            place_tower();
            break;
          case SDL_GAMEPAD_BUTTON_SOUTH: if (m_aircraft.crashed()) { restart(); } else { launch(); } break;
          case SDL_GAMEPAD_BUTTON_RIGHT_STICK: next_target(1); break;
          case SDL_GAMEPAD_BUTTON_LEFT_STICK: if (m_headset) { m_headset->recenter(); } break;
          default: break;
        }
        break;
      default: break;
    }
  }

  void toggle_gear()
  {
    if (!m_aircraft.on_ground()) { m_controls.gear = !m_controls.gear; }
  }

  void read_controls(double seconds)
  {
    bool const* const keys = SDL_GetKeyboardState(nullptr);
    auto const pressed = [&](SDL_Scancode plus, SDL_Scancode minus) { return static_cast<double>(keys[plus]) - static_cast<double>(keys[minus]); };
    auto const axis = [&](SDL_GamepadAxis which) {
      double const value = m_gamepad ? SDL_GetGamepadAxis(m_gamepad, which) / 32767.0 : 0;
      double const beyond = std::max(std::abs(value) - 0.12, 0.0) / 0.88;
      return std::copysign(std::pow(beyond, 1.6), value);
    };
    auto const button = [&](SDL_GamepadButton which) { return m_gamepad && SDL_GetGamepadButton(m_gamepad, which) ? 1.0 : 0.0; };

    m_trigger = keys[SDL_SCANCODE_SPACE] || button(SDL_GAMEPAD_BUTTON_WEST) > 0;

    // Keys move the stick gradually. Up pushes the nose down, as in the game.
    std::array<double, 3> const keyboard{pressed(SDL_SCANCODE_DOWN, SDL_SCANCODE_UP), pressed(SDL_SCANCODE_RIGHT, SDL_SCANCODE_LEFT),
                                         pressed(SDL_SCANCODE_D, SDL_SCANCODE_A)};
    for (std::size_t i = 0; i < 3; ++i) {
      double const step = (keyboard[i] == 0 ? 6 : 2.5) * seconds;
      m_stick[i] += std::clamp(keyboard[i] - m_stick[i], -step, step);
    }
    m_controls.pitch = std::clamp(m_stick[0] + axis(SDL_GAMEPAD_AXIS_LEFTY), -1.0, 1.0);
    m_controls.roll = std::clamp(m_stick[1] + axis(SDL_GAMEPAD_AXIS_LEFTX), -1.0, 1.0);
    m_controls.yaw = std::clamp(m_stick[2] + button(SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER) - button(SDL_GAMEPAD_BUTTON_LEFT_SHOULDER), -1.0, 1.0);

    double const throttle = pressed(SDL_SCANCODE_EQUALS, SDL_SCANCODE_MINUS) + pressed(SDL_SCANCODE_W, SDL_SCANCODE_S)
      + axis(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) - axis(SDL_GAMEPAD_AXIS_LEFT_TRIGGER);
    m_controls.throttle = std::clamp(m_controls.throttle + throttle * 0.5 * seconds, 0.0, 1.0);

    m_look[0] += axis(SDL_GAMEPAD_AXIS_RIGHTX) * 2 * seconds;
    m_look[1] = std::clamp(m_look[1] - axis(SDL_GAMEPAD_AXIS_RIGHTY) * 2 * seconds, -1.5, 1.5);
  }

  void advance(double seconds)
  {
    m_time += seconds;
    m_renderer.set_time(m_time);
    move_traffic(seconds);
    fight(seconds);
    m_pending += seconds;
    for (; m_pending >= STEP; m_pending -= STEP) {
      m_aircraft.step(STEP, m_controls, m_scene.ground(m_aircraft.position().x, m_aircraft.position().z));
    }

    // The camera follows with a delay
    double const follow = 1 - std::exp(-seconds * 4);
    Attitude const& target = m_aircraft.attitude();
    m_camera.forward = normalize(m_camera.forward + (target.forward - m_camera.forward) * follow);
    m_camera.up = m_camera.up + (target.up - m_camera.up) * follow;
    m_camera.up = normalize(m_camera.up - m_camera.forward * dot(m_camera.up, m_camera.forward));
    m_camera.right = cross(m_camera.up, m_camera.forward);

    // Same without pitch and bank for headsets. When flying straight up or down
    // the heading means little.
    double const flat = std::hypot(m_camera.forward.x, m_camera.forward.z);
    m_level += std::remainder(m_camera.heading() - m_level, 2 * SDL_PI_D) * (1 - std::exp(-seconds * 4 * flat));

    if (m_view == View::tower && length(m_aircraft.position() - m_tower) > 1200) { place_tower(); }
  }

  static Vector cross(Vector const& a, Vector const& b)
  {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
  }

  /// Move all parts of the aircraft to where they belong
  void animate(double gear)
  {
    auto const set = [&](char const* name, double position) {
      if (auto const it = m_animations.find(name); it != m_animations.end()) { apply(m_model, it->second, position); }
    };
    // Trailing edges are up at the end of the animations. The foreplanes do
    // the opposite of the elevons.
    double const pitch = m_controls.pitch * 0.35, roll = m_controls.roll * 0.35;
    for (char const* name : {"elevon_li", "elevon_lo"}) { set(name, 0.5 + pitch - roll); }
    for (char const* name : {"elevon_ri", "elevon_ro"}) { set(name, 0.5 + pitch + roll); }
    set("foreplanes", 0.5 - pitch);
    set("rudder", 0.5 + m_controls.yaw * 0.4);
    set("le_flaps", std::clamp(m_aircraft.alpha() / 0.35, 0.0, 1.0));
    set("air_brake", m_aircraft.airbrake() * 0.5);
    set("x_wheels", gear);
  }

  /// Distance from the origin of the model to the lowest point of the wheels
  double wheel_height() const
  {
    auto const transforms = pose(m_model, nullptr, 0);
    float lowest = 0;
    for (std::size_t i = 0; i < m_model.nodes.size(); ++i) {
      if (!normalize_path(m_model.nodes[i].name).starts_with("ucleg")) { continue; }
      if (Mesh const* mesh = m_model.mesh(i, 0)) {
        for (auto const& buffer : mesh->buffers) {
          for (auto const& vertex : buffer.vertices) { lowest = std::min(lowest, transforms[i].apply(vertex.position).y); }
        }
      }
    }
    return lowest < 0 ? -lowest : 2;
  }

  Camera camera()
  {
    Vector const position = m_aircraft.position();
    Camera result;
    if (m_view == View::tower) {
      Vector const forward = normalize(position - m_tower);
      Vector const right = normalize(cross({0, 1, 0}, forward));
      return {m_tower, right, cross(forward, right), forward};
    }
    if (m_view == View::monster) {
      Attitude attitude = Attitude::from_angles(m_monster->attitude().heading() + 2.5, -0.05);
      attitude.rotate(0, 0, m_look[0]);
      attitude.rotate(m_look[1], 0, 0);
      Vector place = m_monster->center() - attitude.forward * (m_monster_shape->radius * 2);
      place.y = std::max(place.y, m_scene.ground(place.x, place.z).height + 5);
      return {place, attitude.right, attitude.up, attitude.forward};
    }
    if (m_view == View::other) {
      auto const& plane = m_traffic.planes().at(m_other);
      Attitude attitude = Attitude::from_angles(plane.heading + 0.6, -0.15);
      attitude.rotate(0, 0, m_look[0]);
      attitude.rotate(m_look[1], 0, 0);
      double const away = m_visitors.at(plane.type).shape->radius * 2.8;
      return {plane.position - attitude.forward * away, attitude.right, attitude.up, attitude.forward};
    }
    Attitude attitude = m_view == View::cockpit ? m_aircraft.attitude() : m_camera;
    attitude.rotate(0, 0, m_look[0]);
    // Not straight ahead, or most of the cockpit would be out of view
    attitude.rotate(m_look[1] - (m_view == View::cockpit ? 10 * DEGREE : 0), 0, 0);
    result.right = attitude.right;
    result.up = attitude.up;
    result.forward = attitude.forward;
    if (m_view == View::cockpit) {
      Attitude const& a = m_aircraft.attitude();
      result.position = position + a.forward * Cockpit::EYE_FORWARD + a.up * Cockpit::EYE_UP;
    } else {
      result.position = position - result.forward * 24 + result.up * 5;
      result.position.y = std::max(result.position.y, m_scene.ground(result.position.x, result.position.z).height + 1.5);
    }
    return result;
  }

  void draw(int width, int height)
  {
    if (m_view == View::cockpit) { m_cockpit.draw_screens(m_aircraft, m_controls, m_traffic, m_monster ? std::optional(m_monster->position()) : std::nullopt); }
    Headset::Step const step = m_headset ? m_headset->begin_frame() : Headset::Step::idle;
    if (m_headset) {
      // The headset sets the pace, the window must not wait as well
      int const interval = step == Headset::Step::idle ? 1 : 0;
      if (interval != m_swap_interval) { SDL_GL_SetSwapInterval(interval); }
      m_swap_interval = interval;
    }
    switch (step) {
      case Headset::Step::idle: {
        Camera const view = camera();
        draw_world(view, {}, width, height);
        m_renderer.draw_lines(hud(view, width, height).points(), GREEN, width, height);
        break;
      }
      case Headset::Step::render: {
        Camera const seat = seat_camera();
        Lines const lines = hud(seat, HUD_WIDTH, HUD_HEIGHT);
        for (std::size_t i = 0; i < 2; ++i) {
          Headset::Eye const eye = place_eye(i);
          Attitude const axes{seat.right, seat.up, seat.forward};
          Attitude const attitude = to_outer(axes, eye.attitude);
          Vector const offset = to_outer(axes, eye.position);
          Camera const view{seat.position + offset, attitude.right, attitude.up, attitude.forward, eye.frustum};
          m_headset->begin_eye(i);
          draw_world(view, offset * -1, eye.width, eye.height);
          m_renderer.draw_lines(to_eye(lines.points(), eye), GREEN, eye.width, eye.height);
          m_headset->end_eye(i);
        }
        m_headset->end_frame();
        [[fallthrough]];
      }
      case Headset::Step::skip:
        m_headset->mirror(width, height);
        break;
    }
  }

  /// The camera for a head that looks straight ahead and does not move
  Camera seat_camera()
  {
    Camera result = camera();
    if (m_view == View::cockpit) {
      Attitude const& a = m_aircraft.attitude();
      return {result.position, a.right, a.up, a.forward};
    }
    // The horizon stays level, anything else makes sick
    bool const chase = m_view == View::chase;
    double const heading = chase ? m_level + m_look[0] : std::atan2(result.forward.x, result.forward.z);
    Attitude const a = Attitude::from_angles(heading, 0);
    if (chase) {
      result.position = m_aircraft.position() - a.forward * 24 + a.up * 5;
      result.position.y = std::max(result.position.y, m_scene.ground(result.position.x, result.position.z).height + 1.5);
    }
    return {result.position, a.right, a.up, a.forward};
  }

  /// Nobody can put the head through the canopy
  Headset::Eye place_eye(std::size_t index) const
  {
    auto const& eyes = m_headset->eyes();
    Headset::Eye eye = eyes[index];
    if (m_view != View::cockpit) { return eye; }
    Vector const head = (eyes[0].position + eyes[1].position) * 0.5;
    Vector const inside{std::clamp(head.x, -0.25, 0.25), std::clamp(head.y, -0.3, 0.15), std::clamp(head.z, -0.4, 0.25)};
    eye.position = eye.position + inside - head;
    return eye;
  }

  /// The HUD is made for the seat. All of it is infinitely far away, so that it
  /// fits to the world behind it for both eyes. In the cockpit one only sees
  /// what is behind the glass.
  std::vector<Lines::Point> to_eye(std::vector<Lines::Point> const& points, Headset::Eye const& eye) const
  {
    constexpr double DISTANCE = 0.42, LEFT = -0.105, RIGHT = 0.105, BOTTOM = -0.085, TOP = 0.105; // of the glass
    double const focus = HUD_HEIGHT / 2.0 / std::tan(Camera::FOV / 2);
    std::vector<Lines::Point> result;
    for (std::size_t i = 0; i + 1 < points.size(); i += 2) {
      std::array<Vector, 2> ends;
      for (std::size_t k = 0; k < 2; ++k) { ends[k] = {(points[i + k][0] - HUD_WIDTH / 2.0) / focus, (HUD_HEIGHT / 2.0 - points[i + k][1]) / focus, 1}; }
      // Cut off where the value is negative
      double first = 0, last = 1;
      auto const cut = [&](double a, double b) {
        if (a < 0 && b < 0) { last = -1; }
        else if (a < 0) { first = std::max(first, a / (a - b)); }
        else if (b < 0) { last = std::min(last, a / (a - b)); }
      };
      if (m_view == View::cockpit) {
        double const away = DISTANCE - eye.position.z;
        if (away < 0.05) { continue; }
        auto const x = [&](Vector const& p) { return eye.position.x + p.x * away; };
        auto const y = [&](Vector const& p) { return eye.position.y + p.y * away; };
        cut(x(ends[0]) - LEFT, x(ends[1]) - LEFT);
        cut(RIGHT - x(ends[0]), RIGHT - x(ends[1]));
        cut(y(ends[0]) - BOTTOM, y(ends[1]) - BOTTOM);
        cut(TOP - y(ends[0]), TOP - y(ends[1]));
      }
      Vector const a = to_inner(eye.attitude, ends[0]), b = to_inner(eye.attitude, ends[1]);
      cut(a.z - 0.1, b.z - 0.1);
      if (first >= last) { continue; }
      for (double const t : {first, last}) {
        Vector const p = a + (b - a) * t;
        auto const& [left, right, bottom, top] = eye.frustum;
        result.push_back({static_cast<float>((p.x / p.z - left) / (right - left) * eye.width),
                          static_cast<float>((top - p.y / p.z) / (top - bottom) * eye.height)});
      }
    }
    return result;
  }

  /// Everything but the HUD. The offset is from the camera to where the head of
  /// the pilot normally is.
  void draw_world(Camera const& view, Vector const& offset, int width, int height)
  {
    m_scene.closest = m_monster ? m_monster->distance(view.position) : 1e9;
    m_scene.draw(view, width, height);
    draw_effects(view, width, height);
    if (m_view == View::other || m_view == View::monster) { return; }

    // Nothing is left of it after being hit. From the inside one only sees it
    // when looking around.
    bool const inside = m_view == View::cockpit;
    if (!(m_aircraft.crashed() && m_damage >= 100) && (!inside || view.own_frustum)) {
      animate(m_aircraft.gear());
      Vector const away = m_aircraft.position() - view.position;
      Matrix const place = to_matrix(m_aircraft.attitude(), away);
      std::vector<Matrix> nodes;
      for (auto const& transform : pose(m_model, nullptr, 0)) { nodes.push_back(to_matrix(transform) * place); }
      m_renderer.begin_foreground(view.view_projection(width, height, 0.5f, 3000));
      for (bool const blended : {false, true}) { m_renderer.draw(m_renderable, m_model, nodes, static_cast<float>(length(away)), blended); }
      draw_flames(place);
    }
    if (inside) {
      m_renderer.begin_foreground(view.view_projection(width, height, 0.02f, 20));
      m_cockpit.draw(m_aircraft, m_controls, warning(), offset);
    }
  }

  void draw_flames(Matrix const& place)
  {
    double const reheat = (m_aircraft.thrust() - Aircraft::REHEAT) / (1 - Aircraft::REHEAT);
    if (reheat <= 0) { return; }
    for (float const x : {-0.55f, 0.55f}) {
      // Flicker, not the same for both engines
      double const flicker = 1 + 0.06 * std::sin(m_time * 71 + x * 9) + 0.04 * std::sin(m_time * 113 + x * 5);
      auto const length = static_cast<float>((1.5 + 3.5 * reheat) * flicker);
      // At the end of the nozzles
      Matrix const local{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, length, 0, x, 0.04f, -5.7f, 1};
      m_renderer.draw(m_flame_renderable, m_flame, {local * place}, 0, true);
    }
  }

  /// Less than five seconds until it hits the ground
  bool warning()
  {
    Vector const& position = m_aircraft.position();
    double const height = position.y - m_scene.ground(position.x, position.z).height;
    return m_aircraft.crashed() || (!m_aircraft.on_ground() && m_aircraft.gear() < 1 && -m_aircraft.velocity().y * 5 > height);
  }

  Lines other_hud(int width, int height)
  {
    if (m_view == View::monster) {
      float const w = static_cast<float>(width), h = static_cast<float>(height), size = std::max(h / 45, 10.0f);
      Lines lines;
      lines.text({w / 2, h * 0.06f}, "KAIJU", size, 0.5f);
      std::string const state = m_monster->dead() ? "DEAD" : std::format("HEALTH {:.0f}%", std::ceil(m_monster->health() / Monster::HEALTH * 100));
      lines.text({w / 2, h * 0.9f}, std::format("{}  {:.1f} NM AWAY", state, length(m_monster->position() - m_aircraft.position()) / 1852), size * 0.8f, 0.5f);
      return lines;
    }
    auto const& plane = m_traffic.planes().at(m_other);
    float const w = static_cast<float>(width), h = static_cast<float>(height), size = std::max(h / 45, 10.0f);
    Lines lines;
    lines.text({w / 2, h * 0.06f}, plane.callsign, size, 0.5f);
    std::string name = plane.type->name;
    std::replace(name.begin(), name.end(), '_', ' ');
    lines.text({w / 2, h * 0.06f + size * 1.8f}, std::format("{} - {}", name, plane.enemy ? "HOSTILE" : "FRIENDLY"), size * 0.8f, 0.5f);
    lines.text({w / 2, h * 0.9f}, std::format("{:.0f} KTS  {:.0f} FT  {:.0f} NM AWAY", plane.speed / KNOT, plane.position.y / FOOT,
      length(plane.position - m_aircraft.position()) / 1852), size * 0.8f, 0.5f);
    return lines;
  }

  /// Box around friends, diamond around enemies
  void draw_markers(Lines& lines, std::function<std::optional<Lines::Point>(Vector const&)> const& project,
                    std::function<bool(Lines::Point const&)> const& visible, float size)
  {
    for (auto const& plane : m_traffic.planes()) {
      if (plane.state != Traffic::Plane::State::flying) { continue; }
      Vector const offset = plane.position - m_aircraft.position();
      double const distance = length(offset);
      if (distance > 30000 || distance < 50) { continue; }
      auto const point = project(offset);
      if (!point || !visible(*point)) { continue; }
      auto const [x, y] = *point;
      float const r = size * 0.7f, d = plane.enemy ? 0 : r;
      std::array<Lines::Point, 4> const corners{{{x - d, y - r}, {x + r, y - d}, {x + d, y + r}, {x - r, y + d}}};
      for (std::size_t i = 0; i < 4; ++i) { lines.line(corners[i], corners[(i + 1) % 4]); }
      // The names of a flight would overlap
      if (plane.leader) { continue; }
      std::string const name = plane.enemy ? plane.type->name : plane.callsign;
      lines.text({x, y + r * 1.5f}, std::format("{} {:.1f}", name, distance / 1852), size * 0.6f, 0.5f);
    }
  }

  void draw_target(Lines& lines, std::function<std::optional<Lines::Point>(Vector const&)> const& project,
                   std::function<bool(Lines::Point const&)> const& visible, float size, Lines::Point center, Lines::Point extent)
  {
    auto const target = selected();
    if (!target) { return; }
    Vector const offset = target->position - m_aircraft.position();
    double const distance = length(offset);
    bool const monster = target->id == m_traffic.planes().size();
    std::string const name = monster ? "KAIJU" : m_traffic.planes()[target->id].type->name;
    double const health = monster ? m_monster->health() / Monster::HEALTH : m_traffic.planes()[target->id].health / 10;
    Attitude const& a = m_aircraft.attitude();

    auto const point = project(offset);
    if (point && visible(*point)) {
      // Corners around the target
      auto const [x, y] = *point;
      float const r = size * 1.3f, d = size * 0.5f;
      for (float const u : {-1.0f, 1.0f}) {
        for (float const v : {-1.0f, 1.0f}) {
          lines.line({x + u * r, y + v * r}, {x + u * (r - d), y + v * r});
          lines.line({x + u * r, y + v * r}, {x + u * r, y + v * (r - d)});
        }
      }
      // What is left of it
      lines.line({x - r, y - r * 1.3f}, {x - r + 2 * r * static_cast<float>(health), y - r * 1.3f});
      if (monster) { lines.text({x, y + r * 1.3f}, std::format("{} {:.1f}", name, distance / 1852), size * 0.6f, 0.5f); }
    } else {
      // Points to where it is
      double const x = dot(offset, a.right), y = dot(offset, a.up), norm = std::max(std::hypot(x, y), 1e-6);
      float const u = static_cast<float>(x / norm), v = static_cast<float>(-y / norm);
      float const inner = extent[1] * 0.45f, outer = inner + size * 1.5f;
      Lines::Point const tip{center[0] + u * outer, center[1] + v * outer};
      lines.line({center[0] + u * inner, center[1] + v * inner}, tip);
      lines.line(tip, {tip[0] - (u + v) * size * 0.5f, tip[1] - (v - u) * size * 0.5f});
      lines.line(tip, {tip[0] - (u - v) * size * 0.5f, tip[1] - (v + u) * size * 0.5f});
    }
    if (distance < 3000) {
      // Put this onto the target to hit it with the cannon
      auto const aim = project(Weapons::aim(m_aircraft.position(), m_aircraft.velocity(), a.forward, *target));
      if (aim && visible(*aim)) {
        lines.circle(*aim, size * 0.8f);
        lines.circle(*aim, size * 0.08f);
      }
    }
    if (!m_aircraft.on_ground() && m_weapons.can_launch(m_aircraft.position(), a.forward, target->position)) {
      lines.text({center[0], center[1] + extent[1] * 0.5f}, "SHOOT", size * 0.9f, 0.5f);
    }
  }

  Lines hud(Camera const& view, int width, int height)
  {
    if (m_view == View::other || m_view == View::monster) { return other_hud(width, height); }
    Lines lines;
    float const w = static_cast<float>(width), h = static_cast<float>(height);
    bool const inside = m_view == View::cockpit;
    float const size = inside ? std::max(h / 72, 8.0f) : std::max(h / 50, 10.0f);
    float const focus = h / 2 / std::tan(Camera::FOV / 2);
    auto const project = [&](Vector const& direction) -> std::optional<Lines::Point> {
      double const depth = dot(direction, view.forward);
      if (depth < 0.2 * length(direction)) { return std::nullopt; }
      return Lines::Point{w / 2 + focus * static_cast<float>(dot(direction, view.right) / depth),
                          h / 2 - focus * static_cast<float>(dot(direction, view.up) / depth)};
    };
    Attitude const& a = m_aircraft.attitude();
    // In the cockpit everything is on the glass, which moves with the aircraft
    Lines::Point center{w / 2, h / 2}, extent{w * 0.25f, h * 0.36f};
    if (inside) {
      auto const glass = project(a.forward);
      if (!glass) { return lines; }
      center = *glass;
      extent = {focus * 0.2f, focus * 0.2f};
    }
    auto const visible = [&](Lines::Point const& p) { return std::abs(p[0] - center[0]) < extent[0] && std::abs(p[1] - center[1]) < extent[1]; };
    if (m_view != View::tower) {
      // Pitch ladder, around the heading of the nose
      double const heading = a.heading();
      for (int angle = -80; angle <= 80; angle += 10) {
        auto const at = [&](double side, double lower) {
          Attitude const rung = Attitude::from_angles(heading, (angle - lower) * DEGREE);
          return project(rung.forward + rung.right * side);
        };
        double const outer = angle == 0 ? 0.25 : 0.14;
        for (double const side : {-1.0, 1.0}) {
          auto const p = at(side * 0.06, 0), q = at(side * outer, 0);
          if (!p || !q || !visible(*p) || !visible(*q)) { continue; }
          lines.line(*p, *q);
          if (angle == 0) { continue; }
          if (auto const end = at(side * outer, angle > 0 ? 0.8 : -0.8)) { lines.line(*q, *end); }
          if (auto const label = at(side * (outer + 0.025), -0.4)) { lines.text(*label, std::to_string(std::abs(angle)), size * 0.7f, 0.5f); }
        }
      }
      draw_markers(lines, project, visible, size);
      draw_target(lines, project, visible, size, center, extent);
      if (auto const nose = project(a.forward)) {
        auto const [x, y] = *nose;
        lines.line({x - size * 0.6f, y}, {x - size * 0.2f, y});
        lines.line({x + size * 0.2f, y}, {x + size * 0.6f, y});
        lines.line({x, y - size * 0.6f}, {x, y - size * 0.2f});
      }
      // Where the aircraft is really going to
      if (m_aircraft.speed() > 15) {
        if (auto const path = project(normalize(m_aircraft.velocity()))) {
          auto const [x, y] = *path;
          lines.circle(*path, size * 0.4f);
          lines.line({x - size * 1.2f, y}, {x - size * 0.4f, y});
          lines.line({x + size * 0.4f, y}, {x + size * 1.2f, y});
          lines.line({x, y - size * 0.9f}, {x, y - size * 0.4f});
        }
      }
    }

    float const left = inside ? center[0] - extent[0] * 0.75f : w * 0.16f, right = inside ? center[0] + extent[0] * 0.75f : w * 0.84f;
    float const top = inside ? center[1] - extent[1] : h * 0.06f, bottom = inside ? center[1] + extent[1] * 0.65f : h * 0.88f;
    float const middle = center[1];
    double const degrees = a.heading() / DEGREE;
    int const heading = static_cast<int>(std::lround(degrees < 0 ? degrees + 360 : degrees)) % 360;
    lines.text({center[0], top}, std::format("{:03}", heading), size * 1.2f, 0.5f);
    lines.text({left, middle - size}, std::format("{:.0f}", m_aircraft.speed() / KNOT), size * 1.4f, 1);
    lines.text({left, middle + size}, std::format("M {:.2f}", m_aircraft.mach()), size * 0.8f, 1);
    lines.text({left, middle + size * 2.4f}, std::format("G {:.1f}", m_aircraft.load()), size * 0.8f, 1);
    lines.text({left, middle + size * 3.8f}, std::format("AOA {:.0f}", m_aircraft.speed() > 15 ? m_aircraft.alpha() / DEGREE : 0.0), size * 0.8f, 1);
    lines.text({right, middle - size}, std::format("{:.0f}", m_aircraft.position().y / FOOT), size * 1.4f);
    lines.text({right, middle + size}, std::format("VS {:.0f}", m_aircraft.velocity().y / FOOT * 60), size * 0.8f);
    double const ground = m_aircraft.position().y - m_scene.ground(m_aircraft.position().x, m_aircraft.position().z).height;
    if (ground < 1500) { lines.text({right, middle + size * 2.4f}, std::format("R {:.0f}", ground / FOOT), size * 0.8f); }

    double const throttle = m_controls.throttle;
    std::string const thrust = throttle > Aircraft::REHEAT
      ? std::format("REHEAT {:.0f}%", (throttle - Aircraft::REHEAT) / (1 - Aircraft::REHEAT) * 100)
      : std::format("THR {:.0f}%", throttle / Aircraft::REHEAT * 100);
    float const inset = inside ? extent[0] * 0.3f : 0;
    lines.text({left + inset, bottom}, thrust, size * 0.8f, inside ? 0.5f : 1.0f);
    std::string state = m_aircraft.gear() == 1 ? "GEAR" : m_aircraft.gear() > 0 ? "GEAR MOVING" : "";
    if (m_controls.airbrake) { state += state.empty() ? "BRAKE" : " BRAKE"; }
    lines.text({right - inset, bottom}, state, size * 0.8f, inside ? 0.5f : 0.0f);
    lines.text({center[0], bottom + size * 1.5f}, std::format("GUN {}  SRM {}  MRM {}", m_weapons.rounds(), m_weapons.short_missiles(), m_weapons.long_missiles()), size * 0.7f, 0.5f);
    if (m_message_time > 0) { lines.text({center[0], top + size * 3.2f}, m_message, size * 0.9f, 0.5f); }
    if (m_damage > 0) { lines.text({center[0], top + size * 2}, std::format("DAMAGE {:.0f}%", std::min(m_damage, 100.0)), size * 0.9f, 0.5f); }
    if (m_aircraft.crashed()) { lines.text({w / 2, h * 0.3f}, (m_damage >= 100 ? m_fate : "CRASHED") + " - R TO RESTART", size * 1.4f, 0.5f); }
    else if (m_paused) { lines.text({w / 2, h * 0.3f}, "PAUSED", size * 1.4f, 0.5f); }

    return lines;
  }

  /// Size of the picture that the HUD is made for in a headset
  static constexpr int HUD_WIDTH = 1200, HUD_HEIGHT = 1000;

  Renderer m_renderer;
  std::unique_ptr<Headset> m_headset; ///< null if there is none
  int m_swap_interval = 1;
  Scene m_scene;
  Model m_model;
  Renderable m_renderable;
  Model m_flame;
  Renderable m_flame_renderable;
  Cockpit m_cockpit;
  std::map<std::string, Animation> m_animations; ///< by name without extension
  SDL_Gamepad* m_gamepad = nullptr;

  struct Visitor
  {
    std::unique_ptr<Shape> shape;
    std::optional<Animation> propeller;
  };
  Campaign m_campaign;
  Traffic m_traffic;
  std::unique_ptr<Shape> m_monster_shape; ///< null if there is no monster
  std::optional<Monster> m_monster;
  Shape const* m_missile = nullptr;
  Weapons m_weapons;
  Effects m_effects;
  std::optional<std::size_t> m_target; ///< see targets()
  bool m_trigger = false; ///< of the cannon
  int m_side = 1; ///< from which wing the next missile comes
  double m_damage = 0; ///< in percent
  bool m_exploded = false;
  std::string m_fate; ///< what happened if the damage is 100 %
  Vector m_last; ///< position of the aircraft in the last frame
  std::string m_message;
  double m_message_time = 0; ///< for which it is still shown
  std::map<AircraftType const*, Visitor> m_visitors;
  std::size_t m_other = 0; ///< the one to look at

  World::Runway const* m_runway = nullptr;
  std::optional<double> m_altitude; ///< to start at
  Aircraft m_aircraft;
  Controls m_controls;
  std::array<double, 3> m_stick{}; ///< pitch, roll and yaw of the keyboard
  double m_pending = 0; ///< time that is not simulated yet
  double m_time = 0;

  View m_view;
  Attitude m_camera; ///< of the chase view
  double m_level = 0; ///< its heading in a headset
  std::array<double, 2> m_look{}; ///< to the right and up, in radians
  Vector m_tower;
  bool m_paused = false, m_quit = false;
};

void usage()
{
  std::cout <<
    "Usage: typhoonfly [OPTION]...\n"
    "\n"
    "Fly the Eurofighter Typhoon over the Iceland of the original game.\n"
    "\n"
    "  --archive FILE       typhoon.dat (default: search Steam libraries)\n"
    "  --names FILE         List of known paths (default: " TYPHOON_NAMES ")\n"
    "  --airfield NAME      Start here, part of a name is enough (default: Keflavik)\n"
    "  --list               List all airfields and exit\n"
    "  --altitude METERS    Start in the air above the airfield\n"
    "  --view NAME          cockpit, chase, tower, other or monster (default: chase)\n"
    "  --monster FILE       Use this .obj file as monster\n"
    "  --no-monster         Peace and quiet\n"
    "  --time HH[:MM]       Time of the day (default: 12:00)\n"
    "  --weather NAME       clear or cloudy (default: clear)\n"
    "  --size WxH           Window size (default: 1280x800)\n"
    "  --vr                 Use a headset, through OpenXR\n"
    "  --vr-simulate YAW,PITCH,ROLL  Show what both eyes would see with a head\n"
    "                       turned by these angles, without a headset\n"
    "  --screenshot FILE    Write a PNG and exit\n"
    "  --seconds SECONDS    Fly without input before the screenshot\n"
    "\n"
    "                       Keyboard         Gamepad\n"
    "Pitch, roll            Arrow keys       Left stick\n"
    "Rudder, steering       A, D             Shoulder buttons\n"
    "Throttle               W/S or =/-       Triggers\n"
    "Landing gear           U or G           Y\n"
    "Air and wheel brakes   B                B\n"
    "Look around            Left drag        Right stick\n"
    "View                   F1, F2, F3       Back\n"
    "Look at others         F4               Back\n"
    "Look at the monster    F5\n"
    "Cannon                 Space            X\n"
    "Missile                M                A\n"
    "Next/previous target   X, Z             Right stick button\n"
    "Center the headset     C                Left stick button\n"
    "Pause                  P                Start\n"
    "Restart                R                A after a crash\n"
    "\n"
    "T, Shift+T changes the time of the day, V the weather, a right click looks\n"
    "ahead again and Escape quits. To take off release the brakes with B, open the\n"
    "throttle and pull at 150 knots.\n";
}

int run(std::vector<std::string> const& args)
{
  Options options;
  bool list = false;
  for (std::size_t i = 0; i < args.size(); ++i) {
    auto const value = [&] {
      if (i + 1 >= args.size()) { throw std::runtime_error(args[i] + " needs an argument"); }
      return args[++i];
    };
    std::string const& arg = args[i];
    if (arg == "--help" || arg == "-h") { usage(); return 0; }
    else if (arg == "--list") { list = true; }
    else if (arg == "--archive") { options.archive = value(); }
    else if (arg == "--names") { options.names = value(); }
    else if (arg == "--airfield") { options.airfield = value(); }
    else if (arg == "--altitude") { options.altitude = std::clamp(std::stod(value()), 50.0, 15000.0); }
    else if (arg == "--weather") { options.weather = value(); }
    else if (arg == "--monster") { options.monster = value(); }
    else if (arg == "--no-monster") { options.monster.clear(); }
    else if (arg == "--screenshot") { options.screenshot = value(); }
    else if (arg == "--seconds") { options.seconds = std::stod(value()); }
    else if (arg == "--vr") { options.vr = true; }
    else if (arg == "--vr-simulate") {
      std::string const angles = value();
      Headset::Pose pose{};
      if (std::sscanf(angles.c_str(), "%lf,%lf,%lf", &pose[0], &pose[1], &pose[2]) != 3) { throw std::runtime_error("invalid angles " + angles); }
      options.vr = true;
      options.simulated_head = pose;
    }
    else if (arg == "--view") {
      std::string const view = value();
      if (view == "cockpit") { options.view = View::cockpit; }
      else if (view == "chase") { options.view = View::chase; }
      else if (view == "tower") { options.view = View::tower; }
      else if (view == "other") { options.other = true; }
      else if (view == "monster") { options.view = View::monster; }
      else { throw std::runtime_error("invalid view " + view); }
    }
    else if (arg == "--time") {
      std::string const time = value();
      int hour = 0, minute = 0;
      if (std::sscanf(time.c_str(), "%d:%d", &hour, &minute) < 1 || hour < 0 || hour > 23 || minute < 0 || minute > 59) {
        throw std::runtime_error("invalid time " + time);
      }
      options.hour = hour + minute / 60.0;
    }
    else if (arg == "--size") {
      std::string const size = value();
      if (std::sscanf(size.c_str(), "%dx%d", &options.width, &options.height) != 2 ||
          options.width < 1 || options.height < 1) { throw std::runtime_error("invalid size " + size); }
    }
    else { throw std::runtime_error("unknown option " + arg); }
  }
  if (options.archive.empty()) { options.archive = find_archive(); }
  if (options.archive.empty()) { throw std::runtime_error("typhoon.dat not found, use --archive"); }

  Archive archive{std::filesystem::path(options.archive)};
  archive.add_paths(std::filesystem::path(options.names));
  if (list) {
    for (auto const& runway : load_world(archive, options.world).runways) {
      std::cout << std::format("{:<20} {:.0f} m, heading {:03.0f}\n", runway.airfield, runway.length, runway.heading / DEGREE);
    }
    return 0;
  }
  if (options.vr && !std::getenv("SDL_VIDEODRIVER") && !std::getenv("SDL_VIDEO_DRIVER")) {
    // SteamVR only works with GLX, so rather use XWayland than Wayland
    SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "x11,wayland");
  }
  Game game(archive, options);
  if (options.other) { game.look_at_others(); }
  if (options.view == View::monster) { game.look_at_monster(); }
  if (options.screenshot.empty()) { game.run(); }
  else { game.screenshot(options.screenshot, options.width, options.height, options.seconds); }
  return 0;
}

} // namespace

int main(int argc, char** argv)
{
  try {
    return run({argv + 1, argv + argc});
  } catch (std::exception const& error) {
    std::cerr << "typhoonfly: " << error.what() << "\n";
    return 1;
  }
}
