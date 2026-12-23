#include "config/config_types.h"
#include "config/schema/ranges.h"
#include "i18n/i18n.h"
#include "i18n/i18n_service.h"
#include "shell/app_icon_colorization_settings.h"
#include "shell/control_center/control_center_panel.h"
#include "shell/control_center/shortcut_registry.h"
#include "shell/settings/settings_registry.h"
#include "shell/settings/settings_registry_common.h"

#include <algorithm>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace settings::registry {

  namespace {

    std::vector<SelectOption> controlCenterShortcutOptions(const Config& cfg) {
      auto catalog = ShortcutRegistry::catalog();
      std::vector<SelectOption> opts;
      opts.reserve(catalog.size());
      for (auto& shortcut : catalog) {
        if (!ShortcutRegistry::isAvailable(shortcut.type, cfg)) {
          continue;
        }
        std::string label = shortcut.literalLabel ? std::move(shortcut.labelKey) : i18n::tr(shortcut.labelKey);
        opts.push_back(
            SelectOption{.value = std::move(shortcut.type), .label = std::move(label), .icon = std::move(shortcut.icon)}
        );
      }
      return opts;
    }

  } // namespace

  void addPanelSettings(std::vector<SettingEntry>& entries, const Config& cfg) {
    using i18n::tr;
    {
      SelectSetting anchorBarSelect;
      for (const auto& name : barNames(cfg)) {
        anchorBarSelect.options.push_back(SelectOption{name, name});
      }
      anchorBarSelect.selectedValue = cfg.shell.panelAnchorBar;
      anchorBarSelect.allowEmptySelection = true;
      entries.push_back(makeEntry(
          SettingsSection::Panels, "general", tr("settings.schema.panels.panel-anchor-bar.label"),
          tr("settings.schema.panels.panel-anchor-bar.description"), {"shell", "panel_anchor_bar"},
          std::move(anchorBarSelect), "anchor attach bar panel wallpaper launcher"
      ));
    }
    entries.push_back(makeEntry(
        SettingsSection::Panels, "general", tr("settings.schema.panels.floating-layer.label"),
        tr("settings.schema.panels.floating-layer.description"), {"shell", "panel", "floating_layer"},
        asSegmented(plainSelect(
            {{"top", "settings.options.layer.top"}, {"overlay", "settings.options.layer.overlay"}},
            cfg.shell.panel.floatingLayer
        )),
        "floating detached panel layer shell z-order input method popup fullscreen"
    ));
    entries.push_back(makeEntry(
        SettingsSection::Panels, "effects", tr("settings.schema.panels.transparency-mode.label"),
        tr("settings.schema.panels.transparency-mode.description"), {"shell", "panel", "transparency_mode"},
        asSegmented(enumSelect(kPanelTransparencyModes, cfg.shell.panel.transparencyMode)),
        "glass alpha transparency translucent opacity cards blur"
    ));
    {
      const bool ru = i18n::Service::instance().language() == "ru";
      const auto loc = [ru](std::string_view ruText, std::string_view enText) {
        return std::string(ru ? ruText : enText);
      };
      constexpr noctalia::config::schema::Range<float> kGlassScaleRange{0.0F, 2.0F, 0.05F};
      constexpr noctalia::config::schema::Range<float> kGlassBevelRange{0.25F, 2.0F, 0.05F};
      entries.push_back(makeEntry(
          SettingsSection::Panels, "effects", loc("Интенсивность Liquid Glass", "Liquid Glass Strength"),
          loc("Общая сила оптического объёма, эффекта Френеля и глубины стекла",
              "Overall optical volume, Fresnel reflection and glass depth intensity"),
          {"shell", "glass", "strength"}, sliderFor(cfg.shell.glass.strength, kGlassScaleRange, false),
          "liquid glass strength fresnel volume apple ios"
      ));
      entries.push_back(makeEntry(
          SettingsSection::Panels, "effects", loc("Тонировка стекла (Tint)", "Liquid Glass Tint"),
          loc("Плотность адаптивной подложки под стеклом для читаемости текста",
              "Adaptive tint density behind clear glass for text legibility"),
          {"shell", "glass", "tint"}, sliderFor(cfg.shell.glass.tint, noctalia::config::schema::kUnitRange, true),
          "liquid glass tint opacity dim contrast legibility"
      ));
      entries.push_back(makeEntry(
          SettingsSection::Panels, "effects", loc("Преломление линзы (Refraction)", "Lens Refraction"),
          loc("Сила краевого преломления и внутренней каустики по периметру стекла",
              "Edge meniscus refraction and internal caustic concentration strength"),
          {"shell", "glass", "refraction"}, sliderFor(cfg.shell.glass.refraction, kGlassScaleRange, false),
          "liquid glass refraction lens meniscus caustic"
      ));
      entries.push_back(makeEntry(
          SettingsSection::Panels, "effects", loc("Толщина фаски (Bevel)", "Lens Bevel Thickness"),
          loc("Ширина выпуклой оптической фаски по краям стеклянных поверхностей",
              "Width of the convex optical meniscus bevel along glass edges"),
          {"shell", "glass", "bevel"}, sliderFor(cfg.shell.glass.bevel, kGlassBevelRange, false),
          "liquid glass bevel thickness curvature edge"
      ));
      entries.push_back(makeEntry(
          SettingsSection::Panels, "effects", loc("Хроматическая дисперсия", "Chromatic Dispersion"),
          loc("Спектральное расщепление света (RGB) на скользящих гранях линзы",
              "Three-wavelength RGB spectral dispersion along grazing lens edges"),
          {"shell", "glass", "dispersion"}, sliderFor(cfg.shell.glass.dispersion, kGlassScaleRange, false),
          "liquid glass chromatic aberration dispersion prism rgb"
      ));
      entries.push_back(makeEntry(
          SettingsSection::Panels, "effects", loc("Зеркальные блики (Specular)", "Specular Rim Highlights"),
          loc("Яркость направленного зеркального блика и контротражения на кромке",
              "Intensity of directional Blinn-Phong specular rim and counter-reflection"),
          {"shell", "glass", "specular"}, sliderFor(cfg.shell.glass.specular, kGlassScaleRange, false),
          "liquid glass specular highlight rim sheen"
      ));
      entries.push_back(makeEntry(
          SettingsSection::Panels, "effects", loc("Адаптивный контраст стекла", "Adaptive Glass Contrast"),
          loc("Автоматическая подстройка контуров и читаемости под светлую и тёмную тему",
              "Automatically adapt glass rim polarity and contrast for light and dark themes"),
          {"shell", "glass", "adaptive_contrast"}, ToggleSetting{cfg.shell.glass.adaptiveContrast},
          "liquid glass adaptive contrast light dark theme legibility"
      ));
      entries.push_back(makeEntry(
          SettingsSection::Panels, "effects", loc("Жидкое стекло на меню и подсказках", "Liquid Glass on Menus & Tooltips"),
          loc("Применять преломляющее стекло ко всем контекстным меню, спискам и тултипам",
              "Apply refractive Liquid Glass to context menus, dropdowns, tray menus and tooltips"),
          {"shell", "glass", "popups"}, ToggleSetting{cfg.shell.glass.popups},
          "liquid glass popups context menu dropdown tooltip tray"
      ));
      entries.push_back(makeEntry(
          SettingsSection::Panels, "effects", loc("Жидкое стекло окна Настроек", "Liquid Glass Settings Window"),
          loc("Применять преломляющее жидкое стекло к окну Настроек",
              "Apply refractive Liquid Glass to the Settings window"),
          {"shell", "glass", "settings_window"}, ToggleSetting{cfg.shell.glass.settingsWindow},
          "liquid glass settings window translucent"
      ));
      entries.push_back(makeEntry(
          SettingsSection::Panels, "effects", loc("Жидкое стекло на доке", "Liquid Glass on Dock"),
          loc("Применять прозрачное стекло к панели дока в режиме Liquid Glass",
              "Apply clear Liquid Glass opacity to the dock when Glass mode is active"),
          {"shell", "glass", "dock"}, ToggleSetting{cfg.shell.glass.dock},
          "liquid glass dock transparency translucent"
      ));
      entries.push_back(makeEntry(
          SettingsSection::Panels, "effects", loc("Жидкое стекло уведомлений", "Liquid Glass on Notifications"),
          loc("Применять прозрачное стекло к всплывающим уведомлениям",
              "Apply clear Liquid Glass opacity to notification toasts"),
          {"shell", "glass", "notifications"}, ToggleSetting{cfg.shell.glass.notifications},
          "liquid glass notifications toast transparency translucent"
      ));
      entries.push_back(makeEntry(
          SettingsSection::Panels, "effects", loc("Жидкое стекло OSD", "Liquid Glass on OSD"),
          loc("Применять прозрачное стекло к индикаторам громкости и яркости (OSD)",
              "Apply clear Liquid Glass opacity to OSD overlays"),
          {"shell", "glass", "osd"}, ToggleSetting{cfg.shell.glass.osd},
          "liquid glass osd volume brightness transparency translucent"
      ));
      constexpr noctalia::config::schema::Range<float> kGlassIslandBorderWidthRange{0.0F, 6.0F, 0.05F};
      constexpr noctalia::config::schema::Range<float> kGlassIslandRadiusRange{0.0F, 36.0F, 1.0F};
      entries.push_back(makeEntry(
          SettingsSection::Panels, "effects", loc("Прозрачность островков бара", "Bar Glass Island Opacity"),
          loc("Плотность заливки плавающих стеклянных островков верхнего/нижнего бара",
              "Fill opacity of floating glass islands when bar background is transparent"),
          {"shell", "glass", "island_opacity"},
          sliderFor(cfg.shell.glass.islandOpacity, noctalia::config::schema::kUnitRange, true),
          "bar glass island opacity transparency alpha frosted"
      ));
      entries.push_back(makeEntry(
          SettingsSection::Panels, "effects", loc("Яркость рамки островков бара", "Bar Island Border Opacity"),
          loc("Прозрачность контурной обводки стеклянных островков бара",
              "Border opacity of floating glass islands on the bar"),
          {"shell", "glass", "island_border_opacity"},
          sliderFor(cfg.shell.glass.islandBorderOpacity, noctalia::config::schema::kUnitRange, true),
          "bar glass island border opacity outline rim"
      ));
      entries.push_back(makeEntry(
          SettingsSection::Panels, "effects", loc("Толщина рамки островков бара", "Bar Island Border Width"),
          loc("Ширина контурной обводки стеклянных островков бара в пикселях",
              "Border stroke width of floating glass islands on the bar in pixels"),
          {"shell", "glass", "island_border_width"},
          sliderFor(cfg.shell.glass.islandBorderWidth, kGlassIslandBorderWidthRange, false),
          "bar glass island border width thickness"
      ));
      entries.push_back(makeEntry(
          SettingsSection::Panels, "effects", loc("Скругление островков бара", "Bar Island Corner Radius"),
          loc("Радиус скругления углов стеклянных островков бара",
              "Corner radius of floating glass islands on the bar"),
          {"shell", "glass", "island_radius"},
          sliderFor(cfg.shell.glass.islandRadius, kGlassIslandRadiusRange, false),
          "bar glass island corner radius pill round"
      ));
    }
    entries.push_back(makeEntry(
        SettingsSection::Panels, "effects", tr("settings.schema.panels.borders.label"),
        tr("settings.schema.panels.borders.description"), {"shell", "panel", "borders"},
        ToggleSetting{cfg.shell.panel.borders}, "outline border shell edge"
    ));
    entries.push_back(makeEntry(
        SettingsSection::Panels, "effects", tr("settings.schema.panels.border-color.label"),
        tr("settings.schema.panels.border-color.description"), {"shell", "panel", "border_color"},
        colorSpecPicker(cfg.shell.panel.borderColor), "outline border color theme accent"
    ));
    entries.push_back(makeEntry(
        SettingsSection::Panels, "effects", tr("settings.schema.panels.border-width.label"),
        tr("settings.schema.panels.border-width.description"), {"shell", "panel", "border_width"},
        sliderFor(cfg.shell.panel.borderWidth, noctalia::config::schema::kPanelBorderWidthRange, false),
        "outline border width thickness"
    ));
    entries.push_back(makeEntry(
        SettingsSection::Panels, "effects", tr("settings.schema.shared.shadow.label"),
        tr("settings.schema.panels.shadow.description"), {"shell", "panel", "shadow"},
        ToggleSetting{cfg.shell.panel.shadow}, "shadow depth"
    ));
    entries.push_back(makeEntry(
        SettingsSection::Panels, "effects", tr("settings.schema.panels.list-item-background.label"),
        tr("settings.schema.panels.list-item-background.description"), {"shell", "panel", "list_item_background"},
        ToggleSetting{cfg.shell.panel.listItemBackground}, "list item background fill row card launcher clipboard"
    ));
    entries.push_back(makeEntry(
        SettingsSection::Panels, "effects", tr("settings.schema.panels.floating-offset.label"),
        tr("settings.schema.panels.floating-offset.description"), {"shell", "panel", "floating_offset"},
        StepperSetting{
            .value = static_cast<int>(cfg.shell.panel.floatingOffset),
            .minValue = 0,
            .maxValue = 100,
            .step = 1,
            .valueSuffix = "px",
        },
        "floating detached panel gap offset distance bar"
    ));
  }

  void addClipboardAndWallpaperPanelSettings(std::vector<SettingEntry>& entries, const Config& cfg) {
    using i18n::tr;
    entries.push_back(makeEntry(
        SettingsSection::Panels, "clipboard", tr("settings.schema.panels.placement-clipboard.label"),
        tr("settings.schema.panels.placement-clipboard.description"), {"shell", "panel", "clipboard_placement"},
        asSegmented(enumSelect(kPanelPlacements, cfg.shell.panel.clipboardPlacement)),
        "attached floating bar panel position"
    ));
    entries.push_back(panelPositionEntry(
        SettingsSection::Panels, "clipboard", "clipboard", "settings.schema.panels.position-clipboard.label",
        "settings.schema.panels.position-clipboard.description", cfg.shell.panel.clipboardPosition
    ));
    entries.push_back(panelOpenNearClickEntry(
        SettingsSection::Panels, "clipboard", "clipboard", "settings.schema.panels.open-near-click-clipboard.label",
        "settings.schema.panels.open-near-click-clipboard.description", cfg.shell.panel.openNearClickClipboard,
        &ShellConfig::PanelConfig::clipboardPlacement, &ShellConfig::PanelConfig::clipboardPosition
    ));
    entries.push_back(makeEntry(
        SettingsSection::Panels, "polkit", tr("settings.schema.panels.placement-polkit.label"),
        tr("settings.schema.panels.placement-polkit.description"), {"shell", "panel", "polkit_placement"},
        asSegmented(enumSelect(kPanelPlacements, cfg.shell.panel.polkitPlacement)),
        "attached floating bar panel polkit auth password"
    ));
    entries.push_back(panelPositionEntry(
        SettingsSection::Panels, "polkit", "polkit", "settings.schema.panels.position-polkit.label",
        "settings.schema.panels.position-polkit.description", cfg.shell.panel.polkitPosition
    ));
    entries.push_back(makeEntry(
        SettingsSection::Panels, "wallpaper", tr("settings.schema.panels.wallpaper-show-names.label"),
        tr("settings.schema.panels.wallpaper-show-names.description"), {"shell", "panel", "wallpaper_show_names"},
        ToggleSetting{cfg.shell.panel.wallpaperShowNames}, "picker grid caption file name label thumbnail"
    ));
    entries.push_back(makeEntry(
        SettingsSection::Panels, "wallpaper", tr("settings.schema.panels.placement-wallpaper.label"),
        tr("settings.schema.panels.placement-wallpaper.description"), {"shell", "panel", "wallpaper_placement"},
        asSegmented(enumSelect(kPanelPlacements, cfg.shell.panel.wallpaperPlacement)),
        "attached floating bar panel position"
    ));
    entries.push_back(panelPositionEntry(
        SettingsSection::Panels, "wallpaper", "wallpaper", "settings.schema.panels.position-wallpaper.label",
        "settings.schema.panels.position-wallpaper.description", cfg.shell.panel.wallpaperPosition
    ));
    entries.push_back(panelOpenNearClickEntry(
        SettingsSection::Panels, "wallpaper", "wallpaper", "settings.schema.panels.open-near-click-wallpaper.label",
        "settings.schema.panels.open-near-click-wallpaper.description", cfg.shell.panel.openNearClickWallpaper,
        &ShellConfig::PanelConfig::wallpaperPlacement, &ShellConfig::PanelConfig::wallpaperPosition
    ));
  }

  void addControlCenterSettings(std::vector<SettingEntry>& entries, const Config& cfg) {
    using i18n::tr;
    entries.push_back(makeEntry(
        SettingsSection::ControlCenter, "layout", tr("settings.schema.panels.placement-control-center.label"),
        tr("settings.schema.panels.placement-control-center.description"),
        {"shell", "panel", "control_center_placement"},
        asSegmented(enumSelect(kPanelPlacements, cfg.shell.panel.controlCenterPlacement)),
        "attached floating bar panel position"
    ));
    entries.push_back(panelPositionEntry(
        SettingsSection::ControlCenter, "layout", "control_center",
        "settings.schema.panels.position-control-center.label",
        "settings.schema.panels.position-control-center.description", cfg.shell.panel.controlCenterPosition
    ));
    entries.push_back(panelOpenNearClickEntry(
        SettingsSection::ControlCenter, "layout", "control_center",
        "settings.schema.panels.open-near-click-control-center.label",
        "settings.schema.panels.open-near-click-control-center.description", cfg.shell.panel.openNearClickControlCenter,
        &ShellConfig::PanelConfig::controlCenterPlacement, &ShellConfig::PanelConfig::controlCenterPosition
    ));
    {
      SliderSetting width =
          sliderFor(cfg.controlCenter.width, noctalia::config::schema::kControlCenterWidthRange, true);
      width.valueSuffix = "px";
      entries.push_back(makeEntry(
          SettingsSection::ControlCenter, "layout", tr("settings.schema.panels.control-center-width.label"),
          tr("settings.schema.panels.control-center-width.description"), {"control_center", "width"}, std::move(width),
          "size dimension wide narrow"
      ));
    }
    entries.push_back(makeEntry(
        SettingsSection::ControlCenter, "navigation", tr("settings.schema.panels.control-center-sidebar.label"),
        tr("settings.schema.panels.control-center-sidebar.description"), {"control_center", "sidebar"},
        asSegmented(enumSelect(kControlCenterSidebarModes, cfg.controlCenter.sidebarMode)),
        "full compact none sidebar icons narrow hidden"
    ));
    entries.push_back(makeEntry(
        SettingsSection::ControlCenter, "navigation", tr("settings.schema.panels.control-center-sidebar-section.label"),
        tr("settings.schema.panels.control-center-sidebar-section.description"), {"control_center", "sidebar_section"},
        asSegmented(enumSelect(kControlCenterSidebarModes, cfg.controlCenter.sidebarSectionMode)),
        "full compact none sidebar icons narrow hidden tab direct widget shortcut"
    ));
    {
      MultiSelectSetting tabs;
      const auto catalog = ControlCenterPanel::hideableTabCatalog();
      tabs.options.reserve(catalog.size());
      tabs.selectedValues.reserve(catalog.size());
      for (const auto& tab : catalog) {
        tabs.options.push_back(SelectOption{std::string(tab.key), tr(tab.titleKey)});
        if (!std::ranges::contains(cfg.controlCenter.hiddenTabs, tab.key)) {
          tabs.selectedValues.emplace_back(tab.key);
        }
      }
      tabs.persistUnselected = true;
      entries.push_back(makeEntry(
          SettingsSection::ControlCenter, "navigation", tr("settings.schema.panels.control-center-tabs.label"),
          tr("settings.schema.panels.control-center-tabs.description"), {"control_center", "hidden_tabs"},
          std::move(tabs), "tabs sections visible hide show display brightness media audio network power"
      ));
    }
    entries.push_back(makeEntry(
        SettingsSection::ControlCenter, "home", tr("settings.schema.panels.home-shortcuts.label"),
        tr("settings.schema.panels.home-shortcuts.description"), {"control_center", "shortcuts"},
        ShortcutListSetting{
            .items = cfg.controlCenter.shortcuts, .suggestedOptions = controlCenterShortcutOptions(cfg), .maxItems = 6
        },
        "quick settings shortcuts toggles wifi bluetooth caffeine night light dnd power media weather clipboard"
    ));
    entries.push_back(makeEntry(
        SettingsSection::ControlCenter, "home", tr("settings.schema.panels.home-shortcuts-show-labels.label"),
        tr("settings.schema.panels.home-shortcuts-show-labels.description"), {"control_center", "show_shortcut_labels"},
        ToggleSetting{cfg.controlCenter.showShortcutLabels}, "shortcuts labels text hide show titles"
    ));
    entries.push_back(makeEntry(
        SettingsSection::ControlCenter, "home", tr("settings.schema.panels.home-session-button.label"),
        tr("settings.schema.panels.home-session-button.description"), {"control_center", "show_session_button"},
        ToggleSetting{cfg.controlCenter.showSessionButton}, "session button show hide"
    ));
    entries.push_back(makeEntry(
        SettingsSection::ControlCenter, "home", tr("settings.schema.panels.home-avatar-border.label"),
        tr("settings.schema.panels.home-avatar-border.description"), {"control_center", "show_avatar_border"},
        ToggleSetting{cfg.controlCenter.showAvatarBorder}, "avatar border ring accent hide show"
    ));
  }

} // namespace settings::registry
