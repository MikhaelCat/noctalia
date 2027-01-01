#include "config/config_types.h"
#include "config/schema/ranges.h"
#include "i18n/i18n.h"
#include "i18n/i18n_service.h"
#include "render/core/glass_settings.h"
#include "render/text/system_font.h"
#include "shell/app_icon_colorization_settings.h"
#include "shell/palette_swatch_preview.h"
#include "shell/settings/settings_registry.h"
#include "shell/settings/settings_registry_common.h"
#include "shell/settings/supported_languages.h"
#include "theme/builtin_palettes.h"
#include "ui/palette.h"
#include "ui/style.h"
#include "util/file_utils.h"

#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace settings::registry {

  namespace {

    SelectSetting builtinPaletteSelect(std::string_view selected, ThemeMode mode) {
      std::vector<SelectOption> opts;
      opts.reserve(noctalia::theme::builtinPalettes().size());
      for (const auto& palette : noctalia::theme::builtinPalettes()) {
        opts.push_back(
            SelectOption{
                .value = std::string(palette.name),
                .label = std::string(palette.name),
                .description = {},
                .preview = builtinPaletteSwatchPreview(palette, mode),
            }
        );
      }
      return SelectSetting{
          .options = std::move(opts), .selectedValue = std::string(selected), .preferredWidth = 240.0F
      };
    }

    SelectSetting wallpaperSchemeSelect(std::string_view selected) {
      return plainSelect(
          {{"m3-content", "theme.scheme.m3-content"},
           {"m3-tonal-spot", "theme.scheme.m3-tonal-spot"},
           {"m3-fruit-salad", "theme.scheme.m3-fruit-salad"},
           {"m3-rainbow", "theme.scheme.m3-rainbow"},
           {"m3-monochrome", "theme.scheme.m3-monochrome"},
           {"vibrant", "theme.scheme.vibrant"},
           {"faithful", "theme.scheme.faithful"},
           {"soft", "theme.scheme.soft"},
           {"dysfunctional", "theme.scheme.dysfunctional"},
           {"muted", "theme.scheme.muted"}},
          selected
      );
    }

    SelectSetting languageSelect(std::string_view selected) {
      std::vector<SelectOption> opts;
      opts.reserve(kSupportedLanguages.size() + 1);
      opts.push_back(SelectOption{"", i18n::tr("common.states.auto")});
      for (const auto& language : kSupportedLanguages) {
        opts.push_back(SelectOption{std::string(language.code), std::string(language.displayName)});
      }
      return SelectSetting{std::move(opts), std::string(selected)};
    }

  } // namespace

  void addAppearanceSettings(std::vector<SettingEntry>& entries, const Config& cfg, const RegistryEnvironment& env) {
    using i18n::tr;
    entries.push_back(makeEntry(
        SettingsSection::Appearance, "theme", tr("settings.schema.appearance.theme-mode.label"),
        tr("settings.schema.appearance.theme-mode.description"), {"theme", "mode"},
        asSegmented(enumSelect(kThemeModes, cfg.theme.mode)), "dark light auto colors"
    ));
    entries.push_back(makeEntry(
        SettingsSection::Appearance, "theme", tr("settings.schema.appearance.shell-theme-mode.label"),
        tr("settings.schema.appearance.shell-theme-mode.description"), {"theme", "shell_mode"},
        asSegmented(enumSelect(kShellThemeModes, cfg.theme.shellMode)),
        "dark light auto follow shell apps templates colors"
    ));
    entries.push_back(makeEntry(
        SettingsSection::Appearance, "theme", tr("settings.schema.appearance.palette-source.label"),
        tr("settings.schema.appearance.palette-source.description"), {"theme", "source"},
        asSegmented(enumSelect(kPaletteSources, cfg.theme.source)), "palette colors"
    ));
    if (cfg.theme.source == PaletteSource::Builtin) {
      entries.push_back(makeEntry(
          SettingsSection::Appearance, "theme", tr("settings.schema.appearance.builtin-palette.label"),
          tr("settings.schema.appearance.builtin-palette.description"), {"theme", "builtin"},
          builtinPaletteSelect(cfg.theme.builtinPalette, shellThemeMode(cfg.theme)), "builtin palette colors"
      ));
    } else if (cfg.theme.source == PaletteSource::Wallpaper) {
      entries.push_back(makeEntry(
          SettingsSection::Appearance, "theme", tr("settings.schema.appearance.wallpaper-generation-scheme.label"),
          tr("settings.schema.appearance.wallpaper-generation-scheme.description"), {"theme", "wallpaper_scheme"},
          wallpaperSchemeSelect(cfg.theme.wallpaperScheme), "wallpaper palette generator scheme material you m3 colors"
      ));
      entries.push_back(makeEntry(
          SettingsSection::Appearance, "theme", tr("settings.schema.appearance.terminal-colors.label"),
          tr("settings.schema.appearance.terminal-colors.description"), {"theme", "terminal_colors"},
          asSegmented(enumSelect(kTerminalColorsOptions, cfg.theme.terminalColors)),
          "terminal ansi colors red green semantic wallpaper"
      ));
    } else if (cfg.theme.source == PaletteSource::Community) {
      SettingControl communityPaletteControl =
          TextSetting{.value = cfg.theme.communityPalette, .placeholder = "Oxocarbon", .browseFileExtensions = {}};
      if (!env.communityPalettes.empty()) {
        communityPaletteControl = SearchPickerSetting{
            .options = env.communityPalettes,
            .selectedValue = cfg.theme.communityPalette,
            .placeholder = tr("settings.schema.appearance.community-palette.search-placeholder"),
            .emptyText = tr("ui.controls.search-picker.empty"),
            .preferredHeight = 240.0F,
            .onSelect = {},
            .keepOpenOnSelect = true,
        };
      }
      entries.push_back(makeEntry(
          SettingsSection::Appearance, "theme", tr("settings.schema.appearance.community-palette.label"),
          tr("settings.schema.appearance.community-palette.description"), {"theme", "community_palette"},
          std::move(communityPaletteControl), "community palette colors"
      ));
    } else if (cfg.theme.source == PaletteSource::Custom) {
      SettingControl customPaletteControl =
          TextSetting{.value = cfg.theme.customPalette, .placeholder = "", .browseFileExtensions = {}};
      if (!env.customPalettes.empty()) {
        customPaletteControl = SearchPickerSetting{
            .options = env.customPalettes,
            .selectedValue = cfg.theme.customPalette,
            .placeholder = tr("settings.schema.appearance.custom-palette.search-placeholder"),
            .emptyText = tr("ui.controls.search-picker.empty"),
            .preferredHeight = 240.0F,
            .onSelect = {},
            .keepOpenOnSelect = true,
        };
      }
      entries.push_back(makeEntry(
          SettingsSection::Appearance, "theme", tr("settings.schema.appearance.custom-palette.label"),
          tr("settings.schema.appearance.custom-palette.description"), {"theme", "custom_palette"},
          std::move(customPaletteControl), "custom palette colors"
      ));
    }
    entries.push_back(makeEntry(
        SettingsSection::Appearance, "theme", tr("settings.schema.appearance.palette-inspector.label"),
        tr("settings.schema.appearance.palette-inspector.description"), {},
        ButtonSetting{
            .label = tr("settings.schema.appearance.palette-inspector.button"),
            .action = {},
            .glyph = "color-swatch",
        },
        "palette inspector template tokens colors swatches hex terminal ansi"
    ));
    entries.push_back(makeEntry(
        SettingsSection::Appearance, "theme", tr("settings.schema.appearance.pure-black-dark.label"),
        tr("settings.schema.appearance.pure-black-dark.description"), {"theme", "pure_black_dark"},
        ToggleSetting{cfg.theme.pureBlackDark}, "oled amoled true black background contrast"
    ));
    entries.push_back(makeEntry(
        SettingsSection::Appearance, "theme", tr("settings.schema.appearance.sync-color-scheme.label"),
        tr("settings.schema.appearance.sync-color-scheme.description"), {"theme", "sync_color_scheme"},
        ToggleSetting{cfg.theme.syncColorScheme}, "gnome gtk portal dark light prefer color scheme apps"
    ));
    {
      SettingControl fontFamilyControl = TextSetting{
          .value = cfg.shell.fontFamily, .placeholder = text::resolveFontFamily(""), .browseFileExtensions = {}
      };
      if (!env.fontFamilies.empty()) {
        fontFamilyControl = SearchPickerSetting{
            .options = env.fontFamilies,
            .selectedValue = cfg.shell.fontFamily,
            .placeholder = text::resolveFontFamily(""),
            .emptyText = tr("ui.controls.search-picker.empty"),
            .preferredHeight = 280.0F,
        };
      }
      entries.push_back(makeEntry(
          SettingsSection::Appearance, "interface", tr("settings.schema.appearance.font-family.label"),
          tr("settings.schema.appearance.font-family.description"), {"shell", "font_family"},
          std::move(fontFamilyControl), "typeface"
      ));
    }
    entries.push_back(makeEntry(
        SettingsSection::Appearance, "interface", tr("settings.schema.appearance.language.label"),
        tr("settings.schema.appearance.language.description"), {"shell", "lang"}, languageSelect(cfg.shell.lang),
        "locale translation", true
    ));
    {
      // Preview while dragging; the config write still happens once on release, so open
      // surfaces rescale in place instead of rebuilding per tick.
      SliderSetting slider =
          sliderFor(cfg.shell.cornerRadiusScale, noctalia::config::schema::kCornerRadiusScaleRange, false);
      slider.preview = [](double value) { Style::setCornerRadiusScale(static_cast<float>(value)); };
      entries.push_back(makeEntry(
          SettingsSection::Appearance, "interface", tr("settings.schema.appearance.corner-roundness.label"),
          tr("settings.schema.appearance.corner-roundness.description"), {"shell", "corner_radius_scale"},
          std::move(slider), "rounded corners radius"
      ));
    }
    {
      const ColorSpec pickerColor = *effectiveShellAppIconColorizationTint(cfg.shell, true);
      entries.push_back(makeEntry(
          SettingsSection::Appearance, "interface", tr("settings.schema.appearance.app-icon-color.label"),
          tr("settings.schema.appearance.app-icon-color.description"), {"shell", "app_icon_color"},
          colorSpecPicker(pickerColor), "color role dock tray application icons"
      ));
    }
    entries.push_back(makeEntry(
        SettingsSection::Appearance, "interface", tr("settings.schema.appearance.show-close-buttons.label"),
        tr("settings.schema.appearance.show-close-buttons.description"), {"shell", "show_close_buttons"},
        ToggleSetting{cfg.shell.showCloseButtons},
        "close button cross dismiss hide panel notification toast popup dialog sheet settings window"
    ));
    {
      constexpr noctalia::config::schema::Range<float> kGlassScaleRange{0.0F, 2.0F, 0.05F};
      constexpr noctalia::config::schema::Range<float> kGlassBevelRange{0.25F, 2.0F, 0.05F};
      constexpr noctalia::config::schema::Range<float> kGlassPanelBorderWidthRange{0.0F, 4.0F, 0.1F};
      constexpr noctalia::config::schema::Range<float> kGlassIslandBorderWidthRange{0.0F, 6.0F, 0.05F};
      constexpr noctalia::config::schema::Range<float> kGlassRadiusRange{0.0F, 36.0F, 1.0F};

      const auto glassSlider = [](float value, const noctalia::config::schema::Range<float>& range, bool integerValue,
                                  float GlassSettings::* member, std::string valueSuffix = {},
                                  bool gateByGlassMode = false) {
        SliderSetting slider = sliderFor(value, range, integerValue);
        slider.valueSuffix = std::move(valueSuffix);
        slider.preview = [member, gateByGlassMode](double v) {
          auto& gs = glassSettings();
          const float next = (gateByGlassMode && !gs.glassModeActive) ? 0.0F : static_cast<float>(v);
          if (gs.*member == next) {
            return;
          }
          gs.*member = next;
          notifyGlassSettingsChanged();
          paletteChanged().emit();
          Style::cornerRadiusChanged().emit();
        };
        return slider;
      };

      entries.push_back(makeEntry(
          SettingsSection::Appearance, "glass", tr("settings.schema.panels.transparency-mode.label"),
          tr("settings.schema.panels.transparency-mode.description"), {"shell", "panel", "transparency_mode"},
          asSegmented(enumSelect(kPanelTransparencyModes, cfg.shell.panel.transparencyMode)),
          "liquid glass alpha transparency translucent opacity cards blur mode"
      ));
      const SettingVisibility glassOn = [](const Config& c) {
        return c.shell.panel.transparencyMode == PanelTransparencyMode::Glass;
      };
      const std::size_t glassStart = entries.size();
      entries.push_back(makeEntry(
          SettingsSection::Appearance, "glass", tr("settings.schema.shell.glass-tint.label"),
          tr("settings.schema.shell.glass-tint.description"), {"shell", "glass", "tint"},
          glassSlider(cfg.shell.glass.tint, noctalia::config::schema::kUnitRange, false, &GlassSettings::tint),
          "liquid glass tint opacity dim panel backdrop contrast legibility"
      ));
      entries.push_back(makeEntry(
          SettingsSection::Appearance, "glass", tr("settings.schema.shell.glass-panel-card-opacity.label"),
          tr("settings.schema.shell.glass-panel-card-opacity.description"), {"shell", "glass", "panel_card_opacity"},
          glassSlider(
              cfg.shell.glass.panelCardOpacity, noctalia::config::schema::kUnitRange, false,
              &GlassSettings::panelCardOpacity
          ),
          "liquid glass panel card input list item opacity translucency"
      ));
      entries.push_back(makeEntry(
          SettingsSection::Appearance, "glass", tr("settings.schema.shell.glass-panel-border-opacity.label"),
          tr("settings.schema.shell.glass-panel-border-opacity.description"),
          {"shell", "glass", "panel_border_opacity"},
          glassSlider(
              cfg.shell.glass.panelBorderOpacity, noctalia::config::schema::kUnitRange, false,
              &GlassSettings::panelBorderOpacity
          ),
          "liquid glass specular 1px border highlight rim opacity outline"
      ));
      entries.push_back(makeEntry(
          SettingsSection::Appearance, "glass", tr("settings.schema.shell.glass-panel-border-width.label"),
          tr("settings.schema.shell.glass-panel-border-width.description"), {"shell", "glass", "panel_border_width"},
          glassSlider(
              cfg.shell.glass.panelBorderWidth, kGlassPanelBorderWidthRange, false, &GlassSettings::panelBorderWidth,
              "px"
          ),
          "liquid glass panel border width 1px thickness stroke"
      ));
      entries.push_back(makeEntry(
          SettingsSection::Appearance, "glass", tr("settings.schema.shell.glass-panel-radius.label"),
          tr("settings.schema.shell.glass-panel-radius.description"), {"shell", "glass", "panel_radius"},
          glassSlider(cfg.shell.glass.panelRadius, kGlassRadiusRange, true, &GlassSettings::panelRadius, "px"),
          "liquid glass panel corner radius round pill"
      ));
      entries.push_back(makeEntry(
          SettingsSection::Appearance, "glass", tr("settings.schema.shell.glass-strength.label"),
          tr("settings.schema.shell.glass-strength.description"), {"shell", "glass", "strength"},
          glassSlider(
              cfg.shell.glass.strength, kGlassScaleRange, false, &GlassSettings::strength, {}, /*gateByGlassMode=*/true
          ),
          "liquid glass strength fresnel volume apple ios"
      ));
      entries.push_back(makeEntry(
          SettingsSection::Appearance, "glass", tr("settings.schema.shell.glass-specular.label"),
          tr("settings.schema.shell.glass-specular.description"), {"shell", "glass", "specular"},
          glassSlider(cfg.shell.glass.specular, kGlassScaleRange, false, &GlassSettings::specular),
          "liquid glass specular highlight rim sheen"
      ));
      entries.push_back(makeEntry(
          SettingsSection::Appearance, "glass", tr("settings.schema.shell.glass-refraction.label"),
          tr("settings.schema.shell.glass-refraction.description"), {"shell", "glass", "refraction"},
          glassSlider(
              cfg.shell.glass.refraction, kGlassScaleRange, false, &GlassSettings::refraction, {},
              /*gateByGlassMode=*/true
          ),
          "liquid glass refraction lens meniscus caustic"
      ));
      entries.push_back(makeEntry(
          SettingsSection::Appearance, "glass", tr("settings.schema.shell.glass-bevel.label"),
          tr("settings.schema.shell.glass-bevel.description"), {"shell", "glass", "bevel"},
          glassSlider(cfg.shell.glass.bevel, kGlassBevelRange, false, &GlassSettings::bevel),
          "liquid glass bevel thickness curvature edge"
      ));
      entries.push_back(makeEntry(
          SettingsSection::Appearance, "glass", tr("settings.schema.shell.glass-dispersion.label"),
          tr("settings.schema.shell.glass-dispersion.description"), {"shell", "glass", "dispersion"},
          glassSlider(cfg.shell.glass.dispersion, kGlassScaleRange, false, &GlassSettings::dispersion),
          "liquid glass chromatic aberration dispersion prism rgb"
      ));
      entries.push_back(makeEntry(
          SettingsSection::Appearance, "glass", tr("settings.schema.shell.glass-adaptive-contrast.label"),
          tr("settings.schema.shell.glass-adaptive-contrast.description"), {"shell", "glass", "adaptive_contrast"},
          ToggleSetting{cfg.shell.glass.adaptiveContrast}, "liquid glass adaptive contrast light dark theme legibility"
      ));
      entries.push_back(makeEntry(
          SettingsSection::Appearance, "glass", tr("settings.schema.shell.glass-island-opacity.label"),
          tr("settings.schema.shell.glass-island-opacity.description"), {"shell", "glass", "island_opacity"},
          glassSlider(
              cfg.shell.glass.islandOpacity, noctalia::config::schema::kUnitRange, false, &GlassSettings::islandOpacity
          ),
          "bar glass island opacity transparency alpha frosted"
      ));
      entries.push_back(makeEntry(
          SettingsSection::Appearance, "glass", tr("settings.schema.shell.glass-island-border-opacity.label"),
          tr("settings.schema.shell.glass-island-border-opacity.description"),
          {"shell", "glass", "island_border_opacity"},
          glassSlider(
              cfg.shell.glass.islandBorderOpacity, noctalia::config::schema::kUnitRange, false,
              &GlassSettings::islandBorderOpacity
          ),
          "bar glass island border opacity outline rim"
      ));
      entries.push_back(makeEntry(
          SettingsSection::Appearance, "glass", tr("settings.schema.shell.glass-island-border-width.label"),
          tr("settings.schema.shell.glass-island-border-width.description"), {"shell", "glass", "island_border_width"},
          glassSlider(
              cfg.shell.glass.islandBorderWidth, kGlassIslandBorderWidthRange, false, &GlassSettings::islandBorderWidth,
              "px"
          ),
          "bar glass island border width thickness"
      ));
      entries.push_back(makeEntry(
          SettingsSection::Appearance, "glass", tr("settings.schema.shell.glass-island-radius.label"),
          tr("settings.schema.shell.glass-island-radius.description"), {"shell", "glass", "island_radius"},
          glassSlider(cfg.shell.glass.islandRadius, kGlassRadiusRange, true, &GlassSettings::islandRadius, "px"),
          "bar glass island corner radius pill round"
      ));
      entries.push_back(makeEntry(
          SettingsSection::Appearance, "glass", tr("settings.schema.shell.glass-popups.label"),
          tr("settings.schema.shell.glass-popups.description"), {"shell", "glass", "popups"},
          ToggleSetting{cfg.shell.glass.popups}, "liquid glass popups context menu dropdown tooltip tray"
      ));
      entries.push_back(makeEntry(
          SettingsSection::Appearance, "glass", tr("settings.schema.shell.glass-settings-window.label"),
          tr("settings.schema.shell.glass-settings-window.description"), {"shell", "glass", "settings_window"},
          ToggleSetting{cfg.shell.glass.settingsWindow}, "liquid glass settings window translucent"
      ));
      entries.push_back(makeEntry(
          SettingsSection::Appearance, "glass", tr("settings.schema.shell.glass-dock.label"),
          tr("settings.schema.shell.glass-dock.description"), {"shell", "glass", "dock"},
          ToggleSetting{cfg.shell.glass.dock}, "liquid glass dock transparency translucent"
      ));
      entries.push_back(makeEntry(
          SettingsSection::Appearance, "glass", tr("settings.schema.shell.glass-notifications.label"),
          tr("settings.schema.shell.glass-notifications.description"), {"shell", "glass", "notifications"},
          ToggleSetting{cfg.shell.glass.notifications}, "liquid glass notifications toast transparency translucent"
      ));
      entries.push_back(makeEntry(
          SettingsSection::Appearance, "glass", tr("settings.schema.shell.glass-osd.label"),
          tr("settings.schema.shell.glass-osd.description"), {"shell", "glass", "osd"},
          ToggleSetting{cfg.shell.glass.osd}, "liquid glass osd volume brightness transparency translucent"
      ));
      for (std::size_t i = glassStart; i < entries.size(); ++i) {
        entries[i].visibleWhen = glassOn;
      }
    }
    entries.push_back(makeEntry(
        SettingsSection::Appearance, "accessibility", tr("settings.schema.appearance.ui-scale.label"),
        tr("settings.schema.appearance.ui-scale.description"), {"accessibility", "ui_scale"},
        sliderFor(cfg.accessibility.uiScale, noctalia::config::schema::kScaleRange, false), "size scale text panels"
    ));
    entries.push_back(makeEntry(
        SettingsSection::Appearance, "accessibility", tr("settings.schema.appearance.font-scale.label"),
        tr("settings.schema.appearance.font-scale.description"), {"accessibility", "font_scale"},
        sliderFor(cfg.accessibility.fontScale, noctalia::config::schema::kScaleRange, false),
        "font text size larger smaller"
    ));
    entries.push_back(makeEntry(
        SettingsSection::Appearance, "accessibility", tr("settings.schema.accessibility.high-contrast.label"),
        tr("settings.schema.accessibility.high-contrast.description"), {"accessibility", "high_contrast"},
        ToggleSetting{cfg.accessibility.highContrast}, "accessibility high contrast visually impaired"
    ));
    entries.push_back(makeEntry(
        SettingsSection::Appearance, "motion", tr("settings.schema.appearance.animations.label"),
        tr("settings.schema.appearance.animations.description"), {"shell", "animation", "enabled"},
        ToggleSetting{cfg.shell.animation.enabled}, "motion"
    ));
    entries.push_back(makeEntry(
        SettingsSection::Appearance, "motion", tr("settings.schema.appearance.animation-speed.label"),
        tr("settings.schema.appearance.animation-speed.description"), {"shell", "animation", "speed"},
        sliderFor(cfg.shell.animation.speed, noctalia::config::schema::kAnimationSpeedRange, false), "motion"
    ));
    entries.push_back(makeEntry(
        SettingsSection::Appearance, "borders", tr("settings.schema.appearance.button-borders.label"),
        tr("settings.schema.appearance.button-borders.description"), {"shell", "button_borders"},
        ToggleSetting{cfg.shell.buttonBorders}, "button outline border flat minimal"
    ));
    entries.push_back(makeEntry(
        SettingsSection::Appearance, "borders", tr("settings.schema.appearance.input-borders.label"),
        tr("settings.schema.appearance.input-borders.description"), {"shell", "input_borders"},
        ToggleSetting{cfg.shell.inputBorders}, "input text box field outline border flat minimal"
    ));
    entries.push_back(makeEntry(
        SettingsSection::Appearance, "borders", tr("settings.schema.appearance.popup-borders.label"),
        tr("settings.schema.appearance.popup-borders.description"), {"shell", "popup_borders"},
        ToggleSetting{cfg.shell.popupBorders}, "popup menu dropdown outline border flat minimal"
    ));
    entries.push_back(makeEntry(
        SettingsSection::Appearance, "borders", tr("settings.schema.appearance.card-borders.label"),
        tr("settings.schema.appearance.card-borders.description"), {"shell", "card_borders"},
        ToggleSetting{cfg.shell.cardBorders}, "card section outline border flat minimal"
    ));
    entries.push_back(makeEntry(
        SettingsSection::Appearance, "effects", tr("settings.schema.shared.shadow-direction.label"),
        tr("settings.schema.appearance.global-shadow-direction.description"), {"shell", "shadow", "direction"},
        enumSelect(kShadowDirections, cfg.shell.shadow.direction), "shadow direction"
    ));
    entries.push_back(makeEntry(
        SettingsSection::Appearance, "effects", tr("settings.schema.shared.shadow-alpha.label"),
        tr("settings.schema.appearance.global-shadow-alpha.description"), {"shell", "shadow", "alpha"},
        sliderFor(cfg.shell.shadow.alpha, noctalia::config::schema::kUnitRange, false), "shadow opacity", true
    ));
    entries.push_back(makeEntry(
        SettingsSection::Appearance, "effects", tr("settings.schema.appearance.popup-shadows.label"),
        tr("settings.schema.appearance.popup-shadows.description"), {"shell", "popup_shadows"},
        ToggleSetting{cfg.shell.popupShadows}, "popup menu dropdown drop shadow depth"
    ));
  }

  void addWallpaperSettings(std::vector<SettingEntry>& entries, const Config& cfg, const RegistryEnvironment& env) {
    using i18n::tr;
    entries.push_back(makeEntry(
        SettingsSection::Wallpaper, "general", tr("settings.schema.shared.enabled.label"),
        tr("settings.schema.wallpaper.enabled.description"), {"wallpaper", "enabled"},
        ToggleSetting{cfg.wallpaper.enabled}, "background image"
    ));
    entries.push_back(makeEntry(
        SettingsSection::Wallpaper, "general", tr("settings.schema.wallpaper.fill-mode.label"),
        tr("settings.schema.wallpaper.fill-mode.description"), {"wallpaper", "fill_mode"},
        asSegmented(enumSelect(kWallpaperFillModes, cfg.wallpaper.fillMode)), "scale aspect"
    ));
    entries.push_back(makeEntry(
        SettingsSection::Wallpaper, "general", tr("settings.schema.wallpaper.fill-color.label"),
        tr("settings.schema.wallpaper.fill-color.description"), {"wallpaper", "fill_color"},
        colorSpecPicker(cfg.wallpaper.fillColor, true), "background solid color"
    ));
    entries.push_back(makeEntry(
        SettingsSection::Wallpaper, "directories", tr("settings.schema.wallpaper.directory.label"),
        tr("settings.schema.wallpaper.directory.description"), {"wallpaper", "directory"},
        TextSetting{
            .value = cfg.wallpaper.directory,
            .placeholder = FileUtils::defaultPicturesDirectory().string(),
            .browseMode = TextSettingBrowseMode::SelectFolder,
            .browseFileExtensions = {}
        },
        "folder path"
    ));
    entries.push_back(makeEntry(
        SettingsSection::Wallpaper, "directories", tr("settings.schema.wallpaper.directory-light.label"),
        tr("settings.schema.wallpaper.directory-light.description"), {"wallpaper", "directory_light"},
        TextSetting{
            .value = cfg.wallpaper.directoryLight,
            .placeholder = tr("settings.schema.wallpaper.directory-light.placeholder"),
            .browseMode = TextSettingBrowseMode::SelectFolder,
            .browseFileExtensions = {}
        },
        "folder path light theme", true
    ));
    entries.push_back(makeEntry(
        SettingsSection::Wallpaper, "directories", tr("settings.schema.wallpaper.directory-dark.label"),
        tr("settings.schema.wallpaper.directory-dark.description"), {"wallpaper", "directory_dark"},
        TextSetting{
            .value = cfg.wallpaper.directoryDark,
            .placeholder = tr("settings.schema.wallpaper.directory-dark.placeholder"),
            .browseMode = TextSettingBrowseMode::SelectFolder,
            .browseFileExtensions = {}
        },
        "folder path dark theme", true
    ));
    entries.push_back(makeEntry(
        SettingsSection::Wallpaper, "directories", tr("settings.schema.wallpaper.per-monitor-directories.label"),
        tr("settings.schema.wallpaper.per-monitor-directories.description"), {"wallpaper", "per_monitor_directories"},
        ToggleSetting{cfg.wallpaper.perMonitorDirectories}, "per display folder"
    ));
    for (const auto& outputOpt : env.availableOutputs) {
      const std::string& connector = outputOpt.value;
      if (connector.empty()) {
        continue;
      }
      const std::vector<std::string> root = {"wallpaper", "monitor", connector};
      auto monitorPath = [&](std::string key) {
        std::vector<std::string> p = root;
        p.push_back(std::move(key));
        return p;
      };
      constexpr SettingsSection section = SettingsSection::Wallpaper;
      const WallpaperMonitorOverride* ovr = nullptr;
      for (const auto& candidate : cfg.wallpaper.monitorOverrides) {
        if (candidate.match == connector) {
          ovr = &candidate;
          break;
        }
      }
      auto perMonOn = SettingVisibility{[](const Config& c) { return c.wallpaper.perMonitorDirectories; }};
      {
        auto e = makeEntry(
            section, "monitors", connector, tr("settings.schema.wallpaper.fill-color.label"), monitorPath("fill_color"),
            colorSpecPicker(
                ovr != nullptr ? ovr->fillColor : std::optional<ColorSpec>{}, true, tr("common.states.inherit")
            ),
            "monitor background solid color", true
        );
        e.visibleWhen = perMonOn;
        entries.push_back(std::move(e));
      }
      {
        auto e = makeEntry(
            section, "monitors", connector, tr("settings.schema.wallpaper.monitor-directory.label"),
            monitorPath("directory"),
            TextSetting{
                .value = ovr != nullptr && ovr->directory.has_value() ? *ovr->directory : "",
                .placeholder = FileUtils::defaultPicturesDirectory().string(),
                .browseMode = TextSettingBrowseMode::SelectFolder,
                .browseFileExtensions = {}
            },
            "monitor folder"
        );
        e.visibleWhen = perMonOn;
        entries.push_back(std::move(e));
      }
      {
        auto e = makeEntry(
            section, "monitors", connector, tr("settings.schema.wallpaper.monitor-directory-light.label"),
            monitorPath("directory_light"),
            TextSetting{
                .value = ovr != nullptr && ovr->directoryLight.has_value() ? *ovr->directoryLight : "",
                .placeholder = tr("settings.schema.wallpaper.monitor-directory-light.placeholder"),
                .browseMode = TextSettingBrowseMode::SelectFolder,
                .browseFileExtensions = {}
            },
            "monitor light folder", true
        );
        e.visibleWhen = perMonOn;
        entries.push_back(std::move(e));
      }
      {
        auto e = makeEntry(
            section, "monitors", connector, tr("settings.schema.wallpaper.monitor-directory-dark.label"),
            monitorPath("directory_dark"),
            TextSetting{
                .value = ovr != nullptr && ovr->directoryDark.has_value() ? *ovr->directoryDark : "",
                .placeholder = tr("settings.schema.wallpaper.monitor-directory-dark.placeholder"),
                .browseMode = TextSettingBrowseMode::SelectFolder,
                .browseFileExtensions = {}
            },
            "monitor dark folder", true
        );
        e.visibleWhen = perMonOn;
        entries.push_back(std::move(e));
      }
    }
    {
      MultiSelectSetting transitions;
      transitions.options.reserve(std::size(kWallpaperTransitions));
      for (const auto& opt : kWallpaperTransitions) {
        transitions.options.push_back(SelectOption{std::string(opt.key), tr(opt.labelKey)});
      }
      transitions.selectedValues.reserve(cfg.wallpaper.transitions.size());
      for (const auto& t : cfg.wallpaper.transitions) {
        transitions.selectedValues.emplace_back(enumToKey(kWallpaperTransitions, t));
      }
      entries.push_back(makeEntry(
          SettingsSection::Wallpaper, "transition", tr("settings.schema.wallpaper.transitions.label"),
          tr("settings.schema.wallpaper.transitions.description"), {"wallpaper", "transition"}, std::move(transitions),
          "effects animation pool"
      ));
    }
    entries.push_back(makeEntry(
        SettingsSection::Wallpaper, "transition", tr("settings.schema.wallpaper.transition-duration.label"),
        tr("settings.schema.wallpaper.transition-duration.description"), {"wallpaper", "transition_duration"},
        sliderFor(
            cfg.wallpaper.transitionDurationMs, noctalia::config::schema::kWallpaperTransitionDurationRange, true
        ),
        "fade animation"
    ));
    entries.push_back(makeEntry(
        SettingsSection::Wallpaper, "transition", tr("settings.schema.wallpaper.edge-smoothness.label"),
        tr("settings.schema.wallpaper.edge-smoothness.description"), {"wallpaper", "edge_smoothness"},
        sliderFor(cfg.wallpaper.edgeSmoothness, noctalia::config::schema::kUnitRange, false), "transition feathering",
        true
    ));
    entries.push_back(makeEntry(
        SettingsSection::Wallpaper, "transition", tr("settings.schema.wallpaper.transition-on-startup.label"),
        tr("settings.schema.wallpaper.transition-on-startup.description"), {"wallpaper", "transition_on_startup"},
        ToggleSetting{cfg.wallpaper.transitionOnStartup}, "startup animation"
    ));
    entries.push_back(makeEntry(
        SettingsSection::Wallpaper, "transition", tr("settings.schema.wallpaper.sync-transitions.label"),
        tr("settings.schema.wallpaper.sync-transitions.description"), {"wallpaper", "sync_transitions"},
        ToggleSetting{cfg.wallpaper.syncTransitions}, "all monitors same effect"
    ));
    entries.push_back(makeEntry(
        SettingsSection::Wallpaper, "automation", tr("settings.schema.wallpaper.automation.label"),
        tr("settings.schema.wallpaper.automation.description"), {"wallpaper", "automation", "enabled"},
        ToggleSetting{cfg.wallpaper.automation.enabled}, "rotate slideshow"
    ));
    entries.push_back(makeEntry(
        SettingsSection::Wallpaper, "automation", tr("settings.schema.wallpaper.automation-interval.label"),
        tr("settings.schema.wallpaper.automation-interval.description"),
        {"wallpaper", "automation", "interval_seconds"},
        StepperSetting{
            .value = cfg.wallpaper.automation.intervalSeconds,
            .minValue = static_cast<int>(noctalia::config::schema::kWallpaperAutomationIntervalRange.min.value()),
            .maxValue = static_cast<int>(noctalia::config::schema::kWallpaperAutomationIntervalRange.max.value()),
            .step = static_cast<int>(noctalia::config::schema::kWallpaperAutomationIntervalRange.step.value()),
            .valueSuffix = "s",
        },
        "rotate slideshow"
    ));
    entries.push_back(makeEntry(
        SettingsSection::Wallpaper, "automation", tr("settings.schema.wallpaper.automation-order.label"),
        tr("settings.schema.wallpaper.automation-order.description"), {"wallpaper", "automation", "order"},
        asSegmented(enumSelect(kWallpaperAutomationOrders, cfg.wallpaper.automation.order)), "rotate slideshow"
    ));
    entries.push_back(makeEntry(
        SettingsSection::Wallpaper, "automation", tr("settings.schema.wallpaper.automation-recursive.label"),
        tr("settings.schema.wallpaper.automation-recursive.description"), {"wallpaper", "automation", "recursive"},
        ToggleSetting{cfg.wallpaper.automation.recursive}, "subdirectories"
    ));
    entries.push_back(makeEntry(
        SettingsSection::Wallpaper, "automation", tr("settings.schema.wallpaper.automation-pause-on-fullscreen.label"),
        tr("settings.schema.wallpaper.automation-pause-on-fullscreen.description"),
        {"wallpaper", "automation", "pause_on_fullscreen"}, ToggleSetting{cfg.wallpaper.automation.pauseOnFullscreen},
        "rotate slideshow game video"
    ));
  }

} // namespace settings::registry
