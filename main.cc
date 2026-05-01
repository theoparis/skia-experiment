#include <string>

#include "graphite_dawn_xcb_app.h"
#include "status_bar_ui.h"
#include "webgpu/webgpu_cpp.h"

namespace {

wgpu::BackendType ParseBackend(int argc, char** argv) {
  if (argc < 2) {
    return wgpu::BackendType::Vulkan;
  }

  const std::string backend = argv[1];
  if (backend == "vulkan") return wgpu::BackendType::Vulkan;
  if (backend == "metal") return wgpu::BackendType::Metal;
  if (backend == "d3d12") return wgpu::BackendType::D3D12;
  if (backend == "d3d11") return wgpu::BackendType::D3D11;
  if (backend == "opengl") return wgpu::BackendType::OpenGL;
  if (backend == "opengles") return wgpu::BackendType::OpenGLES;
  return wgpu::BackendType::Vulkan;
}

}  // namespace

int main(int argc, char** argv) {
  demo::ui::StatusBarModel model = demo::ui::MakeDemoStatusBarModel();

  demo::AppOptions options;
  options.backend = ParseBackend(argc, argv);
  options.window.height = 32;
  options.window.title = "Skia Graphite X11 Status Bar";

  demo::GraphiteDawnXcbApp app(options);
  return app.Run([&model](SkCanvas* canvas, SkISize size) {
    demo::ui::DrawStatusBar(canvas, size, model);
  });
}
