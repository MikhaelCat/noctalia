#include "shell/desktop/widgets/desktop_button_widget.h"

#include "core/log.h"
#include "core/ui_phase.h"
#include "render/scene/input_area.h"
#include "render/scene/node.h"
#include "shell/panel/panel_surface_style.h"
#include "system/process.h"
#include "ui/builders.h"
#include "ui/palette.h"
#include "ui/style.h"

#include <algorithm>
#include <memory>
#include <utility>

namespace {

  constexpr Logger kLog("desktop-button");
  constexpr float kMinContentFit = 0.05F;
  constexpr float kMaxContentFit = 20.0F;

} // namespace

DesktopButtonWidget::DesktopButtonWidget(Options options)
    : m_glyph(std::move(options.glyph)), m_label(std::move(options.label)), m_command(std::move(options.command)),
      m_variant(options.variant), m_labelColor(options.labelColor), m_hoverBackground(options.hoverBackground),
      m_showBackground(options.showBackground) {}

void DesktopButtonWidget::create() {
  auto rootNode = ui::node({});

  auto button = ui::button({
      .out = &m_button,
      .text = m_label,
      .glyph = m_glyph,
      .variant = m_variant,
      .onClick = [this] { executeCommand(); },
  });
  if (m_animations != nullptr) {
    m_button->setAnimationManager(m_animations);
  }

  rootNode->addChild(std::move(button));
  setRoot(std::move(rootNode));
  syncButtonContent();
  syncButtonStyle();
  if (m_editorPreview) {
    setEditorPreview(true);
  }
}

void DesktopButtonWidget::setEditorPreview(bool enabled) noexcept {
  if (m_editorPreview == enabled) {
    return;
  }
  m_editorPreview = enabled;
  if (m_button == nullptr) {
    return;
  }
  if (InputArea* area = m_button->inputArea()) {
    area->setHitTestVisible(!enabled);
  }
  m_button->setHoverSuppressed(enabled);
}

void DesktopButtonWidget::layout(Renderer& renderer) {
  if (m_boxWidth <= 0.0F || m_boxHeight <= 0.0F) {
    m_fillToBox = false;
    DesktopWidget::layout(renderer);
    return;
  }

  UiPhaseScope layoutPhase(UiPhase::Layout);
  onFontFamilyChanged(m_fontFamily, renderer);

  const float innerWidth = boxInnerWidth();
  const float innerHeight = boxInnerHeight();
  const float referenceHeight = Style::controlHeight * m_baseScale;

  // Height drives the primary scale; clamp down when a long label would exceed the box width.
  float fit = std::clamp(innerHeight / referenceHeight, kMinContentFit, kMaxContentFit);
  for (int attempt = 0; attempt < 4; ++attempt) {
    m_fillToBox = false;
    m_contentScale = m_baseScale * fit;
    doLayout(renderer);
    const float contentWidth = std::max(1.0F, root()->width());
    if (contentWidth <= innerWidth + 0.5F) {
      break;
    }
    const float adjusted = fit * (innerWidth / contentWidth);
    if (std::abs(adjusted - fit) < 0.001F) {
      break;
    }
    fit = std::clamp(adjusted, kMinContentFit, kMaxContentFit);
  }

  m_fillToBox = true;
  m_contentScale = m_baseScale * fit;
  doLayout(renderer);
  applyBackground();
}

bool DesktopButtonWidget::applySetting(
    const std::string& key, const WidgetSettingValue& value,
    const std::unordered_map<std::string, WidgetSettingValue>& /*allSettings*/, Renderer& renderer
) {
  if (m_button == nullptr) {
    return false;
  }

  if (key == "glyph") {
    if (const auto* v = std::get_if<std::string>(&value)) {
      m_glyph = *v;
      syncButtonContent();
      layout(renderer);
      return true;
    }
    return false;
  }
  if (key == "label") {
    if (const auto* v = std::get_if<std::string>(&value)) {
      m_label = *v;
      syncButtonContent();
      layout(renderer);
      return true;
    }
    return false;
  }
  if (key == "command") {
    if (const auto* v = std::get_if<std::string>(&value)) {
      m_command = *v;
      return true;
    }
    return false;
  }
  if (key == "background") {
    if (const auto* v = std::get_if<bool>(&value)) {
      m_showBackground = *v;
      syncButtonStyle();
      requestRedraw();
      return true;
    }
    return false;
  }
  if (key == "variant") {
    if (const auto* v = std::get_if<std::string>(&value)) {
      if (*v == "default") {
        m_variant = ButtonVariant::Default;
      } else if (*v == "primary") {
        m_variant = ButtonVariant::Primary;
      } else if (*v == "secondary") {
        m_variant = ButtonVariant::Secondary;
      } else if (*v == "destructive") {
        m_variant = ButtonVariant::Destructive;
      } else if (*v == "outline") {
        m_variant = ButtonVariant::Outline;
      } else if (*v == "ghost") {
        m_variant = ButtonVariant::Ghost;
      } else {
        return false;
      }
      syncButtonStyle();
      layout(renderer);
      return true;
    }
    return false;
  }
  if (key == "hover_background") {
    if (const auto* v = std::get_if<std::string>(&value)) {
      m_hoverBackground = colorSpecFromConfigString(*v, key);
      syncButtonStyle();
      requestRedraw();
      return true;
    }
    return false;
  }
  if (key == "color") {
    if (const auto* v = std::get_if<std::string>(&value)) {
      if (v->empty()) {
        m_labelColor.reset();
      } else {
        m_labelColor = colorSpecFromConfigString(*v, key);
      }
      syncButtonStyle();
      requestRedraw();
      return true;
    }
    return false;
  }

  return DesktopWidget::applySetting(key, value, {}, renderer);
}

void DesktopButtonWidget::onFontFamilyChanged(const std::string& family, Renderer& /*renderer*/) {
  if (m_button != nullptr && m_button->label() != nullptr) {
    m_button->label()->setFontFamily(family);
  }
}

void DesktopButtonWidget::doLayout(Renderer& renderer) {
  if (m_button == nullptr || root() == nullptr) {
    return;
  }

  const bool boxed = m_boxWidth > 0.0F && m_boxHeight > 0.0F;
  const bool fillBox = boxed && m_fillToBox;
  const float innerW = boxed ? boxInnerWidth() : 0.0F;
  const float innerH = boxed ? boxInnerHeight() : 0.0F;

  const float scale = contentScale();
  m_button->setFontSize(Style::fontSizeBody * scale);
  m_button->setGlyphSize(Style::baseGlyphSize * scale);
  m_button->setPadding(Style::spaceSm * scale, Style::spaceMd * scale);
  if (shell::panel_surface::isGlassMode()) {
    m_button->setRadius(shell::panel_surface::cornerRadius(nullptr, scale));
  } else {
    m_button->setStyleRadius(Style::radiusLg, scale);
  }

  if (fillBox) {
    m_button->setMinWidth(innerW);
    m_button->setMinHeight(innerH);
  } else {
    // Glyph-only buttons pin a square explicit size; clear it so label changes can grow width.
    m_button->setSize(0.0F, 0.0F);
    m_button->setMinWidth(0.0F);
    m_button->setMinHeight(Style::controlHeight * scale);
  }

  if (!m_fontFamily.empty() && m_button->label() != nullptr) {
    m_button->label()->setFontFamily(m_fontFamily);
  }

  syncButtonContent();
  syncButtonStyle();

  m_button->layout(renderer);

  if (fillBox) {
    m_button->setSize(innerW, innerH);
  }

  m_button->updateInputArea();

  if (fillBox) {
    root()->setClipChildren(true);
    root()->setSize(innerW, innerH);
  } else {
    root()->setClipChildren(false);
    root()->setSize(m_button->width(), m_button->height());
  }
}

void DesktopButtonWidget::syncButtonContent() {
  if (m_button == nullptr) {
    return;
  }

  m_button->setText(m_label);
  if (m_glyph.empty()) {
    if (m_button->glyph() != nullptr) {
      m_button->glyph()->setVisible(false);
    }
  } else {
    m_button->setGlyph(m_glyph);
    if (m_button->glyph() != nullptr) {
      m_button->glyph()->setVisible(true);
    }
  }
}

void DesktopButtonWidget::syncButtonStyle() {
  if (m_button == nullptr) {
    return;
  }

  m_button->setVariant(m_variant);
  Button::ButtonPalette buttonPalette = Button::defaultPalette(m_variant);
  const ColorSpec baseLabel = m_labelColor.value_or(buttonPalette.normal.label);
  const bool customHoverBg = !(m_hoverBackground == colorSpecFromRole(ColorRole::Hover));

  const bool glassMode = shell::panel_surface::isGlassMode();
  const ColorSpec darkGlassBg = glassMode ? shell::panel_surface::glassOuterFill()
                                          : scaleAlpha(colorSpecFromRole(ColorRole::SurfaceContainer), 0.56F);
  const ColorSpec hoverGlassBg = customHoverBg ? m_hoverBackground
      : glassMode                              ? shell::panel_surface::glassHoverFill(glassSettings().panelCardOpacity)
                                               : scaleAlpha(colorSpecFromRole(ColorRole::SurfaceContainerHigh), 0.72F);
  const ColorSpec pressedGlassBg = glassMode
      ? shell::panel_surface::glassHoverFill(std::min(1.0F, glassSettings().panelCardOpacity + 0.16F))
      : scaleAlpha(colorSpecFromRole(ColorRole::SurfaceContainerHighest), 0.82F);
  const ColorSpec disabledGlassBg = glassMode ? shell::panel_surface::glassSubtleFill(glassSettings().panelCardOpacity)
                                              : scaleAlpha(colorSpecFromRole(ColorRole::SurfaceContainer), 0.28F);

  const ColorSpec normalRim =
      shell::panel_surface::specularRimColor(glassMode ? glassSettings().panelBorderOpacity : 0.18F);
  const ColorSpec hoverRim = shell::panel_surface::specularRimColor(
      glassMode ? std::min(1.0F, glassSettings().panelBorderOpacity + 0.16F) : 0.38F
  );
  const ColorSpec pressedRim = shell::panel_surface::specularRimColor(
      glassMode ? std::min(1.0F, glassSettings().panelBorderOpacity + 0.24F) : 0.46F
  );
  const ColorSpec disabledRim = shell::panel_surface::specularRimColor(0.08F);

  buttonPalette.borderWidth = glassMode ? std::clamp(glassSettings().panelBorderWidth, 0.0F, 4.0F) : 1.0F;

  if (!m_showBackground) {
    buttonPalette.normal = {
        .bg = clearColorSpec(),
        .border = clearColorSpec(),
        .label = baseLabel,
    };
    buttonPalette.hover = {
        .bg = customHoverBg ? m_hoverBackground : shell::panel_surface::specularRimColor(0.12F),
        .border = shell::panel_surface::specularRimColor(0.24F),
        .label = baseLabel,
    };
    buttonPalette.pressed = {
        .bg = shell::panel_surface::specularRimColor(0.20F),
        .border = shell::panel_surface::specularRimColor(0.32F),
        .label = baseLabel,
    };
    buttonPalette.disabled = {
        .bg = clearColorSpec(),
        .border = clearColorSpec(),
        .label = scaleAlpha(baseLabel, Style::disabledAlpha),
    };
    if (buttonPalette.selected.has_value()) {
      buttonPalette.selected = Button::ButtonStateColors{
          .bg = shell::panel_surface::specularRimColor(0.16F),
          .border = shell::panel_surface::specularRimColor(0.28F),
          .label = baseLabel,
      };
    }
  } else if (m_variant == ButtonVariant::Primary || m_variant == ButtonVariant::Destructive) {
    // Accent Liquid Glass button: tinted translucent fill with crisp specular rim.
    const ColorSpec accentRole =
        colorSpecFromRole(m_variant == ButtonVariant::Primary ? ColorRole::Primary : ColorRole::Error);
    buttonPalette.normal = {
        .bg = scaleAlpha(accentRole, 0.84F),
        .border = shell::panel_surface::specularRimColor(0.24F),
        .label = baseLabel,
    };
    buttonPalette.hover = {
        .bg = customHoverBg ? m_hoverBackground : scaleAlpha(accentRole, 0.94F),
        .border = hoverRim,
        .label = m_labelColor.value_or(buttonPalette.hover.label),
    };
    buttonPalette.pressed = {
        .bg = accentRole,
        .border = pressedRim,
        .label = baseLabel,
    };
    buttonPalette.disabled = {
        .bg = scaleAlpha(accentRole, 0.36F),
        .border = disabledRim,
        .label = scaleAlpha(baseLabel, Style::disabledAlpha),
    };
  } else {
    // Ano Shell Liquid Glass GlassButton: dark translucent fill + crisp 1px specular rim + brighter hover rim.
    buttonPalette.normal = {
        .bg = darkGlassBg,
        .border = normalRim,
        .label = baseLabel,
    };
    buttonPalette.hover = {
        .bg = hoverGlassBg,
        .border = hoverRim,
        .label = baseLabel,
    };
    buttonPalette.pressed = {
        .bg = pressedGlassBg,
        .border = pressedRim,
        .label = baseLabel,
    };
    buttonPalette.disabled = {
        .bg = disabledGlassBg,
        .border = disabledRim,
        .label = scaleAlpha(baseLabel, Style::disabledAlpha),
    };
    if (buttonPalette.selected.has_value()) {
      buttonPalette.selected = Button::ButtonStateColors{
          .bg = hoverGlassBg,
          .border = hoverRim,
          .label = baseLabel,
      };
    }
  }

  m_button->setCustomPalette(buttonPalette);
}

void DesktopButtonWidget::executeCommand() const {
  if (m_command.empty()) {
    return;
  }
  if (!process::runAsync(m_command)) {
    kLog.warn("failed to launch command");
  }
}
