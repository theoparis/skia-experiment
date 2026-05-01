#include "status_bar_ui.h"

#include <chrono>
#include <ctime>
#include <iomanip>
#include <sstream>
#include <string>

#include "include/core/SkCanvas.h"
#include "include/core/SkFont.h"
#include "include/core/SkFontMgr.h"
#include "include/core/SkPaint.h"
#include "include/core/SkRRect.h"
#include "include/core/SkRect.h"
#include "include/core/SkTypeface.h"
#include "include/ports/SkFontMgr_fontconfig.h"
#include "include/ports/SkFontScanner_FreeType.h"

namespace demo::ui {
namespace {

constexpr float kHorizontalPadding = 14.0f;
constexpr float kItemGap = 18.0f;
constexpr float kChipRadius = 8.0f;
constexpr float kChipPadX = 10.0f;
constexpr float kChipPadY = 4.0f;

std::string LocalTimeString() {
  const auto now = std::chrono::system_clock::now();
  const std::time_t now_time = std::chrono::system_clock::to_time_t(now);
  std::tm local_tm{};
  localtime_r(&now_time, &local_tm);

  std::ostringstream stream;
  stream << std::put_time(&local_tm, "%a %b %d  %H:%M");
  return stream.str();
}

float MeasureText(const SkFont& font, const std::string& text) {
  return font.measureText(text.data(), text.size(), SkTextEncoding::kUTF8);
}

sk_sp<SkTypeface> DefaultTypeface() {
  static sk_sp<SkTypeface> typeface =
      SkFontMgr_New_FontConfig(nullptr, SkFontScanner_Make_FreeType())
          ->legacyMakeTypeface(nullptr, SkFontStyle());
  return typeface;
}

void DrawItems(SkCanvas* canvas, const std::vector<StatusItem>& items, float x,
               float baseline, const SkFont& font, SkPaint* paint) {
  float cursor = x;
  for (const StatusItem& item : items) {
    const float text_width = MeasureText(font, item.text);
    const float chip_top = baseline - font.getSize() - kChipPadY;
    const float chip_bottom = baseline + kChipPadY;
    SkPaint chip_paint;
    chip_paint.setAntiAlias(true);
    chip_paint.setColor(SkColorSetARGB(0xB0, 0x1B, 0x21, 0x2A));
    canvas->drawRRect(
        SkRRect::MakeRectXY(SkRect::MakeXYWH(cursor - kChipPadX, chip_top,
                                             text_width + 2 * kChipPadX,
                                             chip_bottom - chip_top),
                            kChipRadius, kChipRadius),
        chip_paint);

    paint->setColor(item.color);
    canvas->drawSimpleText(item.text.data(), item.text.size(),
                           SkTextEncoding::kUTF8, cursor, baseline, font,
                           *paint);
    cursor += text_width + kItemGap;
  }
}

float MeasureItems(const std::vector<StatusItem>& items, const SkFont& font) {
  if (items.empty()) {
    return 0.0f;
  }

  float width = 0.0f;
  for (const StatusItem& item : items) {
    width += MeasureText(font, item.text);
  }
  width += kItemGap * static_cast<float>(items.size() - 1);
  return width;
}

}  // namespace

StatusBarModel MakeDemoStatusBarModel() {
  StatusBarModel model;
  model.title = "Skia Graphite";
  model.left = {
      {"Theo"},
      {"Workspace 1", SkColorSetRGB(0xC5, 0xD1, 0xDE)},
      {"GPU UI", SkColorSetRGB(0x7D, 0xD3, 0xFC)},
  };
  model.right = {
      {"Vulkan", SkColorSetRGB(0xC5, 0xD1, 0xDE)},
      {"00:00"},
  };
  return model;
}

void DrawStatusBar(SkCanvas* canvas, SkISize size,
                   const StatusBarModel& input_model) {
  StatusBarModel model = input_model;
  if (!model.right.empty()) {
    model.right.back().text = LocalTimeString();
  }

  canvas->clear(model.background);

  SkPaint paint;
  paint.setAntiAlias(true);

  paint.setColor(SkColorSetARGB(0x70, 0xFF, 0xFF, 0xFF));
  canvas->drawRect(
      SkRect::MakeXYWH(0.0f, static_cast<float>(size.height()) - 1.0f,
                       static_cast<float>(size.width()), 1.0f),
      paint);

  paint.setColor(model.accent);
  canvas->drawRect(
      SkRect::MakeXYWH(0.0f, 0.0f, static_cast<float>(size.width()), 2.0f),
      paint);

  SkFont item_font;
  item_font.setSize(13.0f);
  item_font.setTypeface(DefaultTypeface());
  SkFont title_font;
  title_font.setSize(13.0f);
  title_font.setEmbolden(true);
  title_font.setTypeface(DefaultTypeface());

  const float baseline =
      (static_cast<float>(size.height()) + item_font.getSize()) * 0.5f - 4.0f;

  DrawItems(canvas, model.left, kHorizontalPadding, baseline, item_font,
            &paint);

  paint.setColor(SkColorSetRGB(0xF5, 0xF7, 0xFA));
  const float title_width = MeasureText(title_font, model.title);
  const float title_x = (static_cast<float>(size.width()) - title_width) * 0.5f;
  const float title_top = baseline - title_font.getSize() - kChipPadY;
  const float title_bottom = baseline + kChipPadY;
  SkPaint title_chip;
  title_chip.setAntiAlias(true);
  title_chip.setColor(SkColorSetARGB(0xE0, 0x0F, 0x13, 0x18));
  canvas->drawRRect(
      SkRRect::MakeRectXY(SkRect::MakeXYWH(title_x - kChipPadX, title_top,
                                           title_width + 2 * kChipPadX,
                                           title_bottom - title_top),
                          kChipRadius, kChipRadius),
      title_chip);
  canvas->drawSimpleText(model.title.data(), model.title.size(),
                         SkTextEncoding::kUTF8, title_x, baseline, title_font,
                         paint);

  const float right_width = MeasureItems(model.right, item_font);
  DrawItems(canvas, model.right,
            static_cast<float>(size.width()) - kHorizontalPadding - right_width,
            baseline, item_font, &paint);
}

}  // namespace demo::ui
