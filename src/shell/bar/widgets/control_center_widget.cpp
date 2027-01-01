#include "shell/bar/widgets/control_center_widget.h"

#include "render/animation/animation_manager.h"
#include "render/scene/input_area.h"
#include "render/scene/node.h"
#include "ui/builders.h"
#include "ui/controls/box.h"
#include "ui/controls/image.h"
#include "ui/palette.h"
#include "ui/style.h"

#include <algorithm>
#include <cmath>
#include <memory>

namespace {
  constexpr float kTriggerHitSize = 18.0F;
  constexpr float kTriggerRingSize = 14.0F;
  constexpr float kTriggerDotSize = 6.0F;
} // namespace

ControlCenterWidget::ControlCenterWidget(wl_output* /*output*/, Options options)
    : m_barGlyphId(std::move(options.glyph)),
      m_customImage(widget_custom_image::fromConfig(options.customImage, options.customImageColorize)) {}

ControlCenterWidget::~ControlCenterWidget() {
  if (m_animations != nullptr) {
    m_animations->cancelForOwner(&m_hoverProgress);
  }
}

void ControlCenterWidget::syncTriggerStyle(float hoverProgress) {
  if (m_triggerRing == nullptr || m_triggerDot == nullptr) {
    return;
  }
  const float p = std::clamp(hoverProgress, 0.0F, 1.0F);
  const ColorSpec baseColor = widgetIconColorOr(colorSpecFromRole(ColorRole::OnSurface));
  m_triggerRing->setBorder(scaleAlpha(baseColor, 0.22F + 0.28F * p), 1.0F);
  m_triggerDot->setFill(scaleAlpha(baseColor, 0.70F + 0.30F * p));
  m_triggerDot->setTransformOrigin(0.5F, 0.5F);
  m_triggerDot->setScale(1.0F + 0.22F * p);
}

void ControlCenterWidget::create() {
  auto area = ui::inputArea({});
  m_area = area.get();

  if (m_customImage.enabled()) {
    area->addChild(ui::image({.out = &m_image, .fit = ImageFit::Contain}));
  } else if (!m_barGlyphId.empty() && m_barGlyphId != "noctalia") {
    area->addChild(
        ui::glyph({
            .out = &m_glyph,
            .glyph = m_barGlyphId,
            .glyphSize = Style::baseGlyphSize * m_contentScale,
            .color = widgetIconColorOr(colorSpecFromRole(ColorRole::OnSurface)),
        })
    );
  } else {
    area->addChild(
        ui::box({
            .out = &m_triggerRing,
            .fill = clearColorSpec(),
            .radius = kTriggerRingSize * 0.5F,
            .width = kTriggerRingSize,
            .height = kTriggerRingSize,
            .configure = [](Box& box) {
              box.setHitTestVisible(false);
              box.setSkipGlass(true);
            },
        })
    );
    area->addChild(
        ui::box({
            .out = &m_triggerDot,
            .radius = kTriggerDotSize * 0.5F,
            .width = kTriggerDotSize,
            .height = kTriggerDotSize,
            .configure = [](Box& box) {
              box.setHitTestVisible(false);
              box.setSkipGlass(true);
            },
        })
    );
    syncTriggerStyle(0.0F);

    area->setOnEnter([this](const InputArea::PointerData&) {
      if (m_animations == nullptr) {
        m_hoverProgress = 1.0F;
        syncTriggerStyle(m_hoverProgress);
        requestRedraw();
        return;
      }
      m_animations->cancelForOwner(&m_hoverProgress);
      m_animations->animate(
          m_hoverProgress, 1.0F, Style::animFast, Easing::EaseOutCubic,
          [this](float p) {
            m_hoverProgress = p;
            syncTriggerStyle(p);
            requestRedraw();
          },
          {}, &m_hoverProgress
      );
      requestFrameTick();
    });

    area->setOnLeave([this] {
      if (m_animations == nullptr) {
        m_hoverProgress = 0.0F;
        syncTriggerStyle(m_hoverProgress);
        requestRedraw();
        return;
      }
      m_animations->cancelForOwner(&m_hoverProgress);
      m_animations->animate(
          m_hoverProgress, 0.0F, Style::animFast, Easing::EaseOutCubic,
          [this](float p) {
            m_hoverProgress = p;
            syncTriggerStyle(p);
            requestRedraw();
          },
          {}, &m_hoverProgress
      );
      requestFrameTick();
    });
  }

  setRoot(std::move(area));
}

void ControlCenterWidget::doLayout(Renderer& renderer, float /*containerWidth*/, float /*containerHeight*/) {
  auto* node = root();
  if (node == nullptr) {
    return;
  }

  if (m_image != nullptr) {
    widget_custom_image::sync(
        *m_image, renderer, m_customImage, m_contentScale, widgetIconColorOr(colorSpecFromRole(ColorRole::OnSurface))
    );
    node->setSize(m_image->width(), m_image->height());
  } else if (m_glyph != nullptr) {
    m_glyph->setGlyphSize(Style::baseGlyphSize * m_contentScale);
    m_glyph->setColor(widgetIconColorOr(colorSpecFromRole(ColorRole::OnSurface)));
    m_glyph->measure(renderer);
    node->setSize(m_glyph->width(), m_glyph->height());
  } else if (m_triggerRing != nullptr && m_triggerDot != nullptr) {
    const float hitSize = std::round(kTriggerHitSize * m_contentScale);
    const float ringSize = std::round(kTriggerRingSize * m_contentScale);
    const float dotSize = std::round(kTriggerDotSize * m_contentScale);
    m_triggerRing->setSize(ringSize, ringSize);
    m_triggerRing->setRadius(ringSize * 0.5F);
    m_triggerRing->setPosition((hitSize - ringSize) * 0.5F, (hitSize - ringSize) * 0.5F);
    m_triggerDot->setSize(dotSize, dotSize);
    m_triggerDot->setRadius(dotSize * 0.5F);
    m_triggerDot->setPosition((hitSize - dotSize) * 0.5F, (hitSize - dotSize) * 0.5F);
    syncTriggerStyle(m_hoverProgress);
    node->setSize(hitSize, hitSize);
  }
}
