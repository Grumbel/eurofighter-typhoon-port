// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "model.hpp"

#include <algorithm>
#include <cmath>
#include <set>
#include <stdexcept>

namespace typhoon {

namespace {

std::string stem(std::string const& filename)
{
  return normalize_path(filename.substr(0, filename.rfind('.')));
}

} // namespace

std::vector<float> Model::distances() const
{
  std::set<float> result{0.0f};
  for (auto const& node : nodes) {
    for (auto const& level : node.levels) { result.insert(std::max(level.distance, 0.0f)); }
  }
  return {result.begin(), result.end()};
}

Mesh const* Model::mesh(std::size_t node, float distance) const
{
  Mesh const* result = nullptr;
  for (auto const& level : nodes[node].levels) {
    if (level.distance <= distance) { result = level.mesh.get(); }
  }
  return result;
}

Vec3 NodeTransform::rotate(Vec3 v) const
{
  auto const& r = rotation;
  return {v.x * r[0] + v.y * r[3] + v.z * r[6], v.x * r[1] + v.y * r[4] + v.z * r[7],
          v.x * r[2] + v.y * r[5] + v.z * r[8]};
}

Vec3 NodeTransform::apply(Vec3 v) const
{
  Vec3 const r = rotate(v);
  return {r.x + translation.x, r.y + translation.y, r.z + translation.z};
}

std::vector<NodeTransform> pose(Model const& model, Animation const* animation, std::size_t frame)
{
  std::vector<NodeTransform> result;
  for (auto const& node : model.nodes) {
    NodeTransform local;
    local.rotation = node.rotation;
    local.translation = node.translation;
    if (animation) {
      for (auto const& track : animation->tracks) {
        if (!track.frames.empty() && normalize_path(track.node) == normalize_path(node.name)) {
          auto const& key = track.frames[std::min(frame, track.frames.size() - 1)];
          local.rotation = key.rotation;
          local.translation = key.translation;
        }
      }
    }
    local.translation.x *= model.scale;
    local.translation.y *= model.scale;
    local.translation.z *= model.scale;
    if (node.parent >= 0) {
      NodeTransform const& parent = result[static_cast<std::size_t>(node.parent)];
      NodeTransform world;
      for (std::size_t i = 0; i < 3; ++i) {
        Vec3 const row = parent.rotate({local.rotation[3 * i], local.rotation[3 * i + 1], local.rotation[3 * i + 2]});
        world.rotation[3 * i] = row.x;
        world.rotation[3 * i + 1] = row.y;
        world.rotation[3 * i + 2] = row.z;
      }
      world.translation = parent.apply(local.translation);
      local = world;
    }
    result.push_back(local);
  }
  return result;
}

void apply(Model& model, Animation const& animation, double position)
{
  for (auto const& track : animation.tracks) {
    if (track.frames.empty()) { continue; }
    for (auto& node : model.nodes) {
      if (normalize_path(track.node) != normalize_path(node.name)) { continue; }
      double const frame = std::clamp(position, 0.0, 1.0) * static_cast<double>(track.frames.size() - 1);
      auto const& key = track.frames[static_cast<std::size_t>(std::lround(frame))];
      node.rotation = key.rotation;
      node.translation = key.translation;
    }
  }
}

ModelLoader::ModelLoader(Archive const& archive) :
  m_archive(archive)
{
  for (auto const& [path, hash] : archive.paths()) {
    for (std::string const directory : {"mats\\", "textures\\"}) {
      std::size_t const pos = path.rfind(directory);
      if (pos != std::string::npos) { m_fallback.emplace(path.substr(pos), path); }
    }
  }
}

std::optional<Bytes> ModelLoader::find(std::string const& base, std::string const& file) const
{
  if (auto data = m_archive.read(base + file)) { return data; }
  // The game keeps materials in memory, so that models can use those of others
  auto const it = m_fallback.find(file);
  if (it != m_fallback.end()) { return m_archive.read(it->second); }
  return std::nullopt;
}

Model ModelLoader::load(std::string const& filename) const
{
  Model model;
  model.path = normalize_path(filename);
  auto const data = m_archive.read(model.path);
  if (!data) { throw std::runtime_error("file not found: " + model.path); }

  // Models are in obj\...\NAME\{hmf,dmf,bmf}\.
  std::size_t const file = model.path.rfind('\\');
  std::size_t const directory = file == std::string::npos || file == 0 ? file : model.path.rfind('\\', file - 1);
  if (directory != std::string::npos) { model.base = model.path.substr(0, directory + 1); }

  // The game passes this factor in when loading, for cutscenes it is 1
  if (model.base.starts_with("obj\\")) { model.scale = 0.01f; }

  auto const load_mesh = [&](std::string const& path) -> std::shared_ptr<Mesh const> {
    auto const mesh = m_archive.read(path);
    if (!mesh) { model.missing.push_back(path); return nullptr; }
    return std::make_shared<Mesh const>(parse_mesh(*mesh));
  };
  auto const load_levels = [&](LodModel const& lods) {
    std::vector<Model::Level> levels;
    for (auto const& level : lods.levels) {
      levels.push_back({level.mesh.empty() ? nullptr : load_mesh(model.base + "bmf\\" + stem(level.mesh) + ".fvf"),
                        level.distance});
    }
    return levels;
  };

  std::string_view const type = guess_type(*data);
  if (type == "fvf") {
    model.nodes.push_back({"mesh", -1, {}, {{load_mesh(model.path), 0}}});
  } else if (type == "dmf") {
    LodModel const lods = parse_dmf(*data);
    model.nodes.push_back({lods.name, -1, {}, load_levels(lods)});
  } else if (type == "hmf") {
    for (auto const& node : parse_hmf(*data).nodes) {
      std::string const path = model.base + "dmf\\" + stem(node.model) + ".dmf";
      auto const dmf = m_archive.read(path);
      if (!dmf) { model.missing.push_back(path); }
      model.nodes.push_back({node.name, node.parent, node.translation,
                             dmf ? load_levels(parse_dmf(*dmf)) : std::vector<Model::Level>()});
    }
  } else {
    throw std::runtime_error("not a model: " + model.path);
  }
  if (model.scale != 1) { set_rest_pose(model); }
  return model;
}

std::optional<Material> ModelLoader::material(std::string const& base, std::string const& name) const
{
  auto const data = find(base, "mats\\" + normalize_path(name));
  if (!data) { return std::nullopt; }
  return parse_material(*data);
}

std::optional<Image> ModelLoader::texture(std::string const& base, std::string const& name) const
{
  std::string const file = "textures\\" + normalize_path(name);
  // Same order as the game: opaque, alpha blended, alpha tested
  for (std::string const suffix : {"", "_ab", "_at"}) {
    if (auto const data = find(base, file + suffix + ".dds")) { return parse_dds(*data); }
  }
  if (auto const data = find(base, file + ".bmp")) { return parse_bmp(*data); }
  return std::nullopt;
}

void ModelLoader::set_rest_pose(Model& model) const
{
  // Some control surfaces are modelled along an axis and only brought into
  // place by their animation, which the game always applies. Use the frame
  // with the least rotation for those.
  auto const all = animations(model);
  for (auto& node : model.nodes) {
    std::string const name = normalize_path(node.name);
    Animation::Frame const* best = nullptr;
    float best_trace = -2;
    for (auto const& animation : all) {
      for (auto const& track : animation.tracks) {
        if (normalize_path(track.node) != name) { continue; }
        for (auto const& frame : track.frames) {
          float const trace = frame.rotation[0] + frame.rotation[4] + frame.rotation[8];
          if (trace > best_trace) {
            best = &frame;
            best_trace = trace;
          }
        }
      }
    }
    // 3 means no rotation at all, in which case the hierarchy is right already
    if (best && best_trace < 2.99f) {
      node.rotation = best->rotation;
      node.translation = best->translation;
    }
  }
}

std::vector<Animation> ModelLoader::animations(Model const& model) const
{
  std::vector<Animation> result;
  std::string const directory = model.base + "hmf\\";
  for (auto it = m_archive.paths().lower_bound(directory);
       it != m_archive.paths().end() && it->first.starts_with(directory); ++it) {
    if (!it->first.ends_with(".ani")) { continue; }
    Animation animation = parse_ani(*m_archive.read(it->first));
    bool const used = std::any_of(animation.tracks.begin(), animation.tracks.end(), [&](auto const& track) {
      return std::any_of(model.nodes.begin(), model.nodes.end(), [&](auto const& node) {
        return normalize_path(node.name) == normalize_path(track.node);
      });
    });
    if (used) {
      animation.name = it->first.substr(directory.size());
      result.push_back(std::move(animation));
    }
  }
  return result;
}

} // namespace typhoon
