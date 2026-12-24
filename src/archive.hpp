// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace typhoon {

using Bytes = std::span<std::uint8_t const>;

/// Hash that the game uses to look up files, expects a normalized path.
std::uint32_t hash_path(std::string_view path);

/// Lower case with backslashes, the way the game looks files up.
std::string normalize_path(std::string_view path);

/// "DID DAT" container, called "xfs" by the game (typhoon.dat, speech.xfs).
///
/// Paths are only stored as hashes. The readable ones come from a list that
/// is matched against the hashes, see names.hpp.
class Archive
{
public:
  struct Entry
  {
    std::uint32_t hash;
    std::uint32_t offset; ///< of the payload
    std::uint32_t size;
    std::uint32_t compression; ///< 0: none, 1: RA (not used by the retail files)
  };

  explicit Archive(std::filesystem::path const& filename);
  explicit Archive(std::vector<std::uint8_t> data);

  /// Returns the number of paths that exist in the archive.
  std::size_t add_paths(std::vector<std::string> const& paths);
  std::size_t add_paths(std::filesystem::path const& listfile);

  std::vector<Entry> const& entries() const { return m_entries; }
  Entry const* find(std::string_view path) const;
  Entry const* find(std::uint32_t hash) const;
  Bytes read(Entry const& entry) const;
  std::optional<Bytes> read(std::string_view path) const;

  /// Sorted by path
  std::map<std::string, std::uint32_t> const& paths() const { return m_paths; }

  /// Path of the entry, or unknown/HASH.EXT if it is not known.
  std::string name(Entry const& entry) const;

private:
  void parse();

  std::vector<std::uint8_t> m_data;
  std::vector<Entry> m_entries;
  std::unordered_map<std::uint32_t, std::size_t> m_index;
  std::map<std::string, std::uint32_t> m_paths;
  std::unordered_map<std::uint32_t, std::string> m_names;
};

/// Guess the type of a file from its content, returned as file extension.
/// "mat" and "dem" are the names used here for materials, which have no
/// extension in the game, and height maps.
std::string_view guess_type(Bytes data);

} // namespace typhoon
