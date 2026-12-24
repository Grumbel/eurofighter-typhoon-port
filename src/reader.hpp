// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>

#include "archive.hpp"

namespace typhoon {

/// Bounds checked access to little endian data. The host is assumed to be
/// little endian as well.
class Reader
{
public:
  explicit Reader(Bytes data) : m_data(data) {}

  template<typename T>
  T get(std::size_t offset) const
  {
    if (offset > m_data.size() || m_data.size() - offset < sizeof(T)) {
      throw std::runtime_error("read past the end of the file");
    }
    T value;
    std::memcpy(&value, m_data.data() + offset, sizeof(T));
    return value;
  }

  std::uint8_t u8(std::size_t offset) const { return get<std::uint8_t>(offset); }
  std::uint16_t u16(std::size_t offset) const { return get<std::uint16_t>(offset); }
  std::uint32_t u32(std::size_t offset) const { return get<std::uint32_t>(offset); }
  float f32(std::size_t offset) const { return get<float>(offset); }

  /// Zero terminated string in a fixed size field
  std::string str(std::size_t offset, std::size_t size) const
  {
    Bytes const field = sub(offset, size);
    std::string result;
    for (std::uint8_t const c : field) {
      if (c == 0) { break; }
      result.push_back(static_cast<char>(c));
    }
    return result;
  }

  Bytes sub(std::size_t offset, std::size_t size) const
  {
    if (offset > m_data.size() || m_data.size() - offset < size) {
      throw std::runtime_error("read past the end of the file");
    }
    return m_data.subspan(offset, size);
  }

  std::size_t size() const { return m_data.size(); }

private:
  Bytes m_data;
};

} // namespace typhoon
