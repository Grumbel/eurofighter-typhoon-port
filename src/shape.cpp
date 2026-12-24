// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "shape.hpp"

#include <algorithm>
#include <cmath>
#include <sstream>

#include "reader.hpp"

namespace typhoon {

namespace {

// Direct3D flexible vertex format
constexpr std::uint32_t FVF_NORMAL = 0x010;
constexpr std::uint32_t FVF_DIFFUSE = 0x040;

std::uint32_t texcoord_count(std::uint32_t fvf) { return (fvf >> 8) & 0xf; }

std::uint32_t fvf_stride(std::uint32_t fvf)
{
  return 12 + ((fvf & FVF_NORMAL) ? 12 : 0) + ((fvf & FVF_DIFFUSE) ? 4 : 0) + 8 * texcoord_count(fvf);
}

Vec3 read_vec3(Reader const& in, std::size_t offset)
{
  return {in.f32(offset), in.f32(offset + 4), in.f32(offset + 8)};
}

/// Tokenized lines without comments
std::vector<std::vector<std::string>> parse_lines(Bytes data)
{
  std::istringstream in(std::string(data.begin(), data.end()));
  std::vector<std::vector<std::string>> lines;
  for (std::string line; std::getline(in, line);) {
    line = line.substr(0, line.find(';'));
    std::istringstream words(line);
    std::vector<std::string> tokens;
    for (std::string word; words >> word;) { tokens.push_back(word); }
    if (!tokens.empty()) { lines.push_back(std::move(tokens)); }
  }
  return lines;
}

bool equal(std::string_view a, std::string_view b)
{
  return normalize_path(a) == normalize_path(b);
}

float to_float(std::string const& text)
{
  try {
    return std::stof(text);
  } catch (std::exception const&) {
    throw std::runtime_error("not a number: " + text);
  }
}

} // namespace

std::size_t Mesh::triangle_count() const
{
  std::size_t count = 0;
  for (auto const& buffer : buffers) {
    for (auto const& submesh : buffer.submeshes) { count += submesh.indices.size() / 3; }
  }
  return count;
}

Mesh parse_mesh(Bytes data)
{
  Reader const in(data);
  if (in.u32(0) != 0) { throw std::runtime_error("not a FVF mesh"); }

  // The file is a memory image, followed by vertices and material names. The
  // pointers in it are overwritten on load and contain garbage.
  Mesh mesh;
  std::size_t const image_size = in.u32(4);
  std::size_t const buffer_count = in.u8(8);
  std::size_t const material_count = in.u8(9);
  mesh.box_min = read_vec3(in, 0x10);
  mesh.box_max = read_vec3(in, 0x20);
  mesh.center = read_vec3(in, 0x30);
  mesh.radius_squared = in.f32(0x3c);

  std::size_t vertex_pos = image_size;
  std::size_t pos = 0x78 + 32 * buffer_count;
  for (std::size_t i = 0; i < buffer_count; ++i) {
    std::size_t const header = 0x78 + 32 * i;
    VertexBuffer buffer;
    buffer.fvf = in.u32(header + 0x10);
    std::size_t const stride = in.u16(header + 0x14);
    std::size_t const vertex_count = in.u16(header + 0x16);
    std::size_t const submesh_count = in.u16(header + 0x1a);
    if (stride != fvf_stride(buffer.fvf)) { throw std::runtime_error("unsupported vertex format"); }

    std::size_t index_pos = pos + 32 * submesh_count;
    for (std::size_t j = 0; j < submesh_count; ++j) {
      // Bounding sphere at +4, triangle count at +0x1a. Indices are relative
      // to the vertex range of the submesh.
      Submesh submesh;
      submesh.material = in.u16(pos + 32 * j); // followed by garbage
      std::size_t const first_vertex = in.u16(pos + 32 * j + 0x14);
      std::size_t const submesh_vertices = in.u16(pos + 32 * j + 0x16);
      std::size_t const index_count = in.u16(pos + 32 * j + 0x18);
      if (submesh.material >= material_count) { throw std::runtime_error("invalid material index"); }
      for (std::size_t k = 0; k < index_count; ++k) {
        std::uint16_t const index = in.u16(index_pos + 2 * k);
        if (index >= submesh_vertices || first_vertex + index >= vertex_count) { throw std::runtime_error("invalid vertex index"); }
        submesh.indices.push_back(static_cast<std::uint16_t>(first_vertex + index));
      }
      index_pos += 2 * index_count;
      buffer.submeshes.push_back(std::move(submesh));
    }
    pos = index_pos;

    for (std::size_t j = 0; j < vertex_count; ++j) {
      std::size_t offset = vertex_pos + stride * j;
      Vertex vertex;
      vertex.position = read_vec3(in, offset);
      offset += 12;
      if (buffer.fvf & FVF_NORMAL) { vertex.normal = read_vec3(in, offset); offset += 12; }
      if (buffer.fvf & FVF_DIFFUSE) { vertex.diffuse = in.u32(offset); offset += 4; }
      // V counts from the bottom of the image
      if (texcoord_count(buffer.fvf) > 0) { vertex.uv = {in.f32(offset), 1 - in.f32(offset + 4)}; offset += 8; }
      if (texcoord_count(buffer.fvf) > 1) { vertex.uv2 = {in.f32(offset), 1 - in.f32(offset + 4)}; }
      buffer.vertices.push_back(vertex);
    }
    vertex_pos += stride * vertex_count;
    mesh.buffers.push_back(std::move(buffer));
  }

  for (std::size_t i = 0; i < material_count; ++i) {
    mesh.materials.push_back(in.str(vertex_pos + 16 * i, 16));
  }
  return mesh;
}

Material parse_material(Bytes data)
{
  Reader const in(data);
  Material material;
  // Newer sections come first, older ones repeat the same data for old readers.
  bool has_colors = false;
  for (std::size_t pos = 0;; pos += 8) {
    std::uint32_t const id = in.u32(pos);
    std::size_t const offset = in.u16(pos + 4);
    std::size_t const size = in.u16(pos + 6);
    if (id == 0) { break; }
    if (id == 6) {
      has_colors = true;
      // D3DMATERIAL7: diffuse, ambient, specular, emissive, power
      for (std::size_t i = 0; i < 4; ++i) {
        material.diffuse[i] = in.f32(offset + 4 * i);
        material.emissive[i] = in.f32(offset + 0x30 + 4 * i);
      }
    } else if (id == 3 && !has_colors) {
      // Specular, diffuse, emissive as RGB, alpha. Some files use 0 to 255,
      // which Direct3D clamps.
      for (std::size_t i = 0; i < 3; ++i) {
        material.diffuse[i] = std::clamp(in.f32(offset + 0x0c + 4 * i), 0.0f, 1.0f);
        material.emissive[i] = std::clamp(in.f32(offset + 0x18 + 4 * i), 0.0f, 1.0f);
      }
      material.diffuse[3] = std::clamp(in.f32(offset + 0x24), 0.0f, 1.0f);
    } else if (id == 2) {
      material.flags = in.u32(offset);
    } else if (id == 4) {
      for (std::size_t stage = 0; stage + 72 <= size; stage += 72) {
        std::string name = in.str(offset + stage + 0x28, 16);
        if (name.empty()) { continue; }
        std::uint32_t const flags = in.u32(offset + stage);
        bool const scrolls = (in.u32(offset + stage + 4) & 1) != 0;
        if (!material.textures.empty() && material.combine == Material::Combine::none) {
          if (flags & 0x100) { material.combine = Material::Combine::add; }
          else if (flags & 0x800) { material.combine = Material::Combine::blend; }
          else if (flags & 0x1000) { material.combine = Material::Combine::modulate2x; }
          else if (flags & 0x400) { material.combine = Material::Combine::modulate; }
        }
        material.textures.push_back(std::move(name));
        // V counts from the bottom of the image
        if (scrolls) { material.scroll.push_back({in.f32(offset + stage + 0x18), -in.f32(offset + stage + 0x1c)}); }
        else { material.scroll.push_back({0, 0}); }
      }
    }
  }
  if (!has_colors && !(material.flags & Material::FLAG_GLOW)) { material.emissive = {}; }
  return material;
}

LodModel parse_dmf(Bytes data)
{
  LodModel model;
  bool named = false;
  for (auto const& line : parse_lines(data)) {
    if (line.size() == 2 && equal(line[0], "name")) {
      // A few files contain several models, only the first one matters here
      if (named) { break; }
      model.name = line[1];
      named = true;
    } else if (line.size() == 3 && equal(line[0], "lod")) {
      model.levels.push_back({equal(line[1], "none") ? "" : line[1], to_float(line[2])});
    }
  }
  if (!named) { throw std::runtime_error("not a DMF file"); }
  return model;
}

Hierarchy parse_hmf(Bytes data)
{
  std::vector<std::pair<std::string, std::string>> shapes;
  std::vector<std::string> parents;
  Hierarchy result;
  bool in_object = false;
  for (auto const& line : parse_lines(data)) {
    if (equal(line[0], "[beginobject]")) {
      result.nodes.push_back({"", "", -1, {}});
      parents.emplace_back();
      in_object = true;
    } else if (equal(line[0], "[endobject]")) {
      in_object = false;
    } else if (!in_object) {
      if (line.size() == 3 && equal(line[0], "componentshape")) { shapes.emplace_back(line[1], line[2]); }
    } else if (line.size() == 2 && equal(line[0], "identifier")) {
      result.nodes.back().name = line[1];
    } else if (line.size() == 2 && equal(line[0], "componentshape")) {
      auto const it = std::find_if(shapes.begin(), shapes.end(), [&](auto const& s) { return equal(s.first, line[1]); });
      if (it != shapes.end()) { result.nodes.back().model = it->second; }
    } else if (line.size() == 2 && equal(line[0], "parent")) {
      parents.back() = line[1];
    } else if (line.size() == 4 && equal(line[0], "translation")) {
      result.nodes.back().translation = {to_float(line[1]), to_float(line[2]), to_float(line[3])};
    }
    // InitialAngPos, MinAngPos and MaxAngPos are zero in all files
  }
  if (result.nodes.empty()) { throw std::runtime_error("not a HMF file"); }

  for (std::size_t i = 0; i < parents.size(); ++i) {
    // Parents precede their children, which also rules out cycles
    for (std::size_t j = 0; j < i; ++j) {
      if (equal(result.nodes[j].name, parents[i])) { result.nodes[i].parent = static_cast<int>(j); break; }
    }
    if (result.nodes[i].parent < 0 && !equal(parents[i], "none")) {
      throw std::runtime_error("unknown parent: " + parents[i]);
    }
  }
  return result;
}

Animation parse_ani(Bytes data)
{
  Animation result;
  for (auto const& line : parse_lines(data)) {
    if (equal(line[0], "[beginframelist]")) {
      result.tracks.emplace_back();
    } else if (line.size() == 2 && equal(line[0], "name")) {
      (result.tracks.empty() ? result.name : result.tracks.back().node) = line[1];
    } else if (line.size() == 13 && equal(line[0], "frame") && !result.tracks.empty()) {
      Animation::Frame frame;
      for (std::size_t i = 0; i < 9; ++i) { frame.rotation[i] = to_float(line[1 + i]); }
      frame.translation = {to_float(line[10]), to_float(line[11]), to_float(line[12])};
      result.tracks.back().frames.push_back(frame);
    }
  }
  return result;
}

HeightMap parse_dem(Bytes data)
{
  Reader const in(data);
  std::uint32_t const type = in.u32(0);
  HeightMap map{in.u32(4), in.u32(8), in.f32(12), in.f32(16), {}};
  std::uint64_t const cells = std::uint64_t{map.width} * map.height;
  if (type > 1 || 28 + cells * (type + 1) != data.size()) { throw std::runtime_error("not a DEM file"); }
  for (std::size_t i = 0; i < cells; ++i) {
    map.samples.push_back(type == 0 ? in.u8(28 + i) : in.u16(28 + 2 * i));
  }
  return map;
}

} // namespace typhoon
