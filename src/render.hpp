// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <SDL3/SDL.h>
#include <SDL3/SDL_opengl.h>

#include <array>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "model.hpp"

namespace typhoon {

/// Row vectors and row-major, which is the same in memory as what OpenGL
/// expects for column vectors and column-major.
using Matrix = std::array<float, 16>;

Matrix operator*(Matrix const& a, Matrix const& b);
Matrix to_matrix(NodeTransform const& transform);
Matrix perspective(float fov, float aspect, float near, float far);

/// Search the Steam libraries for typhoon.dat, empty if there is none
std::string find_archive();

struct Texture
{
  GLuint id = 0;
  bool blend = false;
};

/// Textures on the GPU, shared between models
class TextureCache
{
public:
  explicit TextureCache(ModelLoader const& loader) : m_loader(loader) {}
  ~TextureCache();
  TextureCache(TextureCache const&) = delete;
  TextureCache& operator=(TextureCache const&) = delete;

  Texture get(std::string const& base, std::string const& name);

private:
  ModelLoader const& m_loader;
  std::map<std::string, Texture> m_textures;
};

/// A model on the GPU
class Renderable
{
public:
  struct Call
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

  Renderable(ModelLoader const& loader, TextureCache& textures, Model const& model);
  ~Renderable();
  Renderable(Renderable const&) = delete;
  Renderable& operator=(Renderable const&) = delete;

  std::vector<Call> const& calls() const { return m_calls; }
  GLuint array() const { return m_array; }

private:
  std::vector<Call> m_calls; ///< opaque ones first
  GLuint m_array = 0;
  std::array<GLuint, 2> m_buffers{};
};

/// Window, OpenGL context and shader
class Renderer
{
public:
  static constexpr std::array<float, 3> SKY{0.42f, 0.52f, 0.62f};

  Renderer(char const* title, int width, int height, bool visible);
  ~Renderer();
  Renderer(Renderer const&) = delete;
  Renderer& operator=(Renderer const&) = delete;

  SDL_Window* window() const { return m_window; }

  /// Clear the screen, fog is the distance in which nothing is visible any
  /// more, 0 for none
  void begin(int width, int height, Matrix const& view_projection, float fog, bool wireframe, bool cull);

  /// Draw either the opaque or the blended parts. The matrices of the nodes
  /// are relative to the camera if there is fog. Use on_ground for flat things
  /// that would otherwise fight with the terrain below them.
  void draw(Renderable const& renderable, Model const& model, std::vector<Matrix> const& nodes,
            float distance, bool blended, bool on_ground = false);

  /// Call the function with a hidden framebuffer and write the result as PNG
  void screenshot(std::string const& filename, int width, int height, std::function<void()> const& function);

private:
  SDL_Window* m_window = nullptr;
  SDL_GLContext m_context = nullptr;
  GLuint m_program = 0;
  std::map<std::string, GLint> m_uniforms;
};

} // namespace typhoon
