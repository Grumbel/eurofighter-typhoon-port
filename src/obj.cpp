// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "obj.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <map>
#include <sstream>
#include <stdexcept>
#include <tuple>

namespace typhoon {

namespace {

/// The coordinate system of the file is right-handed
Vec3 mirror(Vec3 const& v) { return {-v.x, v.y, v.z}; }

Vec3 read_vector(std::istream& in)
{
  Vec3 v;
  if (!(in >> v.x >> v.y >> v.z)) { throw std::runtime_error("invalid vector in OBJ file"); }
  return v;
}

/// Rest of the line without spaces around it
std::string rest(std::istream& in)
{
  std::string text;
  std::getline(in >> std::ws, text);
  while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back()))) { text.pop_back(); }
  return text;
}

/// Collects the triangles of a node
class Builder
{
public:
  using Key = std::tuple<int, int, int>;

  void add(std::string const& material, std::array<Key, 3> const& keys, std::array<Vertex, 3> const& vertices)
  {
    auto const it = std::find(m_materials.begin(), m_materials.end(), material);
    auto const index = static_cast<std::uint32_t>(it - m_materials.begin());
    if (it == m_materials.end()) { m_materials.push_back(material); }
    // Indices only have 16 bits
    if (m_buffers.empty() || m_buffers.back().vertices.size() > 65000) {
      m_buffers.push_back({0, {}, {}});
      m_known.clear();
    }
    auto& buffer = m_buffers.back();
    auto submesh = std::find_if(buffer.submeshes.begin(), buffer.submeshes.end(), [&](auto const& s) { return s.material == index; });
    if (submesh == buffer.submeshes.end()) { submesh = buffer.submeshes.insert(submesh, {index, {}}); }
    for (std::size_t i = 0; i < 3; ++i) {
      // Without a normal in the file each triangle gets its own
      bool const shared = std::get<2>(keys[i]) >= 0;
      auto const next = static_cast<std::uint16_t>(buffer.vertices.size());
      auto const known = shared ? m_known.try_emplace(keys[i], next).first->second : next;
      if (known == next) { buffer.vertices.push_back(vertices[i]); }
      submesh->indices.push_back(known);
    }
  }

  std::shared_ptr<Mesh const> finish()
  {
    if (m_buffers.empty()) { return nullptr; }
    auto mesh = std::make_shared<Mesh>();
    mesh->box_min = mesh->box_max = m_buffers[0].vertices[0].position;
    for (auto const& buffer : m_buffers) {
      for (auto const& [p, normal, diffuse, uv, uv2] : buffer.vertices) {
        mesh->box_min = {std::min(mesh->box_min.x, p.x), std::min(mesh->box_min.y, p.y), std::min(mesh->box_min.z, p.z)};
        mesh->box_max = {std::max(mesh->box_max.x, p.x), std::max(mesh->box_max.y, p.y), std::max(mesh->box_max.z, p.z)};
      }
    }
    mesh->materials = std::move(m_materials);
    mesh->buffers = std::move(m_buffers);
    return mesh;
  }

private:
  std::vector<std::string> m_materials;
  std::vector<VertexBuffer> m_buffers;
  std::map<Key, std::uint16_t> m_known;
};

} // namespace

Model parse_obj(std::istream& in)
{
  std::vector<Vec3> positions, normals;
  std::vector<std::array<float, 2>> texcoords;
  std::vector<std::pair<std::string, Builder>> parts;
  std::string material;
  std::size_t part = 0;
  auto const select = [&](std::string const& name) {
    auto const it = std::find_if(parts.begin(), parts.end(), [&](auto const& p) { return p.first == name; });
    part = static_cast<std::size_t>(it - parts.begin());
    if (it == parts.end()) { parts.emplace_back(name, Builder()); }
  };

  for (std::string line; std::getline(in, line);) {
    std::istringstream words(line);
    std::string key;
    words >> key;
    if (key == "v") { positions.push_back(mirror(read_vector(words))); }
    else if (key == "vn") { normals.push_back(mirror(read_vector(words))); }
    else if (key == "vt") {
      std::array<float, 2> uv{};
      words >> uv[0] >> uv[1];
      texcoords.push_back({uv[0], 1 - uv[1]});
    }
    else if (key == "o" || key == "g") { select(rest(words)); }
    else if (key == "usemtl") { material = normalize_path(rest(words)); }
    else if (key == "f") {
      if (parts.empty()) { select("mesh"); }
      std::vector<Builder::Key> keys;
      std::vector<Vertex> corners;
      for (std::string word; words >> word;) {
        // position/texcoord/normal, negative ones count from the end
        std::array<int, 3> index{-1, -1, -1};
        std::istringstream fields(word);
        std::string field;
        std::array<std::size_t, 3> const sizes{positions.size(), texcoords.size(), normals.size()};
        for (std::size_t i = 0; i < 3 && std::getline(fields, field, '/'); ++i) {
          if (field.empty()) { continue; }
          int value = 0;
          try { value = std::stoi(field); } catch (std::logic_error const&) { throw std::runtime_error("invalid face in OBJ file"); }
          index[i] = value < 0 ? static_cast<int>(sizes[i]) + value : value - 1;
          if (index[i] < 0 || index[i] >= static_cast<int>(sizes[i])) { throw std::runtime_error("invalid index in OBJ file"); }
        }
        if (index[0] < 0) { throw std::runtime_error("invalid face in OBJ file"); }
        Vertex vertex;
        vertex.position = positions[static_cast<std::size_t>(index[0])];
        if (index[1] >= 0) { vertex.uv = texcoords[static_cast<std::size_t>(index[1])]; }
        if (index[2] >= 0) { vertex.normal = normals[static_cast<std::size_t>(index[2])]; }
        keys.emplace_back(index[0], index[1], index[2]);
        corners.push_back(vertex);
      }
      for (std::size_t i = 2; i < corners.size(); ++i) {
        // Front faces are clockwise
        std::array<Vertex, 3> triangle{corners[0], corners[i], corners[i - 1]};
        if (std::get<2>(keys[0]) < 0) {
          Vec3 const &a = triangle[0].position, &b = triangle[1].position, &c = triangle[2].position;
          Vec3 const u{b.x - a.x, b.y - a.y, b.z - a.z}, v{c.x - a.x, c.y - a.y, c.z - a.z};
          Vec3 const n{u.y * v.z - u.z * v.y, u.z * v.x - u.x * v.z, u.x * v.y - u.y * v.x};
          for (auto& vertex : triangle) { vertex.normal = n; }
        }
        parts[part].second.add(material, {keys[0], keys[i], keys[i - 1]}, triangle);
      }
    }
  }

  Model model;
  for (auto& [name, builder] : parts) {
    if (auto mesh = builder.finish()) { model.nodes.push_back({name, -1, {}, {{std::move(mesh), 0}}}); }
  }
  if (model.nodes.empty()) { throw std::runtime_error("OBJ file without faces"); }
  return model;
}

void parse_mtl(std::istream& in, std::filesystem::path const& directory, Model& model)
{
  Material* material = nullptr;
  for (std::string line; std::getline(in, line);) {
    std::istringstream words(line);
    std::string key;
    words >> key;
    if (key == "newmtl") { material = &model.materials[normalize_path(rest(words))]; }
    else if (!material) { continue; }
    else if (key == "Kd") {
      Vec3 const color = read_vector(words);
      material->diffuse = {color.x, color.y, color.z, material->diffuse[3]};
    }
    else if (key == "Ke") {
      // Shines by itself
      Vec3 const color = read_vector(words);
      if (color.x + color.y + color.z > 0) {
        material->diffuse = {color.x, color.y, color.z, material->diffuse[3]};
        material->flags |= Material::FLAG_UNLIT;
      }
    }
    else if (key == "d") {
      words >> material->diffuse[3];
      if (material->diffuse[3] < 1) { material->flags |= Material::FLAG_ALPHA; }
    }
    else if (key == "map_Kd") {
      std::string file = rest(words);
      std::replace(file.begin(), file.end(), '\\', '/');
      material->textures = {(directory / file).string()};
    }
  }
}

void parse_rig(std::istream& in, Model& model)
{
  auto const find = [&](std::string const& name) {
    for (std::size_t i = 0; i < model.nodes.size(); ++i) {
      if (model.nodes[i].name == name) { return i; }
    }
    throw std::runtime_error("unknown node in rig: " + name);
  };
  std::vector<Vec3> pivots(model.nodes.size());
  for (std::string line; std::getline(in, line);) {
    std::istringstream words(line);
    std::string key, name, parent;
    if (!(words >> key) || key != "joint") { continue; }
    words >> name >> parent;
    std::size_t const node = find(name);
    Vec3 const pivot = mirror(read_vector(words));
    Vec3 origin;
    if (parent != "-") {
      std::size_t const index = find(parent);
      if (index >= node) { throw std::runtime_error("parent has to be before its child: " + name); }
      model.nodes[node].parent = static_cast<int>(index);
      origin = pivots[index];
    }
    pivots[node] = pivot;
    model.nodes[node].translation = {pivot.x - origin.x, pivot.y - origin.y, pivot.z - origin.z};
    for (auto& level : model.nodes[node].levels) {
      auto mesh = std::make_shared<Mesh>(*level.mesh);
      auto const move = [&](Vec3& v) { v = {v.x - pivot.x, v.y - pivot.y, v.z - pivot.z}; };
      move(mesh->box_min);
      move(mesh->box_max);
      for (auto& buffer : mesh->buffers) {
        for (auto& vertex : buffer.vertices) { move(vertex.position); }
      }
      level.mesh = std::move(mesh);
    }
  }
}

Model load_obj(std::filesystem::path const& filename)
{
  std::ifstream in(filename);
  if (!in) { throw std::runtime_error("cannot open " + filename.string()); }
  Model model = parse_obj(in);
  model.path = filename.string();

  in.clear();
  in.seekg(0);
  for (std::string line; std::getline(in, line);) {
    std::istringstream words(line);
    std::string key;
    if (!(words >> key) || key != "mtllib") { continue; }
    std::filesystem::path const library = filename.parent_path() / rest(words);
    std::ifstream file(library);
    if (file) { parse_mtl(file, library.parent_path(), model); }
    else { model.missing.push_back(library.string()); }
  }
  std::ifstream rig(std::filesystem::path(filename).replace_extension(".rig"));
  if (rig) { parse_rig(rig, model); }
  return model;
}

} // namespace typhoon
