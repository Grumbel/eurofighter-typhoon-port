// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <SDL3/SDL_opengl.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <iostream>
#include <map>
#include <regex>

#include "archive.hpp"
#include "model.hpp"

using namespace typhoon;

namespace {

// OpenGL functions beyond 1.1, which have to be looked up at runtime
#define GL_FUNCTIONS(X) \
  X(PFNGLCREATESHADERPROC, CreateShader) X(PFNGLSHADERSOURCEPROC, ShaderSource) \
  X(PFNGLCOMPILESHADERPROC, CompileShader) X(PFNGLGETSHADERIVPROC, GetShaderiv) \
  X(PFNGLGETSHADERINFOLOGPROC, GetShaderInfoLog) X(PFNGLCREATEPROGRAMPROC, CreateProgram) \
  X(PFNGLATTACHSHADERPROC, AttachShader) X(PFNGLLINKPROGRAMPROC, LinkProgram) \
  X(PFNGLGETPROGRAMIVPROC, GetProgramiv) X(PFNGLUSEPROGRAMPROC, UseProgram) \
  X(PFNGLGETUNIFORMLOCATIONPROC, GetUniformLocation) X(PFNGLUNIFORMMATRIX4FVPROC, UniformMatrix4fv) \
  X(PFNGLUNIFORM4FPROC, Uniform4f) X(PFNGLUNIFORM1IPROC, Uniform1i) \
  X(PFNGLGENVERTEXARRAYSPROC, GenVertexArrays) X(PFNGLBINDVERTEXARRAYPROC, BindVertexArray) \
  X(PFNGLDELETEVERTEXARRAYSPROC, DeleteVertexArrays) X(PFNGLGENBUFFERSPROC, GenBuffers) \
  X(PFNGLBINDBUFFERPROC, BindBuffer) X(PFNGLBUFFERDATAPROC, BufferData) X(PFNGLDELETEBUFFERSPROC, DeleteBuffers) \
  X(PFNGLVERTEXATTRIBPOINTERPROC, VertexAttribPointer) X(PFNGLENABLEVERTEXATTRIBARRAYPROC, EnableVertexAttribArray) \
  X(PFNGLGENERATEMIPMAPPROC, GenerateMipmap) X(PFNGLGENFRAMEBUFFERSPROC, GenFramebuffers) \
  X(PFNGLBINDFRAMEBUFFERPROC, BindFramebuffer) X(PFNGLGENRENDERBUFFERSPROC, GenRenderbuffers) \
  X(PFNGLBINDRENDERBUFFERPROC, BindRenderbuffer) X(PFNGLRENDERBUFFERSTORAGEPROC, RenderbufferStorage) \
  X(PFNGLFRAMEBUFFERRENDERBUFFERPROC, FramebufferRenderbuffer) \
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

/// Row vectors and row-major, which is the same in memory as what OpenGL
/// expects for column vectors and column-major.
using Matrix = std::array<float, 16>;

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

constexpr char const* VERTEX_SHADER = R"(#version 330 core
layout(location = 0) in vec3 position;
layout(location = 1) in vec3 normal;
layout(location = 2) in vec4 color;
layout(location = 3) in vec2 texcoord;
uniform mat4 model;
uniform mat4 view_projection;
out vec3 v_normal;
out vec4 v_color;
out vec2 v_texcoord;
void main()
{
  v_normal = mat3(model) * normal;
  v_color = color;
  v_texcoord = texcoord;
  gl_Position = view_projection * model * vec4(position, 1.0);
}
)";

constexpr char const* FRAGMENT_SHADER = R"(#version 330 core
in vec3 v_normal;
in vec4 v_color;
in vec2 v_texcoord;
uniform sampler2D image;
uniform vec4 diffuse;
uniform vec4 light; // direction, w: 0 to disable lighting
out vec4 fragment;
void main()
{
  vec4 color = texture(image, v_texcoord) * v_color * diffuse;
  if (color.a <= 0.004) { discard; }
  if (light.w > 0.0 && dot(v_normal, v_normal) > 0.0) {
    vec3 n = normalize(v_normal);
    color.rgb *= 0.45 + 0.65 * max(dot(n, light.xyz), 0.0) + 0.1 * n.y;
  }
  fragment = color;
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

struct Texture
{
  GLuint id = 0;
  bool blend = false;
};

struct DrawCall
{
  std::size_t node;
  Mesh const* mesh; ///< only drawn if selected by the level of detail
  GLsizei count;
  std::size_t offset;
  std::array<float, 4> diffuse;
  Texture texture;
  bool lit;
  bool additive;
  bool blend;
  bool depth_write;
};

/// A model on the GPU
class Renderable
{
public:
  Renderable(ModelLoader const& loader, Model const& model)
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
            Material const material = loader.material(model.base, name).value_or(Material{});
            DrawCall call{i, level.mesh.get(), static_cast<GLsizei>(submesh.indices.size()), indices.size(),
                          material.diffuse, {}, material.lit(), material.additive(), false, true};
            call.diffuse[3] = material.alpha();
            call.texture = texture(loader, model.base, material.textures.empty() ? "" : material.textures.front());
            call.blend = call.additive || call.texture.blend || call.diffuse[3] < 1;
            call.depth_write = !call.blend && !(material.flags & Material::FLAG_NO_DEPTH_WRITE);
            for (std::uint16_t const index : submesh.indices) { indices.push_back(base + index); }
            m_calls.push_back(call);
          }
        }
      }
    }
    std::stable_partition(m_calls.begin(), m_calls.end(), [](DrawCall const& call) { return !call.blend; });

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
  }

  ~Renderable()
  {
    for (auto const& [name, texture] : m_textures) { glDeleteTextures(1, &texture.id); }
    gl::DeleteBuffers(2, m_buffers.data());
    gl::DeleteVertexArrays(1, &m_array);
  }

  Renderable(Renderable const&) = delete;
  Renderable& operator=(Renderable const&) = delete;

  std::vector<DrawCall> const& calls() const { return m_calls; }
  GLuint array() const { return m_array; }

private:
  Texture texture(ModelLoader const& loader, std::string const& base, std::string const& name)
  {
    std::string const key = normalize_path(name);
    auto const it = m_textures.find(key);
    if (it != m_textures.end()) { return it->second; }

    Image image{1, 1, false, false, {255, 255, 255, 255}};
    if (!key.empty()) {
      if (auto found = loader.texture(base, key)) { image = std::move(*found); }
      else { std::cerr << "missing texture: " << key << "\n"; }
    }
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

  std::vector<DrawCall> m_calls;
  std::map<std::string, Texture> m_textures;
  GLuint m_array = 0;
  std::array<GLuint, 2> m_buffers{};
};

struct Options
{
  std::string archive;
  std::string names = TYPHOON_NAMES;
  std::string path;
  std::string screenshot;
  std::string animation;
  std::size_t frame = 0;
  float distance = 0;
  float yaw = 215, pitch = 20;
  int width = 1280, height = 800;
};

class Viewer
{
public:
  Viewer(Archive const& archive, Options const& options) :
    m_archive(archive), m_loader(archive), m_yaw(options.yaw), m_pitch(options.pitch)
  {
    // Whole models first, followed by parts that can only be reached from here
    for (std::string const extension : {".hmf", ".dmf", ".fvf"}) {
      for (auto const& [path, hash] : archive.paths()) {
        if (path.ends_with(extension)) { m_paths.push_back(path); }
      }
    }
    if (m_paths.empty()) { throw std::runtime_error("no models found, is the list of names missing?"); }

    if (!SDL_Init(SDL_INIT_VIDEO)) { throw std::runtime_error(SDL_GetError()); }
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
    SDL_WindowFlags const visibility = options.screenshot.empty() ? SDL_WINDOW_RESIZABLE : SDL_WINDOW_HIDDEN;
    m_window = SDL_CreateWindow("typhoonview", options.width, options.height, SDL_WINDOW_OPENGL | visibility);
    if (!m_window) { throw std::runtime_error(SDL_GetError()); }
    m_context = SDL_GL_CreateContext(m_window);
    if (!m_context) { throw std::runtime_error(SDL_GetError()); }
    SDL_GL_SetSwapInterval(1);
    gl::load();

    m_program = gl::CreateProgram();
    gl::AttachShader(m_program, compile(GL_VERTEX_SHADER, VERTEX_SHADER));
    gl::AttachShader(m_program, compile(GL_FRAGMENT_SHADER, FRAGMENT_SHADER));
    gl::LinkProgram(m_program);
    GLint ok = 0;
    gl::GetProgramiv(m_program, GL_LINK_STATUS, &ok);
    if (!ok) { throw std::runtime_error("cannot link shader program"); }

    load(options.path.empty() ? "obj\\aircraft\\typhoon\\hmf\\typhoon.hmf" : normalize_path(options.path));
    m_distance = options.distance;
    if (!options.animation.empty()) {
      auto const it = std::find_if(m_animations.begin(), m_animations.end(), [&](auto const& a) { return a.name == options.animation; });
      if (it == m_animations.end()) { throw std::runtime_error("animation not found: " + options.animation); }
      m_animation = it - m_animations.begin();
      m_frame = static_cast<double>(options.frame);
    }
  }

  ~Viewer()
  {
    m_renderable.reset();
    SDL_GL_DestroyContext(m_context);
    SDL_DestroyWindow(m_window);
    SDL_Quit();
  }

  Viewer(Viewer const&) = delete;
  Viewer& operator=(Viewer const&) = delete;

  void run()
  {
    Uint64 last = SDL_GetTicks();
    while (!m_quit) {
      for (SDL_Event event; SDL_PollEvent(&event);) { handle(event); }
      Uint64 const now = SDL_GetTicks();
      // The game uses 10 frames per second for vehicles, cutscenes have their
      // own setting, which is 30 for most of them
      double const speed = m_model.path.starts_with("scenes\\") ? 0.03 : 0.01;
      if (!m_paused) { m_frame += static_cast<double>(now - last) * speed; }
      last = now;
      int width = 0, height = 0;
      SDL_GetWindowSizeInPixels(m_window, &width, &height);
      draw(width, height);
      SDL_GL_SwapWindow(m_window);
    }
  }

  void screenshot(std::string const& filename, int width, int height)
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
    draw(width, height);

    std::size_t const stride = static_cast<std::size_t>(width) * 4;
    std::vector<std::uint8_t> pixels(stride * static_cast<std::size_t>(height));
    glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
    Image image{static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height), false, false, {}};
    for (std::size_t y = static_cast<std::size_t>(height); y-- > 0;) {
      for (std::size_t x = 0; x < stride; ++x) { image.rgba.push_back(x % 4 == 3 ? 255 : pixels[y * stride + x]); }
    }
    write_png(filename, image);
  }

private:
  void load(std::string const& path)
  {
    Model model = m_loader.load(path);
    m_renderable.reset();
    m_model = std::move(model);
    m_renderable = std::make_unique<Renderable>(m_loader, m_model);
    m_animations = m_loader.animations(m_model);
    m_animation = -1;
    m_frame = 0;
    m_distance = 0;
    auto const it = std::find(m_paths.begin(), m_paths.end(), m_model.path);
    if (it != m_paths.end()) { m_index = static_cast<std::size_t>(it - m_paths.begin()); }
    for (auto const& file : m_model.missing) { std::cerr << "missing: " << file << "\n"; }
    reset_view();
    update_title();
  }

  void step(std::ptrdiff_t offset)
  {
    auto const count = static_cast<std::ptrdiff_t>(m_paths.size());
    auto const index = ((static_cast<std::ptrdiff_t>(m_index) + offset) % count + count) % count;
    m_index = static_cast<std::size_t>(index);
    try {
      load(m_paths[m_index]);
    } catch (std::exception const& error) {
      std::cerr << m_paths[m_index] << ": " << error.what() << "\n";
    }
  }

  void reset_view()
  {
    Vec3 low{1e9f, 1e9f, 1e9f}, high{-1e9f, -1e9f, -1e9f};
    auto const transforms = pose(m_model, nullptr, 0);
    for (std::size_t i = 0; i < m_model.nodes.size(); ++i) {
      Mesh const* mesh = m_model.mesh(i, 0);
      if (!mesh) { continue; }
      for (auto const& buffer : mesh->buffers) {
        for (auto const& vertex : buffer.vertices) {
          Vec3 const p = transforms[i].apply(vertex.position);
          low = {std::min(low.x, p.x), std::min(low.y, p.y), std::min(low.z, p.z)};
          high = {std::max(high.x, p.x), std::max(high.y, p.y), std::max(high.z, p.z)};
        }
      }
    }
    if (low.x > high.x) { low = high = {}; }
    m_center = {(low.x + high.x) / 2, (low.y + high.y) / 2, (low.z + high.z) / 2};
    m_radius = std::max(1.0f, std::hypot(high.x - low.x, high.y - low.y, high.z - low.z) / 2);
    m_zoom = 2.4f;
  }

  void update_title()
  {
    std::size_t triangles = 0;
    for (std::size_t i = 0; i < m_model.nodes.size(); ++i) {
      if (Mesh const* mesh = m_model.mesh(i, m_distance)) { triangles += mesh->triangle_count(); }
    }
    std::string const title = std::format("{} [{}/{}] - {} triangles from {} m - {}", m_model.path, m_index + 1, m_paths.size(),
      triangles, m_distance, m_animation < 0 ? std::format("{} animations", m_animations.size())
                                             : m_animations[static_cast<std::size_t>(m_animation)].name);
    SDL_SetWindowTitle(m_window, title.c_str());
  }

  void handle(SDL_Event const& event)
  {
    if (event.type == SDL_EVENT_QUIT) {
      m_quit = true;
    } else if (event.type == SDL_EVENT_MOUSE_MOTION && (event.motion.state & SDL_BUTTON_LMASK)) {
      m_yaw += event.motion.xrel * 0.4f;
      m_pitch = std::clamp(m_pitch + event.motion.yrel * 0.4f, -89.0f, 89.0f);
    } else if (event.type == SDL_EVENT_MOUSE_MOTION && (event.motion.state & SDL_BUTTON_RMASK)) {
      float const scale = m_radius * m_zoom * 0.0012f, yaw = m_yaw * SDL_PI_F / 180;
      m_center.x -= std::cos(yaw) * event.motion.xrel * scale;
      m_center.z += std::sin(yaw) * event.motion.xrel * scale;
      m_center.y += event.motion.yrel * scale;
    } else if (event.type == SDL_EVENT_MOUSE_WHEEL) {
      m_zoom = std::clamp(m_zoom * std::pow(0.9f, event.wheel.y), 0.05f, 50.0f);
    } else if (event.type == SDL_EVENT_KEY_DOWN) {
      bool const shift = (event.key.mod & SDL_KMOD_SHIFT) != 0;
      switch (event.key.key) {
        case SDLK_ESCAPE: case SDLK_Q: m_quit = true; break;
        case SDLK_RIGHT: step(1); break;
        case SDLK_LEFT: step(-1); break;
        case SDLK_PAGEDOWN: step(20); break;
        case SDLK_PAGEUP: step(-20); break;
        case SDLK_A: step_animation(shift ? -1 : 1); break;
        case SDLK_L: step_distance(shift); break;
        case SDLK_SPACE: m_paused = !m_paused; break;
        case SDLK_W: m_wireframe = !m_wireframe; break;
        case SDLK_C: m_cull = !m_cull; break;
        case SDLK_R: reset_view(); break;
        default: break;
      }
      update_title();
    }
  }

  void step_animation(int offset)
  {
    auto const count = static_cast<std::ptrdiff_t>(m_animations.size()) + 1;
    m_animation = (m_animation + 1 + offset + count) % count - 1;
    m_frame = 0;
  }

  void step_distance(bool back)
  {
    auto const distances = m_model.distances();
    auto it = std::find(distances.begin(), distances.end(), m_distance);
    if (back) { it = it == distances.begin() ? distances.end() - 1 : it - 1; }
    else if (it == distances.end() || ++it == distances.end()) { it = distances.begin(); }
    m_distance = *it;
  }

  void draw(int width, int height)
  {
    glViewport(0, 0, width, height);
    glDepthMask(GL_TRUE);
    glClearColor(0.42f, 0.52f, 0.62f, 1);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glEnable(GL_DEPTH_TEST);
    glEnable(GL_BLEND);
    glPolygonMode(GL_FRONT_AND_BACK, m_wireframe ? GL_LINE : GL_FILL);
    // Same as Direct3D: front faces are clockwise
    glFrontFace(GL_CW);
    if (m_cull) { glEnable(GL_CULL_FACE); } else { glDisable(GL_CULL_FACE); }

    float const yaw = m_yaw * SDL_PI_F / 180, pitch = m_pitch * SDL_PI_F / 180;
    float const cy = std::cos(yaw), sy = std::sin(yaw), cp = std::cos(pitch), sp = std::sin(pitch);
    // Columns are the axes of the camera: right, up, forward
    Matrix const translate{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, -m_center.x, -m_center.y, -m_center.z, 1};
    float const distance = m_radius * m_zoom;
    Matrix const rotate{cy, sy * sp, sy * cp, 0, 0, cp, -sp, 0, -sy, cy * sp, cy * cp, 0, 0, 0, distance, 1};
    float const aspect = static_cast<float>(width) / static_cast<float>(std::max(height, 1));
    Matrix const view_projection = translate * rotate *
      perspective(SDL_PI_F / 4, aspect, std::max(distance - 1.5f * m_radius, distance * 0.01f), distance + 1.5f * m_radius);

    gl::UseProgram(m_program);
    auto const uniform = [&](char const* name) { return gl::GetUniformLocation(m_program, name); };
    gl::UniformMatrix4fv(uniform("view_projection"), 1, GL_FALSE, view_projection.data());
    gl::Uniform1i(uniform("image"), 0);

    std::vector<Matrix> matrices;
    Animation const* animation = m_animation < 0 ? nullptr : &m_animations[static_cast<std::size_t>(m_animation)];
    std::size_t length = 1;
    if (animation) {
      for (auto const& track : animation->tracks) { length = std::max(length, track.frames.size()); }
    }
    for (auto const& transform : pose(m_model, animation, static_cast<std::size_t>(m_frame) % length)) {
      matrices.push_back(to_matrix(transform));
    }

    gl::BindVertexArray(m_renderable->array());
    for (auto const& call : m_renderable->calls()) {
      if (m_model.mesh(call.node, m_distance) != call.mesh) { continue; }
      gl::UniformMatrix4fv(uniform("model"), 1, GL_FALSE, matrices[call.node].data());
      gl::Uniform4f(uniform("diffuse"), call.diffuse[0], call.diffuse[1], call.diffuse[2], call.diffuse[3]);
      gl::Uniform4f(uniform("light"), 0.37f, 0.74f, -0.56f, call.lit ? 1.0f : 0.0f);
      if (call.additive) { glBlendFunc(GL_ONE, GL_ONE); }
      else { glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA); }
      glDepthMask(call.depth_write ? GL_TRUE : GL_FALSE);
      glBindTexture(GL_TEXTURE_2D, call.texture.id);
      glDrawElements(GL_TRIANGLES, call.count, GL_UNSIGNED_INT,
                     reinterpret_cast<void const*>(call.offset * sizeof(std::uint32_t)));
    }
  }

  Archive const& m_archive;
  ModelLoader m_loader;
  std::vector<std::string> m_paths;
  std::size_t m_index = 0;

  SDL_Window* m_window = nullptr;
  SDL_GLContext m_context = nullptr;
  GLuint m_program = 0;

  Model m_model;
  std::unique_ptr<Renderable> m_renderable;
  std::vector<Animation> m_animations;
  std::ptrdiff_t m_animation = -1;
  double m_frame = 0;
  float m_distance = 0; ///< for the level of detail, in meters

  Vec3 m_center;
  float m_radius = 1, m_zoom = 1, m_yaw, m_pitch;
  bool m_paused = false, m_wireframe = false, m_cull = true, m_quit = false;
};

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

void usage()
{
  std::cout <<
    "Usage: typhoonview [OPTION]... [PATH]\n"
    "\n"
    "Show a .hmf, .dmf or .fvf model from typhoon.dat, use 'typhoondat list' to\n"
    "find out about their paths.\n"
    "\n"
    "  --archive FILE       typhoon.dat (default: search Steam libraries)\n"
    "  --names FILE         List of known paths (default: " TYPHOON_NAMES ")\n"
    "  --distance METERS    Level of detail (default: 0, the best one)\n"
    "  --animation NAME     Play an animation, e.g. x_wheels.ani\n"
    "  --frame N            Start with this frame of the animation\n"
    "  --yaw, --pitch DEG   Camera angles\n"
    "  --size WxH           Window size (default: 1280x800)\n"
    "  --screenshot FILE    Write a PNG and exit\n"
    "\n"
    "Left/Right     Previous/next model      Page Up/Down   Skip 20 models\n"
    "Left drag      Rotate                   Right drag     Move\n"
    "Wheel          Zoom                     R              Reset view\n"
    "A, Shift+A     Next/previous animation  Space          Pause animation\n"
    "L, Shift+L     Level of detail          W              Wireframe\n"
    "C              Back faces               Q, Escape      Quit\n";
}

int run(std::vector<std::string> const& args)
{
  Options options;
  for (std::size_t i = 0; i < args.size(); ++i) {
    auto const value = [&] {
      if (i + 1 >= args.size()) { throw std::runtime_error(args[i] + " needs an argument"); }
      return args[++i];
    };
    std::string const& arg = args[i];
    if (arg == "--help" || arg == "-h") { usage(); return 0; }
    else if (arg == "--archive") { options.archive = value(); }
    else if (arg == "--names") { options.names = value(); }
    else if (arg == "--distance") { options.distance = std::stof(value()); }
    else if (arg == "--animation") { options.animation = value(); }
    else if (arg == "--frame") { options.frame = std::stoul(value()); }
    else if (arg == "--yaw") { options.yaw = std::stof(value()); }
    else if (arg == "--pitch") { options.pitch = std::stof(value()); }
    else if (arg == "--screenshot") { options.screenshot = value(); }
    else if (arg == "--size") {
      std::string const size = value();
      if (std::sscanf(size.c_str(), "%dx%d", &options.width, &options.height) != 2 ||
          options.width < 1 || options.height < 1) { throw std::runtime_error("invalid size " + size); }
    }
    else if (arg.starts_with("-")) { throw std::runtime_error("unknown option " + arg); }
    else { options.path = arg; }
  }
  if (options.archive.empty()) { options.archive = find_archive(); }
  if (options.archive.empty()) { throw std::runtime_error("typhoon.dat not found, use --archive"); }

  Archive archive{std::filesystem::path(options.archive)};
  archive.add_paths(std::filesystem::path(options.names));
  Viewer viewer(archive, options);
  if (options.screenshot.empty()) { viewer.run(); }
  else { viewer.screenshot(options.screenshot, options.width, options.height); }
  return 0;
}

} // namespace

int main(int argc, char** argv)
{
  try {
    return run({argv + 1, argv + argc});
  } catch (std::exception const& error) {
    std::cerr << "typhoonview: " << error.what() << "\n";
    return 1;
  }
}
