// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "effects.hpp"

#include <algorithm>

namespace typhoon {

Vector Effects::random_vector(double size)
{
  return {random(-size, size), random(-size, size), random(-size, size)};
}

void Effects::explosion(Vector const& position, double size, Vector const& velocity)
{
  auto const f = [](double value) { return static_cast<float>(value); };
  m_particles.push_back({position, velocity, 0, 0.25, f(size * 1.6), 0, {1, 0.95f, 0.8f}, {1, 0.8f, 0.4f}, 1, true, 0});
  for (int i = 0; i < 22; ++i) {
    m_particles.push_back({position + random_vector(size * 0.5), velocity + random_vector(size * 2), random(-0.1, 0), random(0.6, 1.3),
                           f(size * random(0.3, 0.6)), f(size * 0.6), {1, 0.8f, 0.4f}, {0.7f, 0.15f, 0.02f}, 0.9f, true, shape()});
  }
  for (int i = 0; i < 16; ++i) {
    m_particles.push_back({position + random_vector(size * 0.9), velocity * 0.3 + random_vector(size * 0.9) + Vector{0, size * 0.4, 0}, random(-0.6, -0.2),
                           random(3, 6), f(size * random(0.4, 0.7)), f(size * 0.35), {0.12f, 0.11f, 0.10f}, {0.35f, 0.35f, 0.35f}, 0.8f, false, shape()});
  }
}

void Effects::smoke(Vector const& position, double size, float gray, double life)
{
  m_particles.push_back({position, random_vector(size * 0.3), 0, life, static_cast<float>(size), static_cast<float>(size * 0.8),
                         {gray, gray, gray}, {gray, gray, gray}, 0.55f, false, shape()});
}

void Effects::sparks(Vector const& position, float size)
{
  m_particles.push_back({position, {}, 0, 0.15, 4 * size, 0, {1, 0.9f, 0.6f}, {1, 0.6f, 0.2f}, 1, true, 0});
  m_particles.push_back({position, random_vector(3) + Vector{0, 4, 0}, 0, 1.2, 2 * size, 5 * size, {0.4f, 0.38f, 0.35f}, {0.5f, 0.5f, 0.5f}, 0.5f, false, shape()});
}

void Effects::step(double seconds)
{
  std::erase_if(m_particles, [&](Particle& p) {
    p.age += seconds;
    if (p.age < 0) { return false; }
    p.position = p.position + p.velocity * seconds;
    p.velocity = p.velocity * std::max(1 - 1.2 * seconds, 0.0);
    p.size += p.growth * static_cast<float>(seconds);
    return p.age > p.life;
  });
}

void Effects::draw(Vector const& camera, std::vector<Renderer::Glow>& glows) const
{
  for (auto const& p : m_particles) {
    if (p.age < 0) { continue; }
    float const t = static_cast<float>(p.age / p.life);
    Vector const offset = p.position - camera;
    Vec3 const place{static_cast<float>(offset.x), static_cast<float>(offset.y), static_cast<float>(offset.z)};
    Renderer::Glow glow{place, place, p.size, {}, p.fire, p.shape};
    for (std::size_t i = 0; i < 3; ++i) { glow.color[i] = p.start[i] + (p.end[i] - p.start[i]) * t; }
    glow.color[3] = p.opacity * (1 - t);
    glows.push_back(glow);
  }
}

} // namespace typhoon
