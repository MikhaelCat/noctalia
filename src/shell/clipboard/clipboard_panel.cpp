#include "shell/clipboard/clipboard_panel.h"

#include "config/config_service.h"
#include "core/deferred_call.h"
#include "core/input/key_symbols.h"
#include "core/input/keybind_matcher.h"
#include "core/log.h"
#include "core/ui_phase.h"
#include "cursor-shape-v1-client-protocol.h"
#include "i18n/i18n.h"
#include "render/core/async_texture_cache.h"
#include "render/core/color.h"
#include "render/core/glass_settings.h"
#include "render/core/renderer.h"
#include "render/core/texture_manager.h"
#include "render/scene/input_area.h"
#include "render/scene/rect_node.h"
#include "shell/control_center/tab.h"
#include "shell/panel/panel_manager.h"
#include "shell/panel/panel_surface_style.h"
#include "shell/wayland/clipboard_service.h"
#include "system/process.h"
#include "time/time_format.h"
#include "ui/builders.h"
#include "ui/controls/image.h"
#include "ui/palette.h"
#include "ui/style.h"
#include "util/string_utils.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <ctime>
#include <memory>
#include <numeric>
#include <optional>
#include <string>
#include <string_view>

namespace {

  constexpr float kRowHeightEstimate = 54.0F;
  constexpr float kPreviewImageHeight = 320.0F;
  constexpr float kListGlyphSize = 18.0F;
  constexpr float kListLeadBoxSize = 36.0F;
  constexpr float kListThumbSize = 36.0F;
  constexpr float kListActionGlyphSize = 15.0F;
  constexpr float kPreviewPlaceholderGlyphSize = 64.0F;
  constexpr std::size_t kListOverscanRows = 3;
  constexpr auto kPreviewPayloadDebounceInterval = std::chrono::milliseconds(75);

  void setSubtreeSkipGlass(Node& root) {
    if (auto* rect = dynamic_cast<RectNode*>(&root)) {
      auto style = rect->style();
      if (!style.skipGlass) {
        style.skipGlass = true;
        rect->setStyle(style);
      }
    }
    for (const auto& child : root.children()) {
      if (child != nullptr) {
        setSubtreeSkipGlass(*child);
      }
    }
  }
  constexpr auto kFilterDebounceInterval = std::chrono::milliseconds(120);
  constexpr Logger kLog("clipboard");

  // Row height derives from measured font metrics so fonts with oversized
  // declared line extents still fit the title + meta stack.
  float listRowHeight(Renderer& renderer, float scale) {
    const TextMetrics title = renderer.measureFont(Style::fontSizeBody * scale, {FontWeight::SemiBold});
    const TextMetrics meta = renderer.measureFont(Style::fontSizeMini * scale, {FontWeight::Normal});
    const float textHeight = std::round(title.bottom - title.top) + std::round(meta.bottom - meta.top) + 2.0F * scale;
    return std::ceil(std::max(kListLeadBoxSize * scale, textHeight) + Style::spaceSm * scale * 2.0F);
  }

  bool isLinkPreview(std::string_view text) {
    const std::string_view trimmed = StringUtils::trim(text);
    return trimmed.starts_with("http://") || trimmed.starts_with("https://");
  }

  ColorSpec hairlineColor(const ConfigService* config) {
    return shell::panel_surface::isGlassMode(config) ? shell::panel_surface::specularRimColor(0.10F)
                                                     : colorSpecFromRole(ColorRole::OutlineVariant, 0.35F);
  }

  Button::ButtonPalette ghostIconPalette(const ConfigService* config, float cardOpacity, bool destructive, bool armed) {
    const bool glass = shell::panel_surface::isGlassMode(config);
    const auto makeState = [](ColorSpec bg, ColorSpec label) {
      return Button::ButtonStateColors{.bg = bg, .border = clearColorSpec(), .label = label};
    };
    const ColorSpec hoverBg = destructive
        ? colorSpecFromRole(ColorRole::Error, 0.18F)
        : (glass ? shell::panel_surface::glassHoverFill(cardOpacity) : colorSpecFromRole(ColorRole::Hover));
    const ColorSpec pressedBg = destructive
        ? colorSpecFromRole(ColorRole::Error, 0.28F)
        : (glass ? shell::panel_surface::glassCardFill(cardOpacity) : colorSpecFromRole(ColorRole::Hover));
    const ColorSpec normalLabel =
        destructive && armed ? colorSpecFromRole(ColorRole::Error) : colorSpecFromRole(ColorRole::OnSurfaceVariant);
    const ColorSpec hoverLabel =
        destructive ? colorSpecFromRole(ColorRole::Error) : colorSpecFromRole(ColorRole::OnSurface);
    return Button::ButtonPalette{
        .borderWidth = 0.0F,
        .normal = makeState(
            destructive && armed ? colorSpecFromRole(ColorRole::Error, 0.18F) : clearColorSpec(), normalLabel
        ),
        .hover = makeState(hoverBg, hoverLabel),
        .pressed = makeState(pressedBg, hoverLabel),
        .disabled = makeState(clearColorSpec(), colorSpecFromRole(ColorRole::OnSurface, Style::disabledAlpha)),
        .selected = makeState(hoverBg, hoverLabel),
    };
  }

  Button::ButtonPalette filterChipPalette(const ConfigService* config, float cardOpacity, bool active) {
    const bool glass = shell::panel_surface::isGlassMode(config);
    const auto makeState = [](ColorSpec bg, ColorSpec label) {
      return Button::ButtonStateColors{.bg = bg, .border = clearColorSpec(), .label = label};
    };
    const ColorSpec activeBg = colorSpecFromRole(ColorRole::Primary, glass ? 0.24F : 0.18F);
    const ColorSpec activeHoverBg = colorSpecFromRole(ColorRole::Primary, glass ? 0.32F : 0.24F);
    const ColorSpec inactiveHoverBg =
        glass ? shell::panel_surface::glassHoverFill(cardOpacity) : colorSpecFromRole(ColorRole::Hover);
    return Button::ButtonPalette{
        .borderWidth = 0.0F,
        .normal = active ? makeState(activeBg, colorSpecFromRole(ColorRole::Primary))
                         : makeState(clearColorSpec(), colorSpecFromRole(ColorRole::OnSurfaceVariant)),
        .hover = active ? makeState(activeHoverBg, colorSpecFromRole(ColorRole::Primary))
                        : makeState(inactiveHoverBg, colorSpecFromRole(ColorRole::OnSurface)),
        .pressed = makeState(colorSpecFromRole(ColorRole::Primary, 0.28F), colorSpecFromRole(ColorRole::Primary)),
        .disabled = makeState(clearColorSpec(), colorSpecFromRole(ColorRole::OnSurface, Style::disabledAlpha)),
        .selected = makeState(activeBg, colorSpecFromRole(ColorRole::Primary)),
    };
  }

  Button::ButtonPalette glassPillPalette(const ConfigService* config, float /*scale*/, float cardOpacity, bool active) {
    if (!shell::panel_surface::isGlassMode(config)) {
      return Button::defaultPalette(active ? ButtonVariant::TabActive : ButtonVariant::Default);
    }
    const auto makeState = [](ColorSpec bg, ColorSpec label) {
      return Button::ButtonStateColors{.bg = bg, .border = clearColorSpec(), .label = label};
    };
    const ColorSpec activeBg = colorSpecFromRole(ColorRole::Primary, 0.86F);
    const ColorSpec activeHoverBg = colorSpecFromRole(ColorRole::Primary, 0.94F);
    const ColorSpec subtleBg = shell::panel_surface::glassSubtleFill(cardOpacity);
    const ColorSpec hoverBg = shell::panel_surface::glassHoverFill(cardOpacity);
    return Button::ButtonPalette{
        .borderWidth = 0.0F,
        .normal = active ? makeState(activeBg, colorSpecFromRole(ColorRole::OnPrimary))
                         : makeState(subtleBg, colorSpecFromRole(ColorRole::OnSurface)),
        .hover = active ? makeState(activeHoverBg, colorSpecFromRole(ColorRole::OnPrimary))
                        : makeState(hoverBg, colorSpecFromRole(ColorRole::OnSurface)),
        .pressed = makeState(colorSpecFromRole(ColorRole::Primary, 0.92F), colorSpecFromRole(ColorRole::OnPrimary)),
        .disabled = makeState(
            shell::panel_surface::glassSubtleFill(cardOpacity * 0.5F),
            colorSpecFromRole(ColorRole::OnSurface, Style::disabledAlpha)
        ),
        .selected = makeState(activeBg, colorSpecFromRole(ColorRole::OnPrimary)),
    };
  }

  Button::ButtonPalette
  glassDestructiveActionPalette(const ConfigService* config, float /*scale*/, float cardOpacity, bool armed) {
    if (!shell::panel_surface::isGlassMode(config)) {
      return Button::defaultPalette(ButtonVariant::Destructive);
    }
    return ghostIconPalette(config, cardOpacity, true, armed);
  }

  bool isDescendantOf(const Node* node, const Node* ancestor) {
    if (node == nullptr || ancestor == nullptr) {
      return false;
    }
    for (const Node* current = node; current != nullptr; current = current->parent()) {
      if (current == ancestor) {
        return true;
      }
    }
    return false;
  }

  void replaceAll(std::string& text, std::string_view needle, std::string_view replacement) {
    if (needle.empty()) {
      return;
    }

    std::size_t pos = 0;
    while ((pos = text.find(needle, pos)) != std::string::npos) {
      text.replace(pos, needle.size(), replacement);
      pos += replacement.size();
    }
  }

  std::string buildImageActionCommand(std::string command, std::string_view imagePath) {
    const bool hasPathPlaceholder = command.contains("{path}");
    const bool hasStdinPlaceholder = command.contains("{stdin}");
    const std::string quotedPath = StringUtils::shellQuote(imagePath);

    if (hasPathPlaceholder) {
      replaceAll(command, "{path}", quotedPath);
    }
    if (hasStdinPlaceholder) {
      replaceAll(command, "{stdin}", "-");
    }

    if (!hasPathPlaceholder || hasStdinPlaceholder) {
      return "cat -- " + quotedPath + " | " + command;
    }
    return command;
  }

  std::string collapseWhitespace(std::string_view text) {
    std::string out;
    out.reserve(text.size());

    bool lastWasSpace = true;
    for (char ch : text) {
      const bool isWhitespace = (ch == ' ' || ch == '\n' || ch == '\t' || ch == '\r');
      if (isWhitespace) {
        if (!lastWasSpace) {
          out.push_back(' ');
        }
        lastWasSpace = true;
        continue;
      }
      out.push_back(ch);
      lastWasSpace = false;
    }

    if (!out.empty() && out.back() == ' ') {
      out.pop_back();
    }
    return out;
  }

  std::string formatBytes(std::size_t bytes) {
    const char* units[] = {"B", "KB", "MB", "GB"};
    auto value = static_cast<double>(bytes);
    std::size_t unitIndex = 0;
    while (value >= 1024.0 && unitIndex + 1 < std::size(units)) {
      value /= 1024.0;
      ++unitIndex;
    }

    char buffer[32];
    if (unitIndex == 0) {
      std::snprintf(buffer, sizeof(buffer), "%zu %s", bytes, units[unitIndex]);
    } else {
      std::snprintf(buffer, sizeof(buffer), "%.1F %s", value, units[unitIndex]);
    }
    return buffer;
  }

  // "image/heic" -> "HEIC", "image/svg+xml" -> "SVG".
  std::string imageFormatLabel(std::string_view mimeType) {
    const std::size_t slash = mimeType.find('/');
    if (slash == std::string_view::npos) {
      return {};
    }
    std::string_view subtype = mimeType.substr(slash + 1);
    subtype = subtype.substr(0, subtype.find('+'));
    std::string label(subtype);
    std::ranges::transform(label, label.begin(), [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    return label;
  }

  std::string formatPreviewMeta(const ClipboardEntry& entry, int imageWidth = 0, int imageHeight = 0) {
    std::string meta = formatTimeAgo(entry.capturedAt) + "  •  " + formatBytes(entry.byteSize);
    if (entry.isImage()) {
      if (const std::string format = imageFormatLabel(entry.dataMimeType); !format.empty()) {
        meta += "  •  " + format;
      }
    }
    if (imageWidth > 0 && imageHeight > 0) {
      meta += "  •  " + std::to_string(imageWidth) + "x" + std::to_string(imageHeight);
    }
    return meta;
  }

  std::string entryTitle(const ClipboardEntry& entry) {
    if (!entry.textPreview.empty()) {
      return entry.textPreview;
    }
    if (entry.isImage()) {
      return i18n::tr("clipboard.entry.image");
    }
    return entry.dataMimeType.empty() ? i18n::tr("clipboard.entry.title") : entry.dataMimeType;
  }

  std::unique_ptr<Button> makeCompactIconButton(
      Button** out, std::string glyph, ButtonVariant variant, float scale, std::function<void()> onClick,
      bool visible = true, bool participatesInLayout = true
  ) {
    const bool glass = glassSettings().glassModeActive;
    return ui::button({
        .out = out,
        .glyph = std::move(glyph),
        .glyphSize = Style::fontSizeBody * scale,
        .variant = variant,
        .minWidth = Style::controlHeightSm * scale,
        .minHeight = Style::controlHeightSm * scale,
        .padding = Style::spaceXs * scale,
        .radius = glass ? Style::controlHeightSm * 0.5F * scale : Style::scaledRadiusMd(scale),
        .visible = visible,
        .participatesInLayout = participatesInLayout,
        .onClick = std::move(onClick),
    });
  }

  std::unique_ptr<Flex> makeInlineConfirmPanel(Flex** out, float scale) {
    const bool glass = glassSettings().glassModeActive;
    return ui::column({
        .out = out,
        .align = FlexAlign::Stretch,
        .gap = Style::spaceXs * scale,
        .padding = Style::spaceSm * scale,
        .fill =
            glass ? colorSpecFromRole(ColorRole::ErrorContainer, 0.78F) : colorSpecFromRole(ColorRole::ErrorContainer),
        .radius = glass ? shell::panel_surface::itemCornerRadius(nullptr, scale) : Style::scaledRadiusSm(scale),
        .border = colorSpecFromRole(ColorRole::Error),
        .borderWidth = glass ? shell::panel_surface::cardBorderWidth(nullptr, scale) : Style::borderWidth,
        .fillWidth = true,
        .visible = false,
        .participatesInLayout = false,
        .configure = [](Flex& panel) { panel.setSkipGlass(true); },
    });
  }

  std::unique_ptr<Button> makeConfirmButton(
      Button** out, std::string text, ButtonVariant variant, float scale, std::function<void()> onClick,
      std::optional<std::string> glyph = std::nullopt
  ) {
    ui::ButtonProps props;
    props.out = out;
    props.text = std::move(text);
    props.fontSize = Style::fontSizeCaption * scale;
    props.variant = variant;
    props.minHeight = Style::controlHeightSm * scale;
    props.paddingV = Style::spaceXs * scale;
    props.paddingH = Style::spaceSm * scale;
    if (glassSettings().glassModeActive) {
      props.radius = Style::controlHeightSm * 0.5F * scale;
    } else {
      props.styleRadius = Style::radiusSm;
      props.styleRadiusScale = scale;
    }
    props.onClick = std::move(onClick);
    if (glyph.has_value()) {
      props.glyph = std::move(*glyph);
      props.glyphSize = Style::fontSizeCaption * scale;
    }
    return ui::button(std::move(props));
  }

  class ClipboardListRow final : public InputArea {
  public:
    ClipboardListRow(float scale, std::optional<ColorSpec> listItemBackground)
        : m_scale(scale), m_listItemBackground(listItemBackground) {
      setVisible(false);

      addChild(
          ui::box({
              .out = &m_background,
              .styleRadius = glassSettings().glassModeActive ? Style::radiusLg : Style::radiusMd,
              .styleRadiusScale = scale,
              .configure = [](Box& box) { box.setSkipGlass(true); },
          })
      );

      auto row = ui::row(
          {.out = &m_row,
           .align = FlexAlign::Center,
           .gap = Style::spaceMd * scale,
           .paddingV = Style::spaceSm * scale,
           .paddingH = Style::spaceSm * scale}
      );
      addChild(std::move(row));

      m_row->addChild(
          ui::box({
              .out = &m_lead,
              .styleRadius = Style::radiusMd,
              .styleRadiusScale = scale,
              .configure = [](Box& box) { box.setSkipGlass(true); },
          })
      );

      m_row->addChild(
          ui::image({
              .out = &m_image,
              .fit = ImageFit::Cover,
              .styleRadius = Style::radiusMd,
              .styleRadiusScale = scale,
              .visible = false,
              .participatesInLayout = false,
              .configure = [](Image& image) {
                image.setAsyncReadyCallback([] { PanelManager::instance().refresh(); });
              },
          })
      );

      m_lead->addChild(
          ui::glyph({
              .out = &m_glyph,
              .glyphSize = kListGlyphSize * scale,
          })
      );

      m_lead->addChild(
          ui::box({
              .out = &m_colorSwatch,
              .styleRadius = Style::radiusSm,
              .styleRadiusScale = scale,
              .visible = false,
              .participatesInLayout = false,
              .configure = [](Box& box) { box.setSkipGlass(true); },
          })
      );

      m_row->addChild(
          ui::column(
              {
                  .out = &m_textColumn,
                  .align = FlexAlign::Start,
                  .gap = 2.0F * scale,
                  .flexGrow = 1.0F,
              },
              ui::label({
                  .out = &m_title,
                  .fontSize = Style::fontSizeBody * scale,
                  .fontWeight = FontWeight::SemiBold,
                  .maxLines = 1,
                  .ellipsize = TextEllipsize::End,
                  .baselineMode = LabelBaselineMode::TextFixedHeight,
                  .configure = [](Label& label) { label.setHitTestVisible(false); },
              }),
              ui::label({
                  .out = &m_meta,
                  .fontSize = Style::fontSizeMini * scale,
                  .maxLines = 1,
                  .ellipsize = TextEllipsize::End,
                  .baselineMode = LabelBaselineMode::TextFixedHeight,
                  .configure = [](Label& label) { label.setHitTestVisible(false); },
              })
          )
      );

      m_row->addChild(
          ui::glyph({
              .out = &m_pinGlyph,
              .glyph = "pin",
              .glyphSize = kListActionGlyphSize * scale,
              .visible = false,
              .participatesInLayout = false,
              .configure = [](Glyph& glyph) { glyph.setHitTestVisible(false); },
          })
      );

      m_row->addChild(
          ui::glyph({
              .out = &m_deleteGlyph,
              .glyph = "trash",
              .glyphSize = kListActionGlyphSize * scale,
              .visible = false,
              .participatesInLayout = false,
              .configure = [](Glyph& glyph) { glyph.setHitTestVisible(false); },
          })
      );
    }

    void setListItemBackground(std::optional<ColorSpec> listItemBackground) {
      m_listItemBackground = listItemBackground;
    }

    void setOverlayHovered(bool hovered) {
      if (m_overlayHovered == hovered) {
        return;
      }
      m_overlayHovered = hovered;
      applyVisualState();
    }

    void bind(
        Renderer& renderer, const ClipboardEntry& entry, std::size_t historyIndex, float width, float height,
        bool selected, bool hovered, std::string imageSource, const ClipboardThumbnailer::Thumbnail* thumbnail
    ) {
      m_historyIndex = historyIndex;
      m_selected = selected;
      m_hovered = hovered;
      m_isImage = entry.isImage();
      m_isLink = !m_isImage && isLinkPreview(entry.textPreview);
      m_pinned = entry.pinned;
      setVisible(true);
      setEnabled(true);
      setSize(width, height);

      if (m_imageSource != imageSource || m_thumbnail != thumbnail) {
        if (m_image != nullptr) {
          m_image->clear(renderer);
          m_image->setVisible(false);
          m_image->setParticipatesInLayout(false);
        }
        m_imageSource = std::move(imageSource);
        m_thumbnail = thumbnail;
        m_thumbnailApplied = false;
      }

      const std::string rawTitle = entryTitle(entry);
      m_title->setText(m_isImage ? rawTitle : collapseWhitespace(rawTitle));
      m_meta->setText(formatTimeAgo(entry.capturedAt) + "  •  " + formatBytes(entry.byteSize));

      if (m_glyph != nullptr) {
        m_glyph->setGlyph(m_isImage ? "photo" : (m_isLink ? "link" : "file-text"));
      }

      Color parsedColor;
      const bool isColor = !m_isImage && tryParseCssColor(entry.textPreview, parsedColor);

      if (m_colorSwatch != nullptr) {
        if (isColor) {
          m_colorSwatch->setFill(fixedColorSpec(parsedColor));
        }
        m_colorSwatch->setVisible(isColor);
        m_colorSwatch->setParticipatesInLayout(isColor);
      }
      if (m_glyph != nullptr) {
        m_glyph->setVisible(!isColor);
        m_glyph->setParticipatesInLayout(!isColor);
      }

      refreshThumbnail(renderer);
      applyVisualState();
      layout(renderer);
    }

    void refreshThumbnail(Renderer& renderer) {
      if (m_image == nullptr || m_glyph == nullptr || m_colorSwatch == nullptr || m_lead == nullptr) {
        return;
      }
      if (!m_isImage || (m_imageSource.empty() && m_thumbnail == nullptr)) {
        m_image->clear(renderer);
        m_image->setVisible(false);
        m_image->setParticipatesInLayout(false);
        m_lead->setVisible(true);
        m_lead->setParticipatesInLayout(true);
        const bool showGlyph = !m_colorSwatch->visible();
        m_glyph->setVisible(showGlyph);
        m_glyph->setParticipatesInLayout(showGlyph);
        return;
      }

      bool ready = false;
      if (m_thumbnail != nullptr) {
        if (!m_thumbnailApplied) {
          m_thumbnailApplied = m_image->setSourceRaw(
              renderer, m_thumbnail->rgba.data(), m_thumbnail->rgba.size(), m_thumbnail->width, m_thumbnail->height,
              m_thumbnail->width * 4, PixmapFormat::RGBA
          );
        }
        ready = m_thumbnailApplied;
      } else {
        const int targetSize = static_cast<int>(std::ceil(kListThumbSize * m_scale));
        ready = m_image->setSourceFile(renderer, m_imageSource, {.targetSize = targetSize});
      }
      m_image->setVisible(ready);
      m_image->setParticipatesInLayout(ready);
      m_lead->setVisible(!ready);
      m_lead->setParticipatesInLayout(!ready);
      m_glyph->setVisible(!ready);
      m_glyph->setParticipatesInLayout(!ready);
    }

  private:
    void doLayout(Renderer& renderer) override {
      const float leadPx = kListLeadBoxSize * m_scale;
      const float thumbPx = kListThumbSize * m_scale;
      const float rowW = width();
      const float rowH = height();
      if (m_background != nullptr) {
        m_background->setPosition(0.0F, 0.0F);
        m_background->setSize(rowW, rowH);
      }
      if (m_row != nullptr) {
        m_row->setPosition(0.0F, 0.0F);
        m_row->setSize(rowW, rowH);
      }
      if (m_lead != nullptr) {
        m_lead->setSize(leadPx, leadPx);
      }
      if (m_image != nullptr) {
        m_image->setSize(thumbPx, thumbPx);
      }
      if (m_glyph != nullptr && m_glyph->visible()) {
        const float glyphPx = kListGlyphSize * m_scale;
        m_glyph->setPosition(std::round((leadPx - glyphPx) * 0.5F), std::round((leadPx - glyphPx) * 0.5F));
      }
      if (m_colorSwatch != nullptr && m_colorSwatch->visible()) {
        const float swatchPx = std::round(leadPx * 0.72F);
        const float offset = std::round((leadPx - swatchPx) * 0.5F);
        m_colorSwatch->setPosition(offset, offset);
        m_colorSwatch->setSize(swatchPx, swatchPx);
      }
      if (m_title != nullptr && m_meta != nullptr) {
        const bool showPin = m_pinned || m_hovered || m_selected;
        const bool showDelete = m_hovered || m_selected;
        float actionsW = 0.0F;
        if (showPin) {
          actionsW += kListActionGlyphSize * m_scale + Style::spaceSm * m_scale;
        }
        if (showDelete) {
          actionsW += kListActionGlyphSize * m_scale + Style::spaceSm * m_scale;
        }
        const float textWidth =
            std::max(0.0F, rowW - leadPx - actionsW - Style::spaceMd * m_scale - Style::spaceSm * m_scale * 2.0F);
        m_title->setMaxWidth(textWidth);
        m_meta->setMaxWidth(textWidth);
      }

      InputArea::doLayout(renderer);
    }

    void applyVisualState() {
      if (m_background == nullptr || m_glyph == nullptr || m_title == nullptr || m_meta == nullptr) {
        return;
      }

      const auto& gs = glassSettings();
      m_background->clearBorder();
      if (gs.glassModeActive) {
        m_background->setRadius(shell::panel_surface::itemCornerRadius(nullptr, m_scale));
        if (m_selected) {
          const float selAlpha = shell::panel_surface::isLightGlassTheme() ? 0.26F : 0.32F;
          m_background->setFill(colorSpecFromRole(ColorRole::Primary, selAlpha));
        } else if (m_hovered) {
          m_background->setFill(shell::panel_surface::glassHoverFill(gs.panelCardOpacity));
        } else {
          m_background->setFill(m_listItemBackground.value_or(clearColorSpec()));
        }
      } else {
        m_background->setStyleRadius(Style::radiusMd, m_scale);
        if (m_selected) {
          m_background->setFill(colorSpecFromRole(ColorRole::Primary));
        } else if (m_hovered) {
          m_background->setFill(colorSpecFromRole(ColorRole::Hover));
        } else {
          m_background->setFill(m_listItemBackground.value_or(clearColorSpec()));
        }
      }

      const bool solidSelected = m_selected && !gs.glassModeActive;
      const auto activeRole = solidSelected ? ColorRole::OnPrimary : ColorRole::OnSurface;
      const ColorRole kindRole = m_isImage ? ColorRole::Secondary : ColorRole::Primary;
      if (m_lead != nullptr) {
        if (m_colorSwatch != nullptr && m_colorSwatch->visible()) {
          m_lead->setFill(clearColorSpec());
        } else {
          m_lead->setFill(
              solidSelected ? colorSpecFromRole(ColorRole::OnPrimary, 0.16F) : colorSpecFromRole(kindRole, 0.14F)
          );
        }
      }
      m_glyph->setColor(solidSelected ? colorSpecFromRole(ColorRole::OnPrimary) : colorSpecFromRole(kindRole));
      m_title->setColor(colorSpecFromRole(activeRole));
      m_meta->setColor(
          solidSelected ? colorSpecFromRole(ColorRole::OnPrimary, 0.78F)
                        : colorSpecFromRole(ColorRole::OnSurfaceVariant)
      );
      if (m_pinGlyph != nullptr) {
        const bool showPin = m_pinned || m_hovered || m_selected;
        m_pinGlyph->setVisible(showPin);
        m_pinGlyph->setParticipatesInLayout(showPin);
        m_pinGlyph->setGlyph(m_pinned ? "pinned" : "pin");
        if (solidSelected) {
          m_pinGlyph->setColor(colorSpecFromRole(ColorRole::OnPrimary, m_pinned || m_overlayHovered ? 1.0F : 0.72F));
        } else if (m_pinned || m_overlayHovered) {
          m_pinGlyph->setColor(colorSpecFromRole(ColorRole::Primary));
        } else {
          m_pinGlyph->setColor(colorSpecFromRole(ColorRole::OnSurfaceVariant, 0.60F));
        }
      }
      if (m_deleteGlyph != nullptr) {
        const bool showDelete = m_hovered || m_selected;
        m_deleteGlyph->setVisible(showDelete);
        m_deleteGlyph->setParticipatesInLayout(showDelete);
        if (solidSelected) {
          m_deleteGlyph->setColor(colorSpecFromRole(ColorRole::OnPrimary, m_overlayHovered ? 1.0F : 0.65F));
        } else if (m_overlayHovered) {
          m_deleteGlyph->setColor(colorSpecFromRole(ColorRole::Error));
        } else {
          m_deleteGlyph->setColor(colorSpecFromRole(ColorRole::OnSurfaceVariant, 0.55F));
        }
      }
    }

    float m_scale = 1.0F;
    std::optional<ColorSpec> m_listItemBackground;
    Box* m_background = nullptr;
    Flex* m_row = nullptr;
    Box* m_lead = nullptr;
    Image* m_image = nullptr;
    Glyph* m_glyph = nullptr;
    Box* m_colorSwatch = nullptr;
    Glyph* m_pinGlyph = nullptr;
    Glyph* m_deleteGlyph = nullptr;
    Flex* m_textColumn = nullptr;
    Label* m_title = nullptr;
    Label* m_meta = nullptr;
    std::size_t m_historyIndex = static_cast<std::size_t>(-1);
    bool m_selected = false;
    bool m_hovered = false;
    bool m_overlayHovered = false;
    bool m_isImage = false;
    bool m_isLink = false;
    bool m_pinned = false;
    std::string m_imageSource;
    const ClipboardThumbnailer::Thumbnail* m_thumbnail = nullptr;
    bool m_thumbnailApplied = false;
  };

} // namespace

class ClipboardListAdapter final : public VirtualGridAdapter {
public:
  ClipboardListAdapter(float scale, ClipboardService* clipboard, std::optional<ColorSpec> listItemBackground)
      : m_scale(scale), m_clipboard(clipboard), m_listItemBackground(listItemBackground) {}

  void setRenderer(Renderer* renderer) { m_renderer = renderer; }
  void setFilteredIndices(const std::vector<std::size_t>* indices) { m_filteredIndices = indices; }
  void setOnActivate(std::function<void(std::size_t)> callback) { m_onActivate = std::move(callback); }
  void setOnTogglePin(std::function<void(std::size_t)> callback) { m_onTogglePin = std::move(callback); }
  void setOnDeleteRow(std::function<void(std::size_t)> callback) { m_onDeleteRow = std::move(callback); }
  void setListItemBackground(std::optional<ColorSpec> listItemBackground) { m_listItemBackground = listItemBackground; }

  bool overlayHitTest(
      std::size_t /*index*/, float cellLocalX, float cellLocalY, float cellWidth, float cellHeight
  ) const override {
    return actionAt(cellLocalX, cellLocalY, cellWidth, cellHeight) != RowAction::None;
  }

  void applyOverlayHover(Node& tile, bool hovered) override {
    static_cast<ClipboardListRow&>(tile).setOverlayHovered(hovered);
  }

  bool
  onPointerPress(std::size_t index, float cellLocalX, float cellLocalY, float cellWidth, float cellHeight) override {
    const RowAction action = actionAt(cellLocalX, cellLocalY, cellWidth, cellHeight);
    if (action != RowAction::None) {
      m_pressedIndex = index;
      m_pressedAction = action;
      return true;
    }
    m_pressedIndex.reset();
    m_pressedAction = RowAction::None;
    return false;
  }

  PointerReleaseResult onPointerRelease(std::optional<std::size_t> index) override {
    const auto pressed = m_pressedIndex;
    const RowAction action = m_pressedAction;
    m_pressedIndex.reset();
    m_pressedAction = RowAction::None;
    if (pressed.has_value() && index == pressed) {
      if (action == RowAction::Pin && m_onTogglePin) {
        m_onTogglePin(*pressed);
        return {.rebind = true};
      }
      if (action == RowAction::Delete && m_onDeleteRow) {
        m_onDeleteRow(*pressed);
        return {.rebind = true};
      }
    }
    return {};
  }

  void onPointerCancel() override {
    m_pressedIndex.reset();
    m_pressedAction = RowAction::None;
  }

  std::size_t itemCount() const override { return m_filteredIndices == nullptr ? 0 : m_filteredIndices->size(); }

  [[nodiscard]] std::unique_ptr<Node> createTile() override {
    return std::make_unique<ClipboardListRow>(m_scale, m_listItemBackground);
  }

  void bindTile(Node& tile, std::size_t index, bool selected, bool hovered) override {
    if (m_renderer == nullptr
        || m_clipboard == nullptr
        || m_filteredIndices == nullptr
        || index >= m_filteredIndices->size()) {
      return;
    }
    const std::size_t historyIndex = (*m_filteredIndices)[index];
    const auto& history = m_clipboard->history();
    if (historyIndex >= history.size()) {
      return;
    }
    auto* row = static_cast<ClipboardListRow*>(&tile);
    row->setListItemBackground(m_listItemBackground);
    std::string imageSource;
    const ClipboardThumbnailer::Thumbnail* thumbnail = nullptr;
    if (history[historyIndex].isImage()) {
      // Thumbnails are applied as raw pixels, so size them for the output's buffer scale.
      const float renderScale = m_renderer->renderScale() > 0.0F ? m_renderer->renderScale() : 1.0F;
      const int targetPx = static_cast<int>(std::ceil(kListThumbSize * m_scale * renderScale));
      if (const auto lookup = m_clipboard->imageThumbnail(historyIndex, targetPx); lookup.supported) {
        thumbnail = lookup.thumbnail;
      } else {
        imageSource = m_clipboard->imageDataUri(historyIndex).value_or("");
      }
    }
    row->bind(
        *m_renderer, history[historyIndex], historyIndex, row->width(), row->height(), selected, hovered && !selected,
        std::move(imageSource), thumbnail
    );
  }

  void onActivate(std::size_t index) override {
    if (m_onActivate) {
      m_onActivate(index);
    }
  }

private:
  enum class RowAction : std::uint8_t {
    None = 0,
    Pin,
    Delete,
  };

  RowAction actionAt(float cellLocalX, float cellLocalY, float cellWidth, float cellHeight) const {
    if (cellLocalY < 0.0F || cellLocalY > cellHeight) {
      return RowAction::None;
    }
    const float sidePad = Style::spaceSm * m_scale;
    const float hitW = (kListActionGlyphSize + Style::spaceXs * 2.0F) * m_scale;
    if (Style::rtl()) {
      const float deleteXMax = sidePad + hitW;
      const float pinXMax = deleteXMax + hitW;
      if (cellLocalX >= 0.0F && cellLocalX <= deleteXMax) {
        return RowAction::Delete;
      }
      if (cellLocalX > deleteXMax && cellLocalX <= pinXMax) {
        return RowAction::Pin;
      }
      return RowAction::None;
    }
    const float deleteXMin = cellWidth - sidePad - hitW;
    const float pinXMin = deleteXMin - hitW;
    if (cellLocalX >= deleteXMin && cellLocalX <= cellWidth) {
      return RowAction::Delete;
    }
    if (cellLocalX >= pinXMin && cellLocalX < deleteXMin) {
      return RowAction::Pin;
    }
    return RowAction::None;
  }

  float m_scale = 1.0F;
  ClipboardService* m_clipboard = nullptr;
  std::optional<ColorSpec> m_listItemBackground;
  Renderer* m_renderer = nullptr;
  const std::vector<std::size_t>* m_filteredIndices = nullptr;
  std::function<void(std::size_t)> m_onActivate;
  std::function<void(std::size_t)> m_onTogglePin;
  std::function<void(std::size_t)> m_onDeleteRow;
  std::optional<std::size_t> m_pressedIndex;
  RowAction m_pressedAction = RowAction::None;
};

ClipboardPanel::ClipboardPanel(ClipboardService* clipboard, ConfigService* config, AsyncTextureCache* asyncTextures)
    : m_clipboard(clipboard), m_config(config), m_asyncTextures(asyncTextures) {
  if (m_clipboard != nullptr) {
    m_clipboard->setThumbnailReadyCallback([this] {
      if (m_listGrid != nullptr) {
        m_listGrid->notifyDataChanged();
        PanelManager::instance().refresh();
      }
    });
  }
}

ClipboardPanel::~ClipboardPanel() {
  if (m_clipboard != nullptr) {
    m_clipboard->setThumbnailReadyCallback({});
  }
}

PanelPlacement ClipboardPanel::panelPlacement() const noexcept {
  return m_config != nullptr ? m_config->config().shell.panel.clipboardPlacement : PanelPlacement::Floating;
}

std::string ClipboardPanel::panelScreenPosition() const {
  return m_config != nullptr ? m_config->config().shell.panel.clipboardPosition : "top_center";
}

void ClipboardPanel::setActivateCallback(std::function<void(const ClipboardEntry&)> callback) {
  m_activateCallback = std::move(callback);
}

void ClipboardPanel::create() {
  const float scale = contentScale();
  const float cardOpacity = panelCardOpacity();
  auto rootLayout = ui::column({
      .out = &m_rootLayout,
      .align = FlexAlign::Stretch,
      .gap = Style::spaceSm * scale,
  });

  auto focusArea = ui::inputArea({});
  focusArea->setFocusable(true);
  focusArea->setTabStop(false);
  focusArea->setVisible(false);
  focusArea->setOnKeyDown([this](const InputArea::KeyData& key) {
    if (key.pressed) {
      handleKeyEvent(key.sym, key.modifiers);
    }
  });
  m_focusArea = static_cast<InputArea*>(rootLayout->addChild(std::move(focusArea)));

  // Top Spotlight-style borderless search bar + subtle ghost clear/close actions
  auto searchBar = ui::row(
      {
          .out = &m_searchBar,
          .align = FlexAlign::Center,
          .gap = Style::spaceSm * scale,
          .paddingV = 0.0F,
          .paddingH = Style::spaceSm * scale,
          .minHeight = 46.0F * scale,
          .flexGrow = 1.0F,
          .configure =
              [](Flex& bar) {
                bar.setSkipGlass(true);
                bar.clearFill();
                bar.clearBorder();
              },
      },
      ui::glyph({
          .out = &m_searchGlyph,
          .glyph = "search",
          .glyphSize = 19.0F * scale,
          .color = colorSpecFromRole(ColorRole::OnSurfaceVariant),
          .configure = [](Glyph& glyph) { glyph.setHitTestVisible(false); },
      }),
      ui::input({
          .out = &m_filterInput,
          .placeholder = i18n::tr("clipboard.filter-placeholder"),
          .fontSize = Style::fontSizeTitle * scale,
          .controlHeight = 42.0F * scale,
          .horizontalPadding = Style::spaceXs * scale,
          .clearButtonEnabled = true,
          .frameVisible = false,
          .surfaceOpacity = cardOpacity,
          .flexGrow = 1.0F,
          .onChange = [this](const std::string& text) { onFilterChanged(text); },
          .onSubmit = [this](const std::string& /*text*/) { activateSelected(); },
          .onKeyEvent = [this](std::uint32_t sym, std::uint32_t modifiers) { return handleKeyEvent(sym, modifiers); },
      })
  );

  auto topHeaderRow = ui::row(
      {.align = FlexAlign::Center, .gap = Style::spaceXs * scale}, std::move(searchBar),
      ui::button({
          .out = &m_clearHistoryButton,
          .glyph = "trash",
          .glyphSize = Style::fontSizeBody * scale,
          .customPalette = ghostIconPalette(m_config, cardOpacity, true, false),
          .tooltip = i18n::tr("clipboard.actions.clear-all"),
          .minWidth = Style::controlHeightSm * scale,
          .minHeight = Style::controlHeightSm * scale,
          .padding = Style::spaceXs * scale,
          .radius = Style::controlHeightSm * 0.5F * scale,
          .onClick = [this] { requestClearUnpinnedHistory(); },
      })
  );
  if (Style::closeButtonsEnabled()) {
    topHeaderRow->addChild(
        ui::button({
            .out = &m_closeButton,
            .glyph = "close",
            .glyphSize = Style::fontSizeBody * scale,
            .customPalette = ghostIconPalette(m_config, cardOpacity, false, false),
            .minWidth = Style::controlHeightSm * scale,
            .minHeight = Style::controlHeightSm * scale,
            .padding = Style::spaceXs * scale,
            .radius = Style::controlHeightSm * 0.5F * scale,
            .onClick = [] { PanelManager::instance().close(); },
        })
    );
  }
  rootLayout->addChild(std::move(topHeaderRow));

  // Category filter pills row (All, Text, Image, Pinned)
  auto makeFilterPill = [this, scale, cardOpacity](Button** out, std::string text, FilterCategory category) {
    return ui::button({
        .out = out,
        .text = std::move(text),
        .fontSize = Style::fontSizeCaption * scale,
        .controlHeight = 28.0F * scale,
        .customPalette = filterChipPalette(m_config, cardOpacity, category == m_filterCategory),
        .paddingV = 0.0F,
        .paddingH = Style::spaceMd * scale,
        .radius = 14.0F * scale,
        .onClick = [this, category] { setFilterCategory(category); },
    });
  };

  auto filterRow = ui::row(
      {
          .out = &m_filterRow,
          .align = FlexAlign::Center,
          .gap = Style::spaceXs * scale,
      },
      makeFilterPill(&m_filterAllButton, i18n::tr("control-center.notifications.filter.all"), FilterCategory::All),
      makeFilterPill(&m_filterTextButton, i18n::tr("settings.widgets.types.text"), FilterCategory::Text),
      makeFilterPill(&m_filterImageButton, i18n::tr("clipboard.entry.image"), FilterCategory::Image),
      makeFilterPill(&m_filterPinnedButton, i18n::tr("launcher.browser.sections.pinned"), FilterCategory::Pinned)
  );
  rootLayout->addChild(std::move(filterRow));

  rootLayout->addChild(
      ui::box({
          .out = &m_headerDivider,
          .fill = hairlineColor(m_config),
          .height = 1.0F,
          .configure = [](Box& box) { box.setSkipGlass(true); },
      })
  );

  auto clearConfirmPanel = makeInlineConfirmPanel(&m_clearConfirmPanel, scale);
  clearConfirmPanel->addChild(
      ui::label({
          .text = i18n::tr("clipboard.confirm.clear-title"),
          .fontSize = Style::fontSizeBody * scale,
          .fontWeight = FontWeight::Bold,
          .color = colorSpecFromRole(ColorRole::OnErrorContainer),
      })
  );
  clearConfirmPanel->addChild(
      ui::label({
          .out = &m_clearConfirmDesc,
          .text = i18n::tr("clipboard.confirm.clear-desc"),
          .fontSize = Style::fontSizeCaption * scale,
          .color = colorSpecFromRole(ColorRole::OnErrorContainer),
      })
  );
  clearConfirmPanel->addChild(
      ui::row(
          {.align = FlexAlign::Center, .gap = Style::spaceSm * scale}, ui::spacer(),
          makeConfirmButton(
              nullptr, i18n::tr("common.actions.cancel"), ButtonVariant::Ghost, scale,
              [this] {
                resetClearConfirmation();
                updateListState();
                PanelManager::instance().refresh();
              }
          ),
          makeConfirmButton(
              &m_clearKeepPinnedButton, i18n::tr("clipboard.actions.keep-pinned"), ButtonVariant::Default, scale,
              [this] { clearUnpinnedHistory(); }
          ),
          makeConfirmButton(
              nullptr, i18n::tr("clipboard.actions.clear-all"), ButtonVariant::Destructive, scale,
              [this] { clearAllHistory(); }, "trash"
          )
      )
  );
  rootLayout->addChild(std::move(clearConfirmPanel));

  auto deleteConfirmPanel = makeInlineConfirmPanel(&m_deleteConfirmPanel, scale);
  deleteConfirmPanel->addChild(
      ui::label({
          .text = i18n::tr("clipboard.confirm.delete-title"),
          .fontSize = Style::fontSizeBody * scale,
          .fontWeight = FontWeight::Bold,
          .color = colorSpecFromRole(ColorRole::OnErrorContainer),
      })
  );
  deleteConfirmPanel->addChild(
      ui::label({
          .text = i18n::tr("clipboard.confirm.delete-desc"),
          .fontSize = Style::fontSizeCaption * scale,
          .color = colorSpecFromRole(ColorRole::OnErrorContainer),
      })
  );
  deleteConfirmPanel->addChild(
      ui::row(
          {.align = FlexAlign::Center, .gap = Style::spaceSm * scale}, ui::spacer(),
          makeConfirmButton(
              nullptr, i18n::tr("common.actions.cancel"), ButtonVariant::Ghost, scale,
              [this] {
                resetDeleteConfirmation();
                updatePreviewActions();
                PanelManager::instance().refresh();
              }
          ),
          makeConfirmButton(
              nullptr, i18n::tr("clipboard.actions.delete-item"), ButtonVariant::Destructive, scale,
              [this] { deleteSelectedEntry(); }, "trash"
          )
      )
  );
  rootLayout->addChild(std::move(deleteConfirmPanel));

  auto contentRow = ui::row({
      .align = FlexAlign::Stretch,
      .gap = Style::spaceMd * scale,
      .flexGrow = 1.0F,
  });

  auto sidebar = ui::column({
      .out = &m_sidebar,
      .align = FlexAlign::Stretch,
      .gap = Style::spaceXs * scale,
      .flexGrow = 2.0F,
  });

  const bool listItemBackground = m_config != nullptr && m_config->config().shell.panel.listItemBackground;
  m_listAdapter = std::make_unique<ClipboardListAdapter>(
      scale, m_clipboard,
      listItemBackground ? std::optional(shell::panel_surface::subtleItemFillColor(m_config, cardOpacity))
                         : std::nullopt
  );
  m_listAdapter->setFilteredIndices(&m_filteredIndices);
  m_listAdapter->setOnActivate([this](std::size_t index) {
    if (m_selectedIndex == index) {
      activateSelected();
      return;
    }
    selectIndex(index);
  });
  m_listAdapter->setOnTogglePin([this](std::size_t index) {
    if (m_clipboard == nullptr || index >= m_filteredIndices.size()) {
      return;
    }
    const std::size_t historyIndex = m_filteredIndices[index];
    const auto& history = m_clipboard->history();
    if (historyIndex >= history.size()) {
      return;
    }
    const std::string storageId = history[historyIndex].storageId;
    if (!m_clipboard->setEntryPinned(historyIndex, !history[historyIndex].pinned)) {
      return;
    }
    selectByStorageId(storageId);
    m_pendingScrollToSelected = true;
    PanelManager::instance().refresh();
  });
  m_listAdapter->setOnDeleteRow([this](std::size_t index) { requestDeleteEntryAt(index); });

  sidebar->addChild(
      ui::virtualGridView({
          .out = &m_listGrid,
          .contentScale = scale,
          .columns = 1,
          .cellHeight = kRowHeightEstimate * scale,
          .squareCells = false,
          .columnGap = 0.0F,
          .rowGap = Style::spaceXs * scale,
          .overscanRows = kListOverscanRows,
          .itemCursorShape = WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_POINTER,
          .scrollbarVisible = true,
          .adapter = m_listAdapter.get(),
          .flexGrow = 1.0F,
      })
  );

  sidebar->addChild(
      ui::column(
          {
              .out = &m_listEmptyState,
              .align = FlexAlign::Center,
              .justify = FlexJustify::Center,
              .gap = Style::spaceSm * scale,
              .padding = Style::spaceLg * scale,
              .flexGrow = 1.0F,
              .visible = false,
              .participatesInLayout = false,
          },
          ui::glyph({
              .out = &m_listEmptyGlyph,
              .glyph = "clipboard",
              .glyphSize = 36.0F * scale,
              .color = colorSpecFromRole(ColorRole::OnSurfaceVariant, 0.55F),
          }),
          ui::label({
              .out = &m_listEmptyLabel,
              .fontSize = Style::fontSizeBody * scale,
              .fontWeight = FontWeight::Medium,
              .color = colorSpecFromRole(ColorRole::OnSurfaceVariant),
              .textAlign = TextAlign::Center,
          })
      )
  );

  contentRow->addChild(std::move(sidebar));

  contentRow->addChild(
      ui::box({
          .out = &m_verticalDivider,
          .fill = hairlineColor(m_config),
          .width = 1.0F,
          .configure = [](Box& box) { box.setSkipGlass(true); },
      })
  );

  auto preview = ui::column({
      .out = &m_previewCard,
      .align = FlexAlign::Stretch,
      .gap = Style::spaceSm * scale,
      .flexGrow = 3.0F,
  });

  auto previewScroll = ui::scrollView({
      .out = &m_previewScrollView,
      .contentScale = scale,
      .scrollbarVisible = true,
      .flexGrow = 1.0F,
      .configure = [scale](ScrollView& scrollView) {
        scrollView.setSkipGlass(true);
        scrollView.clearFill();
        scrollView.clearBorder();
        setSubtreeSkipGlass(scrollView);
        scrollView.setViewportPaddingH(Style::spaceMd * scale);
        scrollView.setViewportPaddingV(Style::spaceMd * scale);
      },
  });
  m_previewContent = previewScroll->content();
  m_previewContent->setDirection(FlexDirection::Vertical);
  m_previewContent->setAlign(FlexAlign::Start);
  m_previewContent->setGap(Style::spaceSm * scale);
  preview->addChild(std::move(previewScroll));

  auto previewFooter = ui::row(
      {
          .out = &m_previewFooter,
          .align = FlexAlign::Center,
          .justify = FlexJustify::SpaceBetween,
          .gap = Style::spaceSm * scale,
          .minHeight = Style::controlHeightSm * scale,
      },
      ui::label({
          .out = &m_previewMeta,
          .fontSize = Style::fontSizeCaption * scale,
          .color = colorSpecFromRole(ColorRole::OnSurfaceVariant),
          .maxLines = 1,
          .ellipsize = TextEllipsize::End,
          .flexGrow = 1.0F,
      }),
      ui::row(
          {.align = FlexAlign::Center, .gap = Style::spaceXs * scale},
          makeCompactIconButton(
              &m_imageActionButton, "photo-edit", ButtonVariant::Default, scale, [this] { runImageAction(); }, false,
              false
          ),
          ui::button({
              .out = &m_pinButton,
              .text = i18n::tr("tray.menu.pin"),
              .glyph = "pin",
              .fontSize = Style::fontSizeCaption * scale,
              .glyphSize = Style::fontSizeCaption * scale,
              .controlHeight = Style::controlHeightSm * scale,
              .customPalette = glassPillPalette(m_config, scale, cardOpacity, false),
              .paddingV = 0.0F,
              .paddingH = Style::spaceMd * scale,
              .radius = glassSettings().glassModeActive ? Style::controlHeightSm * 0.5F * scale
                                                        : Style::scaledRadiusMd(scale),
              .onClick = [this] { togglePinSelected(); },
          }),
          ui::button({
              .out = &m_deleteEntryButton,
              .glyph = "trash",
              .glyphSize = Style::fontSizeBody * scale,
              .customPalette = glassDestructiveActionPalette(m_config, scale, cardOpacity, false),
              .tooltip = i18n::tr("clipboard.actions.delete-item"),
              .minWidth = Style::controlHeightSm * scale,
              .minHeight = Style::controlHeightSm * scale,
              .padding = Style::spaceXs * scale,
              .radius = glassSettings().glassModeActive ? Style::controlHeightSm * 0.5F * scale
                                                        : Style::scaledRadiusMd(scale),
              .onClick = [this] { requestDeleteSelectedEntry(); },
          }),
          ui::button({
              .out = &m_copyButton,
              .text = i18n::tr("settings.schema.keybinds.copy.label"),
              .glyph = "copy",
              .fontSize = Style::fontSizeCaption * scale,
              .glyphSize = Style::fontSizeCaption * scale,
              .controlHeight = Style::controlHeightSm * scale,
              .customPalette = glassPillPalette(m_config, scale, cardOpacity, true),
              .paddingV = 0.0F,
              .paddingH = Style::spaceMd * scale,
              .radius = glassSettings().glassModeActive ? Style::controlHeightSm * 0.5F * scale
                                                        : Style::scaledRadiusMd(scale),
              .onClick = [this] { activateSelected(false); },
          })
      )
  );
  preview->addChild(std::move(previewFooter));

  contentRow->addChild(std::move(preview));
  rootLayout->addChild(std::move(contentRow));

  setRoot(std::move(rootLayout));
  if (m_animations != nullptr) {
    root()->setAnimationManager(m_animations);
  }

  schedulePreviewPayloadRefresh(false);
}

void ClipboardPanel::doLayout(Renderer& renderer, float width, float height) {
  if (m_rootLayout == nullptr
      || m_sidebar == nullptr
      || m_previewCard == nullptr
      || m_listGrid == nullptr
      || m_previewScrollView == nullptr) {
    return;
  }

  m_lastWidth = width;
  m_lastHeight = height;

  m_focusArea->setPosition(0.0F, 0.0F);
  m_focusArea->setSize(1.0F, 1.0F);

  if (m_listAdapter != nullptr) {
    m_listAdapter->setRenderer(&renderer);
  }

  const float rowHeight = listRowHeight(renderer, contentScale());
  if (std::abs(rowHeight - m_listRowHeight) >= 0.5F) {
    m_listRowHeight = rowHeight;
    m_listGrid->setCellHeight(rowHeight);
  }

  // Flex layout handles all sizing: listGrid fills remaining sidebar height
  // (flexGrow), preview fills remaining root width (flexGrow), previewScroll
  // fills remaining preview height (flexGrow). Stretch alignment propagates
  // cross-axis sizes.
  m_rootLayout->setSize(width, height);
  m_rootLayout->layout(renderer);

  bool relayoutNeeded = false;
  const float previewScrollH = m_previewScrollView->height();
  if (m_lastPreviewWidth != m_previewScrollView->contentViewportWidth() || m_lastPreviewHeight != previewScrollH) {
    rebuildPreview(renderer, m_previewScrollView->contentViewportWidth(), previewScrollH);
    relayoutNeeded = true;
  }

  if (m_previewFooter != nullptr && m_previewMeta != nullptr && m_previewFooter->children().size() >= 2) {
    const float buttonsW = m_previewFooter->children()[1]->width();
    const float metaMaxW = std::max(1.0F, m_previewFooter->width() - buttonsW - Style::spaceSm * contentScale());
    if (std::abs(m_previewMeta->maxWidth() - metaMaxW) >= 0.5F) {
      m_previewMeta->setMaxWidth(metaMaxW);
      relayoutNeeded = true;
    }
  }

  if (relayoutNeeded) {
    m_rootLayout->layout(renderer);
  }

  if (m_pendingScrollToSelected) {
    scrollToSelected();
    m_pendingScrollToSelected = false;
  }
}

void ClipboardPanel::doUpdate(Renderer& renderer) {
  updatePreviewActions();

  if (m_clipboard == nullptr || m_lastWidth <= 0.0F) {
    return;
  }

  if (m_lastChangeSerial != m_clipboard->changeSerial()) {
    // The history moved underneath us (an IPC clear, another app's copy, a trim). A pending
    // confirmation was armed against contents that are no longer on screen.
    resetClearConfirmation();
    resetDeleteConfirmation();
    applyFilter();
    if (m_filteredIndices.empty()) {
      m_selectedIndex = 0;
    } else if (m_selectedIndex >= m_filteredIndices.size()) {
      m_selectedIndex = m_filteredIndices.size() - 1;
    }

    m_lastChangeSerial = m_clipboard->changeSerial();
    updateListState();
    if (m_listGrid != nullptr) {
      m_listGrid->notifyDataChanged();
      m_listGrid->setSelectedIndex(
          m_filteredIndices.empty() ? std::nullopt : std::optional<std::size_t>(m_selectedIndex)
      );
    }

    schedulePreviewPayloadRefresh(false);
    const float previewWidth =
        m_previewScrollView != nullptr ? m_previewScrollView->contentViewportWidth() : m_lastWidth;
    const float previewHeight = m_previewScrollView != nullptr ? m_previewScrollView->height() : m_lastHeight;
    rebuildPreview(renderer, previewWidth, previewHeight);
    PanelManager::instance().requestLayout();
  }
}

void ClipboardPanel::onOpen(std::string_view /*context*/) {
  m_selectedIndex = 0;
  m_previewPayloadIndex = static_cast<std::size_t>(-1);
  m_pendingPreviewPayloadIndex = static_cast<std::size_t>(-1);
  m_previewPayloadDebounceTimer.stop();
  m_lastPreviewWidth = -1.0F;
  m_lastPreviewHeight = -1.0F;
  m_pendingScrollToSelected = false;
  m_filterCategory = FilterCategory::All;
  m_filterQuery.clear();
  m_pendingFilterQuery.clear();
  m_filterDebounceTimer.stop();
  if (m_filterInput != nullptr) {
    m_filterInput->setValue("");
  }
  applyFilter();
  updateListState();
  applyGlassChrome(panelCardOpacity());
  if (m_listGrid != nullptr) {
    m_listGrid->notifyDataChanged();
    m_listGrid->setSelectedIndex(
        m_filteredIndices.empty() ? std::nullopt : std::optional<std::size_t>(m_selectedIndex)
    );
    m_listGrid->scrollView().setScrollOffset(0.0F);
  }
  m_lastChangeSerial = m_clipboard != nullptr ? m_clipboard->changeSerial() : 0;
  // Defer payload/image preview loading until after the first frame paints.
  schedulePreviewPayloadRefresh(true);
}

void ClipboardPanel::onClose() {
  resetDeleteConfirmation();
  resetClearConfirmation();
  if (m_listGrid != nullptr) {
    m_listGrid->setAdapter(nullptr);
  }
  m_listAdapter.reset();
  m_rootLayout = nullptr;
  m_focusArea = nullptr;
  m_searchBar = nullptr;
  m_searchGlyph = nullptr;
  m_filterRow = nullptr;
  m_filterAllButton = nullptr;
  m_filterTextButton = nullptr;
  m_filterImageButton = nullptr;
  m_filterPinnedButton = nullptr;
  m_headerDivider = nullptr;
  m_sidebar = nullptr;
  m_clearHistoryButton = nullptr;
  m_clearKeepPinnedButton = nullptr;
  m_clearConfirmPanel = nullptr;
  m_clearConfirmDesc = nullptr;
  m_closeButton = nullptr;
  m_filterInput = nullptr;
  m_listGrid = nullptr;
  m_listEmptyState = nullptr;
  m_listEmptyGlyph = nullptr;
  m_listEmptyLabel = nullptr;
  m_verticalDivider = nullptr;
  m_filteredIndices.clear();
  m_previewCard = nullptr;
  m_previewFooter = nullptr;
  m_previewMeta = nullptr;
  m_imageActionButton = nullptr;
  m_pinButton = nullptr;
  m_copyButton = nullptr;
  m_deleteEntryButton = nullptr;
  m_deleteConfirmPanel = nullptr;
  m_previewScrollView = nullptr;
  m_previewContent = nullptr;
  m_previewImage = nullptr;
  m_previewPlaceholder = nullptr;
  m_previewPayloadDebounceTimer.stop();
  m_filterDebounceTimer.stop();
  m_pendingFilterQuery.clear();
  m_filterQuery.clear();
  clearReleasedRoot();
  m_lastWidth = 0.0F;
  m_lastHeight = 0.0F;
  m_pendingScrollToSelected = false;

  if (m_clipboard != nullptr) {
    m_clipboard->evictAllPayloads();
  }
  if (m_asyncTextures != nullptr) {
    DeferredCall::callLater([asyncTextures = m_asyncTextures] { asyncTextures->trimUnused(0); });
  }
}

InputArea* ClipboardPanel::initialFocusArea() const {
  return m_filterInput != nullptr ? m_filterInput->inputArea() : m_focusArea;
}

bool ClipboardPanel::handleGlobalKey(
    std::uint32_t sym, std::uint32_t modifiers, bool pressed, bool preedit, bool /*repeat*/
) {
  if (!pressed || preedit) {
    return false;
  }

  auto& dispatcher = PanelManager::instance().inputDispatcher();
  InputArea* focused = dispatcher.focusedArea();
  if (focused != nullptr) {
    if (!isDescendantOf(focused, m_rootLayout)) {
      return false;
    }
    if (focused->textInputClient() != nullptr) {
      return false;
    }
    if (dynamic_cast<Button*>(focused->parent()) != nullptr
        && (KeybindMatcher::matches(KeybindAction::Validate, sym, modifiers)
            || sym == XKB_KEY_Return
            || sym == XKB_KEY_KP_Enter
            || sym == XKB_KEY_space)) {
      return false;
    }
  }

  return handleKeyEvent(sym, modifiers);
}

void ClipboardPanel::applyGlassChrome(float opacity) {
  const float scale = contentScale();
  if (m_searchBar != nullptr) {
    m_searchBar->setSkipGlass(true);
    m_searchBar->clearFill();
    m_searchBar->clearBorder();
  }
  const ColorSpec dividerColor = hairlineColor(m_config);
  if (m_headerDivider != nullptr) {
    m_headerDivider->setFill(dividerColor);
  }
  if (m_verticalDivider != nullptr) {
    m_verticalDivider->setFill(dividerColor);
  }
  if (m_clearHistoryButton != nullptr) {
    m_clearHistoryButton->setCustomPalette(ghostIconPalette(m_config, opacity, true, m_clearConfirm));
  }
  if (m_closeButton != nullptr) {
    m_closeButton->setCustomPalette(ghostIconPalette(m_config, opacity, false, false));
  }
  if (m_copyButton != nullptr) {
    m_copyButton->setCustomPalette(glassPillPalette(m_config, scale, opacity, true));
  }
  if (m_previewScrollView != nullptr) {
    m_previewScrollView->setSkipGlass(true);
    m_previewScrollView->clearFill();
    m_previewScrollView->clearBorder();
    setSubtreeSkipGlass(*m_previewScrollView);
  }
  updateFilterPills();
}

void ClipboardPanel::onPanelCardOpacityChanged(float opacity) {
  applyGlassChrome(opacity);
  if (m_filterInput != nullptr) {
    m_filterInput->setSurfaceOpacity(opacity);
  }
  if (m_listAdapter != nullptr) {
    const bool listItemBackground = m_config != nullptr && m_config->config().shell.panel.listItemBackground;
    m_listAdapter->setListItemBackground(
        listItemBackground ? std::optional(shell::panel_surface::subtleItemFillColor(m_config, opacity)) : std::nullopt
    );
    if (m_listGrid != nullptr) {
      m_listGrid->notifyDataChanged();
    }
  }
}

void ClipboardPanel::schedulePreviewPayloadRefresh(bool debounced) {
  const std::size_t historyIndex = selectedHistoryIndex();
  if (m_clipboard == nullptr || historyIndex == static_cast<std::size_t>(-1)) {
    m_previewPayloadDebounceTimer.stop();
    m_previewPayloadIndex = static_cast<std::size_t>(-1);
    m_pendingPreviewPayloadIndex = static_cast<std::size_t>(-1);
    m_lastPreviewWidth = -1.0F;
    m_lastPreviewHeight = -1.0F;
    return;
  }

  if (!debounced || historyIndex == m_previewPayloadIndex) {
    m_previewPayloadDebounceTimer.stop();
    m_previewPayloadIndex = historyIndex;
    m_pendingPreviewPayloadIndex = static_cast<std::size_t>(-1);
    m_lastPreviewWidth = -1.0F;
    m_lastPreviewHeight = -1.0F;
    return;
  }

  m_pendingPreviewPayloadIndex = historyIndex;
  m_lastPreviewWidth = -1.0F;
  m_lastPreviewHeight = -1.0F;
  m_previewPayloadDebounceTimer.start(kPreviewPayloadDebounceInterval, [this] {
    if (m_pendingPreviewPayloadIndex == static_cast<std::size_t>(-1)) {
      return;
    }
    m_previewPayloadIndex = m_pendingPreviewPayloadIndex;
    m_pendingPreviewPayloadIndex = static_cast<std::size_t>(-1);
    m_lastPreviewWidth = -1.0F;
    m_lastPreviewHeight = -1.0F;
    PanelManager::instance().refresh();
  });
}

void ClipboardPanel::updateFilterPills() {
  static const std::deque<ClipboardEntry> kNoHistory;
  const auto& history = m_clipboard != nullptr ? m_clipboard->history() : kNoHistory;
  std::size_t textCount = 0;
  std::size_t imageCount = 0;
  std::size_t pinnedCount = 0;
  for (const auto& entry : history) {
    if (entry.isImage()) {
      ++imageCount;
    } else {
      ++textCount;
    }
    if (entry.pinned) {
      ++pinnedCount;
    }
  }

  const float scale = contentScale();
  const float opacity = panelCardOpacity();
  const auto updatePill = [this, scale,
                           opacity](Button* btn, FilterCategory cat, std::string label, std::size_t count) {
    if (btn == nullptr) {
      return;
    }
    if (count > 0) {
      label += "  " + std::to_string(count);
    }
    btn->setText(label);
    btn->setCustomPalette(filterChipPalette(m_config, opacity, m_filterCategory == cat));
  };
  updatePill(
      m_filterAllButton, FilterCategory::All, i18n::tr("control-center.notifications.filter.all"), history.size()
  );
  updatePill(m_filterTextButton, FilterCategory::Text, i18n::tr("settings.widgets.types.text"), textCount);
  updatePill(m_filterImageButton, FilterCategory::Image, i18n::tr("clipboard.entry.image"), imageCount);
  updatePill(m_filterPinnedButton, FilterCategory::Pinned, i18n::tr("launcher.browser.sections.pinned"), pinnedCount);
}

void ClipboardPanel::setFilterCategory(FilterCategory category) {
  if (m_filterCategory == category) {
    return;
  }
  m_filterCategory = category;
  resetDeleteConfirmation();
  applyFilter();
  m_selectedIndex = 0;
  updateListState();
  if (m_listGrid != nullptr) {
    m_listGrid->notifyDataChanged();
    m_listGrid->setSelectedIndex(
        m_filteredIndices.empty() ? std::nullopt : std::optional<std::size_t>(m_selectedIndex)
    );
  }
  schedulePreviewPayloadRefresh(true);
  m_pendingScrollToSelected = true;
  PanelManager::instance().refresh();
}

void ClipboardPanel::cycleFilterCategory(bool backwards) {
  constexpr FilterCategory kOrder[] = {
      FilterCategory::All,
      FilterCategory::Text,
      FilterCategory::Image,
      FilterCategory::Pinned,
  };
  const int count = static_cast<int>(std::size(kOrder));
  int idx = 0;
  for (int i = 0; i < count; ++i) {
    if (kOrder[i] == m_filterCategory) {
      idx = i;
      break;
    }
  }
  const int next = (idx + (backwards ? count - 1 : 1)) % count;
  setFilterCategory(kOrder[next]);
}

void ClipboardPanel::updateListState() {
  static const std::deque<ClipboardEntry> kNoHistory;
  const auto& history = m_clipboard != nullptr ? m_clipboard->history() : kNoHistory;
  const bool empty = history.empty() || m_filteredIndices.empty();
  const bool hasHistory = !history.empty();
  const bool hasPinned = std::ranges::any_of(history, [](const ClipboardEntry& entry) { return entry.pinned; });
  const bool hasUnpinned = std::ranges::any_of(history, [](const ClipboardEntry& entry) { return !entry.pinned; });
  const bool showKeepPinnedChoice = hasPinned && hasUnpinned;
  if (!hasHistory) {
    resetClearConfirmation();
  }

  updateFilterPills();

  if (m_clearHistoryButton != nullptr) {
    m_clearHistoryButton->setVisible(hasHistory);
    m_clearHistoryButton->setParticipatesInLayout(hasHistory);
    m_clearHistoryButton->setGlyph(m_clearConfirm ? "warning" : "trash");
    m_clearHistoryButton->setCustomPalette(
        glassDestructiveActionPalette(m_config, contentScale(), panelCardOpacity(), m_clearConfirm)
    );
  }
  if (m_clearConfirmPanel != nullptr) {
    m_clearConfirmPanel->setVisible(hasHistory && m_clearConfirm);
    m_clearConfirmPanel->setParticipatesInLayout(hasHistory && m_clearConfirm);
  }
  if (m_clearKeepPinnedButton != nullptr) {
    const bool showKeepPinned = showKeepPinnedChoice && m_clearConfirm;
    m_clearKeepPinnedButton->setVisible(showKeepPinned);
    m_clearKeepPinnedButton->setParticipatesInLayout(showKeepPinned);
    m_clearKeepPinnedButton->setEnabled(hasUnpinned);
  }
  if (m_clearConfirmDesc != nullptr) {
    if (!hasPinned) {
      m_clearConfirmDesc->setText(i18n::tr("clipboard.confirm.clear-desc-no-pinned"));
    } else if (!hasUnpinned) {
      m_clearConfirmDesc->setText(i18n::tr("clipboard.confirm.clear-desc-all-pinned"));
    } else {
      m_clearConfirmDesc->setText(i18n::tr("clipboard.confirm.clear-desc"));
    }
  }

  const bool noMatches = !history.empty() && (!m_filterQuery.empty() || m_filterCategory != FilterCategory::All);
  if (m_listEmptyGlyph != nullptr) {
    m_listEmptyGlyph->setGlyph(noMatches ? "search" : "clipboard");
  }
  if (m_listEmptyLabel != nullptr) {
    m_listEmptyLabel->setText(
        noMatches ? i18n::tr("clipboard.empty.no-matches-title") : i18n::tr("clipboard.empty.history-title")
    );
  }
  if (m_listEmptyState != nullptr) {
    m_listEmptyState->setVisible(empty);
    m_listEmptyState->setParticipatesInLayout(empty);
  }
  if (m_listGrid != nullptr) {
    m_listGrid->setVisible(!empty);
    m_listGrid->setParticipatesInLayout(!empty);
  }
  if (m_verticalDivider != nullptr) {
    m_verticalDivider->setVisible(hasHistory);
    m_verticalDivider->setParticipatesInLayout(hasHistory);
  }
  if (m_previewCard != nullptr) {
    m_previewCard->setVisible(hasHistory);
    m_previewCard->setParticipatesInLayout(hasHistory);
  }
}

void ClipboardPanel::updatePreviewActions() {
  bool hasSelection = false;
  bool showImageAction = false;
  bool pinned = false;
  bool deleteConfirmActive = false;

  if (m_clipboard != nullptr) {
    const std::size_t historyIndex = selectedHistoryIndex();
    const auto& history = m_clipboard->history();
    if (historyIndex != static_cast<std::size_t>(-1) && historyIndex < history.size()) {
      hasSelection = true;
      pinned = history[historyIndex].pinned;
      deleteConfirmActive =
          !m_deleteConfirmStorageId.empty() && m_deleteConfirmStorageId == history[historyIndex].storageId;
      showImageAction = m_config != nullptr
          && !StringUtils::trim(m_config->config().shell.clipboardImageActionCommand).empty()
          && history[historyIndex].isImage();
    }
  }

  const float scale = contentScale();
  const float opacity = panelCardOpacity();

  if (m_previewFooter != nullptr) {
    m_previewFooter->setVisible(hasSelection);
    m_previewFooter->setParticipatesInLayout(hasSelection);
  }

  if (m_copyButton != nullptr) {
    m_copyButton->setVisible(hasSelection);
    m_copyButton->setParticipatesInLayout(hasSelection);
  }

  if (m_deleteEntryButton != nullptr) {
    m_deleteEntryButton->setVisible(hasSelection);
    m_deleteEntryButton->setParticipatesInLayout(hasSelection);
    m_deleteEntryButton->setGlyph(deleteConfirmActive ? "warning" : "trash");
    m_deleteEntryButton->setCustomPalette(glassDestructiveActionPalette(m_config, scale, opacity, deleteConfirmActive));
  }
  if (m_deleteConfirmPanel != nullptr) {
    m_deleteConfirmPanel->setVisible(hasSelection && deleteConfirmActive);
    m_deleteConfirmPanel->setParticipatesInLayout(hasSelection && deleteConfirmActive);
  }

  if (m_imageActionButton != nullptr) {
    m_imageActionButton->setVisible(showImageAction);
    m_imageActionButton->setParticipatesInLayout(showImageAction);
  }

  if (m_pinButton != nullptr) {
    m_pinButton->setVisible(hasSelection);
    m_pinButton->setParticipatesInLayout(hasSelection);
    m_pinButton->setGlyph(pinned ? "pinned" : "pin");
    m_pinButton->setText(pinned ? i18n::tr("tray.menu.unpin") : i18n::tr("tray.menu.pin"));
    m_pinButton->setCustomPalette(glassPillPalette(m_config, scale, opacity, pinned));
  }
}

void ClipboardPanel::rebuildPreview(Renderer& renderer, float width, float height) {
  uiAssertNotRendering("ClipboardPanel::rebuildPreview");
  if (m_previewContent == nullptr || m_previewMeta == nullptr) {
    return;
  }

  updatePreviewActions();

  while (!m_previewContent->children().empty()) {
    m_previewContent->removeChild(m_previewContent->children().front().get());
  }
  m_previewImage = nullptr;
  m_previewPlaceholder = nullptr;

  const float scale = contentScale();
  const auto& history = m_clipboard != nullptr ? m_clipboard->history() : std::deque<ClipboardEntry>{};
  const std::size_t historyIndex = selectedHistoryIndex();
  if (history.empty() || historyIndex == static_cast<std::size_t>(-1)) {
    m_previewMeta->setText("");
    m_lastPreviewWidth = width;
    m_lastPreviewHeight = height;
    return;
  }

  const auto& entry = history[historyIndex];
  m_previewMeta->setText(formatPreviewMeta(entry));

  if (m_previewPayloadIndex != historyIndex) {
    m_previewContent->addChild(
        ui::label({
            .text = i18n::tr("clipboard.preview.loading"),
            .fontSize = Style::fontSizeBody * scale,
            .color = colorSpecFromRole(ColorRole::OnSurfaceVariant),
            .maxWidth = width,
        })
    );
    m_lastPreviewWidth = width;
    m_lastPreviewHeight = height;
    return;
  }

  if (m_clipboard != nullptr
      && m_previewPayloadIndex != static_cast<std::size_t>(-1)
      && m_previewPayloadIndex != historyIndex) {
    m_clipboard->evictEntryPayload(m_previewPayloadIndex);
  }

  if (entry.isImage()) {
    const float imageHeight =
        std::min(kPreviewImageHeight * scale, std::max(180.0F * scale, height - Style::spaceMd * scale));
    // The image stays hidden until a texture arrives. Formats the decoder cannot handle (for
    // example HEIC/AVIF without libheif) never produce one, so the placeholder glyph remains and
    // the entry is still listed and pasteable.
    auto image = ui::image({
        .fit = ImageFit::Contain,
        .styleRadius = Style::radiusMd,
        .styleRadiusScale = scale,
        .width = width,
        .height = imageHeight,
        .visible = false,
        .participatesInLayout = false,
    });
    m_previewImage = image.get();
    auto placeholder = ui::glyph({
        .out = &m_previewPlaceholder,
        .glyph = "photo",
        .glyphSize = kPreviewPlaceholderGlyphSize * scale,
        .color = colorSpecFromRole(ColorRole::OnSurfaceVariant),
        .width = width,
        .height = imageHeight,
    });
    const auto showLoadedImage = [this] {
      if (m_previewImage == nullptr || !m_previewImage->hasImage()) {
        return false;
      }
      m_previewImage->setVisible(true);
      m_previewImage->setParticipatesInLayout(true);
      if (m_previewPlaceholder != nullptr) {
        m_previewPlaceholder->setVisible(false);
        m_previewPlaceholder->setParticipatesInLayout(false);
      }
      return true;
    };
    const int previewTargetSize = static_cast<int>(std::ceil(std::max(width, imageHeight)));
    image->setAsyncReadyCallback([this, historyIndex, showLoadedImage] {
      if (m_clipboard == nullptr
          || m_previewMeta == nullptr
          || m_previewImage == nullptr
          || selectedHistoryIndex() != historyIndex) {
        return;
      }
      const auto& currentHistory = m_clipboard->history();
      if (historyIndex >= currentHistory.size() || !showLoadedImage()) {
        return;
      }
      m_previewMeta->setText(
          formatPreviewMeta(currentHistory[historyIndex], m_previewImage->sourceWidth(), m_previewImage->sourceHeight())
      );
      PanelManager::instance().refresh();
    });
    if (m_clipboard != nullptr) {
      const auto imageSource = m_clipboard->imageDataUri(historyIndex);
      if (imageSource.has_value()) {
        image->setSourceFile(renderer, *imageSource, {.targetSize = previewTargetSize});
        if (showLoadedImage()) {
          m_previewMeta->setText(formatPreviewMeta(entry, image->sourceWidth(), image->sourceHeight()));
        }
      }
    }
    m_previewContent->addChild(std::move(image));
    m_previewContent->addChild(std::move(placeholder));
  } else {
    Color previewColor;
    if (tryParseCssColor(entry.textPreview, previewColor)) {
      const float swatchH = std::round(80.0F * scale);
      m_previewContent->addChild(
          ui::box({
              .fill = fixedColorSpec(previewColor),
              .styleRadius = Style::radiusMd,
              .styleRadiusScale = scale,
              .width = width,
              .height = swatchH,
              .configure = [](Box& box) { box.setSkipGlass(true); },
          })
      );
    }

    if (m_clipboard != nullptr) {
      m_clipboard->ensureEntryLoaded(historyIndex);
    }
    const auto& loadedEntry = m_clipboard != nullptr ? m_clipboard->history()[historyIndex] : entry;
    constexpr std::size_t kMaxPreviewChars = 8000;
    constexpr int kMaxPreviewLines = 200;

    std::string text(loadedEntry.data.begin(), loadedEntry.data.end());
    const bool truncated = text.size() > kMaxPreviewChars;
    if (truncated) {
      text.resize(kMaxPreviewChars);
    }

    // Expand tabs to 4 spaces once up front; Pango's natural wrapping then
    // handles everything else: newlines become paragraph breaks, each
    // paragraph's leading whitespace stays on its first line, continuations
    // have no indent, and the whole layout ellipsizes at kMaxPreviewLines.
    std::string expanded;
    expanded.reserve(text.size());
    for (char ch : text) {
      if (ch == '\t') {
        expanded.append("    ");
      } else {
        expanded.push_back(ch);
      }
    }

    if (expanded.empty()) {
      m_previewContent->addChild(
          ui::label({
              .text = i18n::tr("clipboard.preview.empty-text-payload"),
              .fontSize = Style::fontSizeBody * scale,
              .color = colorSpecFromRole(ColorRole::OnSurfaceVariant),
              .maxWidth = width,
          })
      );
    } else {
      m_previewContent->addChild(
          ui::label({
              .text = expanded,
              .fontSize = Style::fontSizeBody * scale,
              .color = colorSpecFromRole(ColorRole::OnSurface),
              .maxWidth = width,
              .maxLines = kMaxPreviewLines,
          })
      );
      if (truncated) {
        m_previewContent->addChild(
            ui::label({
                .text = i18n::tr("clipboard.preview.truncated"),
                .fontSize = Style::fontSizeCaption * scale,
                .color = colorSpecFromRole(ColorRole::OnSurfaceVariant),
                .maxWidth = width,
            })
        );
      }
    }
  }

  m_previewContent->layout(renderer);
  m_lastPreviewWidth = width;
  m_lastPreviewHeight = height;
}

std::size_t ClipboardPanel::selectedHistoryIndex() const {
  if (m_selectedIndex >= m_filteredIndices.size()) {
    return static_cast<std::size_t>(-1);
  }
  return m_filteredIndices[m_selectedIndex];
}

void ClipboardPanel::applyFilter() {
  m_filteredIndices.clear();
  if (m_clipboard == nullptr) {
    return;
  }
  const auto& history = m_clipboard->history();

  std::string needle;
  needle.reserve(m_filterQuery.size());
  for (char ch : m_filterQuery) {
    needle.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
  }

  m_filteredIndices.reserve(history.size());
  for (std::size_t i = 0; i < history.size(); ++i) {
    const auto& entry = history[i];
    switch (m_filterCategory) {
    case FilterCategory::All:
      break;
    case FilterCategory::Text:
      if (entry.isImage()) {
        continue;
      }
      break;
    case FilterCategory::Image:
      if (!entry.isImage()) {
        continue;
      }
      break;
    case FilterCategory::Pinned:
      if (!entry.pinned) {
        continue;
      }
      break;
    }

    if (needle.empty()) {
      m_filteredIndices.push_back(i);
      continue;
    }
    std::string haystack = entryTitle(entry);
    for (char& ch : haystack) {
      ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    if (haystack.contains(needle)) {
      m_filteredIndices.push_back(i);
    }
  }
}

void ClipboardPanel::onFilterChanged(const std::string& text) {
  if (text == m_pendingFilterQuery && text == m_filterQuery) {
    return;
  }
  m_pendingFilterQuery = text;

  auto commit = [this] {
    if (m_pendingFilterQuery == m_filterQuery) {
      return;
    }
    m_filterQuery = m_pendingFilterQuery;
    applyFilter();
    m_selectedIndex = 0;
    updateListState();
    if (m_listGrid != nullptr) {
      m_listGrid->notifyDataChanged();
      m_listGrid->setSelectedIndex(
          m_filteredIndices.empty() ? std::nullopt : std::optional<std::size_t>(m_selectedIndex)
      );
    }
    schedulePreviewPayloadRefresh(true);
    m_pendingScrollToSelected = true;
    PanelManager::instance().refresh();
  };

  m_filterDebounceTimer.start(kFilterDebounceInterval, commit);
}

void ClipboardPanel::selectIndex(std::size_t index) {
  if (m_clipboard == nullptr || index >= m_filteredIndices.size()) {
    return;
  }
  if (m_selectedIndex == index) {
    return;
  }
  resetDeleteConfirmation();
  m_selectedIndex = index;
  if (m_listGrid != nullptr) {
    m_listGrid->setSelectedIndex(index);
  }
  schedulePreviewPayloadRefresh(true);
  m_pendingScrollToSelected = true;
  PanelManager::instance().refresh();
}

void ClipboardPanel::requestDeleteEntryAt(std::size_t filterIndex) {
  if (m_clipboard == nullptr || filterIndex >= m_filteredIndices.size()) {
    return;
  }
  selectIndex(filterIndex);
  requestDeleteSelectedEntry();
}

void ClipboardPanel::requestDeleteSelectedEntry() {
  if (m_clipboard == nullptr) {
    return;
  }
  const std::size_t historyIndex = selectedHistoryIndex();
  if (historyIndex == static_cast<std::size_t>(-1)) {
    return;
  }
  const auto& history = m_clipboard->history();
  if (historyIndex >= history.size()) {
    return;
  }
  const auto& entry = history[historyIndex];
  const bool confirmClear = m_config == nullptr || m_config->config().shell.clipboardConfirmClearHistory;
  if (!confirmClear && !entry.pinned) {
    resetClearConfirmation();
    performDeleteSelectedEntry();
    return;
  }

  const std::string storageId = entry.storageId;
  if (m_deleteConfirmStorageId == storageId) {
    resetDeleteConfirmation();
  } else {
    resetClearConfirmation();
    m_deleteConfirmStorageId = storageId;
  }
  updateListState();
  updatePreviewActions();
  PanelManager::instance().refresh();
}

void ClipboardPanel::performDeleteSelectedEntry() {
  if (m_clipboard == nullptr) {
    return;
  }
  const std::size_t historyIndex = selectedHistoryIndex();
  if (historyIndex == static_cast<std::size_t>(-1)) {
    return;
  }
  const auto& history = m_clipboard->history();
  if (historyIndex >= history.size()) {
    return;
  }
  resetDeleteConfirmation();
  resetClearConfirmation();
  const std::size_t filterPos = m_selectedIndex;
  if (!m_clipboard->removeHistoryEntry(historyIndex)) {
    return;
  }
  applyFilter();
  if (m_filteredIndices.empty()) {
    m_selectedIndex = 0;
  } else {
    m_selectedIndex = std::min(filterPos, m_filteredIndices.size() - 1);
  }
  updateListState();
  if (m_listGrid != nullptr) {
    m_listGrid->notifyDataChanged();
    m_listGrid->setSelectedIndex(
        m_filteredIndices.empty() ? std::nullopt : std::optional<std::size_t>(m_selectedIndex)
    );
  }
  schedulePreviewPayloadRefresh(false);
  m_pendingScrollToSelected = true;
  PanelManager::instance().refresh();
}

void ClipboardPanel::deleteSelectedEntry() {
  if (m_clipboard == nullptr) {
    return;
  }
  const std::size_t historyIndex = selectedHistoryIndex();
  if (historyIndex == static_cast<std::size_t>(-1)) {
    return;
  }
  const auto& history = m_clipboard->history();
  if (historyIndex >= history.size()) {
    return;
  }
  if (m_deleteConfirmStorageId != history[historyIndex].storageId) {
    return;
  }
  performDeleteSelectedEntry();
}

void ClipboardPanel::selectByStorageId(const std::string& storageId) {
  applyFilter();

  std::size_t newSelected = 0;
  const auto& history = m_clipboard->history();
  for (std::size_t pos = 0; pos < m_filteredIndices.size(); ++pos) {
    const std::size_t idx = m_filteredIndices[pos];
    if (idx < history.size() && history[idx].storageId == storageId) {
      newSelected = pos;
      break;
    }
  }
  m_selectedIndex = m_filteredIndices.empty() ? 0 : newSelected;

  updateListState();
  if (m_listGrid != nullptr) {
    m_listGrid->notifyDataChanged();
    m_listGrid->setSelectedIndex(
        m_filteredIndices.empty() ? std::nullopt : std::optional<std::size_t>(m_selectedIndex)
    );
  }

  schedulePreviewPayloadRefresh(false);
}

void ClipboardPanel::togglePinSelected() {
  if (m_clipboard == nullptr) {
    return;
  }
  const std::size_t historyIndex = selectedHistoryIndex();
  if (historyIndex == static_cast<std::size_t>(-1)) {
    return;
  }
  const auto& history = m_clipboard->history();
  if (historyIndex >= history.size()) {
    return;
  }

  const std::string storageId = history[historyIndex].storageId;
  const bool nextPinned = !history[historyIndex].pinned;
  if (!m_clipboard->setEntryPinned(historyIndex, nextPinned)) {
    return;
  }

  // The toggled entry moved within the deque; keep it selected by locating it
  // again via its stable storage id.
  selectByStorageId(storageId);

  m_pendingScrollToSelected = true;
  PanelManager::instance().refresh();
}

void ClipboardPanel::requestClearUnpinnedHistory() {
  if (m_clipboard == nullptr) {
    return;
  }

  const auto& history = m_clipboard->history();
  if (history.empty()) {
    resetClearConfirmation();
    updateListState();
    return;
  }

  const bool confirmClear = m_config == nullptr || m_config->config().shell.clipboardConfirmClearHistory;
  if (!confirmClear) {
    resetClearConfirmation();
    resetDeleteConfirmation();
    performClearUnpinnedHistory();
    return;
  }

  if (m_clearConfirm) {
    resetClearConfirmation();
  } else {
    resetDeleteConfirmation();
    m_clearConfirm = true;
  }
  updateListState();
  updatePreviewActions();
  PanelManager::instance().refresh();
}

void ClipboardPanel::performClearUnpinnedHistory() {
  if (m_clipboard == nullptr) {
    return;
  }
  const auto& history = m_clipboard->history();
  const bool hasUnpinned = std::ranges::any_of(history, [](const ClipboardEntry& entry) { return !entry.pinned; });
  if (!hasUnpinned) {
    return;
  }
  resetClearConfirmation();
  resetDeleteConfirmation();
  m_clipboard->clearUnpinnedHistory();
  applyFilter();
  if (m_filteredIndices.empty()) {
    m_selectedIndex = 0;
  } else {
    m_selectedIndex = std::min(m_selectedIndex, m_filteredIndices.size() - 1);
  }
  updateListState();
  if (m_listGrid != nullptr) {
    m_listGrid->notifyDataChanged();
    m_listGrid->setSelectedIndex(
        m_filteredIndices.empty() ? std::nullopt : std::optional<std::size_t>(m_selectedIndex)
    );
  }
  schedulePreviewPayloadRefresh(false);
  m_pendingScrollToSelected = true;
  if (m_clipboard->history().empty()) {
    PanelManager::instance().close();
  } else {
    PanelManager::instance().refresh();
  }
}

void ClipboardPanel::performClearAllHistory() {
  if (m_clipboard == nullptr || m_clipboard->history().empty()) {
    return;
  }
  resetClearConfirmation();
  resetDeleteConfirmation();
  m_clipboard->clearHistory();
  applyFilter();
  m_selectedIndex = 0;
  updateListState();
  if (m_listGrid != nullptr) {
    m_listGrid->notifyDataChanged();
    m_listGrid->setSelectedIndex(std::nullopt);
  }
  schedulePreviewPayloadRefresh(false);
  m_pendingScrollToSelected = false;
  if (m_clipboard->history().empty()) {
    PanelManager::instance().close();
  } else {
    PanelManager::instance().refresh();
  }
}

void ClipboardPanel::clearUnpinnedHistory() {
  if (!m_clearConfirm) {
    return;
  }
  performClearUnpinnedHistory();
}

void ClipboardPanel::clearAllHistory() {
  if (!m_clearConfirm) {
    return;
  }
  performClearAllHistory();
}

void ClipboardPanel::resetDeleteConfirmation() { m_deleteConfirmStorageId.clear(); }

void ClipboardPanel::resetClearConfirmation() { m_clearConfirm = false; }

void ClipboardPanel::runImageAction() {
  if (m_clipboard == nullptr || m_config == nullptr) {
    return;
  }

  const std::string configuredCommand = StringUtils::trim(m_config->config().shell.clipboardImageActionCommand);
  if (configuredCommand.empty()) {
    return;
  }

  const std::size_t historyIndex = selectedHistoryIndex();
  if (historyIndex == static_cast<std::size_t>(-1)) {
    return;
  }

  const auto& history = m_clipboard->history();
  if (historyIndex >= history.size() || !history[historyIndex].isImage()) {
    return;
  }

  const std::optional<std::string> exportedPath = m_clipboard->exportEntryForExternalTool(historyIndex);
  if (!exportedPath.has_value()) {
    kLog.warn("clipboard image action failed: selected image could not be exported");
    return;
  }

  const std::string command = buildImageActionCommand(configuredCommand, *exportedPath);
  if (!process::runAsync(command)) {
    kLog.warn("clipboard image action failed to launch: {}", configuredCommand);
    return;
  }
  PanelManager::instance().close();
}

void ClipboardPanel::activateSelected(bool paste) {
  if (m_clipboard == nullptr) {
    return;
  }
  const std::size_t historyIndex = selectedHistoryIndex();
  if (historyIndex == static_cast<std::size_t>(-1)) {
    return;
  }
  if (!m_clipboard->ensureEntryLoaded(historyIndex)) {
    return;
  }
  const ClipboardEntry entry = m_clipboard->history()[historyIndex];
  // Pinned entries already sit at the top; don't reorder them or jump the
  // selection back to the front when they are actioned; just copy.
  const bool wasPinned = entry.pinned;
  const bool promoted = wasPinned ? false : m_clipboard->promoteEntry(historyIndex);
  const bool copied = m_clipboard->copyEntry(entry);
  if (copied || promoted) {
    if (!wasPinned) {
      selectByStorageId(entry.storageId);
    }
    PanelManager::instance().refresh();
    if (!paste) {
      PanelManager::instance().close();
    } else if (m_activateCallback) {
      m_activateCallback(entry);
    }
  }
}

bool ClipboardPanel::handleKeyEvent(std::uint32_t sym, std::uint32_t modifiers) {
  if (m_clipboard == nullptr) {
    return false;
  }

  if (KeySymbol::isTab(sym)) {
    const bool backwards = sym == XKB_KEY_ISO_Left_Tab || (modifiers & KeyMod::Shift) != 0;
    cycleFilterCategory(backwards);
    return true;
  }

  if ((modifiers & KeyMod::Ctrl) != 0 && (sym == XKB_KEY_p || sym == XKB_KEY_P)) {
    togglePinSelected();
    return true;
  }

  if (m_filteredIndices.empty()) {
    return false;
  }

  const auto moveSelection = [this](int delta) {
    const int last = static_cast<int>(m_filteredIndices.size() - 1);
    const int next = std::clamp(static_cast<int>(m_selectedIndex) + delta, 0, last);
    selectIndex(static_cast<std::size_t>(next));
  };

  if (KeySymbol::isPageUp(sym)) {
    const int stride = m_listGrid != nullptr ? static_cast<int>(m_listGrid->pageItemStride()) : 1;
    moveSelection(-stride);
    return true;
  }

  if (KeySymbol::isPageDown(sym)) {
    const int stride = m_listGrid != nullptr ? static_cast<int>(m_listGrid->pageItemStride()) : 1;
    moveSelection(stride);
    return true;
  }

  if (KeybindMatcher::matches(KeybindAction::Up, sym, modifiers)) {
    moveSelection(-1);
    return true;
  }

  if (KeybindMatcher::matches(KeybindAction::Down, sym, modifiers)) {
    moveSelection(1);
    return true;
  }

  if (KeybindMatcher::matches(KeybindAction::Validate, sym, modifiers)) {
    activateSelected();
    return true;
  }

  if (KeybindMatcher::matches(KeybindAction::Delete, sym, modifiers)) {
    const std::size_t historyIndex = selectedHistoryIndex();
    const auto& history = m_clipboard->history();
    if (historyIndex < history.size() && m_deleteConfirmStorageId == history[historyIndex].storageId) {
      deleteSelectedEntry();
    } else {
      requestDeleteSelectedEntry();
    }
    return true;
  }

  return false;
}

void ClipboardPanel::scrollToSelected() {
  if (m_listGrid == nullptr || m_selectedIndex >= m_filteredIndices.size()) {
    return;
  }
  m_listGrid->scrollToIndex(m_selectedIndex);
}
