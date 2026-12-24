// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstdint>
#include <filesystem>
#include <vector>

#include "archive.hpp"

namespace typhoon {

struct Image
{
  std::uint32_t width = 0;
  std::uint32_t height = 0;
  bool has_alpha = false;
  bool blend = false; ///< alpha has more than two levels
  std::vector<std::uint8_t> rgba; ///< top to bottom, not premultiplied
};

/// Largest mipmap of a DXT1, DXT2 or DXT3 compressed texture
Image parse_dds(Bytes data);

/// Uncompressed 8, 24 or 32 bit bitmap
Image parse_bmp(Bytes data);

void write_png(std::filesystem::path const& filename, Image const& image);

} // namespace typhoon
