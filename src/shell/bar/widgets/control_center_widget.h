#pragma once

#include "shell/bar/widget.h"
#include "shell/bar/widget_custom_image.h"

#include <cstdint>
#include <string>

class Box;
class Glyph;
class Image;
class InputArea;
struct wl_output;

class ControlCenterWidget : public Widget {
public:
  struct Options {
    std::string glyph = "noctalia";
    std::string customImage;
    bool customImageColorize = false;
  };

  ControlCenterWidget(wl_output* output, Options options);
  ~ControlCenterWidget() override;

  void create() override;

private:
  void doLayout(Renderer& renderer, float containerWidth, float containerHeight) override;
  void syncTriggerStyle(float hoverProgress);

  std::string m_barGlyphId;
  WidgetCustomImage m_customImage;
  InputArea* m_area = nullptr;
  Glyph* m_glyph = nullptr;
  Image* m_image = nullptr;
  Box* m_triggerRing = nullptr;
  Box* m_triggerDot = nullptr;
  float m_hoverProgress = 0.0F;
};
