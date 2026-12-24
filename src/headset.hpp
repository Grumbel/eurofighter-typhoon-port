// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <array>
#include <memory>
#include <optional>
#include <string>

#include "flight.hpp"
#include "render.hpp"

namespace typhoon {

/// A head-mounted display, through OpenXR. Needs the OpenGL context of the
/// renderer to be current for its whole life.
class Headset
{
public:
  struct Eye
  {
    /// Relative to the seat, in meters: right, up, forward
    Vector position;
    Attitude attitude;
    Frustum frustum;
    int width = 0, height = 0;
  };

  enum class Step
  {
    idle,  ///< not in use, draw into the window as usual
    skip,  ///< nothing to draw this time
    render ///< draw both eyes, then call end_frame()
  };

  /// A fixed head for tests, in degrees: to the right, up and clockwise
  using Pose = std::array<double, 3>;

  /// Throws if there is no headset
  explicit Headset(std::optional<Pose> const& simulated);
  ~Headset();
  Headset(Headset const&) = delete;
  Headset& operator=(Headset const&) = delete;

  std::string const& description() const;

  /// Waits until it is time for the next frame
  Step begin_frame();
  std::array<Eye, 2> const& eyes() const;

  /// Everything between them is drawn for this eye
  void begin_eye(std::size_t index);
  void end_eye(std::size_t index);
  void end_frame();

  /// Show what the left eye sees, or both eyes if it is simulated
  void mirror(int width, int height);

  /// Where the head is now becomes the seat
  void recenter();
  bool exit_requested() const;

private:
  struct Implementation;
  std::unique_ptr<Implementation> m;
};

} // namespace typhoon
