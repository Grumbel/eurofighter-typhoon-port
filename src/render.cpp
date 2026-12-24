// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "render.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <regex>
#include <stdexcept>

namespace typhoon {

namespace {

// OpenGL functions beyond 1.1, which have to be looked up at runtime
#define GL_FUNCTIONS(X) \
  X(PFNGLCREATESHADERPROC, CreateShader) X(PFNGLSHADERSOURCEPROC, ShaderSource) \
  X(PFNGLCOMPILESHADERPROC, CompileShader) X(PFNGLGETSHADERIVPROC, GetShaderiv) \
  X(PFNGLGETSHADERINFOLOGPROC, GetShaderInfoLog) X(PFNGLCREATEPROGRAMPROC, CreateProgram) \
  X(PFNGLATTACHSHADERPROC, AttachShader) X(PFNGLLINKPROGRAMPROC, LinkProgram) \
  X(PFNGLGETPROGRAMIVPROC, GetProgramiv) X(PFNGLUSEPROGRAMPROC, UseProgram) \
  X(PFNGLGETUNIFORMLOCATIONPROC, GetUniformLocation) X(PFNGLUNIFORMMATRIX4FVPROC, UniformMatrix4fv) \
  X(PFNGLUNIFORM4FPROC, Uniform4f) X(PFNGLUNIFORM1IPROC, Uniform1i) X(PFNGLUNIFORM1FPROC, Uniform1f) X(PFNGLUNIFORM2FPROC, Uniform2f) X(PFNGLUNIFORM3FPROC, Uniform3f) X(PFNGLACTIVETEXTUREPROC, ActiveTexture) \
  X(PFNGLGENVERTEXARRAYSPROC, GenVertexArrays) X(PFNGLBINDVERTEXARRAYPROC, BindVertexArray) \
  X(PFNGLDELETEVERTEXARRAYSPROC, DeleteVertexArrays) X(PFNGLGENBUFFERSPROC, GenBuffers) \
  X(PFNGLBINDBUFFERPROC, BindBuffer) X(PFNGLBUFFERDATAPROC, BufferData) X(PFNGLDELETEBUFFERSPROC, DeleteBuffers) \
  X(PFNGLVERTEXATTRIBPOINTERPROC, VertexAttribPointer) X(PFNGLENABLEVERTEXATTRIBARRAYPROC, EnableVertexAttribArray) \
  X(PFNGLGENERATEMIPMAPPROC, GenerateMipmap) X(PFNGLGENFRAMEBUFFERSPROC, GenFramebuffers) \
  X(PFNGLBINDFRAMEBUFFERPROC, BindFramebuffer) X(PFNGLGENRENDERBUFFERSPROC, GenRenderbuffers) \
  X(PFNGLBINDRENDERBUFFERPROC, BindRenderbuffer) X(PFNGLRENDERBUFFERSTORAGEPROC, RenderbufferStorage) \
  X(PFNGLFRAMEBUFFERRENDERBUFFERPROC, FramebufferRenderbuffer) \
  X(PFNGLFRAMEBUFFERTEXTURE2DPROC, FramebufferTexture2D) \
  X(PFNGLCHECKFRAMEBUFFERSTATUSPROC, CheckFramebufferStatus)

namespace gl {
#define X(type, name) type name;
GL_FUNCTIONS(X)
#undef X

void load()
{
#define X(type, name) \
  name = reinterpret_cast<type>(SDL_GL_GetProcAddress("gl" #name)); \
  if (!name) { throw std::runtime_error("OpenGL function missing: gl" #name); }
  GL_FUNCTIONS(X)
#undef X
}
} // namespace gl

constexpr char const* VERTEX_SHADER = R"(#version 330 core
layout(location = 0) in vec3 position;
layout(location = 1) in vec3 normal;
layout(location = 2) in vec4 color;
layout(location = 3) in vec2 texcoord;
layout(location = 4) in vec2 texcoord2;
uniform vec4 scroll;
uniform mat4 model;
uniform mat4 view_projection;
out vec3 v_position;
out vec3 v_normal;
out vec4 v_color;
out vec2 v_texcoord;
out vec2 v_texcoord2;
void main()
{
  v_normal = mat3(model) * normal;
  v_color = color;
  v_texcoord = texcoord + scroll.xy;
  v_texcoord2 = texcoord2 + scroll.zw;
  vec4 world = model * vec4(position, 1.0);
  v_position = world.xyz;
  gl_Position = view_projection * world;
}
)";

constexpr char const* FRAGMENT_SHADER = R"(#version 330 core
in vec3 v_position;
in vec3 v_normal;
in vec4 v_color;
in vec2 v_texcoord;
in vec2 v_texcoord2;
uniform sampler2D image;
uniform sampler2D image2;
uniform int combine; // see Material::Combine
uniform vec4 diffuse;
uniform vec4 light; // direction, w: 0 to disable lighting
uniform vec3 light_color;
uniform float ambient;
uniform vec3 fog;
uniform vec2 fog_range; // no fog if the end is 0
uniform int additive;
out vec4 fragment;
void main()
{
  vec4 color = texture(image, v_texcoord) * v_color * diffuse;
  if (combine != 0) {
    vec3 second = texture(image2, v_texcoord2).rgb;
    if (combine == 1) { color.rgb += second; }
    else if (combine == 2) { color.rgb *= second; }
    else if (combine == 3) { color.rgb *= 2.0 * second; }
  }
  if (color.a <= 0.004) { discard; }
  if (light.w > 0.0 && dot(v_normal, v_normal) > 0.0) {
    vec3 n = normalize(v_normal);
    color.rgb *= min(light_color * (ambient + max(dot(n, light.xyz), 0.0)), 1.0);
  }
  if (combine == 4) {
    // Not lit. The factor is measured from the sea in the game, it is not known
    // where it is stored.
    color.rgb = mix(color.rgb, texture(image2, v_texcoord2).rgb, 0.2);
  }
  if (fog_range.y > 0.0) {
    float visible = clamp((fog_range.y - length(v_position)) / (fog_range.y - fog_range.x), 0.0, 1.0);
    color.rgb = mix(additive != 0 ? vec3(0.0) : fog, color.rgb, visible);
  }
  fragment = color;
}
)";

constexpr char const* SKY_VERTEX_SHADER = R"(#version 330 core
uniform mat4 camera;
uniform vec4 frustum; // left, right, bottom, top
out vec3 direction;
void main()
{
  // A triangle that covers the whole screen
  vec2 p = vec2(gl_VertexID == 1 ? 3.0 : -1.0, gl_VertexID == 2 ? 3.0 : -1.0);
  vec2 place = mix(frustum.xz, frustum.yw, p * 0.5 + 0.5);
  direction = place.x * camera[0].xyz + place.y * camera[1].xyz + camera[2].xyz;
  gl_Position = vec4(p, 1.0, 1.0);
}
)";

constexpr char const* SKY_FRAGMENT_SHADER = R"(#version 330 core
in vec3 direction;
uniform vec4 horizon; // w: 1 if the sky is clear
out vec4 fragment;
void main()
{
  float elevation = degrees(asin(normalize(direction).y));
  fragment = vec4(mix(horizon.rgb, vec3(0.0, 0.0, 50.0 / 255.0), horizon.w * smoothstep(9.3, 17.0, elevation)), 1.0);
}
)";

constexpr char const* LINE_VERTEX_SHADER = R"(#version 330 core
layout(location = 0) in vec2 position;
uniform vec4 screen; // offset, 1 / size
void main()
{
  vec2 p = (position + screen.xy) * screen.zw * 2.0 - 1.0;
  gl_Position = vec4(p.x, -p.y, 0.0, 1.0);
}
)";

constexpr char const* LINE_FRAGMENT_SHADER = R"(#version 330 core
uniform vec4 color;
out vec4 fragment;
void main() { fragment = color; }
)";

constexpr char const* GLOW_VERTEX_SHADER = R"(#version 330 core
layout(location = 0) in vec3 position;
layout(location = 1) in vec2 place;
layout(location = 2) in vec4 color;
layout(location = 3) in float cloud;
uniform mat4 view_projection;
out float v_cloud;
out vec2 v_place;
out vec4 v_color;
void main()
{
  v_place = place;
  v_cloud = cloud;
  v_color = color;
  gl_Position = view_projection * vec4(position, 1.0);
}
)";

constexpr char const* GLOW_FRAGMENT_SHADER = R"(#version 330 core
in vec2 v_place;
in vec4 v_color;
in float v_cloud;
out vec4 fragment;
float random(vec2 p) { return fract(sin(dot(p, vec2(12.9898, 78.233))) * 43758.5453); }
float noise(vec2 p)
{
  vec2 i = floor(p), f = smoothstep(0.0, 1.0, fract(p));
  return mix(mix(random(i), random(i + vec2(1, 0)), f.x), mix(random(i + vec2(0, 1)), random(i + vec2(1, 1)), f.x), f.y);
}
void main()
{
  float edge = max(1.0 - dot(v_place, v_place), 0.0);
  vec3 shade = vec3(1.0);
  if (v_cloud != 0.0) {
    vec2 p = v_place * 2.0 + v_cloud * vec2(17.0, 31.0);
    float n = 0.55 * noise(p) + 0.3 * noise(p * 2.1) + 0.15 * noise(p * 4.3);
    edge = smoothstep(0.25, 0.75, edge * 0.8 + n * 0.75 - 0.2) * min(edge * 3.0, 1.0);
    shade = vec3(0.6 + 0.8 * n);
  }
  // The alpha of the vertex decides how much of the background is left
  fragment = vec4(v_color.rgb * shade, v_color.a) * edge;
}
)";

GLuint compile(GLenum type, char const* source)
{
  GLuint const shader = gl::CreateShader(type);
  gl::ShaderSource(shader, 1, &source, nullptr);
  gl::CompileShader(shader);
  GLint ok = 0;
  gl::GetShaderiv(shader, GL_COMPILE_STATUS, &ok);
  if (!ok) {
    std::array<char, 1024> log{};
    gl::GetShaderInfoLog(shader, static_cast<GLsizei>(log.size()), nullptr, log.data());
    throw std::runtime_error(std::string("cannot compile shader: ") + log.data());
  }
  return shader;
}

GLuint link(char const* vertex_shader, char const* fragment_shader)
{
  GLuint const program = gl::CreateProgram();
  gl::AttachShader(program, compile(GL_VERTEX_SHADER, vertex_shader));
  gl::AttachShader(program, compile(GL_FRAGMENT_SHADER, fragment_shader));
  gl::LinkProgram(program);
  GLint ok = 0;
  gl::GetProgramiv(program, GL_LINK_STATUS, &ok);
  if (!ok) { throw std::runtime_error("cannot link shader program"); }
  return program;
}

} // namespace

Matrix operator*(Matrix const& a, Matrix const& b)
{
  Matrix result{};
  for (std::size_t i = 0; i < 4; ++i) {
    for (std::size_t j = 0; j < 4; ++j) {
      for (std::size_t k = 0; k < 4; ++k) { result[4 * i + j] += a[4 * i + k] * b[4 * k + j]; }
    }
  }
  return result;
}

Matrix to_matrix(NodeTransform const& t)
{
  auto const& r = t.rotation;
  return {r[0], r[1], r[2], 0, r[3], r[4], r[5], 0, r[6], r[7], r[8], 0,
          t.translation.x, t.translation.y, t.translation.z, 1};
}

Matrix perspective(float fov, float aspect, float near, float far)
{
  float const y = 1 / std::tan(fov / 2);
  // Left-handed, z points into the screen
  return {y / aspect, 0, 0, 0, 0, y, 0, 0, 0, 0, (far + near) / (far - near), 1, 0, 0, -2 * far * near / (far - near), 0};
}

Matrix perspective(Frustum const& f, float near, float far)
{
  float const w = f.right - f.left, h = f.top - f.bottom;
  return {2 / w, 0, 0, 0, 0, 2 / h, 0, 0, -(f.right + f.left) / w, -(f.top + f.bottom) / h, (far + near) / (far - near), 1,
          0, 0, -2 * far * near / (far - near), 0};
}

std::string find_archive()
{
  char const* const home = std::getenv("HOME");
  if (!home) { return {}; }
  std::ifstream in(std::filesystem::path(home) / ".local/share/Steam/steamapps/libraryfolders.vdf");
  std::regex const pattern("\\s*\"path\"\\s*\"(.*)\"\\s*");
  for (std::string line; std::getline(in, line);) {
    std::smatch match;
    if (!std::regex_match(line, match, pattern)) { continue; }
    auto const path = std::filesystem::path(match[1].str()) / "steamapps/common/Eurofighter Typhoon/typhoon.dat";
    if (std::filesystem::exists(path)) { return path.string(); }
  }
  return {};
}

TextureCache::~TextureCache()
{
  for (auto const& [name, texture] : m_textures) { glDeleteTextures(1, &texture.id); }
}

Texture TextureCache::get(std::string const& base, std::string const& name)
{
  std::string const file = normalize_path(name);
  std::string const key = file.empty() ? "" : base + file;
  auto const it = m_textures.find(key);
  if (it != m_textures.end()) { return it->second; }

  Image image{1, 1, false, false, {255, 255, 255, 255}};
  if (!file.empty()) {
    if (auto found = m_loader.texture(base, file)) { image = std::move(*found); }
    else { std::cerr << "missing texture: " << key << "\n"; }
  }
  return add(key, image);
}

Texture TextureCache::get_file(std::string const& filename)
{
  auto const it = m_textures.find(filename);
  if (it != m_textures.end()) { return it->second; }
  std::unique_ptr<SDL_Surface, decltype(&SDL_DestroySurface)> const loaded(SDL_LoadSurface(filename.c_str()), SDL_DestroySurface);
  if (!loaded) {
    std::cerr << "cannot load texture " << filename << ": " << SDL_GetError() << "\n";
    return get("", "");
  }
  std::unique_ptr<SDL_Surface, decltype(&SDL_DestroySurface)> const surface(
    SDL_ConvertSurface(loaded.get(), SDL_PIXELFORMAT_RGBA32), SDL_DestroySurface);
  if (!surface) { throw std::runtime_error(SDL_GetError()); }
  Image image{static_cast<std::uint32_t>(surface->w), static_cast<std::uint32_t>(surface->h), false, false, {}};
  for (int y = 0; y < surface->h; ++y) {
    auto const* row = static_cast<std::uint8_t const*>(surface->pixels) + y * surface->pitch;
    image.rgba.insert(image.rgba.end(), row, row + surface->w * 4);
  }
  for (std::size_t i = 3; i < image.rgba.size(); i += 4) { image.blend = image.blend || image.rgba[i] < 255; }
  return add(filename, image);
}

Texture TextureCache::add(std::string const& key, Image const& image)
{
  Texture result{0, image.blend};
  glGenTextures(1, &result.id);
  glBindTexture(GL_TEXTURE_2D, result.id);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, static_cast<GLsizei>(image.width), static_cast<GLsizei>(image.height), 0,
               GL_RGBA, GL_UNSIGNED_BYTE, image.rgba.data());
  gl::GenerateMipmap(GL_TEXTURE_2D);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  m_textures.emplace(key, result);
  return result;
}

Renderable::Renderable(ModelLoader const& loader, TextureCache& textures, Model const& model)
{
  std::vector<Vertex> vertices;
  std::vector<std::uint32_t> indices;
  for (std::size_t i = 0; i < model.nodes.size(); ++i) {
    for (auto const& level : model.nodes[i].levels) {
      if (!level.mesh) { continue; }
      for (auto const& buffer : level.mesh->buffers) {
        auto const base = static_cast<std::uint32_t>(vertices.size());
        for (Vertex vertex : buffer.vertices) {
          // Direct3D stores colors as BGRA
          std::uint32_t const c = vertex.diffuse;
          vertex.diffuse = (c & 0xff00ff00) | (c >> 16 & 0xff) | (c & 0xff) << 16;
          vertices.push_back(vertex);
        }
        for (auto const& submesh : buffer.submeshes) {
          std::string const& name = level.mesh->materials[submesh.material];
          auto const own = model.materials.find(normalize_path(name));
          Material const material = own != model.materials.end() ? own->second : loader.material(model.base, name).value_or(Material{});
          Call call{normalize_path(name), i, level.mesh.get(), static_cast<GLsizei>(submesh.indices.size()), indices.size(),
                        material.diffuse, {}, {}, Material::Combine::none, {}, material.lit(), material.additive(), false, true};
          call.diffuse[3] = material.alpha();
          if (own != model.materials.end() && !material.textures.empty()) { call.texture = textures.get_file(material.textures.front()); }
          else { call.texture = textures.get(model.base, material.textures.empty() ? "" : material.textures.front()); }
          if (!material.scroll.empty()) { call.scroll = {material.scroll[0][0], material.scroll[0][1], 0, 0}; }
          if (material.textures.size() > 1 && (buffer.fvf >> 8 & 0xf) > 1) {
            call.texture2 = textures.get(model.base, material.textures[1]);
            call.combine = material.combine;
            call.scroll[2] = material.scroll[1][0];
            call.scroll[3] = material.scroll[1][1];
          }
          call.blend = call.additive || call.texture.blend || call.diffuse[3] < 1;
          call.depth_write = !call.blend && !(material.flags & Material::FLAG_NO_DEPTH_WRITE);
          for (std::uint16_t const index : submesh.indices) { indices.push_back(base + index); }
          m_calls.push_back(call);
        }
      }
    }
  }
  std::stable_partition(m_calls.begin(), m_calls.end(), [](Call const& call) { return !call.blend; });

  gl::GenVertexArrays(1, &m_array);
  gl::BindVertexArray(m_array);
  gl::GenBuffers(2, m_buffers.data());
  gl::BindBuffer(GL_ARRAY_BUFFER, m_buffers[0]);
  gl::BufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(vertices.size() * sizeof(Vertex)), vertices.data(), GL_STATIC_DRAW);
  gl::BindBuffer(GL_ELEMENT_ARRAY_BUFFER, m_buffers[1]);
  gl::BufferData(GL_ELEMENT_ARRAY_BUFFER, static_cast<GLsizeiptr>(indices.size() * sizeof(std::uint32_t)), indices.data(), GL_STATIC_DRAW);
  auto const attribute = [](GLuint index, GLint size, GLenum type, GLboolean normalized, std::size_t offset) {
    gl::VertexAttribPointer(index, size, type, normalized, sizeof(Vertex), reinterpret_cast<void const*>(offset));
    gl::EnableVertexAttribArray(index);
  };
  attribute(0, 3, GL_FLOAT, GL_FALSE, offsetof(Vertex, position));
  attribute(1, 3, GL_FLOAT, GL_FALSE, offsetof(Vertex, normal));
  attribute(2, 4, GL_UNSIGNED_BYTE, GL_TRUE, offsetof(Vertex, diffuse));
  attribute(3, 2, GL_FLOAT, GL_FALSE, offsetof(Vertex, uv));
  attribute(4, 2, GL_FLOAT, GL_FALSE, offsetof(Vertex, uv2));
}

Renderable::~Renderable()
{
  gl::DeleteBuffers(2, m_buffers.data());
  gl::DeleteVertexArrays(1, &m_array);
}

Renderer::Renderer(char const* title, int width, int height, bool visible)
{
  if (!SDL_Init(SDL_INIT_VIDEO)) { throw std::runtime_error(SDL_GetError()); }
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
  SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
  m_window = SDL_CreateWindow(title, width, height, SDL_WINDOW_OPENGL | (visible ? SDL_WINDOW_RESIZABLE : SDL_WINDOW_HIDDEN));
  if (!m_window) { throw std::runtime_error(SDL_GetError()); }
  m_context = SDL_GL_CreateContext(m_window);
  if (!m_context) { throw std::runtime_error(SDL_GetError()); }
  SDL_GL_SetSwapInterval(1);
  gl::load();

  m_program = link(VERTEX_SHADER, FRAGMENT_SHADER);
  m_sky_program = link(SKY_VERTEX_SHADER, SKY_FRAGMENT_SHADER);
  gl::GenVertexArrays(1, &m_sky_array);
  m_line_program = link(LINE_VERTEX_SHADER, LINE_FRAGMENT_SHADER);
  m_glow_program = link(GLOW_VERTEX_SHADER, GLOW_FRAGMENT_SHADER);
  gl::GenVertexArrays(1, &m_glow_array);
  gl::GenVertexArrays(1, &m_line_array);
  gl::GenBuffers(1, &m_line_buffer);
  for (std::string const name : {"model", "view_projection", "image", "image2", "combine", "scroll", "diffuse", "light", "light_color", "ambient", "fog", "fog_range", "additive"}) {
    m_uniforms[name] = gl::GetUniformLocation(m_program, name.c_str());
  }
}

Renderer::~Renderer()
{
  SDL_GL_DestroyContext(m_context);
  SDL_DestroyWindow(m_window);
  SDL_Quit();
}

void Renderer::begin(int width, int height, Matrix const& view_projection, Environment const& environment, bool wireframe, bool cull)
{
  m_environment = environment;
  Color const& fog = environment.fog;
  glViewport(0, 0, width, height);
  glDepthMask(GL_TRUE);
  glClearColor(fog[0], fog[1], fog[2], 1);
  glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
  glEnable(GL_DEPTH_TEST);
  glEnable(GL_BLEND);
  glPolygonMode(GL_FRONT_AND_BACK, wireframe ? GL_LINE : GL_FILL);
  // Same as Direct3D: front faces are clockwise
  glFrontFace(GL_CW);
  if (cull) { glEnable(GL_CULL_FACE); } else { glDisable(GL_CULL_FACE); }

  gl::UseProgram(m_program);
  gl::UniformMatrix4fv(m_uniforms["view_projection"], 1, GL_FALSE, view_projection.data());
  gl::Uniform1i(m_uniforms["image"], 0);
  gl::Uniform1i(m_uniforms["image2"], 1);
  Color const& light = environment.light;
  gl::Uniform3f(m_uniforms["light_color"], light[0], light[1], light[2]);
  gl::Uniform1f(m_uniforms["ambient"], environment.ambient);
  gl::Uniform3f(m_uniforms["fog"], fog[0], fog[1], fog[2]);
  gl::Uniform2f(m_uniforms["fog_range"], environment.fog_start, environment.fog_end);
}

void Renderer::draw_sky(Matrix const& camera, Frustum const& frustum, bool clear)
{
  glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
  glDisable(GL_DEPTH_TEST);
  glDisable(GL_CULL_FACE);
  gl::UseProgram(m_sky_program);
  gl::UniformMatrix4fv(gl::GetUniformLocation(m_sky_program, "camera"), 1, GL_FALSE, camera.data());
  gl::Uniform4f(gl::GetUniformLocation(m_sky_program, "frustum"), frustum.left, frustum.right, frustum.bottom, frustum.top);
  gl::Uniform4f(gl::GetUniformLocation(m_sky_program, "horizon"),
                m_environment.fog[0], m_environment.fog[1], m_environment.fog[2], clear ? 1 : 0);
  gl::BindVertexArray(m_sky_array);
  glDrawArrays(GL_TRIANGLES, 0, 3);
  glEnable(GL_DEPTH_TEST);
  glEnable(GL_CULL_FACE);
  gl::UseProgram(m_program);
}

void Renderer::begin_foreground(Matrix const& view_projection)
{
  glDepthMask(GL_TRUE);
  glClear(GL_DEPTH_BUFFER_BIT);
  gl::UniformMatrix4fv(m_uniforms["view_projection"], 1, GL_FALSE, view_projection.data());
}

void Renderer::draw_glows(std::vector<Glow> const& glows, Matrix const& view_projection, Vec3 const& right, Vec3 const& up, bool depth)
{
  struct Corner { Vec3 position; std::array<float, 2> place; std::array<float, 4> color; float cloud; };
  std::vector<Corner> corners;
  corners.reserve(glows.size() * 6);
  auto const add = [](Vec3 const& p, Vec3 const& a, float s, Vec3 const& b, float t) {
    return Vec3{p.x + a.x * s + b.x * t, p.y + a.y * s + b.y * t, p.z + a.z * s + b.z * t};
  };
  for (auto const& glow : glows) {
    Vec3 const axis{glow.to.x - glow.from.x, glow.to.y - glow.from.y, glow.to.z - glow.from.z};
    bool const streak = std::abs(axis.x) + std::abs(axis.y) + std::abs(axis.z) > 0;
    float const alpha = glow.color[3];
    std::array<float, 4> const color{glow.color[0] * alpha, glow.color[1] * alpha, glow.color[2] * alpha, glow.light ? 0 : alpha};
    std::array<Corner, 4> quad;
    if (streak) {
      Vec3 side{axis.y * glow.from.z - axis.z * glow.from.y, axis.z * glow.from.x - axis.x * glow.from.z, axis.x * glow.from.y - axis.y * glow.from.x};
      float const size = std::max(std::hypot(side.x, side.y, side.z), 1e-6f);
      side = {side.x / size, side.y / size, side.z / size};
      quad = {{{add(glow.from, side, -glow.radius, up, 0), {-1, 0}, color, 0}, {add(glow.from, side, glow.radius, up, 0), {1, 0}, color, 0},
               {add(glow.to, side, glow.radius, up, 0), {1, 0}, color, 0}, {add(glow.to, side, -glow.radius, up, 0), {-1, 0}, color, 0}}};
    } else {
      float const r = glow.radius;
      quad = {{{add(glow.from, right, -r, up, -r), {-1, -1}, color, 0}, {add(glow.from, right, r, up, -r), {1, -1}, color, 0},
               {add(glow.from, right, r, up, r), {1, 1}, color, 0}, {add(glow.from, right, -r, up, r), {-1, 1}, color, 0}}};
    }
    for (std::size_t const i : {0, 1, 2, 0, 2, 3}) {
      quad[i].cloud = glow.cloud;
      corners.push_back(quad[i]);
    }
  }
  if (corners.empty()) { return; }

  glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
  glDisable(GL_POLYGON_OFFSET_FILL);
  glDisable(GL_CULL_FACE);
  if (!depth) { glDisable(GL_DEPTH_TEST); }
  glDepthMask(GL_FALSE);
  glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
  gl::UseProgram(m_glow_program);
  gl::UniformMatrix4fv(gl::GetUniformLocation(m_glow_program, "view_projection"), 1, GL_FALSE, view_projection.data());
  gl::BindVertexArray(m_glow_array);
  gl::BindBuffer(GL_ARRAY_BUFFER, m_line_buffer);
  gl::BufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(corners.size() * sizeof(Corner)), corners.data(), GL_STREAM_DRAW);
  auto const attribute = [](GLuint index, GLint size, std::size_t offset) {
    gl::EnableVertexAttribArray(index);
    gl::VertexAttribPointer(index, size, GL_FLOAT, GL_FALSE, sizeof(Corner), reinterpret_cast<void const*>(offset));
  };
  attribute(0, 3, offsetof(Corner, position));
  attribute(1, 2, offsetof(Corner, place));
  attribute(2, 4, offsetof(Corner, color));
  attribute(3, 1, offsetof(Corner, cloud));
  glDrawArrays(GL_TRIANGLES, 0, static_cast<GLsizei>(corners.size()));
  glEnable(GL_DEPTH_TEST);
  glEnable(GL_CULL_FACE);
  glDepthMask(GL_TRUE);
  gl::UseProgram(m_program);
}

void Renderer::draw_lines(std::vector<std::array<float, 2>> const& points, Color const& color, int width, int height)
{
  glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
  glDisable(GL_DEPTH_TEST);
  gl::UseProgram(m_line_program);
  gl::BindVertexArray(m_line_array);
  gl::BindBuffer(GL_ARRAY_BUFFER, m_line_buffer);
  gl::BufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(points.size() * sizeof(points[0])), points.data(), GL_STREAM_DRAW);
  gl::EnableVertexAttribArray(0);
  gl::VertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, nullptr);
  glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
  // A dark shadow keeps the lines visible in front of clouds. Lines that are
  // wider than a pixel are optional in OpenGL, so draw them twice.
  std::array<std::array<float, 3>, 4> const passes{{{1.5f, 1.5f, 0}, {2.5f, 2.5f, 0}, {0.5f, 0.5f, 1}, {1.5f, 0.5f, 1}}};
  for (auto const& [x, y, bright] : passes) {
    gl::Uniform4f(gl::GetUniformLocation(m_line_program, "screen"), x, y, 1 / static_cast<float>(width), 1 / static_cast<float>(height));
    gl::Uniform4f(gl::GetUniformLocation(m_line_program, "color"), color[0] * bright, color[1] * bright, color[2] * bright, bright > 0 ? 1.0f : 0.5f);
    glDrawArrays(GL_LINES, 0, static_cast<GLsizei>(points.size()));
  }
  glEnable(GL_DEPTH_TEST);
  gl::UseProgram(m_program);
}

void Renderer::draw(Renderable const& renderable, Model const& model, std::vector<Matrix> const& nodes,
                    float distance, bool blended, bool on_ground, std::optional<Color> const& tint)
{
  if (on_ground) { glEnable(GL_POLYGON_OFFSET_FILL); } else { glDisable(GL_POLYGON_OFFSET_FILL); }
  glPolygonOffset(-2, -16);
  gl::BindVertexArray(renderable.array());
  for (auto const& call : renderable.calls()) {
    if (call.blend != blended || model.mesh(call.node, distance) != call.mesh) { continue; }
    gl::UniformMatrix4fv(m_uniforms["model"], 1, GL_FALSE, nodes[call.node].data());
    Color const color = tint.value_or(Color{call.diffuse[0], call.diffuse[1], call.diffuse[2]});
    gl::Uniform4f(m_uniforms["diffuse"], color[0], color[1], color[2], call.diffuse[3]);
    Vec3 const& to_light = m_environment.to_light;
    gl::Uniform4f(m_uniforms["light"], to_light.x, to_light.y, to_light.z, call.lit && !tint ? 1.0f : 0.0f);
    gl::Uniform1i(m_uniforms["additive"], call.additive ? 1 : 0);
    if (call.additive) { glBlendFunc(GL_ONE, GL_ONE); }
    else { glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA); }
    glDepthMask(call.depth_write ? GL_TRUE : GL_FALSE);
    // Wrapped around to keep the precision
    auto const scroll = [&](std::size_t i) { return static_cast<float>(std::fmod(m_time * call.scroll[i], 1.0)); };
    gl::Uniform4f(m_uniforms["scroll"], scroll(0), scroll(1), scroll(2), scroll(3));
    gl::Uniform1i(m_uniforms["combine"], static_cast<int>(call.combine));
    if (call.texture2) {
      gl::ActiveTexture(GL_TEXTURE1);
      glBindTexture(GL_TEXTURE_2D, call.texture2->id);
      gl::ActiveTexture(GL_TEXTURE0);
    }
    glBindTexture(GL_TEXTURE_2D, call.texture.id);
    glDrawElements(GL_TRIANGLES, call.count, GL_UNSIGNED_INT,
                   reinterpret_cast<void const*>(call.offset * sizeof(std::uint32_t)));
  }
}

Renderer::Screen Renderer::create_screen(Image const& frame)
{
  constexpr std::size_t SIZE = Screen::TEXTURE_SIZE;
  std::vector<std::uint8_t> pixels;
  pixels.reserve(SIZE * SIZE * 4);
  for (std::size_t y = 0; y < SIZE; ++y) {
    for (std::size_t x = 0; x < SIZE; ++x) {
      bool const inside = std::min(x, y) >= Screen::BORDER && std::max(x, y) < SIZE - Screen::BORDER;
      std::size_t const source = (y * frame.height / SIZE * frame.width + x * frame.width / SIZE) * 4;
      for (std::size_t i = 0; i < 4; ++i) { pixels.push_back(i == 3 ? 255 : inside ? 0 : frame.rgba[source + i]); }
    }
  }
  Screen result;
  glGenTextures(1, &result.texture.id);
  glBindTexture(GL_TEXTURE_2D, result.texture.id);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, SIZE, SIZE, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
  gl::GenerateMipmap(GL_TEXTURE_2D);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);

  GLint previous = 0;
  glGetIntegerv(GL_FRAMEBUFFER_BINDING, &previous);
  gl::GenFramebuffers(1, &result.framebuffer);
  gl::BindFramebuffer(GL_FRAMEBUFFER, result.framebuffer);
  gl::FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, result.texture.id, 0);
  bool const complete = gl::CheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
  gl::BindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(previous));
  if (!complete) { throw std::runtime_error("cannot render to a texture"); }
  return result;
}

void Renderer::draw_screen(Screen const& screen, std::vector<std::array<float, 2>> const& points, Color const& color)
{
  GLint previous = 0;
  glGetIntegerv(GL_FRAMEBUFFER_BINDING, &previous);
  gl::BindFramebuffer(GL_FRAMEBUFFER, screen.framebuffer);
  constexpr int OFFSET = Screen::BORDER + Screen::MARGIN, INSIDE = Screen::TEXTURE_SIZE - 2 * Screen::BORDER;
  glViewport(OFFSET, OFFSET, Screen::SIZE, Screen::SIZE);
  glScissor(Screen::BORDER, Screen::BORDER, INSIDE, INSIDE);
  glEnable(GL_SCISSOR_TEST);
  glEnable(GL_BLEND);
  glClearColor(0.01f, 0.03f, 0.02f, 1);
  glClear(GL_COLOR_BUFFER_BIT);
  draw_lines(points, color, Screen::SIZE, Screen::SIZE);
  glDisable(GL_SCISSOR_TEST);
  gl::BindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(previous));
  glBindTexture(GL_TEXTURE_2D, screen.texture.id);
  gl::GenerateMipmap(GL_TEXTURE_2D);
}

void Renderer::screenshot(std::string const& filename, int width, int height, std::function<void()> const& function)
{
  std::array<GLuint, 2> renderbuffers{};
  GLuint framebuffer = 0;
  gl::GenFramebuffers(1, &framebuffer);
  gl::BindFramebuffer(GL_FRAMEBUFFER, framebuffer);
  gl::GenRenderbuffers(2, renderbuffers.data());
  gl::BindRenderbuffer(GL_RENDERBUFFER, renderbuffers[0]);
  gl::RenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, width, height);
  gl::FramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, renderbuffers[0]);
  gl::BindRenderbuffer(GL_RENDERBUFFER, renderbuffers[1]);
  gl::RenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, width, height);
  gl::FramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, renderbuffers[1]);
  if (gl::CheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
    throw std::runtime_error("cannot render offscreen");
  }
  function();

  std::size_t const stride = static_cast<std::size_t>(width) * 4;
  std::vector<std::uint8_t> pixels(stride * static_cast<std::size_t>(height));
  glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
  Image image{static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height), false, false, {}};
  for (std::size_t y = static_cast<std::size_t>(height); y-- > 0;) {
    for (std::size_t x = 0; x < stride; ++x) { image.rgba.push_back(x % 4 == 3 ? 255 : pixels[y * stride + x]); }
  }
  write_png(filename, image);
}

} // namespace typhoon
