// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "names.hpp"

#include <algorithm>
#include <cctype>
#include <format>
#include <map>
#include <set>
#include <unordered_map>

#include "shape.hpp"

namespace typhoon {

namespace {

using Words = std::set<std::string>;

/// Replaces the first %s
std::string fill(std::string_view pattern, std::string_view word)
{
  std::string result(pattern);
  std::size_t const pos = result.find("%s");
  if (pos != std::string::npos) { result.replace(pos, 2, word); }
  return result;
}

std::string stem(std::string const& filename)
{
  return normalize_path(filename.substr(0, filename.rfind('.')));
}

/// The hash of a concatenated string can be calculated from values that only
/// depend on one of the parts each, which makes trying out all combinations
/// of directories and names cheap:
///
///   hash(prefix + suffix) = a + b * s + t  (mod 2^32, mod 0xEE6B2800)
struct PrefixHash
{
  std::uint32_t a = 0, b = 0;

  explicit PrefixHash(std::string_view prefix)
  {
    std::uint32_t sum = 0;
    for (std::size_t i = prefix.size(); i-- > 0;) {
      auto const c = static_cast<std::uint32_t>(static_cast<signed char>(prefix[i]));
      auto const pos = static_cast<std::uint32_t>(i);
      sum += (c + pos) * (c + 19);
      a += (c + 7) * (c + pos) * sum;
      b += (c + 7) * (c + pos);
    }
  }
};

struct SuffixHash
{
  std::uint32_t s = 0, t = 0;

  SuffixHash(std::string_view suffix, std::size_t position)
  {
    for (std::size_t i = suffix.size(); i-- > 0;) {
      auto const c = static_cast<std::uint32_t>(static_cast<signed char>(suffix[i]));
      auto const pos = static_cast<std::uint32_t>(position + i);
      s += (c + pos) * (c + 19);
      if (i + 1 < suffix.size()) { t += (c + 7) * (c + pos) * s; }
    }
  }
};

std::uint32_t combine(PrefixHash const& prefix, SuffixHash const& suffix)
{
  return (prefix.a + prefix.b * suffix.s + suffix.t) % 0xEE6B2800u;
}

/// Suffixes with hashes for all prefix lengths, along with the files of the
/// type that they are supposed to have.
class SuffixSet
{
public:
  static constexpr std::size_t MAX_PREFIX = 128;

  SuffixSet(std::vector<std::string> const& suffixes, std::vector<std::uint32_t> const& files) :
    m_filter(1u << 21, false),
    m_files(files.begin(), files.end()),
    m_hashes(MAX_PREFIX)
  {
    for (std::uint32_t const file : files) { m_filter[file % m_filter.size()] = true; }
    for (std::size_t length = 0; length < MAX_PREFIX; ++length) {
      for (auto const& suffix : suffixes) { m_hashes[length].emplace_back(suffix, length); }
    }
  }

  /// Number of suffixes that result in an existing file, stops at limit
  int count(std::string_view prefix, int limit) const
  {
    if (prefix.size() >= MAX_PREFIX) { return 0; }
    PrefixHash const hash(prefix);
    int hits = 0;
    for (auto const& suffix : m_hashes[prefix.size()]) {
      std::uint32_t const value = combine(hash, suffix);
      if (m_filter[value % m_filter.size()] && m_files.contains(value) && ++hits >= limit) { break; }
    }
    return hits;
  }

private:
  std::vector<bool> m_filter;
  std::set<std::uint32_t> m_files;
  std::vector<std::vector<SuffixHash>> m_hashes;
};

class Recovery
{
public:
  Recovery(Archive const& archive, Bytes executable) :
    m_archive(archive)
  {
    for (auto const& entry : archive.entries()) {
      Bytes const data = archive.read(entry);
      std::string const type(guess_type(data));
      m_types[entry.hash] = type;
      if (type == "txt" || type == "dmf" || type == "hmf" || type == "ani" || type == "ase" || type == "bin") {
        collect_words(data);
      }
      collect_references(entry.hash, type, data);
    }
    collect_words(executable);
  }

  std::vector<std::string> run()
  {
    for (auto const& word : m_words) { test(word, {}); }
    find_bases();
    find_models();
    find_terrain();
    find_by_pattern();
    return {m_found.begin(), m_found.end()};
  }

private:
  void collect_words(Bytes data)
  {
    std::string word;
    auto const flush = [&] {
      while (!word.empty() && word.back() == '.') { word.pop_back(); }
      if (word.size() >= 2 && word.size() <= 64) { m_words.insert(normalize_path(word)); }
      std::size_t const slash = word.find_last_of("\\/");
      std::string const name = word.substr(slash == std::string::npos ? 0 : slash + 1);
      if (name.size() >= 2 && name.size() <= 32) { m_names.insert(stem(name)); }
      word.clear();
    };
    for (std::uint8_t const c : data) {
      if (std::isalnum(c) || (c != 0 && std::string_view("_-.\\/&!~+").find(static_cast<char>(c)) != std::string_view::npos)) {
        word.push_back(static_cast<char>(c));
      } else {
        flush();
      }
    }
    flush();
  }

  void collect_references(std::uint32_t hash, std::string const& type, Bytes data)
  {
    try {
      if (type == "dmf") {
        LodModel const model = parse_dmf(data);
        m_dmfs[normalize_path(model.name)].insert(hash);
        for (auto const& level : model.levels) {
          if (!level.mesh.empty()) { m_meshes.insert(stem(level.mesh)); }
        }
      } else if (type == "hmf") {
        for (auto const& node : parse_hmf(data).nodes) { m_models.insert(stem(node.model)); }
      } else if (type == "fvf") {
        for (auto const& name : parse_mesh(data).materials) { m_materials.insert(normalize_path(name)); }
      } else if (type == "mat") {
        for (auto const& name : parse_material(data).textures) { m_textures.insert(normalize_path(name)); }
      }
    } catch (std::exception const&) {
      // Broken files do not contribute names
    }
  }

  std::vector<std::uint32_t> files_of_type(std::string const& type) const
  {
    std::vector<std::uint32_t> files;
    for (auto const& [hash, t] : m_types) {
      if (t == type) { files.push_back(hash); }
    }
    return files;
  }

  std::string const* type_of(std::string const& path) const
  {
    auto const it = m_types.find(hash_path(path));
    return it == m_types.end() ? nullptr : &it->second;
  }

  /// Without a type the extension of the path decides about what is accepted
  bool test(std::string const& path, std::string_view type)
  {
    std::string const* found = type_of(path);
    if (!found) { return false; }
    if (type.empty()) {
      static Words const binary{"fvf", "dem", "dds", "wav", "bmp", "mat", "dmf", "hmf", "ani", "ase"};
      std::size_t const dot = path.rfind('.');
      std::string const extension = dot == std::string::npos ? "mat" : path.substr(dot + 1);
      if (binary.contains(*found) != binary.contains(extension)) { return false; }
      if (binary.contains(extension) && extension != *found) { return false; }
    } else if (*found != type) {
      return false;
    }
#pragma omp critical(found)
    m_found.insert(path);
    return true;
  }

  /// Find the directories with models and materials
  void find_bases()
  {
    Words directories{""};
    for (auto const& name : m_names) {
      if (name.find_first_of(".\\") == std::string::npos) { directories.insert(name); }
    }
    // Put together at runtime by the game: national markings
    for (std::string const plane : {"typhoon", "prot_typhoon"}) {
      for (std::string const nation : {"_spain", "_ger", "_italy"}) { directories.insert(plane + nation); }
    }
    std::vector<std::string> candidates;
    for (std::string const category : {"", "obj\\", "obj\\aircraft\\", "obj\\ground_vehics\\", "obj\\ships\\",
                                       "obj\\weapons\\", "obj\\statics\\", "obj\\shadows\\", "worlds\\"}) {
      for (auto const& directory : directories) {
        candidates.push_back(category + directory + (directory.empty() ? "" : "\\"));
      }
    }

    auto const make_set = [&](std::string const& directory, Words const& names, std::string const& extension, std::string const& type) {
      std::vector<std::string> suffixes;
      for (auto const& name : names) { suffixes.push_back(directory + name + extension); }
      return SuffixSet(suffixes, files_of_type(type));
    };
    SuffixSet const meshes = make_set("bmf\\", m_meshes, ".fvf", "fvf");
    SuffixSet const materials = make_set("mats\\", m_materials, "", "mat");
    SuffixSet const textures = make_set("textures\\", m_textures, ".dds", "dds");
    Words dmf_names;
    for (auto const& [name, hashes] : m_dmfs) { dmf_names.insert(name); }
    SuffixSet const dmfs = make_set("dmf\\", dmf_names, ".dmf", "dmf");
    std::vector<char> accepted(candidates.size(), 0);
#pragma omp parallel for schedule(dynamic, 64)
    for (std::size_t i = 0; i < candidates.size(); ++i) {
      std::string const& base = candidates[i];
      if (base.find("\\\\") != std::string::npos) { continue; }
      // Enough hits of the right type to rule out coincidence
      bool ok = meshes.count(base, 3) >= 3 || materials.count(base, 2) >= 2 || textures.count(base, 2) >= 2;
      // A single model is enough if it has the right name inside
      bool const check = !ok && dmfs.count(base, 1) > 0;
      for (auto it = m_dmfs.begin(); check && !ok && it != m_dmfs.end(); ++it) {
        ok = it->second.contains(hash_path(base + "dmf\\" + it->first + ".dmf"));
      }
      accepted[i] = ok;
    }
    for (std::size_t i = 0; i < candidates.size(); ++i) {
      if (accepted[i]) { m_bases.insert(candidates[i]); }
    }
  }

  void find_models()
  {
    Words models = m_models;
    for (auto const& [name, hashes] : m_dmfs) { models.insert(name); }
    Words meshes = m_meshes;
    meshes.insert(models.begin(), models.end());
    Words textures = m_textures;
    textures.insert(m_materials.begin(), m_materials.end());
    for (auto const& name : Words(textures)) {
      textures.insert(name + "_at");
      textures.insert(name + "_ab");
    }

    std::vector<std::string> const bases(m_bases.begin(), m_bases.end());
#pragma omp parallel for schedule(dynamic)
    for (std::size_t i = 0; i < bases.size(); ++i) {
      std::string const& base = bases[i];
      for (auto const& name : models) { test(base + "dmf\\" + name + ".dmf", "dmf"); }
      for (auto const& name : meshes) { test(base + "bmf\\" + name + ".fvf", "fvf"); }
      for (auto const& name : m_materials) { test(base + "mats\\" + name, "mat"); }
      for (auto const& name : textures) { test(base + "textures\\" + name + ".dds", "dds"); }
      for (auto const& name : m_names) {
        test(base + "hmf\\" + name + ".hmf", "hmf");
        test(base + "hmf\\" + name + ".ani", "ani");
        // Not referenced by any of the files above, but by scripts
        test(base + "dmf\\" + name + ".dmf", "dmf");
        test(base + "mats\\" + name, "mat");
        test(base + "textures\\" + name + ".dds", "dds");
        test(base + "textures\\" + name + ".bmp", "bmp");
      }
    }
  }

  void find_terrain()
  {
    for (std::string const extension : {"fvf", "dem"}) {
      std::vector<std::string> numbers;
      for (int i = 0; i < 10000; ++i) { numbers.push_back(std::format("{:04}.{}", i, extension)); }
      SuffixSet const tiles(numbers, files_of_type(extension));
      std::vector<std::string> prefixes;
      for (auto const& base : m_bases) {
        if (!base.starts_with("worlds\\")) { continue; }
        for (auto const& name : m_names) { prefixes.push_back(base + "bmf\\" + name); }
      }
      std::vector<char> accepted(prefixes.size(), 0);
#pragma omp parallel for schedule(dynamic, 64)
      for (std::size_t i = 0; i < prefixes.size(); ++i) { accepted[i] = tiles.count(prefixes[i], 4) >= 4; }
      for (std::size_t i = 0; i < prefixes.size(); ++i) {
        if (!accepted[i]) { continue; }
        for (auto const& number : numbers) { test(prefixes[i] + number, extension); }
      }
    }
  }

  void find_by_pattern()
  {
    // From format strings in typhoon.exe and from looking at the results
    static constexpr std::string_view patterns[] = {
      "%s.txt", "%s.dat", "%s.bmp", "%s.raw", "%s.cfg",
      "audio\\%s.cfg", "audio\\%s.txt", "audio\\2d\\wav\\%s.wav",
      "audio\\speech\\wav\\%s.wav",
      "campaign\\%s.dat", "campaign\\%s.txt", "campaign\\%s.cfg",
      "cdl\\%s.cdl", "udl\\%s.udl", "mdl\\%s.mdl", "pdl\\%s.pdl", "kdl\\%s.kdl",
      "cfg\\%s.cfg", "cfg\\%s.txt", "cfg\\weapons\\%s.pak", "cfg\\weapons\\%s.cfg", "cfg\\weapons\\%s.txt",
      "foreign\\%s.xlt", "foreign\\%s.txt", "fxdata\\%s.txt", "fxdata\\%s.cfg",
      "gui\\%s.gui", "gui\\%s.txt", "gui\\%s.bmp", "gui\\bmp\\%s.bmp", "gui\\fonts\\%s.bmp",
      "scenes\\%s.ase", "scenes\\%s.txt", "scenes\\cameras\\%s.ase",
      "scripts\\%s.ctl", "scripts\\%s.hud", "scripts\\%s.ins", "scripts\\%s.kam", "scripts\\%s.txt", "scripts\\%s.cfg",
      "scripts\\cnn\\%s.txt", "scripts\\%s\\help.txt",
      "splash\\%s.bmp",
      "worlds\\ice\\%s.dat", "worlds\\ice\\%s.txt", "worlds\\ice\\map\\%s.bmp", "worlds\\ice\\map\\%s.raw",
      "worlds\\ice\\environments\\%s.env", "worlds\\ice\\environments\\%s.rte",
      "worlds\\ice\\scripts\\%s.spd", "worlds\\ice\\scripts\\%s.ovl", "worlds\\ice\\scripts\\%s.txt", "worlds\\ice\\scripts\\800\\%s.bmp",
      "worlds\\ice\\scripts\\800\\%s.raw", "worlds\\ice\\scripts\\800\\%s.wld",
    };
    for (auto const pattern : patterns) {
      for (auto const& name : m_names) { test(fill(pattern, name), {}); }
    }
    // Texts and subtitles of the news videos
    for (std::string const language : {"", "french\\", "german\\", "italian\\", "spanish\\"}) {
      for (int i = 1; i < 100; ++i) {
        for (std::string const part : {"", "_body", "_head", "_text"}) {
          for (std::string const extension : {"", ".txt", ".cnn"}) {
            test(std::format("scripts\\cnn\\{}r{}{}{}", language, i, part, extension), "txt");
          }
        }
      }
    }
    // Extension included in the text, for all directories known by now
    Words directories;
    for (auto const& path : m_found) {
      std::size_t const slash = path.rfind('\\');
      if (slash != std::string::npos) { directories.insert(path.substr(0, slash + 1)); }
    }
    std::vector<std::string> const list(directories.begin(), directories.end());
#pragma omp parallel for schedule(dynamic)
    for (std::size_t i = 0; i < list.size(); ++i) {
      std::string const& directory = list[i];
      for (auto const& word : m_words) {
        if (word.find('.') != std::string::npos && word.find('\\') == std::string::npos) { test(directory + word, {}); }
      }
    }
  }

  Archive const& m_archive;
  std::unordered_map<std::uint32_t, std::string> m_types;
  Words m_words; ///< may contain directories and extensions
  Words m_names; ///< without directories and extensions
  std::map<std::string, std::set<std::uint32_t>> m_dmfs; ///< internal name to files
  Words m_models, m_meshes, m_materials, m_textures;
  Words m_bases;
  Words m_found;
};

} // namespace

std::vector<std::string> recover_paths(Archive const& archive, Bytes executable)
{
  return Recovery(archive, executable).run();
}

} // namespace typhoon
