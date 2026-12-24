// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <array>
#include <random>
#include <vector>

#include "flight.hpp"
#include "render.hpp"

namespace typhoon {

/// Smoke, fire and explosions
class Effects
{
public:
  void explosion(Vector const& position, double size, Vector const& velocity = {});
  void smoke(Vector const& position, double size, float gray, double life);
  void sparks(Vector const& position, float size);
  void step(double seconds);
  void clear() { m_particles.clear(); }

  /// Relative to the camera
  void draw(Vector const& camera, std::vector<Renderer::Glow>& glows) const;

private:
  struct Particle
  {
    Vector position, velocity;
    double age, life; ///< a negative age is a delay
    float size, growth; ///< in meters and meters per second
    std::array<float, 3> start, end;
    float opacity;
    bool fire;
    float shape;
  };

  double random(double low, double high) { return std::uniform_real_distribution(low, high)(m_random); }
  Vector random_vector(double size);
  float shape() { return static_cast<float>(random(0.1, 9)); }

  std::vector<Particle> m_particles;
  std::minstd_rand m_random;
};

} // namespace typhoon
