// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <array>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "flight.hpp"
#include "scene.hpp"
#include "traffic.hpp"

namespace typhoon {

/// The cockpit of the game with its lamps, engine gauges, horizon ball and the
/// arms of the pilot. The contents of the three screens are new.
class Cockpit
{
public:
  /// Position of the eye in the model of the aircraft
  static constexpr double EYE_UP = 1.2, EYE_FORWARD = 5;

  Cockpit(Scene& scene, Renderer& renderer);

  /// Draw the contents of the screens. Call it before anything else is drawn.
  void draw_screens(Aircraft const& aircraft, Controls const& controls, Traffic const& traffic, std::optional<Vector> const& monster);

  /// Draw the cockpit around the camera, after Renderer::begin_foreground(). The
  /// offset is from the camera to where the head of the pilot normally is.
  void draw(Aircraft const& aircraft, Controls const& controls, bool warning, Vector const& offset);

private:
  struct Part
  {
    Part(Scene& scene, std::string const& path);

    Model model;
    Renderable renderable;
  };

  void set_lamp(std::string const& material, bool on);

  Scene& m_scene;
  Renderer& m_renderer;
  Part m_cockpit, m_left_arm, m_right_arm;
  std::array<std::vector<std::unique_ptr<Part>>, 2> m_gauges; ///< of both engines, from idle to full power
  std::array<Renderer::Screen, 3> m_screens; ///< left, center, right
};

} // namespace typhoon
