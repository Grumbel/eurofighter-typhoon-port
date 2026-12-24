// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <filesystem>
#include <istream>

#include "model.hpp"

namespace typhoon {

/// Read a Wavefront .obj file. Units are meters, up is Y and the model faces Z,
/// which is what Blender writes for something that faces its front view. Each
/// object or group becomes a node.
///
/// Materials (Kd, Ke, d, map_Kd) come from the .mtl files next to it. If there
/// is a file with the same name and the extension .rig, it connects the nodes:
///
///   joint NODE PARENT X Y Z
///
/// makes a node turn around a point when its parent does so. The parent is "-"
/// for none and has to come first.
Model load_obj(std::filesystem::path const& filename);

/// The parts of the above, directory is for textures
Model parse_obj(std::istream& in);
void parse_mtl(std::istream& in, std::filesystem::path const& directory, Model& model);
void parse_rig(std::istream& in, Model& model);

} // namespace typhoon
