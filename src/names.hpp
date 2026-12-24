// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <string>
#include <vector>

#include "archive.hpp"

namespace typhoon {

/// Reconstruct the paths in an archive, which only stores their hashes.
///
/// Candidates are made from words in the text files, in typhoon.exe and from
/// references between models, materials and textures. The content of a file
/// has to fit the path, as the hash alone has too many collisions.
std::vector<std::string> recover_paths(Archive const& archive, Bytes executable);

} // namespace typhoon
