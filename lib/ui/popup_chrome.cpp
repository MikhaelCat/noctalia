#include "ui/popup_chrome.h"

#include "render/core/glass_settings.h"
#include "render/scene/node.h"
#include "render/scene/rect_node.h"
#include "ui/builders.h"
#include "ui/controls/box.h"
#include "ui/palette.h"
#include "ui/style.h"
#include "wayland/popup_surface.h"

#include <algorithm>
#include <cmath>
#include <memory>

namespace {

  constexpr std::int32_t kShadowSafetyPadding = 2;

  std::uint32_t extentFor(float value) noexcept { return static_cast<std::uint32_t>(std::max(1.0F, std::ceil(value))); }

  int roundedInt(float value) noexcept { return static_cast<int>(std::lround(value)); }

} // namespace

namespace popup_chrome {

  InputRect Geometry::inputRect() const noexcept {
    return InputRect{
        .x = bleed.left,
        .y = bleed.up,
        .width = roundedInt(contentWidth),
        .height = roundedInt(contentHeight),
    };
  }

  Geometry
  computeGeometry(float contentWidth, float contentHeight, const ShadowStyle& shadow, bool componentShadow) noexcept {
    Geometry geometry{
        .contentWidth = std::max(1.0F, contentWidth),
        .contentHeight = std::max(1.0F, contentHeight),
    };

    if (surface_shadow::enabled(componentShadow, shadow)) {
      geometry.bleed = surface_shadow::bleed(componentShadow, shadow);
      geometry.bleed.left += kShadowSafetyPadding;
      geometry.bleed.right += kShadowSafetyPadding;
      geometry.bleed.up += kShadowSafetyPadding;
      geometry.bleed.down += kShadowSafetyPadding;
    }

    geometry.surfaceWidth =
        extentFor(geometry.contentWidth + static_cast<float>(geometry.bleed.left + geometry.bleed.right));
    geometry.surfaceHeight =
        extentFor(geometry.contentHeight + static_cast<float>(geometry.bleed.up + geometry.bleed.down));
    return geometry;
  }

  std::int32_t
  adjustedOffsetX(std::int32_t baseOffset, const Geometry& geometry, HorizontalAttachment attachment) noexcept {
    switch (attachment) {
    case HorizontalAttachment::Left:
      return baseOffset - geometry.bleed.left;
    case HorizontalAttachment::Right:
      return baseOffset + geometry.bleed.right;
    case HorizontalAttachment::Center:
      return baseOffset
          + static_cast<std::int32_t>(
                 std::lround(static_cast<float>(geometry.bleed.right - geometry.bleed.left) * 0.5F)
          );
    }
    return baseOffset;
  }

  std::int32_t
  adjustedOffsetY(std::int32_t baseOffset, const Geometry& geometry, VerticalAttachment attachment) noexcept {
    switch (attachment) {
    case VerticalAttachment::Top:
      return baseOffset - geometry.bleed.up;
    case VerticalAttachment::Bottom:
      return baseOffset + geometry.bleed.down;
    case VerticalAttachment::Center:
      return baseOffset
          + static_cast<std::int32_t>(std::lround(static_cast<float>(geometry.bleed.down - geometry.bleed.up) * 0.5F));
    }
    return baseOffset;
  }

  void applyToConfig(PopupSurfaceConfig& config, const Geometry& geometry, Attachment attachment) noexcept {
    config.width = geometry.surfaceWidth;
    config.height = geometry.surfaceHeight;
    config.offsetX = adjustedOffsetX(config.offsetX, geometry, attachment.horizontal);
    config.offsetY = adjustedOffsetY(config.offsetY, geometry, attachment.vertical);
  }

  void setContentInputRegion(PopupSurface& surface, const Geometry& geometry) {
    const auto rect = geometry.inputRect();
    surface.setInputRegion({rect});
    const auto& gs = glassSettings();
    if (gs.glassModeActive && gs.popups) {
      surface.setBlurRegion({rect});
    } else {
      surface.setBlurRegion({});
    }
  }

  RectNode*
  addShadow(Node& parent, const Geometry& geometry, const ShadowStyle& shadow, float radius, float backgroundOpacity) {
    if (!surface_shadow::enabled(true, shadow)) {
      return nullptr;
    }

    auto shadowNode = std::make_unique<RectNode>();
    shadowNode->setStyle(
        surface_shadow::style(
            shadow, backgroundOpacity, surface_shadow::Shape{.radius = Radii{radius, radius, radius, radius}}
        )
    );
    const auto offset = shadowDirectionOffset(shadow.direction);
    shadowNode->setPosition(
        geometry.contentX() + static_cast<float>(offset.x), geometry.contentY() + static_cast<float>(offset.y)
    );
    shadowNode->setFrameSize(geometry.contentWidth, geometry.contentHeight);
    shadowNode->setZIndex(-1);
    return static_cast<RectNode*>(parent.addChild(std::move(shadowNode)));
  }

  Box* addCardBackground(Node& parent, const Geometry& geometry, float contentScale) {
    auto box = ui::box({});
    const auto& gs = glassSettings();
    if (gs.glassModeActive && gs.popups) {
      const bool lightGlass = gs.adaptiveContrast && gs.lightTheme;
      const float alpha = std::clamp(gs.tint * 0.80F, 0.0F, 0.60F);
      box->setFill(
          lightGlass ? Color{0.96F, 0.97F, 0.99F, alpha}
                     : Color{10.0F / 255.0F, 12.0F / 255.0F, 18.0F / 255.0F, alpha}
      );
      const float rimAlpha =
          gs.panelBorderOpacity > 0.0F ? std::clamp(gs.panelBorderOpacity * 1.25F, 0.0F, 1.0F) : 0.0F;
      const float rimWidth = std::clamp(gs.panelBorderWidth, 0.0F, 4.0F);
      if (rimWidth > 0.0F && rimAlpha > 0.0F) {
        const Color rimColor = lightGlass ? Color{0.14F, 0.17F, 0.24F, rimAlpha} : Color{1.0F, 1.0F, 1.0F, rimAlpha};
        box->setBorder(rimColor, rimWidth);
      } else {
        box->clearBorder();
      }
    } else {
      box->setSkipGlass(true);
      box->setCardStyle(contentScale, 1.0F, Style::popupBordersEnabled());
    }
    box->setStyleRadius(Style::radiusLg, contentScale);
    box->setPosition(geometry.contentX(), geometry.contentY());
    box->setFrameSize(geometry.contentWidth, geometry.contentHeight);
    return static_cast<Box*>(parent.addChild(std::move(box)));
  }

} // namespace popup_chrome
