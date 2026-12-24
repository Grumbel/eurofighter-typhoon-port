// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include <algorithm>
#include <filesystem>
#include <format>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <set>

#include "archive.hpp"
#include "model.hpp"
#include "names.hpp"

using namespace typhoon;

namespace {

void usage()
{
  std::cout <<
    "Usage: typhoondat COMMAND [OPTION]... ARCHIVE [ARG]...\n"
    "\n"
    "Commands:\n"
    "  list ARCHIVE [PATTERN]...               List files\n"
    "  extract ARCHIVE -o DIR [PATTERN]...     Extract files\n"
    "  info ARCHIVE PATH                       Describe a model, material or texture\n"
    "  obj ARCHIVE -o DIR PATH                 Convert .hmf, .dmf or .fvf to Wavefront OBJ\n"
    "  recover-names ARCHIVE TYPHOON_EXE       Search for file names, takes a while\n"
    "\n"
    "Options:\n"
    "  -o, --output DIR     Output directory\n"
    "  --distance METERS    Level of detail for obj (default: 0, the best one)\n"
    "  --png                Convert textures to PNG when extracting\n"
    "  --names FILE         List of known paths (default: " TYPHOON_NAMES ")\n"
    "\n"
    "Patterns may contain * and match the whole path, e.g. 'obj/aircraft/typhoon/*'.\n"
    "Files without a known name are listed as unknown/HASH.TYPE.\n";
}

bool match(std::string_view pattern, std::string_view text)
{
  std::size_t p = 0, t = 0, star = std::string_view::npos, mark = 0;
  while (t < text.size()) {
    if (p < pattern.size() && pattern[p] == '*') { star = p++; mark = t; }
    else if (p < pattern.size() && pattern[p] == text[t]) { ++p; ++t; }
    else if (star != std::string_view::npos) { p = star + 1; t = ++mark; }
    else { return false; }
  }
  while (p < pattern.size() && pattern[p] == '*') { ++p; }
  return p == pattern.size();
}

std::string unix_path(std::string path)
{
  std::replace(path.begin(), path.end(), '\\', '/');
  return path;
}

/// Names come from a list, so make sure that they stay in the output directory
std::filesystem::path output_path(std::filesystem::path const& directory, std::string const& name)
{
  std::filesystem::path const path = std::filesystem::path(unix_path(name)).lexically_normal();
  if (path.empty() || path.is_absolute() || *path.begin() == "..") { throw std::runtime_error("unsafe path: " + name); }
  return directory / path;
}

void write_file(std::filesystem::path const& path, Bytes data)
{
  std::ofstream out(path, std::ios::binary);
  out.write(reinterpret_cast<char const*>(data.data()), static_cast<std::streamsize>(data.size()));
  if (!out.flush()) { throw std::runtime_error("cannot write " + path.string()); }
}

std::vector<std::pair<std::string, Archive::Entry const*>> select(Archive const& archive, std::vector<std::string> const& patterns)
{
  std::vector<std::pair<std::string, Archive::Entry const*>> result;
  for (auto const& entry : archive.entries()) {
    std::string const name = archive.name(entry);
    bool const selected = patterns.empty() || std::any_of(patterns.begin(), patterns.end(),
      [&](std::string const& pattern) { return match(normalize_path(pattern), name); });
    if (selected) { result.emplace_back(name, &entry); }
  }
  std::sort(result.begin(), result.end());
  return result;
}

void print_model(Archive const& archive, std::string const& path)
{
  ModelLoader const loader(archive);
  Model const model = loader.load(path);
  std::set<std::string> materials;
  for (auto const& node : model.nodes) {
    std::cout << std::format("node {} parent {} at {} {} {}\n", node.name,
      node.parent < 0 ? "none" : model.nodes[static_cast<std::size_t>(node.parent)].name,
      node.translation.x, node.translation.y, node.translation.z);
    for (auto const& level : node.levels) {
      if (level.mesh) {
        std::cout << std::format("  from {}: {} triangles, {} buffers\n", level.distance, level.mesh->triangle_count(), level.mesh->buffers.size());
        materials.insert(level.mesh->materials.begin(), level.mesh->materials.end());
      } else {
        std::cout << std::format("  from {}: nothing\n", level.distance);
      }
    }
  }
  for (auto const& name : materials) {
    auto const material = loader.material(model.base, name);
    std::cout << "material " << name;
    if (!material) { std::cout << " (missing)"; }
    else {
      for (auto const& texture : material->textures) {
        auto const image = loader.texture(model.base, texture);
        std::cout << (image ? std::format(" {} ({}x{})", texture, image->width, image->height) : std::format(" {} (missing)", texture));
      }
    }
    std::cout << "\n";
  }
  for (auto const& animation : loader.animations(model)) {
    std::size_t frames = 0;
    for (auto const& track : animation.tracks) { frames = std::max(frames, track.frames.size()); }
    std::cout << std::format("animation {}: {} nodes, {} frames\n", animation.name, animation.tracks.size(), frames);
  }
  for (auto const& name : model.missing) { std::cout << "missing " << name << "\n"; }
}

void export_obj(Archive const& archive, std::string const& path, std::filesystem::path const& directory, float distance)
{
  ModelLoader const loader(archive);
  Model const model = loader.load(path);
  auto const transforms = pose(model, nullptr, 0);
  std::string const name = std::filesystem::path(unix_path(model.path)).stem().string();
  std::filesystem::create_directories(directory);

  std::ofstream obj(directory / (name + ".obj"));
  std::ofstream mtl(directory / (name + ".mtl"));
  obj << "# " << unix_path(model.path) << "\nmtllib " << name << ".mtl\n";

  std::set<std::string> materials;
  std::size_t base = 1;
  for (std::size_t i = 0; i < model.nodes.size(); ++i) {
    Mesh const* mesh = model.mesh(i, distance);
    if (!mesh) { continue; }
    obj << "o " << model.nodes[i].name << "\n";
    for (auto const& buffer : mesh->buffers) {
      for (auto const& vertex : buffer.vertices) {
        // OBJ is right-handed, so mirror along z and flip the triangles
        Vec3 const p = transforms[i].apply(vertex.position);
        Vec3 const n = transforms[i].rotate(vertex.normal);
        obj << std::format("v {} {} {}\nvt {} {}\nvn {} {} {}\n", p.x, p.y, -p.z, vertex.uv[0], 1 - vertex.uv[1], n.x, n.y, -n.z);
      }
      for (auto const& submesh : buffer.submeshes) {
        std::string const material = normalize_path(mesh->materials[submesh.material]);
        materials.insert(material);
        obj << "usemtl " << material << "\n";
        for (std::size_t k = 0; k + 2 < submesh.indices.size(); k += 3) {
          obj << "f";
          for (std::size_t const corner : {std::size_t{0}, std::size_t{2}, std::size_t{1}}) {
            std::size_t const index = base + submesh.indices[k + corner];
            obj << std::format(" {0}/{0}/{0}", index);
          }
          obj << "\n";
        }
      }
      base += buffer.vertices.size();
    }
  }

  for (auto const& material_name : materials) {
    Material const material = loader.material(model.base, material_name).value_or(Material{});
    mtl << std::format("newmtl {}\nKd {} {} {}\nKe {} {} {}\nd {}\n", material_name,
      material.diffuse[0], material.diffuse[1], material.diffuse[2],
      material.emissive[0], material.emissive[1], material.emissive[2], material.alpha());
    if (!material.textures.empty()) {
      std::string const texture = normalize_path(material.textures.front());
      if (auto const image = loader.texture(model.base, texture)) {
        write_png(output_path(directory, texture + ".png"), *image);
        mtl << "map_Kd " << texture << ".png\n";
        if (image->has_alpha) { mtl << "map_d -imfchan m " << texture << ".png\n"; }
      }
    }
  }
  if (!obj.flush() || !mtl.flush()) { throw std::runtime_error("cannot write to " + directory.string()); }
  for (auto const& file : model.missing) { std::cerr << "missing: " << file << "\n"; }
}

int run(std::vector<std::string> args)
{
  std::string output;
  std::string names = TYPHOON_NAMES;
  float distance = 0;
  bool png = false;
  std::vector<std::string> rest;
  for (std::size_t i = 0; i < args.size(); ++i) {
    auto const value = [&] {
      if (i + 1 >= args.size()) { throw std::runtime_error(args[i] + " needs an argument"); }
      return args[++i];
    };
    if (args[i] == "--help" || args[i] == "-h") { usage(); return 0; }
    else if (args[i] == "-o" || args[i] == "--output") { output = value(); }
    else if (args[i] == "--names") { names = value(); }
    else if (args[i] == "--distance") { distance = std::stof(value()); }
    else if (args[i] == "--png") { png = true; }
    else if (args[i].starts_with("-")) { throw std::runtime_error("unknown option " + args[i]); }
    else { rest.push_back(args[i]); }
  }
  if (rest.size() < 2) { usage(); return 1; }

  std::string const command = rest[0];
  Archive archive{std::filesystem::path(rest[1])};
  rest.erase(rest.begin(), rest.begin() + 2);

  if (command == "recover-names") {
    if (rest.size() != 1) { throw std::runtime_error("recover-names needs typhoon.exe"); }
    std::ifstream in(rest[0], std::ios::binary);
    if (!in) { throw std::runtime_error("cannot open " + rest[0]); }
    std::vector<std::uint8_t> const executable((std::istreambuf_iterator<char>(in)), {});
    for (auto const& path : recover_paths(archive, executable)) { std::cout << path << "\n"; }
    return 0;
  }

  archive.add_paths(std::filesystem::path(names));
  if (command == "list") {
    for (auto const& [name, entry] : select(archive, rest)) {
      std::cout << std::format("{:10} {}\n", entry->size, unix_path(name));
    }
  } else if (command == "extract") {
    if (output.empty()) { throw std::runtime_error("extract needs --output"); }
    auto const files = select(archive, rest);
    std::set<std::filesystem::path> written;
    for (auto const& [name, entry] : files) {
      std::filesystem::path path = output_path(output, name);
      // One file exists a second time with a double backslash in its path
      if (!written.insert(path).second) { path += std::format(".{:08x}", entry->hash); }
      std::filesystem::create_directories(path.parent_path());
      Bytes const data = archive.read(*entry);
      if (png && guess_type(data) == "dds") { write_png(path.replace_extension(".png"), parse_dds(data)); }
      else { write_file(path, data); }
    }
    std::cout << files.size() << " files extracted\n";
    if (files.empty()) { return 1; }
  } else if (command == "info" || command == "obj") {
    if (rest.size() != 1) { throw std::runtime_error(command + " needs one path"); }
    if (command == "info") {
      auto const data = archive.read(rest[0]);
      if (!data) { throw std::runtime_error("file not found: " + rest[0]); }
      std::string_view const type = guess_type(*data);
      std::cout << "type " << type << ", " << data->size() << " bytes\n";
      if (type == "fvf" || type == "dmf" || type == "hmf") { print_model(archive, rest[0]); }
      else if (type == "dds") { auto const image = parse_dds(*data); std::cout << image.width << "x" << image.height << "\n"; }
      else if (type == "mat") { for (auto const& texture : parse_material(*data).textures) { std::cout << "texture " << texture << "\n"; } }
    } else {
      if (output.empty()) { throw std::runtime_error("obj needs --output"); }
      export_obj(archive, rest[0], output, distance);
    }
  } else {
    throw std::runtime_error("unknown command " + command);
  }
  return 0;
}

} // namespace

int main(int argc, char** argv)
{
  try {
    return run({argv + 1, argv + argc});
  } catch (std::exception const& error) {
    std::cerr << "typhoondat: " << error.what() << "\n";
    return 1;
  }
}
