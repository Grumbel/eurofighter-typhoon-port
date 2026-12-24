// SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "headset.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <format>
#include <stdexcept>
#include <vector>

#include "vr_math.hpp"

#ifdef TYPHOON_OPENXR
// Only the types of the graphics bindings, to do without the headers of X11,
// GLX and EGL
struct _XDisplay;
using Display = _XDisplay;
using GLXFBConfig = struct __GLXFBConfigRec*;
using GLXDrawable = unsigned long;
using GLXContext = struct __GLXcontextRec*;
using EGLDisplay = void*;
using EGLConfig = void*;
using EGLContext = void*;
using EGLenum = unsigned int;
#define XR_USE_PLATFORM_XLIB
#define XR_USE_PLATFORM_EGL
#define XR_USE_GRAPHICS_API_OPENGL
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>

#include <dlfcn.h>
#endif

namespace typhoon {

namespace {

#define GL_FUNCTIONS(X) \
  X(PFNGLGENFRAMEBUFFERSPROC, GenFramebuffers) X(PFNGLBINDFRAMEBUFFERPROC, BindFramebuffer) \
  X(PFNGLGENRENDERBUFFERSPROC, GenRenderbuffers) X(PFNGLBINDRENDERBUFFERPROC, BindRenderbuffer) \
  X(PFNGLRENDERBUFFERSTORAGEMULTISAMPLEPROC, RenderbufferStorageMultisample) \
  X(PFNGLFRAMEBUFFERRENDERBUFFERPROC, FramebufferRenderbuffer) \
  X(PFNGLFRAMEBUFFERTEXTURE2DPROC, FramebufferTexture2D) X(PFNGLBLITFRAMEBUFFERPROC, BlitFramebuffer) \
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

constexpr int SIMULATED_SIZE = 1024;

struct Picture
{
  int width = 0, height = 0;
  GLuint drawing = 0;  ///< framebuffer with multisampling
  GLuint finished = 0; ///< framebuffer without
};

Picture make_picture(int width, int height)
{
  Picture result{width, height};
  std::array<GLuint, 3> buffers{};
  gl::GenRenderbuffers(3, buffers.data());
  GLint samples = 0;
  glGetIntegerv(GL_MAX_SAMPLES, &samples);
  auto const attach = [&](std::size_t index, int count, GLenum format, GLenum attachment) {
    gl::BindRenderbuffer(GL_RENDERBUFFER, buffers[index]);
    gl::RenderbufferStorageMultisample(GL_RENDERBUFFER, count, format, width, height);
    gl::FramebufferRenderbuffer(GL_FRAMEBUFFER, attachment, GL_RENDERBUFFER, buffers[index]);
  };
  auto const check = [] {
    if (gl::CheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) { throw std::runtime_error("cannot draw for the headset"); }
  };
  GLint previous = 0;
  glGetIntegerv(GL_FRAMEBUFFER_BINDING, &previous);
  gl::GenFramebuffers(1, &result.drawing);
  gl::BindFramebuffer(GL_FRAMEBUFFER, result.drawing);
  attach(0, std::min(samples, 4), GL_RGBA8, GL_COLOR_ATTACHMENT0);
  attach(1, std::min(samples, 4), GL_DEPTH_COMPONENT24, GL_DEPTH_ATTACHMENT);
  check();
  gl::GenFramebuffers(1, &result.finished);
  gl::BindFramebuffer(GL_FRAMEBUFFER, result.finished);
  attach(2, 0, GL_RGBA8, GL_COLOR_ATTACHMENT0);
  check();
  gl::BindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(previous));
  return result;
}

#ifdef TYPHOON_OPENXR

/// From the library that has made the current context. SDL loads it on its own,
/// so it does not have to be among the symbols of the program.
template<typename Function>
Function find_function(char const* name)
{
  void* symbol = dlsym(RTLD_DEFAULT, name);
  for (char const* library : {"libGLX.so.0", "libGL.so.1", "libEGL.so.1"}) {
    if (symbol) { break; }
    if (void* handle = dlopen(library, RTLD_LAZY | RTLD_NOLOAD)) { symbol = dlsym(handle, name); }
  }
  return reinterpret_cast<Function>(symbol);
}

std::optional<XrGraphicsBindingOpenGLXlibKHR> current_glx()
{
  auto const get_context = find_function<GLXContext (*)()>("glXGetCurrentContext");
  auto const get_display = find_function<Display* (*)()>("glXGetCurrentDisplay");
  auto const get_drawable = find_function<GLXDrawable (*)()>("glXGetCurrentDrawable");
  if (!get_context || !get_display || !get_drawable || !get_context()) { return std::nullopt; }
  XrGraphicsBindingOpenGLXlibKHR result{XR_TYPE_GRAPHICS_BINDING_OPENGL_XLIB_KHR};
  result.glxContext = get_context();
  result.xDisplay = get_display();
  result.glxDrawable = get_drawable();
  // Configuration of the context and its visual
  auto const query = find_function<int (*)(Display*, GLXContext, int, int*)>("glXQueryContext");
  auto const choose = find_function<GLXFBConfig* (*)(Display*, int, int const*, int*)>("glXChooseFBConfig");
  auto const get_visual = find_function<void* (*)(Display*, GLXFBConfig)>("glXGetVisualFromFBConfig");
  constexpr int FBCONFIG_ID = 0x8013, SCREEN = 0x800c;
  int id = 0, screen = 0, count = 0;
  if (query && choose && get_visual && query(result.xDisplay, result.glxContext, FBCONFIG_ID, &id) == 0
      && query(result.xDisplay, result.glxContext, SCREEN, &screen) == 0) {
    std::array<int, 3> const attributes{FBCONFIG_ID, id, 0};
    GLXFBConfig const* const configs = choose(result.xDisplay, screen, attributes.data(), &count);
    if (configs && count > 0) {
      result.glxFBConfig = configs[0];
      // XVisualInfo starts with a pointer and the ID
      if (void* const visual = get_visual(result.xDisplay, configs[0])) {
        result.visualid = static_cast<std::uint32_t>(static_cast<unsigned long*>(visual)[1]);
      }
    }
  }
  return result;
}

std::optional<XrGraphicsBindingEGLMNDX> current_egl()
{
  auto const get_context = find_function<EGLContext (*)()>("eglGetCurrentContext");
  auto const get_display = find_function<EGLDisplay (*)()>("eglGetCurrentDisplay");
  auto const get_address = find_function<PFN_xrEglGetProcAddressMNDX>("eglGetProcAddress");
  if (!get_context || !get_display || !get_address || !get_context()) { return std::nullopt; }
  XrGraphicsBindingEGLMNDX result{XR_TYPE_GRAPHICS_BINDING_EGL_MNDX};
  result.context = get_context();
  result.display = get_display();
  result.getProcAddress = get_address;
  auto const query = find_function<unsigned (*)(EGLDisplay, EGLContext, int, int*)>("eglQueryContext");
  auto const choose = find_function<unsigned (*)(EGLDisplay, int const*, EGLConfig*, int, int*)>("eglChooseConfig");
  constexpr int CONFIG_ID = 0x3028, NONE = 0x3038;
  int id = 0, count = 0;
  if (query && choose && query(result.display, result.context, CONFIG_ID, &id)) {
    std::array<int, 3> const attributes{CONFIG_ID, id, NONE};
    choose(result.display, attributes.data(), &result.config, 1, &count);
  }
  return result;
}

#endif

} // namespace

struct Headset::Implementation
{
  std::string description;
  std::array<Eye, 2> eyes;
  std::array<Picture, 2> pictures;
  bool simulated = false;
  GLint previous = 0; ///< framebuffer to go back to

  Attitude seat; ///< only turned around the vertical axis
  Vector origin;
  bool recenter = false;
  bool exit = false;

#ifdef TYPHOON_OPENXR
  XrInstance instance = XR_NULL_HANDLE;
  XrSystemId system = XR_NULL_SYSTEM_ID;
  XrSession session = XR_NULL_HANDLE;
  XrSpace space = XR_NULL_HANDLE;
  XrEnvironmentBlendMode blend = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
  std::array<XrView, 2> views{{{XR_TYPE_VIEW}, {XR_TYPE_VIEW}}};
  std::array<XrSwapchain, 2> swapchains{};
  std::array<std::vector<XrSwapchainImageOpenGLKHR>, 2> images;
  GLuint image_framebuffer = 0;
  XrTime time = 0;
  bool running = false, in_frame = false;

  void check(XrResult result, char const* what) const
  {
    if (XR_SUCCEEDED(result)) { return; }
    std::array<char, XR_MAX_RESULT_STRING_SIZE> name{};
    if (!instance || XR_FAILED(xrResultToString(instance, result, name.data()))) {
      throw std::runtime_error(std::format("OpenXR: {}: error {}", what, static_cast<int>(result)));
    }
    throw std::runtime_error(std::format("OpenXR: {}: {}", what, name.data()));
  }

  void open();
  void create_swapchains(std::array<XrViewConfigurationView, 2> const& sizes);
  void poll();
  void end(bool with_pictures);

  ~Implementation()
  {
    if (session) { xrDestroySession(session); }
    if (instance) { xrDestroyInstance(instance); }
  }
#endif
};

#ifdef TYPHOON_OPENXR

void Headset::Implementation::open()
{
  auto const glx = current_glx();
  auto const egl = glx ? std::nullopt : current_egl();
  if (!glx && !egl) { throw std::runtime_error("OpenXR needs a window with GLX or EGL"); }

  // The runtime of SteamVR needs these, but only searches the usual directories,
  // which do not exist on NixOS. It finds them by name if they are loaded
  // already, and the package has them in the search path of this program.
  // Without the last one xrCreateInstance() just says "runtime failure".
  for (char const* library : {"libuuid.so.1", "libGL.so.1", "libEGL.so.1", "libvulkan.so.1"}) { dlopen(library, RTLD_NOW | RTLD_GLOBAL); }

  std::uint32_t count = 0;
  if (XR_FAILED(xrEnumerateInstanceExtensionProperties(nullptr, 0, &count, nullptr))) {
    throw std::runtime_error("no OpenXR runtime found, start SteamVR, Monado or WiVRn or set XR_RUNTIME_JSON");
  }
  std::vector<XrExtensionProperties> extensions(count, {XR_TYPE_EXTENSION_PROPERTIES});
  check(xrEnumerateInstanceExtensionProperties(nullptr, count, &count, extensions.data()), "extensions");
  std::vector<char const*> names{XR_KHR_OPENGL_ENABLE_EXTENSION_NAME};
  if (egl) { names.push_back(XR_MNDX_EGL_ENABLE_EXTENSION_NAME); }
  for (char const* name : names) {
    if (std::none_of(extensions.begin(), extensions.end(), [&](auto const& e) { return std::strcmp(e.extensionName, name) == 0; })) {
      throw std::runtime_error(std::format("the OpenXR runtime does not support {}{}", name, egl ? ", try SDL_VIDEODRIVER=x11" : ""));
    }
  }

  XrInstanceCreateInfo create{XR_TYPE_INSTANCE_CREATE_INFO};
  std::strncpy(create.applicationInfo.applicationName, "Eurofighter Typhoon", XR_MAX_APPLICATION_NAME_SIZE - 1);
  create.applicationInfo.applicationVersion = 1;
  create.applicationInfo.apiVersion = XR_API_VERSION_1_0;
  create.enabledExtensionCount = static_cast<std::uint32_t>(names.size());
  create.enabledExtensionNames = names.data();
  XrResult const created = xrCreateInstance(&create, &instance);
  if (created == XR_ERROR_RUNTIME_FAILURE) {
    throw std::runtime_error("the OpenXR runtime does not start, is it running? SteamVR writes the reason to logs/xrclient_typhoonfly.txt of Steam");
  }
  check(created, "xrCreateInstance");
  XrInstanceProperties properties{XR_TYPE_INSTANCE_PROPERTIES};
  check(xrGetInstanceProperties(instance, &properties), "xrGetInstanceProperties");

  XrSystemGetInfo get{XR_TYPE_SYSTEM_GET_INFO};
  get.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
  XrResult const found = xrGetSystem(instance, &get, &system);
  if (found == XR_ERROR_FORM_FACTOR_UNAVAILABLE) { throw std::runtime_error(std::format("no headset is connected to {}", properties.runtimeName)); }
  check(found, "xrGetSystem");
  XrSystemProperties headset{XR_TYPE_SYSTEM_PROPERTIES};
  check(xrGetSystemProperties(instance, system, &headset), "xrGetSystemProperties");

  // It is an error not to ask
  PFN_xrGetOpenGLGraphicsRequirementsKHR get_requirements = nullptr;
  check(xrGetInstanceProcAddr(instance, "xrGetOpenGLGraphicsRequirementsKHR", reinterpret_cast<PFN_xrVoidFunction*>(&get_requirements)),
        "xrGetOpenGLGraphicsRequirementsKHR");
  XrGraphicsRequirementsOpenGLKHR requirements{XR_TYPE_GRAPHICS_REQUIREMENTS_OPENGL_KHR};
  check(get_requirements(instance, system, &requirements), "xrGetOpenGLGraphicsRequirementsKHR");

  constexpr auto STEREO = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
  std::array<XrViewConfigurationView, 2> sizes{{{XR_TYPE_VIEW_CONFIGURATION_VIEW}, {XR_TYPE_VIEW_CONFIGURATION_VIEW}}};
  check(xrEnumerateViewConfigurationViews(instance, system, STEREO, 2, &count, sizes.data()), "xrEnumerateViewConfigurationViews");
  check(xrEnumerateEnvironmentBlendModes(instance, system, STEREO, 0, &count, nullptr), "xrEnumerateEnvironmentBlendModes");
  std::vector<XrEnvironmentBlendMode> modes(count);
  check(xrEnumerateEnvironmentBlendModes(instance, system, STEREO, count, &count, modes.data()), "xrEnumerateEnvironmentBlendModes");
  if (!modes.empty()) { blend = modes.front(); }

  XrSessionCreateInfo session_create{XR_TYPE_SESSION_CREATE_INFO};
  session_create.next = glx ? static_cast<void const*>(&*glx) : &*egl;
  session_create.systemId = system;
  check(xrCreateSession(instance, &session_create, &session), "xrCreateSession");

  XrReferenceSpaceCreateInfo space_create{XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
  space_create.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL;
  space_create.poseInReferenceSpace.orientation.w = 1;
  check(xrCreateReferenceSpace(session, &space_create, &space), "xrCreateReferenceSpace");

  create_swapchains(sizes);
  description = std::format("{}, {}, {}x{} per eye, {}", properties.runtimeName, headset.systemName, pictures[0].width, pictures[0].height, glx ? "GLX" : "EGL");
}

void Headset::Implementation::create_swapchains(std::array<XrViewConfigurationView, 2> const& sizes)
{
  std::uint32_t count = 0;
  check(xrEnumerateSwapchainFormats(session, 0, &count, nullptr), "xrEnumerateSwapchainFormats");
  std::vector<std::int64_t> formats(count);
  check(xrEnumerateSwapchainFormats(session, count, &count, formats.data()), "xrEnumerateSwapchainFormats");
  // Colors are meant to be shown as they are, which is what sRGB does as long
  // as nothing converts them when they are copied
  if (std::find(formats.begin(), formats.end(), GL_SRGB8_ALPHA8) == formats.end()) { throw std::runtime_error("the OpenXR runtime does not support sRGB"); }

  gl::GenFramebuffers(1, &image_framebuffer);
  for (std::size_t i = 0; i < 2; ++i) {
    XrSwapchainCreateInfo create{XR_TYPE_SWAPCHAIN_CREATE_INFO};
    create.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT;
    create.format = GL_SRGB8_ALPHA8;
    create.sampleCount = 1;
    create.width = sizes[i].recommendedImageRectWidth;
    create.height = sizes[i].recommendedImageRectHeight;
    create.faceCount = 1;
    create.arraySize = 1;
    create.mipCount = 1;
    check(xrCreateSwapchain(session, &create, &swapchains[i]), "xrCreateSwapchain");
    check(xrEnumerateSwapchainImages(swapchains[i], 0, &count, nullptr), "xrEnumerateSwapchainImages");
    images[i].assign(count, {XR_TYPE_SWAPCHAIN_IMAGE_OPENGL_KHR});
    check(xrEnumerateSwapchainImages(swapchains[i], count, &count, reinterpret_cast<XrSwapchainImageBaseHeader*>(images[i].data())), "xrEnumerateSwapchainImages");
    pictures[i] = make_picture(static_cast<int>(create.width), static_cast<int>(create.height));
  }
}

void Headset::Implementation::poll()
{
  for (XrEventDataBuffer event{XR_TYPE_EVENT_DATA_BUFFER}; xrPollEvent(instance, &event) == XR_SUCCESS; event = {XR_TYPE_EVENT_DATA_BUFFER}) {
    switch (event.type) {
      case XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED:
        switch (reinterpret_cast<XrEventDataSessionStateChanged const&>(event).state) {
          case XR_SESSION_STATE_READY: {
            XrSessionBeginInfo begin{XR_TYPE_SESSION_BEGIN_INFO};
            begin.primaryViewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
            running = XR_SUCCEEDED(xrBeginSession(session, &begin));
            break;
          }
          case XR_SESSION_STATE_STOPPING:
            running = false;
            xrEndSession(session);
            break;
          case XR_SESSION_STATE_EXITING: case XR_SESSION_STATE_LOSS_PENDING:
            running = false;
            exit = true;
            break;
          default: break;
        }
        break;
      case XR_TYPE_EVENT_DATA_INSTANCE_LOSS_PENDING:
        running = false;
        exit = true;
        break;
      case XR_TYPE_EVENT_DATA_REFERENCE_SPACE_CHANGE_PENDING:
        // Recentered with the menu of the runtime
        seat = {};
        origin = {};
        break;
      default: break;
    }
  }
}

void Headset::Implementation::end(bool with_pictures)
{
  if (!in_frame) { return; }
  in_frame = false;
  std::array<XrCompositionLayerProjectionView, 2> projections{};
  for (std::size_t i = 0; i < 2; ++i) {
    projections[i].type = XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW;
    projections[i].pose = views[i].pose;
    projections[i].fov = views[i].fov;
    projections[i].subImage.swapchain = swapchains[i];
    projections[i].subImage.imageRect.extent = {pictures[i].width, pictures[i].height};
  }
  XrCompositionLayerProjection layer{XR_TYPE_COMPOSITION_LAYER_PROJECTION};
  layer.space = space;
  layer.viewCount = 2;
  layer.views = projections.data();
  auto const* const header = reinterpret_cast<XrCompositionLayerBaseHeader const*>(&layer);
  XrFrameEndInfo info{XR_TYPE_FRAME_END_INFO};
  info.displayTime = time;
  info.environmentBlendMode = blend;
  info.layerCount = with_pictures ? 1 : 0;
  info.layers = with_pictures ? &header : nullptr;
  xrEndFrame(session, &info);
}

#endif

Headset::Headset(std::optional<Pose> const& simulated) : m(std::make_unique<Implementation>())
{
  gl::load();
  if (simulated) {
    m->simulated = true;
    m->description = "simulated";
    auto const [yaw, pitch, roll] = *simulated;
    constexpr double DEGREE = SDL_PI_D / 180;
    for (std::size_t i = 0; i < 2; ++i) {
      m->pictures[i] = make_picture(SIMULATED_SIZE, SIMULATED_SIZE);
      Eye& eye = m->eyes[i];
      eye.attitude = Attitude::from_angles(yaw * DEGREE, pitch * DEGREE);
      eye.attitude.rotate(0, roll * DEGREE, 0);
      eye.position = eye.attitude.right * (i == 0 ? -0.032 : 0.032);
      // Wider towards the outside, as real ones
      eye.frustum = i == 0 ? Frustum{-1.2f, 0.9f, -1.1f, 1} : Frustum{-0.9f, 1.2f, -1.1f, 1};
    }
  } else {
#ifdef TYPHOON_OPENXR
    m->open();
#else
    throw std::runtime_error("built without OpenXR");
#endif
  }
  for (std::size_t i = 0; i < 2; ++i) {
    m->eyes[i].width = m->pictures[i].width;
    m->eyes[i].height = m->pictures[i].height;
  }
}

Headset::~Headset() = default;

std::string const& Headset::description() const { return m->description; }
std::array<Headset::Eye, 2> const& Headset::eyes() const { return m->eyes; }
void Headset::recenter() { m->recenter = true; }
bool Headset::exit_requested() const { return m->exit; }

Headset::Step Headset::begin_frame()
{
  if (m->simulated) { return Step::render; }
#ifdef TYPHOON_OPENXR
  m->poll();
  if (!m->running) { return Step::idle; }
  XrFrameWaitInfo wait{XR_TYPE_FRAME_WAIT_INFO};
  XrFrameState state{XR_TYPE_FRAME_STATE};
  XrFrameBeginInfo begin{XR_TYPE_FRAME_BEGIN_INFO};
  if (XR_FAILED(xrWaitFrame(m->session, &wait, &state)) || XR_FAILED(xrBeginFrame(m->session, &begin))) { return Step::idle; }
  m->in_frame = true;
  m->time = state.predictedDisplayTime;

  XrViewLocateInfo locate{XR_TYPE_VIEW_LOCATE_INFO};
  locate.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
  locate.displayTime = m->time;
  locate.space = m->space;
  XrViewState view{XR_TYPE_VIEW_STATE};
  std::uint32_t count = 0;
  if (!state.shouldRender || XR_FAILED(xrLocateViews(m->session, &locate, &view, 2, &count, m->views.data())) || count != 2
      || !(view.viewStateFlags & XR_VIEW_STATE_ORIENTATION_VALID_BIT)) {
    m->end(false);
    return Step::skip;
  }

  std::array<Vector, 2> positions;
  std::array<Attitude, 2> attitudes;
  for (std::size_t i = 0; i < 2; ++i) {
    auto const& [orientation, position] = m->views[i].pose;
    positions[i] = from_openxr(position.x, position.y, position.z);
    attitudes[i] = from_openxr(orientation.x, orientation.y, orientation.z, orientation.w);
  }
  Vector const middle = (positions[0] + positions[1]) * 0.5;
  // Without tracking of the position only the distance between the eyes is left
  bool const tracked = view.viewStateFlags & XR_VIEW_STATE_POSITION_VALID_BIT;
  if (m->recenter) {
    m->recenter = false;
    Vector const forward = attitudes[0].forward + attitudes[1].forward;
    m->seat = Attitude::from_angles(std::atan2(forward.x, forward.z), 0);
    m->origin = middle;
  }
  for (std::size_t i = 0; i < 2; ++i) {
    auto const& fov = m->views[i].fov;
    m->eyes[i].position = to_inner(m->seat, positions[i] - (tracked ? m->origin : middle));
    m->eyes[i].attitude = to_inner(m->seat, attitudes[i]);
    m->eyes[i].frustum = {std::tan(fov.angleLeft), std::tan(fov.angleRight), std::tan(fov.angleDown), std::tan(fov.angleUp)};
  }
  return Step::render;
#else
  return Step::idle;
#endif
}

void Headset::begin_eye(std::size_t index)
{
  glGetIntegerv(GL_FRAMEBUFFER_BINDING, &m->previous);
  gl::BindFramebuffer(GL_FRAMEBUFFER, m->pictures[index].drawing);
}

void Headset::end_eye(std::size_t index)
{
  auto const& [width, height, drawing, finished] = m->pictures[index];
  auto const copy = [&](GLuint from, GLuint to) {
    gl::BindFramebuffer(GL_READ_FRAMEBUFFER, from);
    gl::BindFramebuffer(GL_DRAW_FRAMEBUFFER, to);
    gl::BlitFramebuffer(0, 0, width, height, 0, 0, width, height, GL_COLOR_BUFFER_BIT, GL_NEAREST);
  };
  copy(drawing, finished);
#ifdef TYPHOON_OPENXR
  if (m->in_frame) {
    XrSwapchain const swapchain = m->swapchains[index];
    XrSwapchainImageAcquireInfo acquire{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
    std::uint32_t image = 0;
    if (XR_SUCCEEDED(xrAcquireSwapchainImage(swapchain, &acquire, &image))) {
      XrSwapchainImageWaitInfo wait{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
      wait.timeout = XR_INFINITE_DURATION;
      if (XR_SUCCEEDED(xrWaitSwapchainImage(swapchain, &wait))) {
        gl::BindFramebuffer(GL_DRAW_FRAMEBUFFER, m->image_framebuffer);
        gl::FramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, m->images[index].at(image).image, 0);
        copy(finished, m->image_framebuffer);
      }
      XrSwapchainImageReleaseInfo release{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
      xrReleaseSwapchainImage(swapchain, &release);
    }
  }
#endif
  gl::BindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(m->previous));
}

void Headset::end_frame()
{
#ifdef TYPHOON_OPENXR
  m->end(true);
#endif
}

void Headset::mirror(int width, int height)
{
  GLint target = 0;
  glGetIntegerv(GL_FRAMEBUFFER_BINDING, &target);
  glClearColor(0, 0, 0, 1);
  glClear(GL_COLOR_BUFFER_BIT);
  if (m->simulated) {
    for (int i = 0; i < 2; ++i) {
      Picture const& picture = m->pictures[static_cast<std::size_t>(i)];
      int const size = std::min(width / 2, height), x = width / 2 * i + (width / 2 - size) / 2, y = (height - size) / 2;
      gl::BindFramebuffer(GL_READ_FRAMEBUFFER, picture.finished);
      gl::BlitFramebuffer(0, 0, picture.width, picture.height, x, y, x + size, y + size, GL_COLOR_BUFFER_BIT, GL_LINEAR);
    }
  } else if (width > 0 && height > 0) {
    // As much as fits, without borders
    Picture const& picture = m->pictures[0];
    double const scale = std::max(static_cast<double>(width) / picture.width, static_cast<double>(height) / picture.height);
    int const w = static_cast<int>(width / scale), h = static_cast<int>(height / scale), x = (picture.width - w) / 2, y = (picture.height - h) / 2;
    gl::BindFramebuffer(GL_READ_FRAMEBUFFER, picture.finished);
    gl::BlitFramebuffer(x, y, x + w, y + h, 0, 0, width, height, GL_COLOR_BUFFER_BIT, GL_LINEAR);
  }
  gl::BindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(target));
}

} // namespace typhoon
