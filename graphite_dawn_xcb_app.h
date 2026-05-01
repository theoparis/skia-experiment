#ifndef GRAPHITE_DAWN_XCB_APP_H_
#define GRAPHITE_DAWN_XCB_APP_H_

#include <functional>
#include <memory>
#include <string>

#include "include/core/SkSize.h"
#include "webgpu/webgpu_cpp.h"

class SkCanvas;
class SkColorSpace;

namespace demo {

struct StatusBarWindowOptions {
  int height = 30;
  std::string title = "Skia Graphite Status Bar";
};

struct AppOptions {
  wgpu::BackendType backend = wgpu::BackendType::Vulkan;
  StatusBarWindowOptions window;
};

using DrawFrameCallback = std::function<void(SkCanvas*, SkISize)>;

class GraphiteDawnXcbApp {
 public:
  explicit GraphiteDawnXcbApp(AppOptions options = {});
  ~GraphiteDawnXcbApp();

  GraphiteDawnXcbApp(const GraphiteDawnXcbApp&) = delete;
  GraphiteDawnXcbApp& operator=(const GraphiteDawnXcbApp&) = delete;

  int Run(const DrawFrameCallback& draw_frame);

 private:
  struct Impl;

  AppOptions options_;
  std::unique_ptr<Impl> impl_;
};

}  // namespace demo

#endif  // GRAPHITE_DAWN_XCB_APP_H_
