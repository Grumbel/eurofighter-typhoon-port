// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <SDL3/SDL.h>
#include <SDL3/SDL_opengl.h>

#include <array>
#include <functional>
#include <map>
#include <memory>
#include <optional>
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

/// Edges of the picture, one meter in front of the camera
struct Frustum
{
  float left, right, bottom, top;
};
Matrix perspective(Frustum const& frustum, float near, float far);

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

  /// From a PNG or BMP file
  Texture get_file(std::string const& filename);

private:
  Texture add(std::string const& key, Image const& image);

  ModelLoader const& m_loader;
  std::map<std::string, Texture> m_textures;
};

/// A model on the GPU
class Renderable
{
public:
  struct Call
  {
    std::string material; ///< name in lower case
    std::size_t node;
    Mesh const* mesh; ///< only drawn if selected by the level of detail
    GLsizei count;
    std::size_t offset;
    std::array<float, 4> diffuse;
    Texture texture;
    std::optional<Texture> texture2; ///< with its own texture coordinates
    Material::Combine combine;
    std::array<float, 4> scroll; ///< per second, for both textures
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
  std::vector<Call>& calls() { return m_calls; } ///< to change colors and textures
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
  using Color = std::array<float, 3>;

  /// A screen in the cockpit, which shows lines. The frame around it comes from
  /// an image.
  struct Screen
  {
    static constexpr int TEXTURE_SIZE = 512;
    static constexpr int BORDER = 86; ///< of the texture, for the frame
    static constexpr int MARGIN = 26; ///< inside of the border, partly hidden by the frame
    static constexpr int SIZE = TEXTURE_SIZE - 2 * (BORDER + MARGIN);
    GLuint framebuffer = 0;
    Texture texture;
  };

  struct Environment
  {
    Color light{1, 1, 1}; ///< white is neutral
    Vec3 to_light{0.37f, 0.74f, -0.56f};
    float ambient = 0.45f;
    Color fog{0.42f, 0.52f, 0.62f}; ///< also the background
    float fog_start = 0, fog_end = 0; ///< distances, no fog if the end is 0
  };

  Renderer(char const* title, int width, int height, bool visible);
  ~Renderer();
  Renderer(Renderer const&) = delete;
  Renderer& operator=(Renderer const&) = delete;

  SDL_Window* window() const { return m_window; }

  /// Time in seconds, for moving textures
  void set_time(double seconds) { m_time = seconds; }

  /// Fill the background with a sky that is as in the horizon mesh of the
  /// game, but reaches everywhere. Call it after begin(). The rows of the
  /// matrix are the directions right, up and forward of the camera.
  /// Everything has the color of the fog if it is not clear.
  void draw_sky(Matrix const& camera, Frustum const& frustum, bool clear);

  /// Clear the screen
  void begin(int width, int height, Matrix const& view_projection, Environment const& environment, bool wireframe, bool cull);

  /// Draw either the opaque or the blended parts. The matrices of the nodes
  /// are relative to the camera if there is fog. Use on_ground for flat things
  /// that would otherwise fight with the terrain below them. A tint replaces
  /// both the color of the material and the light.
  void draw(Renderable const& renderable, Model const& model, std::vector<Matrix> const& nodes,
            float distance, bool blended, bool on_ground = false, std::optional<Color> const& tint = {});

  /// A soft disc that faces the camera or, if both ends differ, a soft streak
  struct Glow
  {
    Vec3 from, to; ///< relative to the camera
    float radius;
    std::array<float, 4> color;
    bool light; ///< adds to the background instead of covering it
    float cloud = 0; ///< other than 0 for uneven edges, each number gives another shape
  };

  /// In the given order. Without depth they are in front of everything.
  void draw_glows(std::vector<Glow> const& glows, Matrix const& view_projection, Vec3 const& right, Vec3 const& up, bool depth);

  /// Everything after this is in front of what was drawn before, with another
  /// projection
  void begin_foreground(Matrix const& view_projection);

  /// Pairs of points in pixels from the top left, on top of everything
  void draw_lines(std::vector<std::array<float, 2>> const& points, Color const& color, int width, int height);

  Screen create_screen(Image const& frame);

  /// Replace the contents, points are in pixels from the top left of the
  /// screen. This has to be done before begin().
  void draw_screen(Screen const& screen, std::vector<std::array<float, 2>> const& points, Color const& color);

  /// Call the function with a hidden framebuffer and write the result as PNG
  void screenshot(std::string const& filename, int width, int height, std::function<void()> const& function);

private:
  SDL_Window* m_window = nullptr;
  SDL_GLContext m_context = nullptr;
  GLuint m_program = 0;
  GLuint m_sky_program = 0;
  GLuint m_sky_array = 0;
  GLuint m_line_program = 0;
  GLuint m_line_array = 0;
  GLuint m_line_buffer = 0;
  GLuint m_glow_program = 0;
  GLuint m_glow_array = 0;
  double m_time = 0;
  Environment m_environment;
  std::map<std::string, GLint> m_uniforms;
};

} // namespace typhoon
