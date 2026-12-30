#include "shell/settings/settings_sidebar.h"

#include "i18n/i18n.h"
#include "render/core/renderer.h"
#include "shell/panel/panel_surface_style.h"
#include "shell/settings/settings_registry.h"
#include "ui/builders.h"
#include "ui/controls/roving_list_nav.h"
#include "ui/palette.h"
#include "ui/style.h"
#include "util/string_utils.h"

#include <algorithm>
#include <cctype>
#include <format>
#include <functional>
#include <string_view>
#include <utility>
#include <vector>

namespace settings {
  namespace {

    constexpr float kSidebarWidth = 236.0F;
    constexpr float kSidebarPadding = 10.0F;
    constexpr float kSidebarGap = 4.0F;
    constexpr float kPrimaryNavGlyphSize = 16.0F;
    constexpr float kPrimaryNavGap = 10.0F;
    constexpr float kPrimaryNavPaddingH = 12.0F;
    constexpr float kPrimaryNavPaddingV = 7.0F;
    constexpr float kPrimaryNavMinHeight = 36.0F;
    constexpr float kSecondaryNavMinHeight = 32.0F;
    constexpr float kPrimaryNavFontSize = 13.5F;
    constexpr float kNavBadgeSize = 26.0F;
    constexpr float kNavBadgeRadius = 7.0F;

    Color rgb8(int r, int g, int b) {
      return Color{static_cast<float>(r) / 255.0F, static_cast<float>(g) / 255.0F, static_cast<float>(b) / 255.0F, 1.0F};
    }

    Color sectionTint(std::string_view id) {
      if (id == "appearance") return rgb8(99, 102, 241);
      if (id == "wallpaper") return rgb8(14, 165, 233);
      if (id == "lock-screen") return rgb8(245, 158, 11);
      if (id == "panels") return rgb8(20, 184, 166);
      if (id == "launcher") return rgb8(6, 182, 212);
      if (id == "control-center") return rgb8(168, 85, 247);
      if (id == "notifications") return rgb8(244, 85, 82);
      if (id == "osd") return rgb8(16, 185, 129);
      if (id == "screenshot") return rgb8(249, 115, 22);
      if (id == "shell") return rgb8(59, 130, 246);
      if (id == "system") return rgb8(71, 105, 128);
      if (id == "services") return rgb8(34, 197, 94);
      if (id == "location") return rgb8(37, 140, 235);
      if (id == "calendar") return rgb8(244, 63, 112);
      if (id == "plugins") return rgb8(139, 92, 246);
      if (id == "bar") return rgb8(79, 70, 229);
      return rgb8(100, 116, 139);
    }

    void addNavButton(RovingListNavHost& nav, std::unique_ptr<Button> button, std::function<void()> onClick) {
      Button* raw = button.get();
      nav.registerItem(raw, std::move(onClick));
      nav.addChild(std::move(button));
    }

    std::string normalizedConfigId(std::string_view text) { return StringUtils::trim(text); }

    bool isValidConfigId(std::string_view text) {
      const auto trimmed = StringUtils::trim(text);
      if (trimmed.empty()) {
        return false;
      }
      return std::ranges::all_of(trimmed, [](unsigned char c) { return std::isalnum(c) != 0 || c == '_' || c == '-'; });
    }

    bool barNameExists(const std::vector<std::string>& barNames, std::string_view name) {
      return std::ranges::contains(barNames, name);
    }

    std::string nextAvailableBarName(const std::vector<std::string>& barNames) {
      for (std::size_t i = 1;; ++i) {
        const std::string candidate = i == 1 ? "bar" : std::format("bar_{}", i);
        if (!barNameExists(barNames, candidate)) {
          return candidate;
        }
      }
    }

    void setButtonLabelWeight(Button& button, FontWeight weight) {
      if (button.label() != nullptr) {
        button.label()->setFontWeight(weight);
      }
    }

    Button::ButtonPalette makeGlassNavPalette(bool selected, float scale) {
      const auto& gs = glassSettings();
      const float baseBorderAlpha = std::clamp(gs.panelBorderOpacity, 0.12F, 0.36F);
      if (selected) {
        return Button::ButtonPalette{
            .borderWidth = 1.0F * scale,
            .normal =
                {
                    .bg = fixedColorSpec(Color{1.0F, 1.0F, 1.0F, 0.12F}),
                    .border = shell::panel_surface::specularRimColor(std::min(1.0F, baseBorderAlpha + 0.12F)),
                    .label = colorSpecFromRole(ColorRole::OnSurface),
                },
            .hover =
                {
                    .bg = fixedColorSpec(Color{1.0F, 1.0F, 1.0F, 0.15F}),
                    .border = shell::panel_surface::specularRimColor(std::min(1.0F, baseBorderAlpha + 0.16F)),
                    .label = colorSpecFromRole(ColorRole::OnSurface),
                },
            .pressed =
                {
                    .bg = colorSpecFromRole(ColorRole::Primary, 0.34F),
                    .border = shell::panel_surface::specularRimColor(std::min(1.0F, baseBorderAlpha + 0.20F)),
                    .label = colorSpecFromRole(ColorRole::OnSurface),
                },
            .disabled =
                {
                    .bg = colorSpecFromRole(ColorRole::Primary, 0.10F),
                    .border = clearColorSpec(),
                    .label = scaleAlpha(colorSpecFromRole(ColorRole::OnSurfaceVariant), 0.5F),
                },
            .selected = std::nullopt,
        };
      }
      return Button::ButtonPalette{
          .borderWidth = 1.0F * scale,
          .normal =
              {
                  .bg = clearColorSpec(),
                  .border = clearColorSpec(),
                  .label = colorSpecFromRole(ColorRole::OnSurfaceVariant),
              },
          .hover =
              {
                  .bg = fixedColorSpec(Color{1.0F, 1.0F, 1.0F, 0.07F}),
                  .border = clearColorSpec(),
                  .label = colorSpecFromRole(ColorRole::OnSurface),
              },
          .pressed =
              {
                  .bg = shell::panel_surface::glassHoverFill(gs.panelCardOpacity * 0.90F),
                  .border = shell::panel_surface::specularRimColor(baseBorderAlpha),
                  .label = colorSpecFromRole(ColorRole::OnSurface),
              },
          .disabled =
              {
                  .bg = clearColorSpec(),
                  .border = clearColorSpec(),
                  .label = scaleAlpha(colorSpecFromRole(ColorRole::OnSurfaceVariant), 0.5F),
              },
          .selected = std::nullopt,
      };
    }

    Button::ButtonPalette makeGlassActionButtonPalette(float scale) {
      const auto& gs = glassSettings();
      const float baseBorderAlpha = std::clamp(gs.panelBorderOpacity, 0.12F, 0.36F);
      return Button::ButtonPalette{
          .borderWidth = 1.0F * scale,
          .normal =
              {
                  .bg = shell::panel_surface::glassSubtleFill(gs.panelCardOpacity),
                  .border = shell::panel_surface::specularRimColor(baseBorderAlpha),
                  .label = colorSpecFromRole(ColorRole::OnSurface),
              },
          .hover =
              {
                  .bg = shell::panel_surface::glassHoverFill(gs.panelCardOpacity),
                  .border = shell::panel_surface::specularRimColor(std::min(1.0F, baseBorderAlpha + 0.14F)),
                  .label = colorSpecFromRole(ColorRole::OnSurface),
              },
          .pressed =
              {
                  .bg = colorSpecFromRole(ColorRole::Primary, 0.24F),
                  .border = shell::panel_surface::specularRimColor(std::min(1.0F, baseBorderAlpha + 0.20F)),
                  .label = colorSpecFromRole(ColorRole::OnSurface),
              },
          .disabled =
              {
                  .bg = clearColorSpec(),
                  .border = clearColorSpec(),
                  .label = scaleAlpha(colorSpecFromRole(ColorRole::OnSurfaceVariant), 0.5F),
              },
          .selected = std::nullopt,
      };
    }

    // Primary sidebar nav style: top-level section rows with medium/semibold label typography.
    std::unique_ptr<Button> makePrimaryNavButton(
        std::string_view glyph, std::string text, float scale, bool selected, bool glassMode,
        std::function<void()> onClick, std::string_view tintId = {}
    ) {
      const bool badge = !tintId.empty();
      const Color tint = sectionTint(tintId);
      return ui::button({
          .text = std::move(text),
          .glyph = std::string(glyph),
          .fontSize = kPrimaryNavFontSize * scale,
          .glyphSize = kPrimaryNavGlyphSize * scale,
          .contentAlign = ButtonContentAlign::Start,
          .variant = selected ? ButtonVariant::TabActive : ButtonVariant::Tab,
          .customPalette = glassMode ? std::optional<Button::ButtonPalette>{makeGlassNavPalette(selected, scale)}
                                     : std::nullopt,
          .minHeight = kPrimaryNavMinHeight * scale,
          .paddingTop = kPrimaryNavPaddingV * scale,
          .paddingRight = kPrimaryNavPaddingH * scale,
          .paddingBottom = kPrimaryNavPaddingV * scale,
          .paddingLeft = (badge ? kPrimaryNavPaddingH + (kNavBadgeSize - kPrimaryNavGlyphSize) * 0.5F - 2.0F
                                : kPrimaryNavPaddingH) * scale,
          .gap = (badge ? kPrimaryNavGap + (kNavBadgeSize - kPrimaryNavGlyphSize) * 0.5F + 2.0F : kPrimaryNavGap) * scale,
          .styleRadius = Style::radiusXl,
          .styleRadiusScale = scale,
          .onClick = std::move(onClick),
          .configure = [selected, badge, tint, scale](Button& button) {
            setButtonLabelWeight(button, selected ? FontWeight::Bold : FontWeight::Medium);
            button.setTabStop(false);
            if (badge) {
              button.setGlyphBadge(tint, Color{1.0F, 1.0F, 1.0F, 1.0F}, kNavBadgeSize * scale, kNavBadgeRadius * scale);
            }
          },
      });
    }

    // Secondary sidebar nav style: indented compact rows for bars and monitors.
    std::unique_ptr<Button> makeSecondaryNavButton(
        std::string_view glyph, std::string text, float scale, bool selected, bool glassMode,
        std::function<void()> onClick
    ) {
      return ui::button({
          .text = std::move(text),
          .glyph = std::string(glyph),
          .fontSize = Style::fontSizeCaption * scale,
          .glyphSize = Style::fontSizeCaption * scale,
          .contentAlign = ButtonContentAlign::Start,
          .variant = selected ? ButtonVariant::TabActive : ButtonVariant::Tab,
          .customPalette = glassMode ? std::optional<Button::ButtonPalette>{makeGlassNavPalette(selected, scale)}
                                     : std::nullopt,
          .minHeight = kSecondaryNavMinHeight * scale,
          .paddingTop = Style::spaceXs * scale,
          .paddingRight = Style::spaceMd * scale,
          .paddingBottom = Style::spaceXs * scale,
          .paddingLeft = (Style::spaceLg + Style::spaceSm) * scale,
          .gap = Style::spaceSm * scale,
          .styleRadius = Style::radiusXl,
          .styleRadiusScale = scale,
          .onClick = std::move(onClick),
          .configure = [selected](Button& button) {
            setButtonLabelWeight(button, selected ? FontWeight::SemiBold : FontWeight::Medium);
            button.setTabStop(false);
          },
      });
    }

    std::unique_ptr<Button>
    makeCreateButton(std::string text, float scale, bool glassMode, std::function<void()> onClick) {
      return ui::button({
          .text = std::move(text),
          .fontSize = Style::fontSizeCaption * scale,
          .variant = ButtonVariant::Default,
          .customPalette =
              glassMode ? std::optional<Button::ButtonPalette>{makeGlassActionButtonPalette(scale)} : std::nullopt,
          .minHeight = Style::controlHeightSm * scale,
          .paddingV = Style::spaceXs * scale,
          .paddingH = Style::spaceMd * scale,
          .styleRadius = Style::radiusXl,
          .styleRadiusScale = scale,
          .onClick = std::move(onClick),
      });
    }

    std::unique_ptr<Button> makeCreateCancelButton(float scale, bool glassMode, std::function<void()> onClick) {
      return ui::button({
          .glyph = "close",
          .glyphSize = Style::fontSizeCaption * scale,
          .variant = ButtonVariant::Ghost,
          .customPalette =
              glassMode ? std::optional<Button::ButtonPalette>{makeGlassNavPalette(false, scale)} : std::nullopt,
          .minWidth = Style::controlHeightSm * scale,
          .minHeight = Style::controlHeightSm * scale,
          .padding = Style::spaceXs * scale,
          .styleRadius = Style::radiusXl,
          .styleRadiusScale = scale,
          .onClick = std::move(onClick),
      });
    }

  } // namespace

  std::unique_ptr<Flex> buildSettingsSidebar(SettingsSidebarContext ctx) {
    const Config& cfg = ctx.config;
    std::vector<std::string> existingBarNames = ctx.availableBars;
    const std::string nextBarName = nextAvailableBarName(existingBarNames);

    auto* scroll = &ctx.contentScrollState;
    auto* selectedSection = &ctx.selectedSection;
    auto* selectedBarName = &ctx.selectedBarName;
    auto* selectedMonitorOverride = &ctx.selectedMonitorOverride;
    auto* creatingBarName = &ctx.creatingBarName;

    const auto clearTransientState = std::move(ctx.clearTransientState);
    const auto clearSearchQuery = std::move(ctx.clearSearchQuery);
    const auto requestRebuild = std::move(ctx.requestRebuild);
    const auto createBar = std::move(ctx.createBar);
    const auto openMonitorOverrideCreate = std::move(ctx.openMonitorOverrideCreate);
    const float scale = ctx.scale;
    const bool searchActive = ctx.globalSearchActive;
    const bool showActiveTab = !searchActive;
    const bool glassMode =
        cfg.shell.panel.transparencyMode == PanelTransparencyMode::Glass && cfg.shell.glass.settingsWindow;

    auto sidebarScroll = ui::scrollView({
        .state = &ctx.sidebarScrollState,
        .contentScale = scale,
        .scrollbarVisible = true,
        .viewportPaddingH = 0.0F,
        .viewportPaddingV = 0.0F,
        .fill = glassMode
            ? fixedColorSpec(Color{8.0F / 255.0F, 10.0F / 255.0F, 16.0F / 255.0F, 0.72F})
            : (ctx.config.shell.settingsWindowTranslucent ? clearColorSpec() : colorSpecFromRole(ColorRole::Surface)),
        .styleRadius = Style::radiusXl,
        .styleRadiusScale = scale,
        .minWidth = kSidebarWidth * scale,
        .fillHeight = true,
        .width = kSidebarWidth * scale,
        .height = 0.0F,
        .configure = [glassMode, scale](ScrollView& scrollView) {
          if (glassMode) {
            scrollView.setRadius(shell::panel_surface::cardCornerRadius(nullptr, scale));
            const float rimWidth = shell::panel_surface::cardBorderWidth(nullptr, scale);
            if (rimWidth > 0.0F && glassSettings().panelBorderOpacity > 0.0F) {
              scrollView.setBorder(shell::panel_surface::cardBorderColor(), rimWidth);
            } else {
              scrollView.clearBorder();
            }
          } else {
            scrollView.clearBorder();
          }
        },
    });

    auto sidebarNav = std::make_unique<RovingListNavHost>(RovingListNavController::Options{
        .axis = RovingListNavAxis::Vertical,
        .mode = RovingListNavMode::FollowFocus,
        .keepItemsInTabOrder = false,
        .scrollIntoView = std::move(ctx.scrollSidebarNodeIntoView),
        .syncIndexFromSelection = {},
    });
    sidebarNav->setTabFocusKey("settings.sidebar");
    sidebarNav->setGap(kSidebarGap * scale);
    sidebarNav->setPadding(kSidebarPadding * scale);
    RovingListNavHost* nav = sidebarNav.get();

    for (const auto& section : ctx.sections) {
      const std::string sectionId(settingsSectionId(section));
      const bool selected = showActiveTab && sectionId == *selectedSection;
      const auto onClick = [selectedSection, scroll, sectionId, searchActive, clearTransientState, clearSearchQuery,
                            requestRebuild, selectedMonitorOverride] {
        if (searchActive || *selectedSection != sectionId) {
          scroll->offset = 0.0F;
        }
        *selectedSection = sectionId;
        selectedMonitorOverride->clear();
        clearSearchQuery();
        clearTransientState();
        requestRebuild();
      };
      addNavButton(
          *nav,
          makePrimaryNavButton(
              sectionGlyph(section), i18n::tr(settingsSectionLabelKey(section)), scale, selected, glassMode, onClick, sectionId
          ),
          onClick
      );
    }

    for (const auto& barName : ctx.availableBars) {
      const bool barSelected =
          showActiveTab && *selectedSection == "bar" && *selectedBarName == barName && selectedMonitorOverride->empty();
      const auto onBarClick = [selectedSection, selectedBarName, selectedMonitorOverride, scroll, barName, searchActive,
                               clearTransientState, clearSearchQuery, requestRebuild] {
        if (searchActive
            || *selectedSection != "bar"
            || *selectedBarName != barName
            || !selectedMonitorOverride->empty()) {
          scroll->offset = 0.0F;
        }
        *selectedSection = "bar";
        *selectedBarName = barName;
        selectedMonitorOverride->clear();
        clearSearchQuery();
        clearTransientState();
        requestRebuild();
      };
      addNavButton(
          *nav,
          makePrimaryNavButton(
              sectionGlyph(SettingsSection::Bar), i18n::tr("settings.entities.bar.label", "name", barName), scale,
              barSelected, glassMode, onBarClick, "bar"
          ),
          onBarClick
      );

      const auto* bar = settings::findBar(cfg, barName);
      if (bar == nullptr) {
        continue;
      }

      for (const auto& ovr : bar->monitorOverrides) {
        const bool ovrSelected = showActiveTab
            && *selectedSection == "bar"
            && *selectedBarName == barName
            && *selectedMonitorOverride == ovr.match;
        auto match = ovr.match;
        const auto onMonitorClick = [selectedSection, selectedBarName, selectedMonitorOverride, scroll, barName, match,
                                     searchActive, clearTransientState, clearSearchQuery, requestRebuild] {
          if (searchActive
              || *selectedSection != "bar"
              || *selectedBarName != barName
              || *selectedMonitorOverride != match) {
            scroll->offset = 0.0F;
          }
          *selectedSection = "bar";
          *selectedBarName = barName;
          *selectedMonitorOverride = match;
          clearSearchQuery();
          clearTransientState();
          requestRebuild();
        };
        addNavButton(
            *nav,
            makeSecondaryNavButton(
                "device-desktop", i18n::tr("settings.entities.monitor-override.label", "name", ovr.match), scale,
                ovrSelected, glassMode, onMonitorClick
            ),
            onMonitorClick
        );
      }

      if (*selectedSection != "bar" || *selectedBarName != barName) {
        continue;
      }

      // Secondary sidebar action style: same compact indentation as monitor rows. Opens the create
      // flow in a modal (wide enough for the output picker) rather than expanding it inline here.
      const auto onNewMonitorClick = [openMonitorOverrideCreate, barName, clearTransientState] {
        clearTransientState();
        if (openMonitorOverrideCreate) {
          openMonitorOverrideCreate(barName);
        }
      };
      addNavButton(
          *nav,
          ui::button({
              .text = i18n::tr("settings.entities.monitor-override.new"),
              .glyph = "add",
              .fontSize = Style::fontSizeCaption * scale,
              .glyphSize = Style::fontSizeCaption * scale,
              .contentAlign = ButtonContentAlign::Start,
              .variant = ButtonVariant::Ghost,
              .customPalette =
                  glassMode ? std::optional<Button::ButtonPalette>{makeGlassNavPalette(false, scale)} : std::nullopt,
              .minHeight = kSecondaryNavMinHeight * scale,
              .paddingTop = Style::spaceXs * scale,
              .paddingRight = Style::spaceMd * scale,
              .paddingBottom = Style::spaceXs * scale,
              .paddingLeft = (Style::spaceLg + Style::spaceSm) * scale,
              .gap = Style::spaceSm * scale,
              .styleRadius = Style::radiusXl,
              .styleRadiusScale = scale,
              .onClick = onNewMonitorClick,
              .configure =
                  [](Button& button) {
                    setButtonLabelWeight(button, FontWeight::Medium);
                    button.setTabStop(false);
                  },
          }),
          onNewMonitorClick
      );
    }

    // Primary sidebar action style: same scale as top-level section rows.
    const auto onNewBarClick = [creatingBarName, nextBarName, clearTransientState, requestRebuild] {
      clearTransientState();
      *creatingBarName = nextBarName;
      requestRebuild();
    };
    addNavButton(
        *nav,
        ui::button({
            .text = i18n::tr("settings.entities.bar.new"),
            .glyph = "add",
            .fontSize = kPrimaryNavFontSize * scale,
            .glyphSize = kPrimaryNavGlyphSize * scale,
            .contentAlign = ButtonContentAlign::Start,
            .variant = ButtonVariant::Ghost,
            .customPalette =
                glassMode ? std::optional<Button::ButtonPalette>{makeGlassNavPalette(false, scale)} : std::nullopt,
            .minHeight = kPrimaryNavMinHeight * scale,
            .paddingV = kPrimaryNavPaddingV * scale,
            .paddingH = kPrimaryNavPaddingH * scale,
            .gap = kPrimaryNavGap * scale,
            .styleRadius = Style::radiusXl,
            .styleRadiusScale = scale,
            .onClick = onNewBarClick,
            .configure =
                [](Button& button) {
                  setButtonLabelWeight(button, FontWeight::Medium);
                  button.setTabStop(false);
                },
        }),
        onNewBarClick
    );

    if (!creatingBarName->empty()) {
      auto createPanel = ui::column({
          .align = FlexAlign::Stretch,
          .gap = Style::spaceXs * scale,
          .configure = [scale](Flex& panel) { panel.setPadding(Style::spaceXs * scale, Style::spaceXs * scale); },
      });

      Input* inputPtr = nullptr;
      auto input = ui::input({
          .out = &inputPtr,
          .value = *creatingBarName,
          .placeholder = i18n::tr("settings.entities.bar.id-placeholder"),
          .fontSize = Style::fontSizeCaption * scale,
          .controlHeight = Style::controlHeightSm * scale,
          .horizontalPadding = Style::spaceSm * scale,
          .surfaceOpacity = glassMode ? std::optional<float>{0.55F} : std::nullopt,
          .width = 120.0F * scale,
          .height = Style::controlHeightSm * scale,
          .configure = [scale](Input& field) { field.setFrameRadius(10.0F * scale); },
      });

      auto doCreate = [existingBarNames, createBar, inputPtr](const std::string& rawName) {
        const std::string name = normalizedConfigId(rawName);
        if (!isValidConfigId(name) || barNameExists(existingBarNames, name)) {
          inputPtr->setInvalid(true);
          return;
        }
        inputPtr->setInvalid(false);
        createBar(name);
      };

      inputPtr->setOnChange([creatingBarName, inputPtr](const std::string& value) {
        *creatingBarName = value;
        inputPtr->setInvalid(false);
      });
      inputPtr->setOnSubmit([doCreate](const std::string& text) mutable { doCreate(text); });

      createPanel->addChild(std::move(input));
      createPanel->addChild(
          ui::row(
              {
                  .align = FlexAlign::Center,
                  .gap = Style::spaceXs * scale,
              },
              makeCreateButton(
                  i18n::tr("settings.entities.bar.create"), scale, glassMode,
                  [doCreate, inputPtr] mutable { doCreate(inputPtr->value()); }
              ),
              makeCreateCancelButton(scale, glassMode, [creatingBarName, requestRebuild] {
                creatingBarName->clear();
                requestRebuild();
              })
          )
      );
      sidebarNav->addChild(std::move(createPanel));
    }

    auto* sidebar = sidebarScroll->content();
    sidebar->setDirection(FlexDirection::Vertical);
    sidebar->setAlign(FlexAlign::Stretch);
    sidebar->addChild(std::move(sidebarNav));

    if (ctx.outNav != nullptr) {
      *ctx.outNav = nav;
    }

    return sidebarScroll;
  }

} // namespace settings
