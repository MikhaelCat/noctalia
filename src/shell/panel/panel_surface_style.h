#pragma once

#include "config/config_service.h"
#include "config/config_types.h"
#include "render/core/glass_settings.h"
#include "ui/palette.h"
#include "ui/surface_shadow.h"

#include <algorithm>
#include <cstdint>

// Sizing and styling shared by the panel surfaces: PanelManager's single active
// panel and PersistentPanelHost's long-lived ones.
namespace shell::panel_surface {

  // Extra margin around the shadow bleed. The shadow is drawn inside the surface,
  // so a surface sized to the bleed alone clips its own outermost falloff row.
  inline constexpr std::int32_t kShadowSafetyPadding = 2;

  inline surface_shadow::Bleed bleed(bool hasDecoration, const ShadowStyle& shadow) noexcept {
    auto out = surface_shadow::bleed(hasDecoration, shadow);
    if (surface_shadow::enabled(hasDecoration, shadow)) {
      out.left += kShadowSafetyPadding;
      out.right += kShadowSafetyPadding;
      out.up += kShadowSafetyPadding;
      out.down += kShadowSafetyPadding;
    }
    return out;
  }

  inline std::uint32_t surfaceExtent(std::uint32_t contentSize, std::int32_t before, std::int32_t after) noexcept {
    const auto total =
        static_cast<std::int64_t>(contentSize) + static_cast<std::int64_t>(before) + static_cast<std::int64_t>(after);
    return static_cast<std::uint32_t>(std::max<std::int64_t>(1, total));
  }

  inline float contentScale(const ConfigService* configService) noexcept {
    if (configService == nullptr) {
      return 1.0F;
    }
    return std::max(0.1F, configService->config().accessibility.uiScale);
  }

  inline bool isGlassMode(const ConfigService* configService = nullptr) noexcept {
    if (glassSettings().glassModeActive) {
      return true;
    }
    return configService != nullptr
        && configService->config().shell.panel.transparencyMode == PanelTransparencyMode::Glass;
  }

  inline bool isLightGlassTheme() noexcept {
    const auto& gs = glassSettings();
    return gs.adaptiveContrast && gs.lightTheme;
  }

  inline ColorSpec specularRimColor(float opacity) noexcept {
    const float alpha = std::clamp(opacity, 0.0F, 1.0F);
    return fixedColorSpec(isLightGlassTheme() ? Color{0.14F, 0.17F, 0.24F, alpha} : Color{1.0F, 1.0F, 1.0F, alpha});
  }

  inline float backgroundOpacity(const ConfigService* configService) noexcept {
    if (isGlassMode(configService)) {
      return std::clamp(glassSettings().tint, 0.0F, 1.0F);
    }
    const auto mode =
        configService != nullptr ? configService->config().shell.panel.transparencyMode : PanelTransparencyMode::Solid;
    return detachedPanelBackgroundOpacityForTransparencyMode(mode);
  }

  inline ColorSpec borderColor(const ConfigService* configService, float panelBackgroundOpacity) noexcept {
    if (isGlassMode(configService)) {
      return specularRimColor(glassSettings().panelBorderOpacity);
    }
    const ColorSpec spec = configService != nullptr ? configService->config().shell.panel.borderColor
                                                    : colorSpecFromRole(ColorRole::OutlineVariant);
    return scaleAlpha(spec, std::max(panelBackgroundOpacity, 0.75F)); // keep the glass rim visible on clear panels
  }

  inline float borderWidth(const ConfigService* configService) noexcept {
    if (isGlassMode(configService)) {
      return std::clamp(glassSettings().panelBorderWidth, 0.0F, 4.0F);
    }
    if (configService == nullptr) {
      return Style::borderWidth;
    }
    return std::max(0.0F, configService->config().shell.panel.borderWidth);
  }

  inline float cornerRadius(const ConfigService* configService, float scale) noexcept {
    if (isGlassMode(configService)) {
      return std::clamp(glassSettings().panelRadius, 0.0F, 36.0F) * scale;
    }
    return Style::scaledRadiusXl(scale);
  }

  // Canonical Dark Smoked Liquid Glass opacity curve for outer floating surfaces,
  // driven live by glassSettings().tint (0.0 -> 0.0, default 0.35 -> 0.62, 1.0 -> 0.90).
  inline float glassOuterOpacity(float tintValue) noexcept {
    const float t = std::clamp(tintValue, 0.0F, 1.0F);
    if (t <= 0.35F) {
      return (t / 0.35F) * 0.62F;
    }
    return 0.62F + ((t - 0.35F) / 0.65F) * 0.28F;
  }

  // Canonical Dark Smoked Liquid Glass opacity curve for inner cards,
  // driven live by glassSettings().panelCardOpacity (0.0 -> 0.0, default 0.24 -> 0.64, 1.0 -> 0.92).
  inline float glassCardOpacity(float cardOpacityValue) noexcept {
    const float c = std::clamp(cardOpacityValue, 0.0F, 1.0F);
    if (c <= 0.24F) {
      return (c / 0.24F) * 0.64F;
    }
    return 0.64F + ((c - 0.24F) / 0.76F) * 0.28F;
  }

  // Canonical outer panel / floating surface smoked fill: rgba(10, 12, 18, alpha) in dark theme,
  // frosted light glass in light theme.
  inline ColorSpec glassOuterFillWithAlpha(float alpha) noexcept {
    const float a = std::clamp(alpha, 0.0F, 1.0F);
    if (isLightGlassTheme()) {
      return fixedColorSpec(Color{0.96F, 0.97F, 0.99F, a});
    }
    return fixedColorSpec(Color{10.0F / 255.0F, 12.0F / 255.0F, 18.0F / 255.0F, a});
  }

  inline ColorSpec glassOuterFill(float tintValue = glassSettings().tint) noexcept {
    return glassOuterFillWithAlpha(glassOuterOpacity(tintValue));
  }

  // Canonical inner card smoked fill: rgba(14, 17, 26, alpha) in dark theme,
  // frosted white in light theme.
  inline ColorSpec glassCardFillWithAlpha(float alpha) noexcept {
    const float a = std::clamp(alpha, 0.0F, 1.0F);
    if (isLightGlassTheme()) {
      return fixedColorSpec(Color{1.0F, 1.0F, 1.0F, a});
    }
    return fixedColorSpec(Color{14.0F / 255.0F, 17.0F / 255.0F, 26.0F / 255.0F, a});
  }

  // Dark Smoked Liquid Glass inner card fill driven live by panelCardOpacity.
  inline ColorSpec glassCardFill(float fillOpacity) noexcept {
    const float clamped = std::clamp(fillOpacity, 0.0F, 1.0F);
    if (isLightGlassTheme()) {
      const float alpha = std::clamp(clamped * 0.55F, 0.0F, 0.55F);
      return fixedColorSpec(Color{1.0F, 1.0F, 1.0F, alpha});
    }
    return fixedColorSpec(Color{14.0F / 255.0F, 17.0F / 255.0F, 26.0F / 255.0F, glassCardOpacity(clamped)});
  }

  // Subtler smoked glass wash for list rows, nested expandable rows, and pill containers.
  inline ColorSpec glassSubtleFill(float fillOpacity) noexcept {
    const float clamped = std::clamp(fillOpacity, 0.0F, 1.0F);
    if (isLightGlassTheme()) {
      const float alpha = std::clamp(clamped * 0.40F, 0.0F, 0.42F);
      return fixedColorSpec(Color{1.0F, 1.0F, 1.0F, alpha});
    }
    return fixedColorSpec(Color{14.0F / 255.0F, 17.0F / 255.0F, 26.0F / 255.0F, glassCardOpacity(clamped) * 0.68F});
  }

  // Luminous crystalline lift for hovered glass rows, tiles, and buttons.
  inline ColorSpec glassHoverFill(float fillOpacity) noexcept {
    const float clamped = std::clamp(fillOpacity, 0.0F, 1.0F);
    if (isLightGlassTheme()) {
      const float alpha = std::clamp(clamped * 0.40F + 0.06F, 0.08F, 0.32F);
      return fixedColorSpec(Color{0.14F, 0.17F, 0.24F, alpha});
    }
    const float alpha = std::clamp(clamped * 0.45F + 0.05F, 0.09F, 0.42F);
    return fixedColorSpec(Color{1.0F, 1.0F, 1.0F, alpha});
  }

  // Settings window backing: dark smoked charcoal in dark themes so light text stays readable
  // over bright wallpapers; themed Surface role in light glass themes.
  inline ColorSpec settingsWindowGlassFill() noexcept {
    const float tint = std::clamp(glassSettings().tint, 0.0F, 1.0F);
    if (isLightGlassTheme()) {
      return colorSpecFromRole(ColorRole::Surface, std::clamp(tint + 0.25F, 0.60F, 0.88F));
    }
    return fixedColorSpec(Color{10.0F / 255.0F, 12.0F / 255.0F, 18.0F / 255.0F, std::clamp(tint + 0.25F, 0.60F, 0.88F)});
  }

  inline ColorSpec cardFillColor(const ConfigService* configService, float fillOpacity) noexcept {
    if (isGlassMode(configService)) {
      return glassCardFill(fillOpacity);
    }
    return colorSpecFromRole(ColorRole::SurfaceContainer, fillOpacity);
  }

  inline ColorSpec subtleItemFillColor(const ConfigService* configService, float fillOpacity) noexcept {
    if (isGlassMode(configService)) {
      return glassSubtleFill(fillOpacity);
    }
    return colorSpecFromRole(ColorRole::SurfaceContainer, fillOpacity);
  }

  inline ColorSpec cardBorderColor(const ConfigService* configService = nullptr) noexcept {
    if (isGlassMode(configService)) {
      return specularRimColor(glassSettings().panelBorderOpacity);
    }
    return colorSpecFromRole(ColorRole::OutlineVariant);
  }

  inline ColorSpec hoverBorderColor(const ConfigService* configService = nullptr) noexcept {
    if (isGlassMode(configService)) {
      return specularRimColor(std::min(1.0F, glassSettings().panelBorderOpacity + 0.14F));
    }
    return colorSpecFromRole(ColorRole::Hover);
  }

  inline ColorSpec selectedBorderColor(const ConfigService* configService = nullptr) noexcept {
    if (isGlassMode(configService)) {
      return specularRimColor(std::min(1.0F, glassSettings().panelBorderOpacity + 0.22F));
    }
    return colorSpecFromRole(ColorRole::Primary);
  }

  inline float cardBorderWidth(const ConfigService* configService = nullptr, float scale = 1.0F) noexcept {
    if (isGlassMode(configService)) {
      return std::min(std::clamp(glassSettings().panelBorderWidth, 0.0F, 4.0F), 1.5F) * scale;
    }
    return Style::borderWidth;
  }

  inline float cardCornerRadius(const ConfigService* configService, float scale) noexcept {
    if (isGlassMode(configService)) {
      return std::max(6.0F, std::clamp(glassSettings().panelRadius, 0.0F, 36.0F) - 4.0F) * scale;
    }
    return Style::scaledRadiusXl(scale);
  }

  inline float itemCornerRadius(const ConfigService* configService, float scale) noexcept {
    if (isGlassMode(configService)) {
      return std::max(6.0F, std::clamp(glassSettings().panelRadius, 0.0F, 36.0F) - 6.0F) * scale;
    }
    return Style::scaledRadiusMd(scale);
  }

  inline float cardOpacity(const ConfigService* configService, float panelBackgroundOpacity) noexcept {
    if (isGlassMode(configService)) {
      return std::clamp(glassSettings().panelCardOpacity, 0.0F, 1.0F);
    }
    const auto mode =
        configService != nullptr ? configService->config().shell.panel.transparencyMode : PanelTransparencyMode::Solid;
    return panelCardOpacityForTransparencyMode(mode, panelBackgroundOpacity);
  }

  template <typename ControlT>
  inline void applyGlassSurfaceChrome(ControlT& control, const ConfigService* configService, float scale) {
    control.setFill(glassOuterFill());
    control.setRadius(cornerRadius(configService, scale));
    const float rimWidth = borderWidth(configService) * scale;
    if (rimWidth > 0.0F && glassSettings().panelBorderOpacity > 0.0F) {
      control.setBorder(specularRimColor(glassSettings().panelBorderOpacity), rimWidth);
    } else {
      control.clearBorder();
    }
  }

  template <typename ControlT>
  inline void applyGlassCardChrome(
      ControlT& control, const ConfigService* configService, float scale, float fillOpacity
  ) {
    if (isGlassMode(configService)) {
      control.setFill(glassCardFill(fillOpacity));
      control.setRadius(cardCornerRadius(configService, scale));
      const float rimWidth = cardBorderWidth(configService, scale);
      if (rimWidth > 0.0F && glassSettings().panelBorderOpacity > 0.0F) {
        control.setBorder(cardBorderColor(configService), rimWidth);
      } else {
        control.clearBorder();
      }
      return;
    }
    control.setFill(colorSpecFromRole(ColorRole::SurfaceContainer, fillOpacity));
    control.setStyleRadius(Style::radiusXl, scale);
    if (Style::cardBordersEnabled()) {
      control.setBorder(colorSpecFromRole(ColorRole::OutlineVariant), Style::borderWidth);
    } else {
      control.clearBorder();
    }
  }

} // namespace shell::panel_surface
