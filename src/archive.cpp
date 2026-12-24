// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "archive.hpp"

#include <algorithm>
#include <format>
#include <fstream>
#include <iterator>

#include "reader.hpp"

namespace typhoon {

namespace {

enum Section : std::uint32_t
{
  SECTION_INFO = 0,
  SECTION_NAMES = 1, // encrypted, ignored by the game
  SECTION_INDEX = 2,
  SECTION_DATA = 3,
  SECTION_EXTENDED = 4, // refers to a second archive, not used
};

std::vector<std::uint8_t> read_file(std::filesystem::path const& filename)
{
  std::ifstream in(filename, std::ios::binary);
  if (!in) { throw std::runtime_error("cannot open " + filename.string()); }
  std::vector<std::uint8_t> data(std::filesystem::file_size(filename));
  if (!in.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(data.size()))) {
    throw std::runtime_error("cannot read " + filename.string());
  }
  return data;
}

} // namespace

std::uint32_t hash_path(std::string_view path)
{
  // The game sums up (d+7)(d+j)(c+i)(c+19) for all pairs j <= i, except for
  // j being the last character. Summing up the inner part from the back gives
  // the same result in linear time.
  std::uint32_t suffix = 0;
  std::uint32_t total = 0;
  for (std::size_t i = path.size(); i-- > 0;) {
    auto const c = static_cast<std::uint32_t>(static_cast<std::int32_t>(static_cast<signed char>(path[i])));
    auto const pos = static_cast<std::uint32_t>(i);
    suffix += (c + pos) * (c + 19);
    if (i + 1 < path.size()) {
      total += (c + 7) * (c + pos) * suffix;
    }
  }
  return total % 0xEE6B2800u;
}

std::string normalize_path(std::string_view path)
{
  std::string result;
  for (char c : path) {
    if (c == '/') { c = '\\'; }
    if (c >= 'A' && c <= 'Z') { c = static_cast<char>(c - 'A' + 'a'); }
    result.push_back(c);
  }
  return result;
}

Archive::Archive(std::filesystem::path const& filename) :
  Archive(read_file(filename))
{}

Archive::Archive(std::vector<std::uint8_t> data) :
  m_data(std::move(data))
{
  parse();
}

void Archive::parse()
{
  Reader const in(m_data);
  if (in.str(0, 8) != "DID DAT\x1a") { throw std::runtime_error("not a DID DAT archive"); }

  // Offset 8 holds the size of the section table, 0xc the number of sections.
  std::uint32_t const sections = in.u32(0xc);
  if (sections > 64) { throw std::runtime_error("unreasonable number of sections"); }

  std::optional<std::uint32_t> info;
  std::optional<std::uint32_t> index;
  for (std::uint32_t i = 0; i < sections; ++i) {
    std::uint32_t const id = in.u32(0x10 + 8 * i);
    std::uint32_t const offset = in.u32(0x14 + 8 * i);
    if (id == SECTION_INFO) { info = offset; }
    if (id == SECTION_INDEX) { index = offset; }
  }
  if (!info || !index) { throw std::runtime_error("archive has no index"); }

  std::uint32_t const count = in.u32(std::size_t{*info} + 4);
  in.sub(*index, std::size_t{count} * 8);
  m_entries.reserve(count);
  for (std::size_t i = 0; i < count; ++i) {
    std::uint32_t const hash = in.u32(*index + 8 * i);
    std::size_t const offset = in.u32(*index + 8 * i + 4);
    Entry const entry{hash, static_cast<std::uint32_t>(offset + 8), in.u32(offset), in.u32(offset + 4)};
    in.sub(entry.offset, entry.size);
    m_index.emplace(hash, m_entries.size());
    m_entries.push_back(entry);
  }
}

std::size_t Archive::add_paths(std::vector<std::string> const& paths)
{
  std::size_t found = 0;
  for (auto const& path : paths) {
    std::string const normalized = normalize_path(path);
    Entry const* entry = find(hash_path(normalized));
    if (entry && m_names.emplace(entry->hash, normalized).second) {
      m_paths.emplace(normalized, entry->hash);
      ++found;
    }
  }
  return found;
}

std::size_t Archive::add_paths(std::filesystem::path const& listfile)
{
  std::ifstream in(listfile);
  if (!in) { throw std::runtime_error("cannot open " + listfile.string()); }
  std::vector<std::string> paths;
  for (std::string line; std::getline(in, line);) {
    if (!line.empty() && line[0] != '#') { paths.push_back(line); }
  }
  return add_paths(paths);
}

Archive::Entry const* Archive::find(std::string_view path) const
{
  return find(hash_path(normalize_path(path)));
}

Archive::Entry const* Archive::find(std::uint32_t hash) const
{
  auto const it = m_index.find(hash);
  return it == m_index.end() ? nullptr : &m_entries[it->second];
}

Bytes Archive::read(Entry const& entry) const
{
  if (entry.compression != 0) { throw std::runtime_error("compressed files are not supported"); }
  return Bytes(m_data).subspan(entry.offset, entry.size);
}

std::optional<Bytes> Archive::read(std::string_view path) const
{
  Entry const* entry = find(path);
  if (!entry) { return std::nullopt; }
  return read(*entry);
}

std::string Archive::name(Entry const& entry) const
{
  auto const it = m_names.find(entry.hash);
  if (it != m_names.end()) { return it->second; }
  return std::format("unknown\\{:08x}.{}", entry.hash, guess_type(read(entry)));
}

std::string_view guess_type(Bytes data)
{
  auto const starts_with = [&](std::string_view magic) {
    return data.size() >= magic.size() && std::equal(magic.begin(), magic.end(), data.begin(),
      [](char a, std::uint8_t b) { return static_cast<std::uint8_t>(a) == b; });
  };
  if (starts_with("RIFF")) { return "wav"; }
  if (starts_with("DDS ")) { return "dds"; }
  if (starts_with("\xd0\xcf\x11\xe0")) { return "doc"; }

  Reader const in(data);
  if (starts_with("BM") && data.size() > 14 && in.u32(2) <= data.size() + 16 && in.u32(6) == 0) { return "bmp"; }

  if (data.size() >= 28) {
    std::uint32_t const type = in.u32(0);
    std::uint64_t const cells = std::uint64_t{in.u32(4)} * in.u32(8);
    if (type <= 1 && cells > 0 && 28 + cells * (type + 1) == data.size()) { return "dem"; }

    if (type == 0 && data.size() >= 0x78) {
      std::uint64_t size = in.u32(4) + std::uint64_t{16} * in.u8(9);
      std::size_t const buffers = in.u8(8);
      if (buffers > 0 && 0x78 + 32 * buffers <= data.size()) {
        for (std::size_t i = 0; i < buffers; ++i) {
          size += std::uint64_t{in.u16(0x78 + 32 * i + 0x14)} * in.u16(0x78 + 32 * i + 0x16);
        }
        if (size == data.size()) { return "fvf"; }
      }
    }
    // Materials start with a table of (id, offset, size), with descending ids.
    if (type >= 4 && type <= 6 && in.u32(8) == type - 1 && in.u32(16) == type - 2) { return "mat"; }
  }

  std::size_t const head = std::min<std::size_t>(data.size(), 400);
  bool const text = std::none_of(data.begin(), data.begin() + static_cast<std::ptrdiff_t>(head),
    [](std::uint8_t c) { return c < 32 && c != '\t' && c != '\n' && c != '\r' && c != 0x1a; });
  if (!text) { return "bin"; }
  std::string_view const str(reinterpret_cast<char const*>(data.data()), head);
  if (str.find("[BeginDmf]") != str.npos) { return "dmf"; }
  if (str.find("[BeginComponents]") != str.npos) { return "hmf"; }
  if (str.find("[BeginAnimation]") != str.npos) { return "ani"; }
  if (str.starts_with("*3DSMAX_ASCIIEXPORT")) { return "ase"; }
  return "txt";
}

} // namespace typhoon
