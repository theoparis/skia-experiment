#include "graphite_dawn_xcb_app.h"

#include <X11/Xlib-xcb.h>
#include <X11/Xlib.h>
#include <xcb/xcb.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

#undef None

#include "dawn/dawn_proc.h"
#include "dawn/native/DawnNative.h"
#include "include/core/SkCanvas.h"
#include "include/core/SkColorSpace.h"
#include "include/core/SkSurface.h"
#include "include/gpu/graphite/BackendTexture.h"
#include "include/gpu/graphite/Context.h"
#include "include/gpu/graphite/ContextOptions.h"
#include "include/gpu/graphite/Recorder.h"
#include "include/gpu/graphite/Recording.h"
#include "include/gpu/graphite/Surface.h"
#include "include/gpu/graphite/dawn/DawnBackendContext.h"
#include "include/gpu/graphite/dawn/DawnGraphiteTypes.h"

namespace demo {
namespace {

using Clock = std::chrono::steady_clock;

constexpr uint32_t kEventMask =
    XCB_EVENT_MASK_EXPOSURE | XCB_EVENT_MASK_STRUCTURE_NOTIFY;

wgpu::BackendType DefaultBackend() { return wgpu::BackendType::Vulkan; }

bool BackendMatchesSelection(wgpu::BackendType requested,
                             WGPUBackendType actual) {
  if (requested == wgpu::BackendType::Undefined) {
    return true;
  }
  return static_cast<WGPUBackendType>(requested) == actual;
}

std::string SurfaceStatusToString(wgpu::SurfaceGetCurrentTextureStatus status) {
  switch (status) {
    case wgpu::SurfaceGetCurrentTextureStatus::SuccessOptimal:
      return "success-optimal";
    case wgpu::SurfaceGetCurrentTextureStatus::SuccessSuboptimal:
      return "success-suboptimal";
    case wgpu::SurfaceGetCurrentTextureStatus::Timeout:
      return "timeout";
    case wgpu::SurfaceGetCurrentTextureStatus::Outdated:
      return "outdated";
    case wgpu::SurfaceGetCurrentTextureStatus::Lost:
      return "lost";
    case wgpu::SurfaceGetCurrentTextureStatus::Error:
      return "error";
  }
  return "unknown";
}

class XcbAtoms {
 public:
  explicit XcbAtoms(xcb_connection_t* connection) : connection_(connection) {}

  xcb_atom_t Intern(const char* name) {
    const auto it = cache_.find(name);
    if (it != cache_.end()) {
      return it->second;
    }

    xcb_intern_atom_cookie_t cookie =
        xcb_intern_atom(connection_, 0, std::strlen(name), name);
    xcb_intern_atom_reply_t* reply =
        xcb_intern_atom_reply(connection_, cookie, nullptr);
    if (reply == nullptr) {
      return XCB_ATOM_NONE;
    }

    const xcb_atom_t atom = reply->atom;
    free(reply);
    cache_.emplace(name, atom);
    return atom;
  }

 private:
  xcb_connection_t* connection_;
  std::unordered_map<std::string, xcb_atom_t> cache_;
};

void SetAtomProperty(xcb_connection_t* connection, xcb_window_t window,
                     xcb_atom_t property, xcb_atom_t type,
                     const xcb_atom_t* values, uint32_t count) {
  xcb_change_property(connection, XCB_PROP_MODE_REPLACE, window, property, type,
                      32, count, values);
}

void SetCardinalProperty(xcb_connection_t* connection, xcb_window_t window,
                         xcb_atom_t property, const uint32_t* values,
                         uint32_t count) {
  xcb_change_property(connection, XCB_PROP_MODE_REPLACE, window, property,
                      XCB_ATOM_CARDINAL, 32, count, values);
}

void MoveResizeWindow(xcb_connection_t* connection, xcb_window_t window,
                      int32_t x, int32_t y, uint32_t width, uint32_t height) {
  const uint32_t values[] = {static_cast<uint32_t>(x), static_cast<uint32_t>(y),
                             width, height};
  xcb_configure_window(connection, window,
                       XCB_CONFIG_WINDOW_X | XCB_CONFIG_WINDOW_Y |
                           XCB_CONFIG_WINDOW_WIDTH | XCB_CONFIG_WINDOW_HEIGHT,
                       values);
}

const xcb_screen_t* FindScreen(const xcb_setup_t* setup, int screen_index) {
  xcb_screen_iterator_t iter = xcb_setup_roots_iterator(setup);
  while (screen_index-- > 0) {
    xcb_screen_next(&iter);
  }
  return iter.rem > 0 ? iter.data : nullptr;
}

std::optional<wgpu::TextureFormat> PickSurfaceFormat(
    const wgpu::SurfaceCapabilities& capabilities) {
  constexpr std::array<wgpu::TextureFormat, 4> kPreferredFormats = {
      wgpu::TextureFormat::BGRA8Unorm,
      wgpu::TextureFormat::RGBA8Unorm,
      wgpu::TextureFormat::BGRA8UnormSrgb,
      wgpu::TextureFormat::RGBA8UnormSrgb,
  };

  for (wgpu::TextureFormat preferred : kPreferredFormats) {
    for (size_t i = 0; i < capabilities.formatCount; ++i) {
      if (capabilities.formats[i] == preferred) {
        return preferred;
      }
    }
  }

  if (capabilities.formatCount == 0) {
    return std::nullopt;
  }
  return capabilities.formats[0];
}

}  // namespace

struct GraphiteDawnXcbApp::Impl {
  explicit Impl(const AppOptions& options)
      : options(options),
        instance(MakeInstance()),
        color_space(SkColorSpace::MakeSRGB()) {}

  ~Impl() { TearDown(); }

  bool Initialize() {
    if (!CreateWindow()) {
      return false;
    }
    if (!CreateSurface()) {
      return false;
    }
    if (!CreateDeviceAndContext()) {
      return false;
    }
    ConfigureSurface();
    needs_redraw = true;
    return true;
  }

  int Run(const DrawFrameCallback& draw_frame) {
    if (!Initialize()) {
      return EXIT_FAILURE;
    }

    while (!should_exit) {
      DrainEvents();

      if (needs_resize) {
        MoveResizeWindow(connection, window, 0, 0, width_pixels,
                         options.window.height);
        ConfigureSurface();
        needs_resize = false;
        needs_redraw = true;
      }

      const auto now = Clock::now();
      if (now >= next_frame_deadline) {
        needs_redraw = true;
        next_frame_deadline = now + std::chrono::seconds(1);
      }

      if (needs_redraw && !RenderFrame(draw_frame)) {
        return EXIT_FAILURE;
      }

      std::this_thread::sleep_for(std::chrono::milliseconds(16));
    }

    return EXIT_SUCCESS;
  }

  bool RenderFrame(const DrawFrameCallback& draw_frame) {
    wgpu::SurfaceTexture surface_texture;
    surface.GetCurrentTexture(&surface_texture);
    const auto status = surface_texture.status;
    if (status == wgpu::SurfaceGetCurrentTextureStatus::Outdated ||
        status == wgpu::SurfaceGetCurrentTextureStatus::Lost) {
      ConfigureSurface();
      return true;
    }
    if (status != wgpu::SurfaceGetCurrentTextureStatus::SuccessOptimal &&
        status != wgpu::SurfaceGetCurrentTextureStatus::SuccessSuboptimal) {
      std::cerr << "Failed to acquire surface texture: "
                << SurfaceStatusToString(status) << std::endl;
      return false;
    }

    wgpu::Texture texture = surface_texture.texture;
    auto backend_texture =
        skgpu::graphite::BackendTextures::MakeDawn(texture.Get());
    sk_sp<SkSurface> sk_surface = SkSurfaces::WrapBackendTexture(
        recorder.get(), backend_texture, color_space, nullptr);
    if (!sk_surface) {
      std::cerr << "Failed to wrap Dawn surface texture for Skia" << std::endl;
      return false;
    }

    draw_frame(sk_surface->getCanvas(),
               SkISize::Make(width_pixels, options.window.height));

    std::unique_ptr<skgpu::graphite::Recording> recording = recorder->snap();
    if (!recording) {
      std::cerr << "Failed to snap Graphite recording" << std::endl;
      return false;
    }
    if (!context->insertRecording({recording.get()})) {
      std::cerr << "Failed to submit Graphite recording" << std::endl;
      return false;
    }
    if (!context->submit()) {
      std::cerr << "Failed to flush Graphite work" << std::endl;
      return false;
    }
    if (!surface.Present()) {
      std::cerr << "Failed to present Dawn surface" << std::endl;
      return false;
    }

    needs_redraw = false;
    return true;
  }

  bool CreateWindow() {
    int preferred_screen = 0;
    display = XOpenDisplay(nullptr);
    if (display == nullptr) {
      std::cerr << "Failed to open X11 display" << std::endl;
      return false;
    }

    connection = XGetXCBConnection(display);
    if (connection == nullptr) {
      std::cerr << "Failed to connect to X11 via XCB" << std::endl;
      return false;
    }
    XSetEventQueueOwner(display, XCBOwnsEventQueue);
    preferred_screen = DefaultScreen(display);

    const xcb_setup_t* setup = xcb_get_setup(connection);
    screen = FindScreen(setup, preferred_screen);
    if (screen == nullptr) {
      std::cerr << "Failed to find X11 screen" << std::endl;
      return false;
    }

    width_pixels = screen->width_in_pixels;
    window = xcb_generate_id(connection);

    const uint32_t values[] = {screen->black_pixel, kEventMask, 1};
    xcb_create_window(
        connection, XCB_COPY_FROM_PARENT, window, screen->root, 0, 0,
        width_pixels, options.window.height, 0, XCB_WINDOW_CLASS_INPUT_OUTPUT,
        screen->root_visual,
        XCB_CW_BACK_PIXEL | XCB_CW_EVENT_MASK | XCB_CW_OVERRIDE_REDIRECT,
        values);

    xcb_change_property(connection, XCB_PROP_MODE_REPLACE, window,
                        XCB_ATOM_WM_NAME, XCB_ATOM_STRING, 8,
                        options.window.title.size(),
                        options.window.title.c_str());

    XcbAtoms atoms(connection);
    const xcb_atom_t dock_type = atoms.Intern("_NET_WM_WINDOW_TYPE_DOCK");
    const xcb_atom_t atom_window_type = atoms.Intern("_NET_WM_WINDOW_TYPE");
    SetAtomProperty(connection, window, atom_window_type, XCB_ATOM_ATOM,
                    &dock_type, 1);

    const xcb_atom_t atom_state = atoms.Intern("_NET_WM_STATE");
    const xcb_atom_t state_above = atoms.Intern("_NET_WM_STATE_ABOVE");
    const xcb_atom_t state_sticky = atoms.Intern("_NET_WM_STATE_STICKY");
    const xcb_atom_t state_skip_taskbar =
        atoms.Intern("_NET_WM_STATE_SKIP_TASKBAR");
    const xcb_atom_t state_skip_pager =
        atoms.Intern("_NET_WM_STATE_SKIP_PAGER");
    const std::array<xcb_atom_t, 4> states = {
        state_above, state_sticky, state_skip_taskbar, state_skip_pager};
    SetAtomProperty(connection, window, atom_state, XCB_ATOM_ATOM,
                    states.data(), states.size());

    const uint32_t desktop = 0xFFFFFFFFu;
    SetCardinalProperty(connection, window, atoms.Intern("_NET_WM_DESKTOP"),
                        &desktop, 1);

    const std::array<uint32_t, 4> strut = {
        0, 0, static_cast<uint32_t>(options.window.height), 0};
    SetCardinalProperty(connection, window, atoms.Intern("_NET_WM_STRUT"),
                        strut.data(), strut.size());

    const std::array<uint32_t, 12> strut_partial = {
        0, 0, static_cast<uint32_t>(options.window.height), 0, 0, 0, 0,
        0, 0, static_cast<uint32_t>(width_pixels - 1),      0, 0,
    };
    SetCardinalProperty(connection, window,
                        atoms.Intern("_NET_WM_STRUT_PARTIAL"),
                        strut_partial.data(), strut_partial.size());

    wm_protocols = atoms.Intern("WM_PROTOCOLS");
    wm_delete_window = atoms.Intern("WM_DELETE_WINDOW");
    SetAtomProperty(connection, window, wm_protocols, XCB_ATOM_ATOM,
                    &wm_delete_window, 1);

    MoveResizeWindow(connection, window, 0, 0, width_pixels,
                     options.window.height);
    xcb_map_window(connection, window);
    MoveResizeWindow(connection, window, 0, 0, width_pixels,
                     options.window.height);
    xcb_flush(connection);
    return true;
  }

  bool CreateSurface() {
    wgpu::SurfaceSourceXlibWindow source;
    source.display = display;
    source.window = window;

    wgpu::SurfaceDescriptor descriptor;
    descriptor.nextInChain = &source;
    surface = wgpu::Instance(instance->Get()).CreateSurface(&descriptor);
    if (!surface) {
      std::cerr << "Failed to create Dawn XCB surface" << std::endl;
      return false;
    }
    return true;
  }

  bool CreateDeviceAndContext() {
    DawnProcTable backend_procs = dawn::native::GetProcs();
    dawnProcSetProcs(&backend_procs);

    wgpu::RequestAdapterOptions adapter_options{};
    adapter_options.compatibleSurface = surface;
    adapter_options.backendType = options.backend;
    adapter_options.featureLevel =
        (options.backend == wgpu::BackendType::OpenGL ||
         options.backend == wgpu::BackendType::OpenGLES)
            ? wgpu::FeatureLevel::Compatibility
            : wgpu::FeatureLevel::Core;

    static constexpr const char* kToggles[] = {
#if !defined(SK_DEBUG)
        "skip_validation",
#endif
        "disable_lazy_clear_for_mapped_at_creation_buffer",
        "allow_unsafe_apis",
        "disable_robustness",
    };
    wgpu::DawnTogglesDescriptor toggles_desc{};
    toggles_desc.enabledToggleCount = sizeof(kToggles) / sizeof(kToggles[0]);
    toggles_desc.enabledToggles = kToggles;
    adapter_options.nextInChain = &toggles_desc;

    std::vector<dawn::native::Adapter> adapters =
        instance->EnumerateAdapters(&adapter_options);
    if (adapters.empty()) {
      std::cerr << "No Dawn adapters available for the selected backend"
                << std::endl;
      return false;
    }

    std::sort(
        adapters.begin(), adapters.end(),
        [](const dawn::native::Adapter& a, const dawn::native::Adapter& b) {
          WGPUAdapterInfo info_a{};
          WGPUAdapterInfo info_b{};
          wgpuAdapterGetInfo(a.Get(), &info_a);
          wgpuAdapterGetInfo(b.Get(), &info_b);
          return std::tie(info_a.adapterType, info_a.backendType) <
                 std::tie(info_b.adapterType, info_b.backendType);
        });

    dawn::native::Adapter matched_adapter;
    for (const auto& candidate : adapters) {
      WGPUAdapterInfo info{};
      wgpuAdapterGetInfo(candidate.Get(), &info);
      if (BackendMatchesSelection(options.backend, info.backendType)) {
        matched_adapter = candidate;
        break;
      }
    }
    if (!matched_adapter) {
      std::cerr << "No Dawn adapter matched the requested backend" << std::endl;
      return false;
    }

    adapter = wgpu::Adapter(matched_adapter.Get());

    wgpu::SurfaceCapabilities capabilities;
    if (!surface.GetCapabilities(adapter, &capabilities)) {
      std::cerr << "Failed to query Dawn surface capabilities" << std::endl;
      return false;
    }
    const std::optional<wgpu::TextureFormat> format =
        PickSurfaceFormat(capabilities);
    if (!format.has_value()) {
      std::cerr << "Dawn surface did not expose a supported format"
                << std::endl;
      return false;
    }
    surface_format = *format;

    wgpu::DeviceDescriptor device_desc{};
    device_desc.nextInChain = &toggles_desc;

    wgpu::Limits limits = {};
    adapter.GetLimits(&limits);
    device_desc.requiredLimits = &limits;

    device_desc.SetDeviceLostCallback(
        wgpu::CallbackMode::AllowSpontaneous,
        [](const wgpu::Device&, wgpu::DeviceLostReason reason,
           wgpu::StringView message) {
          if (reason != wgpu::DeviceLostReason::Destroyed) {
            std::cerr << "Device lost: "
                      << std::string(message.data, message.length) << std::endl;
          }
        });
    device_desc.SetUncapturedErrorCallback(
        [](const wgpu::Device&, wgpu::ErrorType, wgpu::StringView message) {
          std::cerr << "Device error: "
                    << std::string(message.data, message.length) << std::endl;
        });

    device = adapter.CreateDevice(&device_desc);
    if (!device) {
      std::cerr << "Failed to create Dawn device" << std::endl;
      return false;
    }

    skgpu::graphite::DawnBackendContext backend_context;
    backend_context.fInstance = wgpu::Instance(instance->Get());
    backend_context.fDevice = device;
    backend_context.fQueue = device.GetQueue();

    skgpu::graphite::ContextOptions context_options;
    context = skgpu::graphite::ContextFactory::MakeDawn(backend_context,
                                                        context_options);
    if (!context) {
      std::cerr << "Failed to create Graphite Dawn context" << std::endl;
      return false;
    }

    recorder = context->makeRecorder();
    if (!recorder) {
      std::cerr << "Failed to create Graphite recorder" << std::endl;
      return false;
    }

    return true;
  }

  void ConfigureSurface() {
    wgpu::SurfaceConfiguration config{};
    config.device = device;
    config.format = surface_format;
    config.usage = wgpu::TextureUsage::RenderAttachment |
                   wgpu::TextureUsage::TextureBinding |
                   wgpu::TextureUsage::CopySrc | wgpu::TextureUsage::CopyDst;
    config.width = width_pixels;
    config.height = options.window.height;
    config.alphaMode = wgpu::CompositeAlphaMode::Opaque;
    config.presentMode = wgpu::PresentMode::Fifo;
    surface.Configure(&config);
  }

  void DrainEvents() {
    while (xcb_generic_event_t* event = xcb_poll_for_event(connection)) {
      const uint8_t type = event->response_type & ~0x80;
      switch (type) {
        case XCB_EXPOSE:
          needs_redraw = true;
          break;
        case XCB_CONFIGURE_NOTIFY: {
          const auto* configure =
              reinterpret_cast<const xcb_configure_notify_event_t*>(event);
          if (configure->width > 0 && configure->width != width_pixels) {
            width_pixels = configure->width;
            needs_resize = true;
          }
          break;
        }
        case XCB_CLIENT_MESSAGE: {
          const auto* client_message =
              reinterpret_cast<const xcb_client_message_event_t*>(event);
          if (client_message->type == wm_protocols &&
              static_cast<xcb_atom_t>(client_message->data.data32[0]) ==
                  wm_delete_window) {
            should_exit = true;
          }
          break;
        }
        default:
          break;
      }
      free(event);
    }
  }

  void TearDown() {
    recorder.reset();
    context.reset();
    surface = nullptr;
    adapter = nullptr;
    device = nullptr;
    instance.reset();

    if (connection != nullptr) {
      if (window != XCB_WINDOW_NONE) {
        xcb_destroy_window(connection, window);
        xcb_flush(connection);
      }
      connection = nullptr;
    }
    if (display != nullptr) {
      XCloseDisplay(display);
      display = nullptr;
      connection = nullptr;
    }
  }

  static std::unique_ptr<dawn::native::Instance> MakeInstance() {
    DawnProcTable backend_procs = dawn::native::GetProcs();
    dawnProcSetProcs(&backend_procs);

    wgpu::InstanceDescriptor desc{};
    static const auto kTimedWaitAny = wgpu::InstanceFeatureName::TimedWaitAny;
    desc.requiredFeatureCount = 1;
    desc.requiredFeatures = &kTimedWaitAny;
    return std::make_unique<dawn::native::Instance>(&desc);
  }

  AppOptions options;
  std::unique_ptr<dawn::native::Instance> instance;
  Display* display = nullptr;
  xcb_connection_t* connection = nullptr;
  const xcb_screen_t* screen = nullptr;
  xcb_window_t window = XCB_WINDOW_NONE;
  xcb_atom_t wm_protocols = XCB_ATOM_NONE;
  xcb_atom_t wm_delete_window = XCB_ATOM_NONE;
  int width_pixels = 0;
  wgpu::Surface surface;
  wgpu::Adapter adapter;
  wgpu::Device device;
  wgpu::TextureFormat surface_format = wgpu::TextureFormat::Undefined;
  std::unique_ptr<skgpu::graphite::Context> context;
  std::unique_ptr<skgpu::graphite::Recorder> recorder;
  sk_sp<SkColorSpace> color_space;
  bool needs_redraw = false;
  bool needs_resize = false;
  bool should_exit = false;
  Clock::time_point next_frame_deadline = Clock::now();
};

GraphiteDawnXcbApp::GraphiteDawnXcbApp(AppOptions options)
    : options_(std::move(options)) {
  if (options_.backend == wgpu::BackendType::Undefined) {
    options_.backend = DefaultBackend();
  }
}

GraphiteDawnXcbApp::~GraphiteDawnXcbApp() = default;

int GraphiteDawnXcbApp::Run(const DrawFrameCallback& draw_frame) {
  impl_ = std::make_unique<Impl>(options_);
  return impl_->Run(draw_frame);
}

}  // namespace demo
