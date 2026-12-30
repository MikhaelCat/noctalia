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

    constexpr float kSidebarWidth = 224.0F;
    constexpr float kSidebarPadding = 8.0F;
    constexpr float kSidebarItemMaxWidth = kSidebarWidth - 2.0F * kSidebarPadding;
    constexpr float kSidebarGap = 2.0F;
    constexpr float kPrimaryNavGlyphSize = 15.0F;
    constexpr float kPrimaryNavGap = 9.0F;
    constexpr float kPrimaryNavPaddingH = 10.0F;
    constexpr float kPrimaryNavPaddingV = 7.0F;
    constexpr float kPrimaryNavMinHeight = 34.0F;
    constexpr float kSecondaryNavMinHeight = 30.0F;
    constexpr float kPrimaryNavFontSize = 13.0F;
    constexpr float kNavIndicatorWidth = 3.0F;
    constexpr float kNavIndicatorHeight = 16.0F;
    constexpr float kSecondaryIndicatorHeight = 12.0F;
    constexpr float kNavItemRadius = 10.0F;
    constexpr float kSidebarRailRadius = 16.0F;

    ColorSpec monochromeText(bool active, bool light) {
      if (light) {
        return colorSpecFromRole(active ? ColorRole::OnSurface : ColorRole::OnSurfaceVariant);
      }
      return active ? fixedColorSpec(Color{1.0F, 1.0F, 1.0F, 1.0F})
                    : fixedColorSpec(Color{142.0F / 255.0F, 152.0F / 255.0F, 172.0F / 255.0F, 1.0F});
    }

    ColorSpec monochromeHoverText(bool light) {
      if (light) {
        return colorSpecFromRole(ColorRole::OnSurface);
      }
      return fixedColorSpec(Color{232.0F / 255.0F, 236.0F / 255.0F, 244.0F / 255.0F, 1.0F});
    }

    void attachNavIndicator(Button& button, bool selected, float scale, float indicatorHeight) {
      const bool light = shell::panel_surface::isLightGlassTheme();
      const float width = kNavIndicatorWidth * scale;
      const float height = indicatorHeight * scale;
      auto pill = ui::box({
          .fill = selected
              ? (light ? colorSpecFromRole(ColorRole::Primary) : fixedColorSpec(Color{1.0F, 1.0F, 1.0F, 0.96F}))
              : clearColorSpec(),
          .radius = width * 0.5F,
          .width = width,
          .height = height,
      });
      button.insertChildAt(0, std::move(pill));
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

    Button::ButtonPalette makeGlassNavPalette(bool selected, float /*scale*/) {
      const bool light = shell::panel_surface::isLightGlassTheme();
      if (selected) {
        return Button::ButtonPalette{
            .borderWidth = 0.0F,
            .normal =
                {
                    .bg = light ? fixedColorSpec(Color{0.14F, 0.17F, 0.24F, 0.08F})
                                : fixedColorSpec(Color{1.0F, 1.0F, 1.0F, 0.08F}),
                    .border = clearColorSpec(),
                    .label = monochromeText(true, light),
                },
            .hover =
                {
                    .bg = light ? fixedColorSpec(Color{0.14F, 0.17F, 0.24F, 0.11F})
                                : fixedColorSpec(Color{1.0F, 1.0F, 1.0F, 0.11F}),
                    .border = clearColorSpec(),
                    .label = monochromeText(true, light),
                },
            .pressed =
                {
                    .bg = light ? fixedColorSpec(Color{0.14F, 0.17F, 0.24F, 0.15F})
                                : fixedColorSpec(Color{1.0F, 1.0F, 1.0F, 0.14F}),
                    .border = clearColorSpec(),
                    .label = monochromeText(true, light),
                },
            .disabled =
                {
                    .bg = clearColorSpec(),
                    .border = clearColorSpec(),
                    .label = scaleAlpha(monochromeText(false, light), 0.5F),
                },
            .selected = std::nullopt,
        };
      }
      return Button::ButtonPalette{
          .borderWidth = 0.0F,
          .normal =
              {
                  .bg = clearColorSpec(),
                  .border = clearColorSpec(),
                  .label = monochromeText(false, light),
              },
          .hover =
              {
                  .bg = light ? fixedColorSpec(Color{0.14F, 0.17F, 0.24F, 0.05F})
                              : fixedColorSpec(Color{1.0F, 1.0F, 1.0F, 0.045F}),
                  .border = clearColorSpec(),
                  .label = monochromeHoverText(light),
              },
          .pressed =
              {
                  .bg = light ? fixedColorSpec(Color{0.14F, 0.17F, 0.24F, 0.10F})
                              : fixedColorSpec(Color{1.0F, 1.0F, 1.0F, 0.09F}),
                  .border = clearColorSpec(),
                  .label = monochromeText(true, light),
              },
          .disabled =
              {
                  .bg = clearColorSpec(),
                  .border = clearColorSpec(),
                  .label = scaleAlpha(monochromeText(false, light), 0.5F),
              },
          .selected = std::nullopt,
      };
    }

    Button::ButtonPalette makeGlassActionButtonPalette(float scale) {
      const bool light = shell::panel_surface::isLightGlassTheme();
      const auto& gs = glassSettings();
      return Button::ButtonPalette{
          .borderWidth = 1.0F * scale,
          .normal =
              {
                  .bg = shell::panel_surface::glassSubtleFill(gs.panelCardOpacity),
                  .border = shell::panel_surface::specularRimColor(gs.panelBorderOpacity),
                  .label = monochromeText(true, light),
              },
          .hover =
              {
                  .bg = shell::panel_surface::glassHoverFill(gs.panelCardOpacity),
                  .border = shell::panel_surface::specularRimColor(std::min(1.0F, gs.panelBorderOpacity + 0.10F)),
                  .label = monochromeText(true, light),
              },
          .pressed =
              {
                  .bg = light ? fixedColorSpec(Color{0.14F, 0.17F, 0.24F, 0.16F})
                              : fixedColorSpec(Color{1.0F, 1.0F, 1.0F, 0.16F}),
                  .border = shell::panel_surface::specularRimColor(std::min(1.0F, gs.panelBorderOpacity + 0.16F)),
                  .label = monochromeText(true, light),
              },
          .disabled =
              {
                  .bg = clearColorSpec(),
                  .border = clearColorSpec(),
                  .label = scaleAlpha(monochromeText(false, light), 0.5F),
              },
          .selected = std::nullopt,
      };
    }

    // Primary sidebar nav style: monochrome glyphs + sleek vertical active indicator bar.
    std::unique_ptr<Button> makePrimaryNavButton(
        std::string_view glyph, std::string text, float scale, bool selected, bool glassMode,
        std::function<void()> onClick
    ) {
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
          .maxWidth = kSidebarItemMaxWidth * scale,
          .paddingTop = kPrimaryNavPaddingV * scale,
          .paddingRight = kPrimaryNavPaddingH * scale,
          .paddingBottom = kPrimaryNavPaddingV * scale,
          .paddingLeft = (glassMode ? 6.0F : kPrimaryNavPaddingH) * scale,
          .gap = kPrimaryNavGap * scale,
          .radius = glassMode ? std::optional<float>{kNavItemRadius * scale} : std::nullopt,
          .styleRadius = glassMode ? std::nullopt : std::optional<float>{Style::radiusXl},
          .styleRadiusScale = scale,
          .onClick = std::move(onClick),
          .configure = [selected, glassMode, scale](Button& button) {
            setButtonLabelWeight(button, selected ? FontWeight::SemiBold : FontWeight::Medium);
            button.setTabStop(false);
            if (glassMode) {
              attachNavIndicator(button, selected, scale, kNavIndicatorHeight);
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
          .maxWidth = kSidebarItemMaxWidth * scale,
          .paddingTop = Style::spaceXs * scale,
          .paddingRight = kPrimaryNavPaddingH * scale,
          .paddingBottom = Style::spaceXs * scale,
          .paddingLeft = (glassMode ? 18.0F : (Style::spaceLg + Style::spaceSm)) * scale,
          .gap = Style::spaceSm * scale,
          .radius = glassMode ? std::optional<float>{kNavItemRadius * scale} : std::nullopt,
          .styleRadius = glassMode ? std::nullopt : std::optional<float>{Style::radiusXl},
          .styleRadiusScale = scale,
          .onClick = std::move(onClick),
          .configure = [selected, glassMode, scale](Button& button) {
            setButtonLabelWeight(button, selected ? FontWeight::SemiBold : FontWeight::Medium);
            button.setTabStop(false);
            if (glassMode) {
              attachNavIndicator(button, selected, scale, kSecondaryIndicatorHeight);
            }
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
            ? shell::panel_surface::glassSubtleFill(glassSettings().panelCardOpacity)
            : (ctx.config.shell.settingsWindowTranslucent ? clearColorSpec() : colorSpecFromRole(ColorRole::Surface)),
        .styleRadius = Style::radiusXl,
        .styleRadiusScale = scale,
        .minWidth = kSidebarWidth * scale,
        .fillHeight = true,
        .width = kSidebarWidth * scale,
        .height = 0.0F,
        .configure = [glassMode, scale](ScrollView& scrollView) {
          if (glassMode) {
            scrollView.setSkipGlass(true);
            scrollView.setRadius(kSidebarRailRadius * scale);
            const float rimWidth = shell::panel_surface::cardBorderWidth(nullptr, scale);
            if (rimWidth > 0.0F && glassSettings().panelBorderOpacity > 0.0F) {
              scrollView.setBorder(
                  shell::panel_surface::specularRimColor(glassSettings().panelBorderOpacity), rimWidth
              );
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
    sidebarNav->setAlign(FlexAlign::Stretch);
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
              sectionGlyph(section), i18n::tr(settingsSectionLabelKey(section)), scale, selected, glassMode, onClick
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
              barSelected, glassMode, onBarClick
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
              .maxWidth = kSidebarItemMaxWidth * scale,
              .paddingTop = Style::spaceXs * scale,
              .paddingRight = kPrimaryNavPaddingH * scale,
              .paddingBottom = Style::spaceXs * scale,
              .paddingLeft = (glassMode ? 18.0F : (Style::spaceLg + Style::spaceSm)) * scale,
              .gap = Style::spaceSm * scale,
              .radius = glassMode ? std::optional<float>{kNavItemRadius * scale} : std::nullopt,
              .styleRadius = glassMode ? std::nullopt : std::optional<float>{Style::radiusXl},
              .styleRadiusScale = scale,
              .onClick = onNewMonitorClick,
              .configure =
                  [glassMode, scale](Button& button) {
                    setButtonLabelWeight(button, FontWeight::Medium);
                    button.setTabStop(false);
                    if (glassMode) {
                      attachNavIndicator(button, false, scale, kSecondaryIndicatorHeight);
                    }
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
            .maxWidth = kSidebarItemMaxWidth * scale,
            .paddingTop = kPrimaryNavPaddingV * scale,
            .paddingRight = kPrimaryNavPaddingH * scale,
            .paddingBottom = kPrimaryNavPaddingV * scale,
            .paddingLeft = (glassMode ? 6.0F : kPrimaryNavPaddingH) * scale,
            .gap = kPrimaryNavGap * scale,
            .radius = glassMode ? std::optional<float>{kNavItemRadius * scale} : std::nullopt,
            .styleRadius = glassMode ? std::nullopt : std::optional<float>{Style::radiusXl},
            .styleRadiusScale = scale,
            .onClick = onNewBarClick,
            .configure = [glassMode, scale](Button& button) {
              setButtonLabelWeight(button, FontWeight::Medium);
              button.setTabStop(false);
              if (glassMode) {
                attachNavIndicator(button, false, scale, kNavIndicatorHeight);
              }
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
