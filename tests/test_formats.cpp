// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include <cmath>
#include <cstring>
#include <iostream>

#include "archive.hpp"
#include "model.hpp"
#include "world.hpp"

using namespace typhoon;

namespace {

int failures = 0;

#define CHECK(expression) \
  do { if (!(expression)) { std::cerr << __LINE__ << ": " #expression "\n"; ++failures; } } while (false)

template<typename Function>
bool throws(Function function)
{
  try { function(); } catch (std::exception const&) { return true; }
  return false;
}

struct Writer
{
  std::vector<std::uint8_t> data;

  template<typename T> Writer& put(T value)
  {
    data.resize(data.size() + sizeof(T));
    std::memcpy(data.data() + data.size() - sizeof(T), &value, sizeof(T));
    return *this;
  }
  Writer& str(std::string_view text, std::size_t size)
  {
    for (std::size_t i = 0; i < size; ++i) { data.push_back(i < text.size() ? static_cast<std::uint8_t>(text[i]) : 0); }
    return *this;
  }
  Writer& pad(std::size_t size) { data.resize(size); return *this; }
};

Bytes bytes(std::string_view text) { return {reinterpret_cast<std::uint8_t const*>(text.data()), text.size()}; }

/// One triangle with positions, normals and texture coordinates
std::vector<std::uint8_t> make_mesh(std::uint16_t last_index, std::uint16_t first_vertex = 0)
{
  Writer out;
  std::uint32_t const image = 0x78 + 32 + 32 + 6;
  out.put<std::uint32_t>(0).put(image).put<std::uint8_t>(1).put<std::uint8_t>(1).pad(0x78);
  out.put<std::uint32_t>(0).put(image).put<std::uint32_t>(0).put<std::uint32_t>(0);
  out.put<std::uint32_t>(0x112).put<std::uint16_t>(32).put<std::uint16_t>(3).put<std::uint16_t>(1).put<std::uint16_t>(1).put<std::uint32_t>(0);
  out.put<std::uint32_t>(0xadad0000).pad(0x98 + 0x14).put(first_vertex).put<std::uint16_t>(3).put<std::uint16_t>(3).put<std::uint16_t>(1).put<std::uint32_t>(0);
  out.put<std::uint16_t>(0).put<std::uint16_t>(1).put(last_index);
  for (int i = 0; i < 3; ++i) {
    for (int j = 0; j < 8; ++j) { out.put(static_cast<float>(10 * i + j)); }
  }
  out.str("Metal", 16);
  return out.data;
}

std::vector<std::uint8_t> make_archive(std::vector<std::pair<std::string, std::vector<std::uint8_t>>> const& files)
{
  Writer out, index;
  std::uint32_t const start = 0x10 + 3 * 8;
  std::uint32_t size = 0;
  for (auto const& [path, data] : files) {
    index.put(hash_path(path)).put(start + size);
    size += 8 + static_cast<std::uint32_t>(data.size());
  }
  out.str("DID DAT\x1a", 8).put<std::uint16_t>(24).put<std::uint16_t>(0xffff).put<std::uint32_t>(3);
  out.put<std::uint32_t>(3).put(start);
  out.put<std::uint32_t>(0).put(start + size);
  out.put<std::uint32_t>(2).put(start + size + 16);
  for (auto const& [path, data] : files) {
    out.put(static_cast<std::uint32_t>(data.size())).put<std::uint32_t>(0);
    out.data.insert(out.data.end(), data.begin(), data.end());
  }
  out.put<std::uint32_t>(12).put(static_cast<std::uint32_t>(files.size())).put<std::uint32_t>(0).put<std::uint32_t>(0);
  out.data.insert(out.data.end(), index.data.begin(), index.data.end());
  return out.data;
}

std::vector<std::uint8_t> text(std::string_view value) { return {value.begin(), value.end()}; }

} // namespace

int main()
{
  // Taken from the retail typhoon.dat
  CHECK(hash_path("gui\\typhoon.gui") == 0x0835f3fe);
  CHECK(hash_path("campaign\\coll.dat") == 0x88d09a0c);
  CHECK(hash_path("campaign\\seq4.dat") == 0x266b03cc);
  CHECK(hash_path("") == 0);
  CHECK(normalize_path("GUI/Typhoon.gui") == "gui\\typhoon.gui");

  auto const mesh_data = make_mesh(2);
  CHECK(guess_type(mesh_data) == "fvf");
  Mesh const mesh = parse_mesh(mesh_data);
  CHECK(mesh.triangle_count() == 1);
  CHECK(mesh.materials == std::vector<std::string>{"Metal"});
  CHECK(mesh.buffers.at(0).vertices.at(1).normal.y == 14);
  CHECK(mesh.buffers.at(0).vertices.at(2).uv[1] == 1 - 27);
  CHECK(throws([] { parse_mesh(make_mesh(3)); }));
  CHECK(throws([] { parse_mesh(make_mesh(2, 1)); }));
  CHECK(parse_mesh(make_mesh(1, 1)).buffers.at(0).submeshes.at(0).indices == (std::vector<std::uint16_t>{1, 2, 2}));
  CHECK(throws([&] { parse_mesh(Bytes(mesh_data).first(200)); }));

  // Old material without section 6
  Writer old;
  old.put<std::uint32_t>(3).put<std::uint16_t>(24).put<std::uint16_t>(40);
  old.put<std::uint32_t>(2).put<std::uint16_t>(64).put<std::uint16_t>(8).put<std::uint32_t>(0).put<std::uint32_t>(0);
  for (float const value : {0.f, 0.f, 0.f, 0.25f, 255.f, 0.f, 1.f, 1.f, 1.f, 0.5f}) { old.put(value); }
  old.put<std::uint32_t>(0x422).put<std::uint32_t>(0);
  Material const material = parse_material(old.data);
  CHECK((material.diffuse == std::array<float, 4>{0.25f, 1, 0, 0.5f}));
  CHECK(material.alpha() == 0.5f && material.additive() && material.lit() && material.emissive[0] == 0);

  LodModel const lods = parse_dmf(bytes("[BeginDmf]\r\nName Part\r\n;LOD x.bmf 1\r\nLOD Part.bmf -10\r\nLOD None 500\r\n[EndDmf]\r\n"));
  CHECK(lods.name == "Part");
  CHECK(lods.levels.size() == 2 && lods.levels[0].mesh == "Part.bmf" && lods.levels[1].mesh.empty());

  std::string const hmf =
    "[BeginComponents]\nComponentShape a_shape part.dmf\nComponentShape b_shape part.dmf\n[EndComponents]\n"
    "[BeginObject]\nIdentifier a\nComponentShape a_shape\nParent none\nTranslation 100 0 0\n[EndObject]\n"
    "[BeginObject]\nIdentifier b\nComponentShape b_shape\nParent a\nTranslation 0 200 0\n[EndObject]\n";
  CHECK(throws([] { parse_hmf(bytes("[BeginObject]\nIdentifier a\nParent b\n[EndObject]\n")); }));

  std::string const ani =
    "[BeginAnimation]\nName test\nNumber 1\nFrameList a\n[EndAnimation]\n"
    "[BeginFrameList]\nName a\nNumberFrames 1\nFrame 0 1 0 -1 0 0 0 0 1 500 0 0\n[EndFrameList]\n";

  auto const archive_data = make_archive({
    {"obj\\x\\hmf\\x.hmf", text(hmf)},
    {"obj\\x\\hmf\\move.ani", text(ani)},
    {"obj\\x\\dmf\\part.dmf", text("[BeginDmf]\nName part\nLOD Part.bmf -10\nLOD none 500\n[EndDmf]\n")},
    {"obj\\x\\bmf\\part.fvf", mesh_data},
  });
  Archive archive(archive_data);
  CHECK(archive.entries().size() == 4);
  CHECK(archive.add_paths(std::vector<std::string>{"obj/x/hmf/X.hmf", "obj/x/hmf/move.ani", "missing"}) == 2);
  CHECK(archive.name(*archive.find("obj\\x\\bmf\\part.fvf")).ends_with(".fvf"));
  CHECK(archive.name(*archive.find("obj\\x\\bmf\\part.fvf")).starts_with("unknown\\"));
  CHECK(!archive.read("missing"));
  CHECK(throws([&] { Archive(std::vector<std::uint8_t>(archive_data.begin(), archive_data.end() - 4)); }));

  ModelLoader const loader(archive);
  Model const model = loader.load("obj/x/hmf/x.hmf");
  CHECK(model.missing.empty());
  CHECK(model.nodes.size() == 2);
  CHECK(model.mesh(1, 0) != nullptr);
  CHECK(model.mesh(1, 500) == nullptr);
  CHECK((model.distances() == std::vector<float>{0, 500}));
  Vec3 const rest = pose(model, nullptr, 0).at(1).apply({0, 0, 0});
  // "a" only appears rotated by 90 degrees in its animation, which therefore
  // provides the rest pose as well
  CHECK(rest.x == 3 && rest.y == 0);
  auto const animations = loader.animations(model);
  CHECK(animations.size() == 1);
  // The parent is rotated by 90 degrees and takes the child with it
  Vec3 const moved = pose(model, &animations.at(0), 7).at(1).apply({0, 0, 0});
  CHECK(moved.x == 3 && moved.y == 0);

  // DXT1 block: transparent mode, first pixel uses index 3
  Writer dds;
  dds.str("DDS ", 12).put<std::uint32_t>(4).put<std::uint32_t>(4).pad(84).str("DXT1", 4).pad(128);
  dds.put<std::uint16_t>(0x001f).put<std::uint16_t>(0xf800).put<std::uint32_t>(0x00000007);
  Image const image = parse_dds(dds.data);
  CHECK(image.has_alpha && !image.blend && image.rgba[3] == 0);
  CHECK(image.rgba[4] == 255 && image.rgba[6] == 0 && image.rgba[7] == 255);
  CHECK(image.rgba[8] == 0 && image.rgba[10] == 255);

  Archive const world_archive(make_archive({
    {"worlds\\x\\scripts\\1\\1.wld", text("; comment\r\nDEFAULT_TILE sea.bmf\r\nLANDSCAPE bmf, gen, 100, 50, 8500, 8000\r\nENV  town ;x\r\n")},
    {"worlds\\x\\environments\\town.env", text(
      "START_GROUP \"A\" 0 AT 10 20\nADDOBJ HUT.HMF SCALE 0.01 AT 100, 3, 200 ROT 0, 16384, 0 NAME NONE INDEX 0 GROUP A INDEX 0\nEND_GROUP\n")},
  }));
  World const world = load_world(world_archive, "worlds/x/scripts/1/1.wld");
  CHECK(world.tile_path(7, 3) == "worlds\\x\\bmf\\gen0307.fvf");
  CHECK(world.infill_path(7, 3) == "worlds\\x\\bmf\\burn0307.fvf");
  CHECK(!world.objects.at(0).ground);
  CHECK(world.default_tile == "worlds\\x\\bmf\\sea.fvf");
  CHECK(world.rows == 50 && world.tile_depth == 8000);
  CHECK(world.places.size() == 1 && world.places[0].name == "A" && world.places[0].z == 20);
  CHECK(world.objects.size() == 1 && world.objects[0].model == "hut.hmf" && world.objects[0].y == 3);
  CHECK(std::abs(world.objects[0].heading - 1.5708f) < 0.001f);
  CHECK(throws([] { World().parse_environment(bytes("ADDOBJ HUT.HMF SCALE\n")); }));

  // Runways are relative to the place of the airfield, a quarter turn is 16384
  World airfields;
  airfields.places = {{"_AF_Test", 1000, 2000}};
  airfields.parse_airbases(bytes("AIRBASE_TYPE \"test\"\nRUNWAY 10 -20 3000 60 16384 2 1 2\nEND_AIRBASE\n"
                                 "AIRBASE_TYPE \"unknown\"\nRUNWAY 1 1 1 1 0 0\nEND_AIRBASE\n"));
  CHECK(airfields.runways.size() == 1);
  CHECK(airfields.runways.at(0).airfield == "Test" && airfields.runways.at(0).length == 3000);
  CHECK(airfields.runways.at(0).x == 1010 && airfields.runways.at(0).z == 1980);
  CHECK(std::abs(airfields.runways.at(0).heading - 1.5708) < 0.001);

  // Positions of an animation are between 0 and 1, other nodes stay
  Model moving;
  moving.nodes = {{"wing", -1, {}, {}}, {"tail", -1, {5, 0, 0}, {}}};
  Animation flap;
  flap.tracks = {{"WING", {{{1, 0, 0, 0, 1, 0, 0, 0, 1}, {1, 0, 0}}, {{1, 0, 0, 0, 1, 0, 0, 0, 1}, {2, 0, 0}}, {{1, 0, 0, 0, 1, 0, 0, 0, 1}, {3, 0, 0}}}}};
  apply(moving, flap, 0.5);
  CHECK(moving.nodes[0].translation.x == 2 && moving.nodes[1].translation.x == 5);
  apply(moving, flap, 7);
  CHECK(moving.nodes[0].translation.x == 3);

  // Two pixels: nothing and a cloud, stored from the bottom to the top
  auto const make_bmp = [](std::uint32_t upper, std::uint32_t lower) {
    Writer bmp;
    bmp.str("BM", 10).put<std::uint32_t>(54).put<std::uint32_t>(40).put<std::uint32_t>(1).put<std::uint32_t>(2);
    bmp.put<std::uint16_t>(1).put<std::uint16_t>(24).pad(54);
    bmp.put(lower).put(upper);
    return bmp.data;
  };
  std::string colors(72, '\0');
  colors[3 * 23] = '\xff';
  Archive const cloud_archive(make_archive({
    {"w\\a.atm", text("FOG_RANGE  12000,39000\nSKY_TOP_VRT_LO 0,0,50\nCLOUDTILE c.bmf 10000.0 8000.0 //x\nCLOUDDEF a.cld\n")},
    {"w\\a.cld", text("CLOUDMAP m.bmp\nHEIGHTMAP h.bmp\nCLOUD puff.bmf 0 0 255\nCLOUDTOD tod\n")},
    {"w\\m.bmp", make_bmp(0x0000ff, 0)},
    {"w\\h.bmp", make_bmp(0x0a0a0a, 0)},
    {"w\\tod_bot.raw", text(colors)},
  }));
  World::Weather const weather = world.load_weather(cloud_archive, "w/a.atm");
  CHECK(weather.name == "a" && weather.fog_start == 12000 && weather.fog_end == 39000);
  CHECK(weather.cover == "worlds\\x\\bmf\\c.fvf" && std::abs(weather.cover_height - 3048) < 0.01);
  CHECK(weather.clouds.size() == 1);
  CHECK(weather.clouds.at(0).mesh == "worlds\\x\\bmf\\puff.fvf" && weather.clouds.at(0).scale == 3);
  CHECK(weather.clouds.at(0).z == 12000 && std::abs(weather.clouds.at(0).y - 304.8) < 0.01);
  CHECK(weather.color(23, false)[0] == 1 && weather.color(23.5, false)[0] == 0.5f && weather.color(-0.5, false)[0] == 0.5f);
  CHECK(weather.color(12, false)[0] == 0 && weather.color(12, true)[0] == 1);

  if (failures == 0) { std::cout << "all tests passed\n"; }
  return failures == 0 ? 0 : 1;
}
