#include "shell/control_center/tab.h"

#include "render/core/glass_settings.h"
#include "shell/panel/panel_surface_style.h"
#include "ui/builders.h"
#include "ui/controls/collapsible.h"

#include <algorithm>
#include <memory>
#include <utility>

namespace control_center {

  void applySectionCardStyle(Flex& card, float scale, float fillOpacity) {
    card.setCardStyle(scale, fillOpacity);
    if (shell::panel_surface::isGlassMode()) {
      shell::panel_surface::applyGlassCardChrome(card, nullptr, scale, fillOpacity);
    }
    card.setDirection(FlexDirection::Vertical);
    card.setAlign(FlexAlign::Stretch);
    card.setGap(Style::spaceSm * scale);
    card.setPadding(Style::spaceMd * scale);
    if (shell::panel_surface::isGlassMode()) {
      // Crisp 1px specular rim on smoked glass cards.
      card.setBorder(
          shell::panel_surface::cardBorderColor(), std::max(1.0F, shell::panel_surface::cardBorderWidth(nullptr, scale))
      );
    }
  }

  Label* addTitle(Flex& parent, const std::string& text, float scale) {
    Label* ptr = nullptr;
    auto label = ui::label({
        .out = &ptr,
        .text = text,
        .fontSize = Style::fontSizeTitle * scale,
        .fontWeight = FontWeight::Bold,
        .color = colorSpecFromRole(ColorRole::OnSurface),
    });
    parent.addChild(std::move(label));
    return ptr;
  }

  std::unique_ptr<Flex> makeCardHeaderRow(const std::string& title, float scale) {
    return ui::row(
        {.align = FlexAlign::Center, .gap = Style::spaceSm * scale, .minHeight = Style::controlHeightSm * scale},
        ui::label({
            .text = title,
            .fontSize = Style::fontSizeBody * scale,
            .fontWeight = FontWeight::Bold,
            .color = colorSpecFromRole(ColorRole::OnSurface),
            .flexGrow = 1.0F,
        })
    );
  }

  void applyExpandableRowStyle(Collapsible& row, float scale) {
    row.setScale(scale);
    if (shell::panel_surface::isGlassMode()) {
      const auto& gs = glassSettings();
      row.setRadius(shell::panel_surface::itemCornerRadius(nullptr, scale));
      row.setFill(shell::panel_surface::glassSubtleFill(gs.panelCardOpacity));
      const float rimWidth = shell::panel_surface::cardBorderWidth(nullptr, scale);
      if (rimWidth > 0.0F && gs.panelBorderOpacity > 0.0F) {
        row.setBorder(shell::panel_surface::cardBorderColor(), rimWidth);
      } else {
        row.clearBorder();
      }
      return;
    }
    row.setStyleRadius(Style::radiusMd, scale);
    row.setFill(colorSpecFromRole(ColorRole::Surface));
    row.clearBorder();
  }

  std::unique_ptr<Flex> makeExpandableRowHeader(float scale) {
    auto header = ui::row(
        {.align = FlexAlign::Center, .gap = Style::spaceSm * scale, .minHeight = Style::controlHeightLg * scale}
    );
    header->setPadding(Style::spaceSm * scale, Style::spaceMd * scale);
    return header;
  }

  std::unique_ptr<Flex> makeExpandableRowBody(float scale) {
    return ui::column({
        .align = FlexAlign::Stretch,
        .gap = Style::spaceSm * scale,
        .configure = [scale](Flex& col) {
          col.setPadding(
              Style::spaceXs * scale, Style::spaceMd * scale, Style::spaceSm * scale, Style::spaceMd * scale
          );
        },
    });
  }

  std::unique_ptr<Flex> makeExpandableRowDetail(const std::string& label, std::unique_ptr<Node> control, float scale) {
    auto row = ui::row(
        {.align = FlexAlign::Center, .gap = Style::spaceSm * scale},
        ui::label({
            .text = label,
            .fontSize = Style::fontSizeCaption * scale,
            .color = colorSpecFromRole(ColorRole::OnSurfaceVariant),
            .flexGrow = 1.0F,
        })
    );
    row->addChild(std::move(control));
    return row;
  }

  std::unique_ptr<Button>
  makeRowActionButton(std::string glyph, ButtonVariant variant, float scale, std::function<void()> onClick) {
    return ui::button({
        .glyph = std::move(glyph),
        .glyphSize = Style::fontSizeBody * scale,
        .variant = variant,
        .padding = Style::spaceXs * scale,
        .styleRadius = Style::radiusSm,
        .styleRadiusScale = scale,
        .onClick = std::move(onClick),
    });
  }

} // namespace control_center

std::unique_ptr<Flex> Tab::createHeaderActions() { return nullptr; }
