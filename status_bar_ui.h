#ifndef STATUS_BAR_UI_H_
#define STATUS_BAR_UI_H_

#include <string>
#include <vector>

#include "include/core/SkColor.h"
#include "include/core/SkSize.h"

class SkCanvas;

namespace demo::ui {

struct StatusItem {
  std::string text;
  SkColor color = SkColorSetRGB(0xF5, 0xF7, 0xFA);
};

struct StatusBarModel {
  std::string title;
  std::vector<StatusItem> left;
  std::vector<StatusItem> right;
  SkColor background = SkColorSetRGB(0x12, 0x16, 0x1C);
  SkColor accent = SkColorSetRGB(0x7D, 0xD3, 0xFC);
};

StatusBarModel MakeDemoStatusBarModel();
void DrawStatusBar(SkCanvas* canvas, SkISize size, const StatusBarModel& model);

}  // namespace demo::ui

#endif  // STATUS_BAR_UI_H_
