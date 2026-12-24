// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "image.hpp"

#include <algorithm>
#include <array>
#include <fstream>

#include "reader.hpp"

namespace typhoon {

namespace {

std::array<std::uint8_t, 3> rgb565(std::uint32_t c)
{
  std::uint32_t const r = c >> 11, g = (c >> 5) & 63, b = c & 31;
  return {static_cast<std::uint8_t>(r << 3 | r >> 2), static_cast<std::uint8_t>(g << 2 | g >> 4),
          static_cast<std::uint8_t>(b << 3 | b >> 2)};
}

void put32(std::vector<std::uint8_t>& out, std::uint32_t value)
{
  for (int shift = 24; shift >= 0; shift -= 8) { out.push_back(static_cast<std::uint8_t>(value >> shift)); }
}

void write_chunk(std::ostream& out, std::string_view type, std::vector<std::uint8_t> const& data)
{
  std::vector<std::uint8_t> chunk;
  put32(chunk, static_cast<std::uint32_t>(data.size()));
  chunk.insert(chunk.end(), type.begin(), type.end());
  chunk.insert(chunk.end(), data.begin(), data.end());
  std::uint32_t crc = 0xffffffff;
  for (std::size_t i = 4; i < chunk.size(); ++i) {
    crc ^= chunk[i];
    for (int bit = 0; bit < 8; ++bit) { crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320u : 0); }
  }
  put32(chunk, ~crc);
  out.write(reinterpret_cast<char const*>(chunk.data()), static_cast<std::streamsize>(chunk.size()));
}

} // namespace

Image parse_dds(Bytes data)
{
  Reader const in(data);
  if (in.str(0, 4) != "DDS ") { throw std::runtime_error("not a DDS file"); }
  std::string const format = in.str(84, 4);
  if (format != "DXT1" && format != "DXT2" && format != "DXT3") {
    throw std::runtime_error("unsupported DDS format: " + format);
  }
  bool const dxt1 = format == "DXT1";

  Image image;
  image.blend = !dxt1;
  image.height = in.u32(12);
  image.width = in.u32(16);
  if (image.width == 0 || image.height == 0 || image.width > 8192 || image.height > 8192) {
    throw std::runtime_error("invalid DDS size");
  }
  image.rgba.resize(std::size_t{image.width} * image.height * 4);

  std::size_t pos = 128;
  for (std::uint32_t by = 0; by < image.height; by += 4) {
    for (std::uint32_t bx = 0; bx < image.width; bx += 4) {
      std::uint64_t const alpha = dxt1 ? 0 : in.get<std::uint64_t>(pos);
      if (!dxt1) { pos += 8; }
      std::uint32_t const c0 = in.u16(pos), c1 = in.u16(pos + 2), bits = in.u32(pos + 4);
      pos += 8;
      std::array<std::array<std::uint8_t, 3>, 4> colors{rgb565(c0), rgb565(c1)};
      bool const transparent = dxt1 && c0 <= c1;
      for (std::size_t i = 0; i < 3; ++i) {
        int const a = colors[0][i], b = colors[1][i];
        colors[2][i] = static_cast<std::uint8_t>(transparent ? (a + b) / 2 : (2 * a + b) / 3);
        colors[3][i] = static_cast<std::uint8_t>(transparent ? 0 : (a + 2 * b) / 3);
      }
      for (std::uint32_t i = 0; i < 16; ++i) {
        std::uint32_t const x = bx + i % 4, y = by + i / 4;
        if (x >= image.width || y >= image.height) { continue; }
        std::uint32_t const index = (bits >> (2 * i)) & 3;
        std::uint32_t a = 255;
        if (!dxt1) { a = static_cast<std::uint32_t>((alpha >> (4 * i)) & 15) * 17; }
        else if (transparent && index == 3) { a = 0; }
        std::uint8_t* const out = &image.rgba[(std::size_t{y} * image.width + x) * 4];
        for (std::size_t c = 0; c < 3; ++c) {
          std::uint32_t value = colors[index][c];
          if (format == "DXT2" && a > 0) { value = std::min(255u, value * 255 / a); }
          out[c] = static_cast<std::uint8_t>(value);
        }
        out[3] = static_cast<std::uint8_t>(a);
        image.has_alpha = image.has_alpha || a != 255;
      }
    }
  }
  return image;
}

Image parse_bmp(Bytes data)
{
  Reader const in(data);
  if (in.str(0, 2) != "BM") { throw std::runtime_error("not a BMP file"); }
  std::size_t const pixels = in.u32(10);
  std::int32_t const height = in.get<std::int32_t>(22);
  std::size_t const bytes = in.u16(28) / 8u;
  if ((bytes != 1 && bytes != 3 && bytes != 4) || in.u32(30) != 0) { throw std::runtime_error("unsupported BMP format"); }

  Image image;
  image.width = in.u32(18);
  image.height = static_cast<std::uint32_t>(height < 0 ? -std::int64_t{height} : height);
  if (image.width == 0 || image.height == 0 || image.width > 8192 || image.height > 8192) {
    throw std::runtime_error("invalid BMP size");
  }
  std::size_t const palette = 14 + std::size_t{in.u32(14)};
  std::size_t const stride = (image.width * bytes + 3) / 4 * 4;
  for (std::size_t y = 0; y < image.height; ++y) {
    std::size_t const row = pixels + stride * (height < 0 ? y : image.height - 1 - y);
    for (std::size_t x = 0; x < image.width; ++x) {
      std::size_t const color = bytes == 1 ? palette + std::size_t{4} * in.u8(row + x) : row + x * bytes;
      image.rgba.insert(image.rgba.end(), {in.u8(color + 2), in.u8(color + 1), in.u8(color), 255});
    }
  }
  return image;
}

void write_png(std::filesystem::path const& filename, Image const& image)
{
  std::vector<std::uint8_t> raw;
  std::size_t const stride = std::size_t{image.width} * 4;
  for (std::size_t y = 0; y < image.height; ++y) {
    raw.push_back(0);
    raw.insert(raw.end(), image.rgba.begin() + static_cast<std::ptrdiff_t>(y * stride),
               image.rgba.begin() + static_cast<std::ptrdiff_t>((y + 1) * stride));
  }

  // Uncompressed deflate blocks, which saves the dependency on zlib
  std::vector<std::uint8_t> zlib{0x78, 0x01};
  for (std::size_t pos = 0; pos < raw.size();) {
    std::size_t const size = std::min<std::size_t>(raw.size() - pos, 65535);
    zlib.push_back(pos + size == raw.size());
    for (std::size_t const value : {size, ~size}) {
      zlib.push_back(static_cast<std::uint8_t>(value));
      zlib.push_back(static_cast<std::uint8_t>(value >> 8));
    }
    zlib.insert(zlib.end(), raw.begin() + static_cast<std::ptrdiff_t>(pos), raw.begin() + static_cast<std::ptrdiff_t>(pos + size));
    pos += size;
  }
  std::uint32_t a = 1, b = 0;
  for (std::uint8_t const c : raw) { a = (a + c) % 65521; b = (b + a) % 65521; }
  put32(zlib, b << 16 | a);

  std::vector<std::uint8_t> header;
  put32(header, image.width);
  put32(header, image.height);
  header.insert(header.end(), {8, 6, 0, 0, 0});

  std::ofstream out(filename, std::ios::binary);
  out.write("\x89PNG\r\n\x1a\n", 8);
  write_chunk(out, "IHDR", header);
  write_chunk(out, "IDAT", zlib);
  write_chunk(out, "IEND", {});
  if (!out.flush()) { throw std::runtime_error("cannot write " + filename.string()); }
}

} // namespace typhoon
