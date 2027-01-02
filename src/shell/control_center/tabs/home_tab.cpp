#include "shell/control_center/tabs/home_tab.h"
#include <cstdlib>
#include <fstream>

#include "config/config_service.h"
#include "core/deferred_call.h"
#include "core/input/keybind_matcher.h"
#include "core/log.h"
#include "cursor-shape-v1-client-protocol.h"
#include "dbus/bluetooth/bluetooth_service.h"
#include "dbus/mpris/mpris_art.h"
#include "dbus/mpris/mpris_service.h"
#include "dbus/network/inetwork_service.h"
#include "dbus/power/power_profiles_service.h"
#include "dbus/upower/upower_service.h"
#include "i18n/i18n.h"
#include "ipc/ipc_service.h"
#include "notification/notification_manager.h"
#include "notification/notifications.h"
#include "pipewire/pipewire_service.h"
#include "render/scene/input_area.h"
#include "scripting/plugin_id.h"
#include "shell/control_center/shortcut_registry.h"
#include "shell/dialogs/file_dialog.h"
#include "shell/panel/panel_manager.h"
#include "shell/panel/panel_surface_style.h"
#include "shell/profile/avatar_path.h"
#include "system/brightness_service.h"
#include "system/directory_scanner.h"
#include "system/distro_info.h"
#include "system/gamma_service.h"
#include "system/process.h"
#include "theme/theme_service.h"
#include "ui/builders.h"
#include "ui/controls/button.h"
#include "ui/controls/flex.h"
#include "ui/controls/glyph.h"
#include "ui/controls/grid_view.h"
#include "ui/controls/image.h"
#include "ui/controls/label.h"
#include "ui/controls/scroll_view.h"
#include "ui/controls/slider.h"
#include "ui/style.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <memory>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

using namespace control_center;

namespace {

  constexpr Logger kLog("control-center");
  constexpr std::uintmax_t kAvatarSourceWarnBytes = 8ULL * 1024ULL * 1024ULL;
  constexpr auto kSliderHoldoff = std::chrono::milliseconds(180);
  constexpr float kCardRadiusPx = 18.0F;
  constexpr float kPillRadiusPx = 999.0F;
  constexpr float kSliderTrackHeightPx = 22.0F;
  constexpr float kSliderThumbSizePx = 18.0F;
  constexpr std::size_t kQuickToggleColumns = 4;
  constexpr std::size_t kMaxQuickToggles = 8;

  constexpr std::array<std::string_view, 3> kProfileKeys = {"power-saver", "balanced", "performance"};
  constexpr std::array<const char*, 3> kProfileLabelKeys = {
      "control-center.home.power-profiles.eco",
      "control-center.home.power-profiles.balanced",
      "control-center.home.power-profiles.performance",
  };

  bool isDedicatedHomeTabShortcut(std::string_view type) noexcept {
    return type == "wifi"
        || type == "network"
        || type == "bluetooth"
        || type == "notification"
        || type == "notifications"
        || type == "dnd"
        || type == "dark_mode"
        || type == "dark-mode"
        || type == "theme"
        || type == "nightlight"
        || type == "night-light"
        || type == "night_light"
        || type == "audio"
        || type == "mic_mute"
        || type == "mic-mute"
        || type == "power_profile"
        || type == "power-profile"
        || type == "session";
  }

  bool isDarkGlassMode(const ConfigService* config) noexcept {
    return shell::panel_surface::isGlassMode(config) && !shell::panel_surface::isLightGlassTheme();
  }

  void applyAnoCardStyle(Flex& card, float scale, float fillOpacity, const ConfigService* config) {
    applySectionCardStyle(card, scale, fillOpacity);
    shell::panel_surface::applyGlassCardChrome(card, config, scale, fillOpacity);
    if (shell::panel_surface::isGlassMode(config)) {
      card.setRadius(kCardRadiusPx * scale);
    }
    card.setClipChildren(true);
  }

  Button::ButtonPalette
  makeCircularGlassPalette(bool active, float fillOpacity, float scale, const ConfigService* config) {
    const bool darkGlass = isDarkGlassMode(config);
    const bool lightGlass = shell::panel_surface::isGlassMode(config) && shell::panel_surface::isLightGlassTheme();
    const float borderW = (darkGlass || lightGlass) ? 1.0F : Style::borderWidth;

    if (active) {
      const ColorSpec border = darkGlass
          ? fixedColorSpec(Color{1.0F, 1.0F, 1.0F, 0.24F})
          : (lightGlass ? shell::panel_surface::selectedBorderColor(config) : clearColorSpec());
      return Button::ButtonPalette{
          .borderWidth = borderW,
          .normal =
              {
                  .bg = colorSpecFromRole(ColorRole::Primary, 0.90F),
                  .border = border,
                  .label = colorSpecFromRole(ColorRole::OnPrimary),
              },
          .hover =
              {
                  .bg = colorSpecFromRole(ColorRole::Primary, 0.96F),
                  .border = border,
                  .label = colorSpecFromRole(ColorRole::OnPrimary),
              },
          .pressed =
              {
                  .bg = colorSpecFromRole(ColorRole::Primary, 1.0F),
                  .border = border,
                  .label = colorSpecFromRole(ColorRole::OnPrimary),
              },
          .disabled =
              {
                  .bg = colorSpecFromRole(ColorRole::Primary, 0.35F),
                  .border = clearColorSpec(),
                  .label = colorSpecFromRole(ColorRole::OnPrimary, 0.55F),
              },
          .selected = std::nullopt,
      };
    }

    if (darkGlass) {
      return Button::ButtonPalette{
          .borderWidth = 1.0F,
          .normal =
              {
                  .bg = fixedColorSpec(Color{1.0F, 1.0F, 1.0F, 0.08F}),
                  .border = fixedColorSpec(Color{1.0F, 1.0F, 1.0F, 0.13F}),
                  .label = colorSpecFromRole(ColorRole::OnSurface),
              },
          .hover =
              {
                  .bg = fixedColorSpec(Color{1.0F, 1.0F, 1.0F, 0.16F}),
                  .border = fixedColorSpec(Color{1.0F, 1.0F, 1.0F, 0.22F}),
                  .label = colorSpecFromRole(ColorRole::OnSurface),
              },
          .pressed =
              {
                  .bg = colorSpecFromRole(ColorRole::Primary, 0.28F),
                  .border = fixedColorSpec(Color{1.0F, 1.0F, 1.0F, 0.24F}),
                  .label = colorSpecFromRole(ColorRole::OnSurface),
              },
          .disabled =
              {
                  .bg = fixedColorSpec(Color{1.0F, 1.0F, 1.0F, 0.04F}),
                  .border = fixedColorSpec(Color{1.0F, 1.0F, 1.0F, 0.06F}),
                  .label = scaleAlpha(colorSpecFromRole(ColorRole::OnSurfaceVariant), 0.45F),
              },
          .selected = std::nullopt,
      };
    }

    if (lightGlass) {
      return Button::ButtonPalette{
          .borderWidth = shell::panel_surface::cardBorderWidth(config, scale),
          .normal =
              {
                  .bg = shell::panel_surface::glassCardFill(fillOpacity),
                  .border = shell::panel_surface::cardBorderColor(config),
                  .label = colorSpecFromRole(ColorRole::OnSurface),
              },
          .hover =
              {
                  .bg = shell::panel_surface::glassHoverFill(fillOpacity),
                  .border = shell::panel_surface::hoverBorderColor(config),
                  .label = colorSpecFromRole(ColorRole::OnSurface),
              },
          .pressed =
              {
                  .bg = colorSpecFromRole(ColorRole::Primary, 0.22F),
                  .border = shell::panel_surface::selectedBorderColor(config),
                  .label = colorSpecFromRole(ColorRole::OnSurface),
              },
          .disabled =
              {
                  .bg = shell::panel_surface::glassSubtleFill(fillOpacity * 0.6F),
                  .border = clearColorSpec(),
                  .label = scaleAlpha(colorSpecFromRole(ColorRole::OnSurfaceVariant), 0.5F),
              },
          .selected = std::nullopt,
      };
    }

    return Button::ButtonPalette{
        .borderWidth = Style::cardBordersEnabled() ? Style::borderWidth : 0.0F,
        .normal =
            {
                .bg = colorSpecFromRole(ColorRole::Surface, std::clamp(fillOpacity, 0.55F, 1.0F)),
                .border = colorSpecFromRole(ColorRole::OutlineVariant),
                .label = colorSpecFromRole(ColorRole::OnSurface),
            },
        .hover =
            {
                .bg = colorSpecFromRole(ColorRole::Hover, 0.28F),
                .border = colorSpecFromRole(ColorRole::Hover),
                .label = colorSpecFromRole(ColorRole::OnSurface),
            },
        .pressed =
            {
                .bg = colorSpecFromRole(ColorRole::Primary, 0.26F),
                .border = colorSpecFromRole(ColorRole::Primary),
                .label = colorSpecFromRole(ColorRole::OnSurface),
            },
        .disabled =
            {
                .bg = colorSpecFromRole(ColorRole::Surface, 0.35F),
                .border = clearColorSpec(),
                .label = scaleAlpha(colorSpecFromRole(ColorRole::OnSurfaceVariant), 0.45F),
            },
        .selected = std::nullopt,
    };
  }

  Button::ButtonPalette makeSegmentPillPalette(bool active, const ConfigService* config) {
    if (active) {
      return Button::ButtonPalette{
          .borderWidth = isDarkGlassMode(config) ? 1.0F : 0.0F,
          .normal =
              {
                  .bg = colorSpecFromRole(ColorRole::Primary, 0.90F),
                  .border = fixedColorSpec(Color{1.0F, 1.0F, 1.0F, 0.22F}),
                  .label = colorSpecFromRole(ColorRole::OnPrimary),
              },
          .hover =
              {
                  .bg = colorSpecFromRole(ColorRole::Primary, 0.96F),
                  .border = fixedColorSpec(Color{1.0F, 1.0F, 1.0F, 0.26F}),
                  .label = colorSpecFromRole(ColorRole::OnPrimary),
              },
          .pressed =
              {
                  .bg = colorSpecFromRole(ColorRole::Primary, 1.0F),
                  .border = fixedColorSpec(Color{1.0F, 1.0F, 1.0F, 0.26F}),
                  .label = colorSpecFromRole(ColorRole::OnPrimary),
              },
          .disabled =
              {
                  .bg = colorSpecFromRole(ColorRole::Primary, 0.40F),
                  .border = clearColorSpec(),
                  .label = colorSpecFromRole(ColorRole::OnPrimary, 0.55F),
              },
          .selected = std::nullopt,
      };
    }

    const ColorSpec hoverBg = isDarkGlassMode(config) ? fixedColorSpec(Color{1.0F, 1.0F, 1.0F, 0.10F})
                                                      : colorSpecFromRole(ColorRole::Hover, 0.16F);
    return Button::ButtonPalette{
        .borderWidth = 0.0F,
        .normal =
            {
                .bg = clearColorSpec(),
                .border = clearColorSpec(),
                .label = colorSpecFromRole(ColorRole::OnSurfaceVariant),
            },
        .hover =
            {
                .bg = hoverBg,
                .border = clearColorSpec(),
                .label = colorSpecFromRole(ColorRole::OnSurface),
            },
        .pressed =
            {
                .bg = colorSpecFromRole(ColorRole::Primary, 0.22F),
                .border = clearColorSpec(),
                .label = colorSpecFromRole(ColorRole::OnSurface),
            },
        .disabled =
            {
                .bg = clearColorSpec(),
                .border = clearColorSpec(),
                .label = scaleAlpha(colorSpecFromRole(ColorRole::OnSurfaceVariant), 0.40F),
            },
        .selected = std::nullopt,
    };
  }

  Button::ButtonPalette makeDeviceOptionPalette(bool isDefault, const ConfigService* config) {
    if (isDefault) {
      return Button::ButtonPalette{
          .borderWidth = isDarkGlassMode(config) ? 1.0F : 0.0F,
          .normal =
              {
                  .bg = colorSpecFromRole(ColorRole::Primary, 0.90F),
                  .border = fixedColorSpec(Color{1.0F, 1.0F, 1.0F, 0.22F}),
                  .label = colorSpecFromRole(ColorRole::OnPrimary),
              },
          .hover =
              {
                  .bg = colorSpecFromRole(ColorRole::Primary, 0.96F),
                  .border = fixedColorSpec(Color{1.0F, 1.0F, 1.0F, 0.26F}),
                  .label = colorSpecFromRole(ColorRole::OnPrimary),
              },
          .pressed =
              {
                  .bg = colorSpecFromRole(ColorRole::Primary, 1.0F),
                  .border = fixedColorSpec(Color{1.0F, 1.0F, 1.0F, 0.26F}),
                  .label = colorSpecFromRole(ColorRole::OnPrimary),
              },
          .disabled =
              {
                  .bg = colorSpecFromRole(ColorRole::Primary, 0.40F),
                  .border = clearColorSpec(),
                  .label = colorSpecFromRole(ColorRole::OnPrimary, 0.55F),
              },
          .selected = std::nullopt,
      };
    }

    const ColorSpec hoverBg = isDarkGlassMode(config)
        ? fixedColorSpec(Color{1.0F, 1.0F, 1.0F, 0.10F})
        : (shell::panel_surface::isGlassMode(config) ? shell::panel_surface::glassHoverFill(0.24F)
                                                     : colorSpecFromRole(ColorRole::Hover, 0.16F));
    return Button::ButtonPalette{
        .borderWidth = 0.0F,
        .normal =
            {
                .bg = clearColorSpec(),
                .border = clearColorSpec(),
                .label = colorSpecFromRole(ColorRole::OnSurface),
            },
        .hover =
            {
                .bg = hoverBg,
                .border = clearColorSpec(),
                .label = colorSpecFromRole(ColorRole::OnSurface),
            },
        .pressed =
            {
                .bg = colorSpecFromRole(ColorRole::Primary, 0.22F),
                .border = clearColorSpec(),
                .label = colorSpecFromRole(ColorRole::OnSurface),
            },
        .disabled =
            {
                .bg = clearColorSpec(),
                .border = clearColorSpec(),
                .label = scaleAlpha(colorSpecFromRole(ColorRole::OnSurfaceVariant), 0.40F),
            },
        .selected = std::nullopt,
    };
  }

  void applyIconCircleStyle(Flex& circle, Glyph* glyph, bool active, float fillOpacity, const ConfigService* config) {
    circle.setSkipGlass(true);
    if (active) {
      circle.setFill(colorSpecFromRole(ColorRole::Primary, 0.90F));
      if (isDarkGlassMode(config)) {
        circle.setBorder(fixedColorSpec(Color{1.0F, 1.0F, 1.0F, 0.24F}), 1.0F);
      } else {
        circle.clearBorder();
      }
      if (glyph != nullptr) {
        glyph->setColor(colorSpecFromRole(ColorRole::OnPrimary));
      }
      return;
    }

    if (isDarkGlassMode(config)) {
      circle.setFill(fixedColorSpec(Color{1.0F, 1.0F, 1.0F, 0.08F}));
      circle.setBorder(fixedColorSpec(Color{1.0F, 1.0F, 1.0F, 0.13F}), 1.0F);
    } else if (shell::panel_surface::isGlassMode(config)) {
      circle.setFill(shell::panel_surface::glassCardFill(fillOpacity));
      circle.setBorder(shell::panel_surface::cardBorderColor(config), 1.0F);
    } else {
      circle.setFill(colorSpecFromRole(ColorRole::Surface, std::clamp(fillOpacity, 0.55F, 1.0F)));
      circle.clearBorder();
    }
    if (glyph != nullptr) {
      glyph->setColor(colorSpecFromRole(ColorRole::OnSurface));
    }
  }

  void applyPillContainerStyle(Flex& pill, float fillOpacity, const ConfigService* config) {
    pill.setSkipGlass(true);
    pill.setRadius(kPillRadiusPx);
    if (shell::panel_surface::isGlassMode(config)) {
      pill.setFill(shell::panel_surface::glassSubtleFill(fillOpacity));
      pill.setBorder(shell::panel_surface::specularRimColor(glassSettings().panelBorderOpacity), 1.0F);
    } else {
      pill.setFill(colorSpecFromRole(ColorRole::Surface, std::clamp(fillOpacity, 0.55F, 1.0F)));
      pill.setBorder(colorSpecFromRole(ColorRole::OutlineVariant), Style::borderWidth);
    }
  }

  void applyCardHoverBorder(Flex& host, bool hovered, const ConfigService* config) {
    if (shell::panel_surface::isGlassMode(config)) {
      host.setBorder(
          hovered ? shell::panel_surface::hoverBorderColor(config)
                  : shell::panel_surface::specularRimColor(glassSettings().panelBorderOpacity),
          1.0F
      );
    } else if (hovered) {
      host.setBorder(colorSpecFromRole(ColorRole::Hover), Style::borderWidth);
    } else if (Style::cardBordersEnabled()) {
      host.setBorder(colorSpecFromRole(ColorRole::OutlineVariant), Style::borderWidth);
    } else {
      host.clearBorder();
    }
  }

  bool isCardHoveredOrFocused(const Flex* card) {
    if (card == nullptr) {
      return false;
    }
    return std::ranges::any_of(card->children(), [](const auto& child) {
      const auto* ia = dynamic_cast<const InputArea*>(child.get());
      return ia != nullptr && !ia->participatesInLayout() && (ia->hovered() || ia->focused());
    });
  }

  void attachClickableOverlay(
      Flex& host, std::function<void()> onActivate, bool hoverBorder = false, const ConfigService* config = nullptr
  ) {
    auto area = ui::inputArea({});
    area->setParticipatesInLayout(false);
    area->setZIndex(2);
    area->setFocusable(true);
    area->setCursorShape(WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_POINTER);

    Flex* hostPtr = &host;
    InputArea* areaPtr = area.get();
    if (hoverBorder) {
      const auto updateHover = [hostPtr, config](bool hovered) {
        applyCardHoverBorder(*hostPtr, hovered, config);
        PanelManager::instance().requestRedraw();
      };
      area->setOnEnter([updateHover](const InputArea::PointerData&) { updateHover(true); });
      area->setOnLeave([updateHover, areaPtr] {
        if (!areaPtr->focused()) {
          updateHover(false);
        }
      });
      area->setOnFocusGain([updateHover] { updateHover(true); });
      area->setOnFocusLoss([updateHover, areaPtr] {
        if (!areaPtr->hovered()) {
          updateHover(false);
        }
      });
    }

    auto activate = std::move(onActivate);
    area->setOnClick([activate](const InputArea::PointerData&) { activate(); });
    area->setOnKeyDown([activate](const InputArea::KeyData& key) {
      if (key.pressed && KeybindMatcher::matches(KeybindAction::Validate, key.sym, key.modifiers)) {
        activate();
      }
    });

    host.addChild(std::move(area));
  }

  void syncOverlaySizesRecursive(Node* node) {
    if (node == nullptr) {
      return;
    }
    for (const auto& child : node->children()) {
      if (auto* ia = dynamic_cast<InputArea*>(child.get()); ia != nullptr && !ia->participatesInLayout()) {
        ia->setPosition(0.0F, 0.0F);
        ia->setSize(node->width(), node->height());
      } else {
        syncOverlaySizesRecursive(child.get());
      }
    }
  }

  std::filesystem::path avatarStartDirectory(const AccountsService* accounts, const ConfigService* config) {
    const std::string currentPath =
        config != nullptr ? shell::resolvedAvatarPath(accounts, config->config()) : std::string{};
    const std::filesystem::path current(currentPath);
    std::error_code ec;
    if (!current.empty() && std::filesystem::exists(current, ec) && current.has_parent_path()) {
      return current.parent_path();
    }
    if (const char* home = std::getenv("HOME"); home != nullptr && home[0] != '\0') {
      return std::filesystem::path(home) / "Pictures";
    }
    return {};
  }

  void openControlCenterTabFallback(std::string_view tab) {
    PanelManager::instance().togglePanel("control-center", PanelOpenRequest{.context = tab});
  }

  const BrightnessDisplay* primaryControllableDisplay(const BrightnessService* brightness) {
    if (brightness == nullptr) {
      return nullptr;
    }
    for (const auto& d : brightness->displays()) {
      if (d.controllable) {
        return &d;
      }
    }
    return nullptr;
  }

  void applyDeviceListContainerStyle(Flex& list, float scale, float fillOpacity, const ConfigService* config) {
    list.setSkipGlass(true);
    list.setClipChildren(true);
    list.setRadius(12.0F * scale);
    if (shell::panel_surface::isGlassMode(config)) {
      const bool lightGlass = shell::panel_surface::isLightGlassTheme();
      list.setFill(
          lightGlass ? fixedColorSpec(Color{0.96F, 0.97F, 0.99F, 0.82F})
                     : fixedColorSpec(Color{10.0F / 255.0F, 14.0F / 255.0F, 22.0F / 255.0F, 0.78F})
      );
      list.setBorder(shell::panel_surface::specularRimColor(glassSettings().panelBorderOpacity), 1.0F);
    } else {
      list.setFill(colorSpecFromRole(ColorRole::Surface, std::clamp(fillOpacity, 0.55F, 1.0F)));
      list.setBorder(colorSpecFromRole(ColorRole::OutlineVariant), Style::borderWidth);
    }
  }

  void applyAudioDividerStyle(Flex& divider, const ConfigService* config) {
    divider.setSkipGlass(true);
    if (isDarkGlassMode(config)) {
      divider.setFill(fixedColorSpec(Color{1.0F, 1.0F, 1.0F, 0.09F}));
    } else if (shell::panel_surface::isGlassMode(config)) {
      divider.setFill(shell::panel_surface::cardBorderColor(config));
    } else {
      divider.setFill(colorSpecFromRole(ColorRole::OutlineVariant, 0.35F));
    }
  }

  std::string truncateUtf8(std::string_view text, std::size_t maxCodepoints) {
    std::size_t count = 0;
    std::size_t bytePos = 0;
    while (bytePos < text.size()) {
      if (count == maxCodepoints) {
        return std::string(text.substr(0, bytePos)) + "…";
      }
      const auto ch = static_cast<unsigned char>(text[bytePos]);
      std::size_t step = 1;
      if ((ch & 0xE0U) == 0xC0U) {
        step = 2;
      } else if ((ch & 0xF0U) == 0xE0U) {
        step = 3;
      } else if ((ch & 0xF8U) == 0xF0U) {
        step = 4;
      }
      bytePos = std::min(text.size(), bytePos + step);
      ++count;
    }
    return std::string(text);
  }

  std::string formatMediaTimeUs(std::int64_t us) {
    if (us <= 0) {
      return "0:00";
    }
    const auto totalSeconds = us / 1'000'000;
    const auto hours = totalSeconds / 3600;
    const auto minutes = (totalSeconds % 3600) / 60;
    const auto seconds = totalSeconds % 60;
    if (hours > 0) {
      return std::format("{}:{:02}:{:02}", hours, minutes, seconds);
    }
    return std::format("{}:{:02}", minutes, seconds);
  }

  std::string toUpperAscii(std::string text) {
    for (char& ch : text) {
      ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
    }
    return text;
  }

  std::string batteryStatusText(const UPowerState& state) {
    if (!state.isPresent) {
      return i18n::tr("control-center.home.battery.on-ac");
    }
    switch (state.state) {
    case BatteryState::Charging:
    case BatteryState::PendingCharge:
      return i18n::tr("control-center.home.battery.charging");
    case BatteryState::FullyCharged:
      return i18n::tr("control-center.home.battery.charged");
    case BatteryState::Discharging:
    case BatteryState::PendingDischarge:
      return i18n::tr("control-center.home.battery.on-battery");
    case BatteryState::Empty:
      return i18n::tr("control-center.home.battery.empty");
    case BatteryState::Unknown:
    default:
      return i18n::tr(state.onBattery ? "control-center.home.battery.on-battery" : "control-center.home.battery.on-ac");
    }
  }

} // namespace

HomeTab::HomeTab(const ControlCenterServices& services)
    : m_network(services.network), m_bluetooth(services.bluetooth), m_notifications(services.notifications),
      m_theme(services.theme), m_brightness(services.brightness), m_nightLight(services.nightLight),
      m_audio(services.audio), m_upower(services.upower), m_powerProfiles(services.powerProfiles),
      m_config(services.config), m_accounts(services.accounts), m_ipc(services.ipc), m_mpris(services.mpris),
      m_httpClient(services.httpClient), m_services(services.shortcutServices()) {}

HomeTab::~HomeTab() = default;

void HomeTab::setOnNavigateTab(std::function<void(std::string_view)> callback) {
  m_onNavigateTab = std::move(callback);
}

bool HomeTab::dragging() const noexcept {
  return (m_brightnessSlider != nullptr && m_brightnessSlider->dragging())
      || (m_audioSlider != nullptr && m_audioSlider->dragging())
      || (m_micSlider != nullptr && m_micSlider->dragging());
}

bool HomeTab::dismissTransientUi() {
  if (!m_outputListOpen && !m_inputListOpen) {
    return false;
  }
  m_outputListOpen = false;
  m_inputListOpen = false;
  if (m_audioSinkList != nullptr) {
    m_audioSinkList->setVisible(false);
    m_audioSinkList->setParticipatesInLayout(false);
  }
  if (m_micSourceList != nullptr) {
    m_micSourceList->setVisible(false);
    m_micSourceList->setParticipatesInLayout(false);
  }
  PanelManager::instance().requestLayout();
  PanelManager::instance().requestRedraw();
  return true;
}

void HomeTab::navigateToTab(std::string_view key) {
  if (m_onNavigateTab != nullptr) {
    m_onNavigateTab(key);
    return;
  }
  openControlCenterTabFallback(key);
}

std::unique_ptr<Flex> HomeTab::create() {
  m_aliveGuard = std::make_shared<int>(1);
  m_pendingArtDownloads.clear();
  m_lastArtUrl.clear();
  m_playerProgressRatio = 0.0F;

  const float scale = contentScale();
  const float opacity = panelCardOpacity();
  const float cardGap = 10.0F * scale;
  const float cardPad = 12.0F * scale;
  const float circleBtnSize = 34.0F * scale;

  auto root = ui::column({
      .out = &m_rootLayout,
      .align = FlexAlign::Stretch,
      .gap = 0.0F,
  });

  auto scroll = ui::scrollView({
      .out = &m_scrollView,
      .state = &m_scrollState,
      .contentScale = scale,
      .scrollbarVisible = true,
      .viewportPaddingH = 0.0F,
      .viewportPaddingV = 0.0F,
      .flexGrow = 1.0F,
      .configure = [](ScrollView& sv) {
        sv.clearFill();
        sv.clearBorder();
      },
  });

  m_cardsStack = scroll->content();
  m_cardsStack->setDirection(FlexDirection::Vertical);
  m_cardsStack->setAlign(FlexAlign::Stretch);
  m_cardsStack->setGap(cardGap);

  // =========================================================================
  // ROW 1: 2-column split (~58% Connectivity | ~42% Focus + Theme)
  // =========================================================================
  auto row1 = ui::row({
      .align = FlexAlign::Stretch,
      .gap = cardGap,
      .fillWidth = true,
  });

  // Left: Connectivity card (Wi-Fi, Bluetooth)
  auto connectivityCard = ui::column({
      .out = &m_connectivityCard,
      .align = FlexAlign::Stretch,
      .justify = FlexJustify::Center,
      .gap = 12.0F * scale,
      .padding = cardPad,
      .flexGrow = 58.0F,
      .configure = [this, scale, opacity](Flex& card) { applyAnoCardStyle(card, scale, opacity, m_config); },
  });

  const auto makeConnectivityRow = [&](Button** iconBtnOut, Label** statusOut, const char* glyphName,
                                       std::string titleText, std::string defaultStatus,
                                       std::function<void()> onIconClick, std::string_view targetTab) {
    auto row = ui::row({
        .align = FlexAlign::Center,
        .gap = 10.0F * scale,
        .fillWidth = true,
    });

    row->addChild(
        ui::button({
            .out = iconBtnOut,
            .glyph = glyphName,
            .glyphSize = 17.0F * scale,
            .contentAlign = ButtonContentAlign::Center,
            .minWidth = circleBtnSize,
            .minHeight = circleBtnSize,
            .padding = 0.0F,
            .radius = kPillRadiusPx,
            .width = circleBtnSize,
            .height = circleBtnSize,
            .onClick = std::move(onIconClick),
            .configure = [this, scale, opacity](Button& b) {
              b.setCustomPalette(makeCircularGlassPalette(false, opacity, scale, m_config));
              b.setSurfaceOpacity(1.0F);
            },
        })
    );

    auto navRow = ui::row({
        .align = FlexAlign::Center,
        .justify = FlexJustify::SpaceBetween,
        .gap = 6.0F * scale,
        .flexGrow = 1.0F,
    });

    navRow->addChild(
        ui::column(
            {.align = FlexAlign::Stretch, .gap = 1.0F * scale, .flexGrow = 1.0F},
            ui::label({
                .text = std::move(titleText),
                .fontSize = 12.5F * scale,
                .fontWeight = FontWeight::Bold,
                .color = colorSpecFromRole(ColorRole::OnSurface),
                .maxLines = 1,
                .ellipsize = TextEllipsize::End,
            }),
            ui::label({
                .out = statusOut,
                .text = std::move(defaultStatus),
                .fontSize = 10.5F * scale,
                .color = colorSpecFromRole(ColorRole::OnSurfaceVariant),
                .maxLines = 1,
                .ellipsize = TextEllipsize::End,
            })
        )
    );

    navRow->addChild(
        ui::glyph({
            .glyph = "chevron-right",
            .glyphSize = 14.0F * scale,
            .color = scaleAlpha(colorSpecFromRole(ColorRole::OnSurfaceVariant), 0.72F),
        })
    );

    attachClickableOverlay(*navRow, [this, tab = std::string(targetTab)] { navigateToTab(tab); });
    row->addChild(std::move(navRow));
    return row;
  };

  connectivityCard->addChild(makeConnectivityRow(
      &m_wifiIconBtn, &m_wifiStatus, "wifi", i18n::tr("control-center.shortcuts.wifi"), i18n::tr("common.states.off"),
      [this] {
        if (m_network != nullptr) {
          m_network->setWirelessEnabled(!m_network->state().wirelessEnabled);
          PanelManager::instance().refresh();
        }
      },
      "network"
  ));

  connectivityCard->addChild(makeConnectivityRow(
      &m_btIconBtn, &m_btStatus, "bluetooth", i18n::tr("control-center.bluetooth.bluetooth"),
      i18n::tr("common.states.off"),
      [this] {
        if (m_bluetooth != nullptr) {
          m_bluetooth->setPowered(!m_bluetooth->state().powered);
          PanelManager::instance().refresh();
        }
      },
      "bluetooth"
  ));

  row1->addChild(std::move(connectivityCard));

  // Right: 2 stacked cards (Фокус + Оформление)
  auto rightCol = ui::column({
      .align = FlexAlign::Stretch,
      .gap = cardGap,
      .flexGrow = 42.0F,
  });

  // Card: Фокус (DND)
  auto focusCard = ui::row({
      .out = &m_focusCard,
      .align = FlexAlign::Center,
      .gap = 10.0F * scale,
      .padding = cardPad,
      .flexGrow = 1.0F,
      .configure = [this, scale, opacity](Flex& card) {
        applyAnoCardStyle(card, scale, opacity, m_config);
        card.setDirection(FlexDirection::Horizontal);
        card.setAlign(FlexAlign::Center);
      },
  });
  focusCard->addChild(
      ui::column(
          {.out = &m_focusIconCircle,
           .align = FlexAlign::Center,
           .justify = FlexJustify::Center,
           .radius = kPillRadiusPx,
           .width = circleBtnSize,
           .height = circleBtnSize},
          ui::glyph({
              .out = &m_focusIconGlyph,
              .glyph = "moon",
              .glyphSize = 17.0F * scale,
              .color = colorSpecFromRole(ColorRole::OnSurface),
          })
      )
  );
  focusCard->addChild(
      ui::column(
          {.align = FlexAlign::Stretch, .gap = 1.0F * scale, .flexGrow = 1.0F},
          ui::label({
              .text = i18n::tr("control-center.home.focus.title"),
              .fontSize = 12.5F * scale,
              .fontWeight = FontWeight::Bold,
              .color = colorSpecFromRole(ColorRole::OnSurface),
              .maxLines = 1,
              .ellipsize = TextEllipsize::End,
          }),
          ui::label({
              .out = &m_focusStatus,
              .text = i18n::tr("common.states.off"),
              .fontSize = 10.5F * scale,
              .color = colorSpecFromRole(ColorRole::OnSurfaceVariant),
              .maxLines = 1,
              .ellipsize = TextEllipsize::End,
          })
      )
  );
  attachClickableOverlay(
      *focusCard,
      [this] {
        if (m_notifications != nullptr) {
          (void)m_notifications->toggleDoNotDisturb();
          PanelManager::instance().refresh();
        }
      },
      true, m_config
  );
  rightCol->addChild(std::move(focusCard));

  // Card: Оформление (Dark / Light)
  auto themeCard = ui::row({
      .out = &m_themeCard,
      .align = FlexAlign::Center,
      .gap = 10.0F * scale,
      .padding = cardPad,
      .flexGrow = 1.0F,
      .configure = [this, scale, opacity](Flex& card) {
        applyAnoCardStyle(card, scale, opacity, m_config);
        card.setDirection(FlexDirection::Horizontal);
        card.setAlign(FlexAlign::Center);
      },
  });
  themeCard->addChild(
      ui::column(
          {.out = &m_themeIconCircle,
           .align = FlexAlign::Center,
           .justify = FlexJustify::Center,
           .radius = kPillRadiusPx,
           .width = circleBtnSize,
           .height = circleBtnSize},
          ui::glyph({
              .out = &m_themeIconGlyph,
              .glyph = "moon",
              .glyphSize = 17.0F * scale,
              .color = colorSpecFromRole(ColorRole::OnSurface),
          })
      )
  );
  themeCard->addChild(
      ui::column(
          {.align = FlexAlign::Stretch, .gap = 1.0F * scale, .flexGrow = 1.0F},
          ui::label({
              .text = i18n::tr("control-center.home.appearance.title"),
              .fontSize = 12.5F * scale,
              .fontWeight = FontWeight::Bold,
              .color = colorSpecFromRole(ColorRole::OnSurface),
              .maxLines = 1,
              .ellipsize = TextEllipsize::End,
          }),
          ui::label({
              .out = &m_themeStatus,
              .text = i18n::tr("control-center.home.appearance.dark"),
              .fontSize = 10.5F * scale,
              .color = colorSpecFromRole(ColorRole::OnSurfaceVariant),
              .maxLines = 1,
              .ellipsize = TextEllipsize::End,
          })
      )
  );
  attachClickableOverlay(
      *themeCard,
      [this] {
        if (m_theme != nullptr) {
          m_theme->toggleLightDark();
          PanelManager::instance().refresh();
        }
      },
      true, m_config
  );
  rightCol->addChild(std::move(themeCard));

  row1->addChild(std::move(rightCol));
  m_cardsStack->addChild(std::move(row1));

  // =========================================================================
  // STUDIO MEDIA PLAYER TILE (ccPlayerTile, visible only when MPRIS active)
  // =========================================================================
  auto playerCard = ui::column({
      .out = &m_playerCard,
      .align = FlexAlign::Stretch,
      .gap = 8.0F * scale,
      .padding = cardPad,
      .fillWidth = true,
      .visible = false,
      .participatesInLayout = false,
      .configure = [this, scale, opacity](Flex& card) { applyAnoCardStyle(card, scale, opacity, m_config); },
  });

  const float artSize = 48.0F * scale;
  const float artRadius = 12.0F * scale;
  auto artFrame = ui::column(
      {.out = &m_playerArtFrame,
       .align = FlexAlign::Center,
       .justify = FlexJustify::Center,
       .radius = artRadius,
       .clipChildren = true,
       .width = artSize,
       .height = artSize,
       .configure =
           [this, opacity](Flex& f) {
             f.setSkipGlass(true);
             if (isDarkGlassMode(m_config)) {
               f.setFill(fixedColorSpec(Color{1.0F, 1.0F, 1.0F, 0.08F}));
               f.setBorder(fixedColorSpec(Color{1.0F, 1.0F, 1.0F, 0.16F}), 1.0F);
             } else {
               f.setFill(shell::panel_surface::glassSubtleFill(opacity));
               f.setBorder(shell::panel_surface::cardBorderColor(m_config), 1.0F);
             }
           }},
      ui::glyph({
          .out = &m_playerArtFallback,
          .glyph = "disc",
          .glyphSize = 22.0F * scale,
          .color = colorSpecFromRole(ColorRole::OnSurfaceVariant),
      }),
      ui::image({
          .out = &m_playerArtImage,
          .fit = ImageFit::Cover,
          .radius = artRadius,
          .width = artSize,
          .height = artSize,
          .visible = false,
          .participatesInLayout = false,
          .configure = [](Image& img) {
            img.setZIndex(1);
            img.setHitTestVisible(false);
            img.setAsyncReadyCallback([] { PanelManager::instance().refresh(); });
          },
      })
  );

  auto playerInfo = ui::column(
      {.align = FlexAlign::Stretch, .gap = 1.5F * scale, .flexGrow = 1.0F},
      ui::label({
          .out = &m_playerIdentityLabel,
          .text = toUpperAscii(i18n::tr("control-center.tabs.media")),
          .fontSize = 8.5F * scale,
          .fontWeight = FontWeight::Bold,
          .color = colorSpecFromRole(ColorRole::Primary),
          .maxLines = 1,
          .ellipsize = TextEllipsize::End,
      }),
      ui::label({
          .out = &m_playerTitleLabel,
          .text = i18n::tr("control-center.media.nothing-playing"),
          .fontSize = 12.0F * scale,
          .fontWeight = FontWeight::Bold,
          .color = colorSpecFromRole(ColorRole::OnSurface),
          .maxLines = 1,
          .ellipsize = TextEllipsize::End,
      }),
      ui::label({
          .out = &m_playerArtistLabel,
          .text = "",
          .fontSize = 10.5F * scale,
          .color = colorSpecFromRole(ColorRole::OnSurfaceVariant),
          .maxLines = 1,
          .ellipsize = TextEllipsize::End,
      })
  );

  const float smallMediaBtn = 28.0F * scale;
  const float playMediaBtn = 34.0F * scale;
  auto playerControls = ui::row(
      {.align = FlexAlign::Center, .gap = 4.0F * scale},
      ui::button({
          .out = &m_playerPrevBtn,
          .glyph = "media-prev",
          .glyphSize = 14.0F * scale,
          .contentAlign = ButtonContentAlign::Center,
          .minWidth = smallMediaBtn,
          .minHeight = smallMediaBtn,
          .padding = 0.0F,
          .radius = kPillRadiusPx,
          .width = smallMediaBtn,
          .height = smallMediaBtn,
          .onClick =
              [this] {
                if (m_mpris != nullptr) {
                  (void)m_mpris->previousActive();
                  PanelManager::instance().refresh();
                }
              },
          .configure =
              [this, scale, opacity](Button& b) {
                b.setCustomPalette(makeCircularGlassPalette(false, opacity, scale, m_config));
                b.setSurfaceOpacity(1.0F);
              },
      }),
      ui::button({
          .out = &m_playerPlayPauseBtn,
          .glyph = "media-play",
          .glyphSize = 16.0F * scale,
          .contentAlign = ButtonContentAlign::Center,
          .minWidth = playMediaBtn,
          .minHeight = playMediaBtn,
          .padding = 0.0F,
          .radius = kPillRadiusPx,
          .width = playMediaBtn,
          .height = playMediaBtn,
          .onClick =
              [this] {
                if (m_mpris != nullptr) {
                  (void)m_mpris->playPauseActive();
                  PanelManager::instance().refresh();
                }
              },
          .configure =
              [this, scale, opacity](Button& b) {
                b.setCustomPalette(makeCircularGlassPalette(true, opacity, scale, m_config));
                b.setSurfaceOpacity(1.0F);
              },
      }),
      ui::button({
          .out = &m_playerNextBtn,
          .glyph = "media-next",
          .glyphSize = 14.0F * scale,
          .contentAlign = ButtonContentAlign::Center,
          .minWidth = smallMediaBtn,
          .minHeight = smallMediaBtn,
          .padding = 0.0F,
          .radius = kPillRadiusPx,
          .width = smallMediaBtn,
          .height = smallMediaBtn,
          .onClick =
              [this] {
                if (m_mpris != nullptr) {
                  (void)m_mpris->nextActive();
                  PanelManager::instance().refresh();
                }
              },
          .configure =
              [this, scale, opacity](Button& b) {
                b.setCustomPalette(makeCircularGlassPalette(false, opacity, scale, m_config));
                b.setSurfaceOpacity(1.0F);
              },
      })
  );

  playerCard->addChild(
      ui::row(
          {.align = FlexAlign::Center, .gap = 10.0F * scale, .fillWidth = true}, std::move(artFrame),
          std::move(playerInfo), std::move(playerControls)
      )
  );

  auto progressTrack = ui::column({
      .out = &m_playerProgressTrack,
      .radius = kPillRadiusPx,
      .clipChildren = true,
      .height = 4.0F * scale,
      .flexGrow = 1.0F,
      .configure = [this, opacity](Flex& track) {
        track.setSkipGlass(true);
        track.setFill(
            isDarkGlassMode(m_config) ? fixedColorSpec(Color{1.0F, 1.0F, 1.0F, 0.14F})
                                      : shell::panel_surface::glassSubtleFill(opacity)
        );
      },
  });
  progressTrack->addChild(
      ui::column({
          .out = &m_playerProgressFill,
          .radius = kPillRadiusPx,
          .height = 4.0F * scale,
          .participatesInLayout = false,
          .configure = [](Flex& fill) {
            fill.setSkipGlass(true);
            fill.setFill(colorSpecFromRole(ColorRole::Primary));
          },
      })
  );

  playerCard->addChild(
      ui::row(
          {.out = &m_playerProgressRow,
           .align = FlexAlign::Center,
           .gap = 6.0F * scale,
           .fillWidth = true,
           .visible = false,
           .participatesInLayout = false},
          ui::label({
              .out = &m_playerPosLabel,
              .text = "0:00",
              .fontSize = 8.5F * scale,
              .color = colorSpecFromRole(ColorRole::OnSurfaceVariant),
              .maxLines = 1,
          }),
          std::move(progressTrack),
          ui::label({
              .out = &m_playerLenLabel,
              .text = "0:00",
              .fontSize = 8.5F * scale,
              .color = colorSpecFromRole(ColorRole::OnSurfaceVariant),
              .maxLines = 1,
          })
      )
  );

  m_cardsStack->addChild(std::move(playerCard));

  // =========================================================================
  // ROW 2: Экран (Brightness) card
  // =========================================================================
  auto brightnessCard = ui::column({
      .out = &m_brightnessCard,
      .align = FlexAlign::Stretch,
      .gap = 8.0F * scale,
      .padding = cardPad,
      .fillWidth = true,
      .configure = [this, scale, opacity](Flex& card) { applyAnoCardStyle(card, scale, opacity, m_config); },
  });

  brightnessCard->addChild(
      ui::row(
          {.align = FlexAlign::Center, .justify = FlexJustify::SpaceBetween, .gap = 8.0F * scale, .fillWidth = true},
          ui::row(
              {.align = FlexAlign::Center, .gap = 8.0F * scale},
              ui::label({
                  .text = i18n::tr("control-center.home.display.title"),
                  .fontSize = 10.5F * scale,
                  .fontWeight = FontWeight::Bold,
                  .color = colorSpecFromRole(ColorRole::OnSurfaceVariant),
              }),
              ui::label({
                  .out = &m_brightnessPercent,
                  .text = "100%",
                  .fontSize = 12.0F * scale,
                  .fontWeight = FontWeight::Bold,
                  .color = colorSpecFromRole(ColorRole::OnSurface),
              })
          ),
          ui::button({
              .out = &m_nightLightPill,
              .text = i18n::tr("control-center.shortcuts.nightlight") + " >",
              .fontSize = 10.5F * scale,
              .minHeight = 24.0F * scale,
              .maxWidth = 160.0F * scale,
              .paddingV = 3.0F * scale,
              .paddingH = 10.0F * scale,
              .radius = kPillRadiusPx,
              .onClick =
                  [this] {
                    if (m_nightLight != nullptr) {
                      m_nightLight->toggleEnabled();
                      PanelManager::instance().refresh();
                    }
                  },
              .configure =
                  [this, scale, opacity](Button& b) {
                    b.setCustomPalette(makeCircularGlassPalette(false, opacity, scale, m_config));
                    b.setSurfaceOpacity(1.0F);
                    if (b.label() != nullptr) {
                      b.label()->setMaxLines(1);
                      b.label()->setEllipsize(TextEllipsize::End);
                    }
                  },
          })
      )
  );

  brightnessCard->addChild(
      ui::row(
          {.align = FlexAlign::Center, .gap = 8.0F * scale, .fillWidth = true},
          ui::glyph({
              .glyph = "sun",
              .glyphSize = 16.0F * scale,
              .color = colorSpecFromRole(ColorRole::OnSurfaceVariant),
          }),
          ui::slider({
              .out = &m_brightnessSlider,
              .minValue = 0.0,
              .maxValue = 100.0,
              .step = 1.0,
              .value = 100.0,
              .trackHeight = kSliderTrackHeightPx * scale,
              .thumbSize = kSliderThumbSizePx * scale,
              .controlHeight = (kSliderTrackHeightPx + 4.0F) * scale,
              .flexGrow = 1.0F,
              .onValueChanged =
                  [this](double val) {
                    if (m_updatingBrightnessSlider || m_brightness == nullptr) {
                      return;
                    }
                    const float normalized = std::clamp(static_cast<float>(val) / 100.0F, 0.0F, 1.0F);
                    m_brightnessHoldoffUntil = std::chrono::steady_clock::now() + kSliderHoldoff;
                    bool applied = false;
                    for (const auto& d : m_brightness->displays()) {
                      if (d.controllable) {
                        m_brightness->setBrightness(d.id, normalized);
                        applied = true;
                      }
                    }
                    if (!applied) {
                      m_brightness->setAllBrightness(normalized);
                    }
                    if (m_brightnessPercent != nullptr) {
                      m_brightnessPercent->setText(std::format("{}%", static_cast<int>(std::lround(val))));
                    }
                    PanelManager::instance().requestRedraw();
                  },
              .onDragEnd = [this] { m_brightnessHoldoffUntil = std::chrono::steady_clock::now() + kSliderHoldoff; },
          })
      )
  );

  m_cardsStack->addChild(std::move(brightnessCard));

  // =========================================================================
  // ROW 3: Звук (Output + Input Audio) card
  // =========================================================================
  auto audioCard = ui::column({
      .out = &m_audioCard,
      .align = FlexAlign::Stretch,
      .gap = 8.0F * scale,
      .padding = cardPad,
      .fillWidth = true,
      .configure = [this, scale, opacity](Flex& card) { applyAnoCardStyle(card, scale, opacity, m_config); },
  });

  // --- Output (Вывод) ---
  audioCard->addChild(
      ui::row(
          {.align = FlexAlign::Center, .justify = FlexJustify::SpaceBetween, .gap = 8.0F * scale, .fillWidth = true},
          ui::row(
              {.align = FlexAlign::Center, .gap = 8.0F * scale},
              ui::label({
                  .text = i18n::tr("control-center.home.audio.title"),
                  .fontSize = 10.5F * scale,
                  .fontWeight = FontWeight::Bold,
                  .color = colorSpecFromRole(ColorRole::OnSurfaceVariant),
              }),
              ui::label({
                  .out = &m_audioPercent,
                  .text = "0%",
                  .fontSize = 12.0F * scale,
                  .fontWeight = FontWeight::Bold,
                  .color = colorSpecFromRole(ColorRole::OnSurface),
              })
          ),
          ui::button({
              .out = &m_audioSinkPill,
              .text = i18n::tr("control-center.audio.output-device-prefix") + " ▾",
              .fontSize = 10.5F * scale,
              .minHeight = 24.0F * scale,
              .maxWidth = 195.0F * scale,
              .paddingV = 3.0F * scale,
              .paddingH = 10.0F * scale,
              .radius = kPillRadiusPx,
              .onClick =
                  [this] {
                    m_outputListOpen = !m_outputListOpen;
                    if (m_outputListOpen) {
                      m_inputListOpen = false;
                    }
                    PanelManager::instance().refresh();
                  },
              .configure =
                  [this, scale, opacity](Button& b) {
                    b.setCustomPalette(makeCircularGlassPalette(false, opacity, scale, m_config));
                    b.setSurfaceOpacity(1.0F);
                    if (b.label() != nullptr) {
                      b.label()->setMaxLines(1);
                      b.label()->setEllipsize(TextEllipsize::End);
                    }
                  },
          })
      )
  );

  const float muteBtnSize = 26.0F * scale;
  audioCard->addChild(
      ui::row(
          {.align = FlexAlign::Center, .gap = 8.0F * scale, .fillWidth = true},
          ui::button({
              .out = &m_audioMuteBtn,
              .glyph = "volume-high",
              .glyphSize = 15.0F * scale,
              .contentAlign = ButtonContentAlign::Center,
              .minWidth = muteBtnSize,
              .minHeight = muteBtnSize,
              .padding = 0.0F,
              .radius = kPillRadiusPx,
              .width = muteBtnSize,
              .height = muteBtnSize,
              .onClick =
                  [this] {
                    if (m_audio != nullptr) {
                      const AudioNode* sink = m_audio->defaultSink();
                      const bool currentlyMuted = sink != nullptr && sink->muted;
                      m_audio->setMuted(!currentlyMuted);
                      PanelManager::instance().refresh();
                    }
                  },
              .configure =
                  [this, scale, opacity](Button& b) {
                    b.setCustomPalette(makeCircularGlassPalette(false, opacity, scale, m_config));
                    b.setSurfaceOpacity(1.0F);
                  },
          }),
          ui::slider({
              .out = &m_audioSlider,
              .minValue = 0.0,
              .maxValue = 100.0,
              .step = 1.0,
              .value = 50.0,
              .trackHeight = kSliderTrackHeightPx * scale,
              .thumbSize = kSliderThumbSizePx * scale,
              .controlHeight = (kSliderTrackHeightPx + 4.0F) * scale,
              .flexGrow = 1.0F,
              .onValueChanged =
                  [this](double val) {
                    if (m_updatingAudioSlider || m_audio == nullptr) {
                      return;
                    }
                    const float normalized = std::clamp(static_cast<float>(val) / 100.0F, 0.0F, 1.0F);
                    m_audioHoldoffUntil = std::chrono::steady_clock::now() + kSliderHoldoff;
                    m_audio->setVolume(normalized);
                    if (m_audioPercent != nullptr) {
                      m_audioPercent->setText(std::format("{}%", static_cast<int>(std::lround(val))));
                    }
                    PanelManager::instance().requestRedraw();
                  },
              .onDragEnd = [this] { m_audioHoldoffUntil = std::chrono::steady_clock::now() + kSliderHoldoff; },
          })
      )
  );

  audioCard->addChild(
      ui::column({
          .out = &m_audioSinkList,
          .align = FlexAlign::Stretch,
          .gap = 4.0F * scale,
          .padding = 6.0F * scale,
          .fillWidth = true,
          .visible = false,
          .participatesInLayout = false,
          .configure = [this, scale, opacity](Flex& list) {
            applyDeviceListContainerStyle(list, scale, opacity, m_config);
          },
      })
  );

  // Subtle smoked glass hairline divider between Output and Input
  audioCard->addChild(
      ui::column({
          .out = &m_audioDivider,
          .fillWidth = true,
          .height = 1.0F,
          .configure = [this](Flex& div) { applyAudioDividerStyle(div, m_config); },
      })
  );

  // --- Input / Mic (Ввод) ---
  audioCard->addChild(
      ui::row(
          {.align = FlexAlign::Center, .justify = FlexJustify::SpaceBetween, .gap = 8.0F * scale, .fillWidth = true},
          ui::row(
              {.align = FlexAlign::Center, .gap = 8.0F * scale},
              ui::label({
                  .text = i18n::tr("control-center.home.mic.title"),
                  .fontSize = 10.5F * scale,
                  .fontWeight = FontWeight::Bold,
                  .color = colorSpecFromRole(ColorRole::OnSurfaceVariant),
              }),
              ui::label({
                  .out = &m_micPercent,
                  .text = "0%",
                  .fontSize = 12.0F * scale,
                  .fontWeight = FontWeight::Bold,
                  .color = colorSpecFromRole(ColorRole::OnSurface),
              })
          ),
          ui::button({
              .out = &m_micSourcePill,
              .text = i18n::tr("control-center.audio.input-device-prefix") + " ▾",
              .fontSize = 10.5F * scale,
              .minHeight = 24.0F * scale,
              .maxWidth = 195.0F * scale,
              .paddingV = 3.0F * scale,
              .paddingH = 10.0F * scale,
              .radius = kPillRadiusPx,
              .onClick =
                  [this] {
                    m_inputListOpen = !m_inputListOpen;
                    if (m_inputListOpen) {
                      m_outputListOpen = false;
                    }
                    PanelManager::instance().refresh();
                  },
              .configure =
                  [this, scale, opacity](Button& b) {
                    b.setCustomPalette(makeCircularGlassPalette(false, opacity, scale, m_config));
                    b.setSurfaceOpacity(1.0F);
                    if (b.label() != nullptr) {
                      b.label()->setMaxLines(1);
                      b.label()->setEllipsize(TextEllipsize::End);
                    }
                  },
          })
      )
  );

  audioCard->addChild(
      ui::row(
          {.align = FlexAlign::Center, .gap = 8.0F * scale, .fillWidth = true},
          ui::button({
              .out = &m_micMuteBtn,
              .glyph = "microphone",
              .glyphSize = 15.0F * scale,
              .contentAlign = ButtonContentAlign::Center,
              .minWidth = muteBtnSize,
              .minHeight = muteBtnSize,
              .padding = 0.0F,
              .radius = kPillRadiusPx,
              .width = muteBtnSize,
              .height = muteBtnSize,
              .onClick =
                  [this] {
                    if (m_audio != nullptr) {
                      const AudioNode* source = m_audio->defaultSource();
                      const bool currentlyMuted = source != nullptr && source->muted;
                      m_audio->setMicMuted(!currentlyMuted);
                      PanelManager::instance().refresh();
                    }
                  },
              .configure =
                  [this, scale, opacity](Button& b) {
                    b.setCustomPalette(makeCircularGlassPalette(false, opacity, scale, m_config));
                    b.setSurfaceOpacity(1.0F);
                  },
          }),
          ui::slider({
              .out = &m_micSlider,
              .minValue = 0.0,
              .maxValue = 100.0,
              .step = 1.0,
              .value = 50.0,
              .trackHeight = kSliderTrackHeightPx * scale,
              .thumbSize = kSliderThumbSizePx * scale,
              .controlHeight = (kSliderTrackHeightPx + 4.0F) * scale,
              .flexGrow = 1.0F,
              .onValueChanged =
                  [this](double val) {
                    if (m_updatingMicSlider || m_audio == nullptr) {
                      return;
                    }
                    const float normalized = std::clamp(static_cast<float>(val) / 100.0F, 0.0F, 1.0F);
                    m_micHoldoffUntil = std::chrono::steady_clock::now() + kSliderHoldoff;
                    m_audio->setMicVolume(normalized);
                    if (m_micPercent != nullptr) {
                      m_micPercent->setText(std::format("{}%", static_cast<int>(std::lround(val))));
                    }
                    PanelManager::instance().requestRedraw();
                  },
              .onDragEnd = [this] { m_micHoldoffUntil = std::chrono::steady_clock::now() + kSliderHoldoff; },
          })
      )
  );

  audioCard->addChild(
      ui::column({
          .out = &m_micSourceList,
          .align = FlexAlign::Stretch,
          .gap = 4.0F * scale,
          .padding = 6.0F * scale,
          .fillWidth = true,
          .visible = false,
          .participatesInLayout = false,
          .configure = [this, scale, opacity](Flex& list) {
            applyDeviceListContainerStyle(list, scale, opacity, m_config);
          },
      })
  );

  m_cardsStack->addChild(std::move(audioCard));

  // =========================================================================
  // ROW 4: Quick Toggles grid card (unique shortcuts not already on HomeTab)
  // =========================================================================
  const std::vector<ShortcutConfig> fallbackShortcuts = defaultControlCenterShortcuts();
  const auto& shortcuts = (m_config != nullptr && !m_config->config().controlCenter.shortcuts.empty())
      ? m_config->config().controlCenter.shortcuts
      : fallbackShortcuts;

  std::vector<std::unique_ptr<Shortcut>> previous;
  previous.reserve(m_shortcutPads.size());
  for (auto& pad : m_shortcutPads) {
    previous.push_back(std::move(pad.shortcut));
  }
  m_shortcutPads.clear();

  auto takeReusable = [&previous](std::string_view type) -> std::unique_ptr<Shortcut> {
    for (auto it = previous.begin(); it != previous.end(); ++it) {
      if (*it != nullptr && (*it)->id() == type) {
        auto found = std::move(*it);
        previous.erase(it);
        return found;
      }
    }
    return nullptr;
  };

  const bool pluginsChanged = m_config != nullptr && !(m_config->config().plugins == m_lastPlugins);
  if (m_config != nullptr) {
    m_lastPlugins = m_config->config().plugins;
  }

  auto shortcutsCard = ui::column({
      .out = &m_shortcutsCard,
      .align = FlexAlign::Stretch,
      .padding = cardPad,
      .fillWidth = true,
      .configure = [this, scale, opacity](Flex& card) { applyAnoCardStyle(card, scale, opacity, m_config); },
  });

  auto grid = std::make_unique<GridView>();
  grid->setColumns(kQuickToggleColumns);
  grid->setColumnGap(8.0F * scale);
  grid->setRowGap(10.0F * scale);
  grid->setPadding(0.0F);
  grid->setUniformCellSize(true);
  grid->setStretchItems(true);
  grid->setSquareCells(false);
  grid->setMinCellHeight(0.0F);
  grid->setSpanLastItem(false);
  m_shortcutsGrid = grid.get();

  const float toggleBtnSize = 42.0F * scale;
  std::vector<std::string_view> quickToggleTypes;
  quickToggleTypes.reserve(kMaxQuickToggles);
  for (const auto& sc : shortcuts) {
    if (quickToggleTypes.size() >= kMaxQuickToggles) {
      break;
    }
    if (isDedicatedHomeTabShortcut(sc.type) || std::ranges::contains(quickToggleTypes, std::string_view(sc.type))) {
      continue;
    }
    quickToggleTypes.push_back(sc.type);
  }
  constexpr std::array<std::string_view, 8> kQuickToggleFillers = {
      "caffeine",  "screen-record", "screen_time", "notifications_history",
      "clipboard", "wallpaper",     "weather",     "system",
  };
  for (const std::string_view filler : kQuickToggleFillers) {
    if (quickToggleTypes.size() >= kQuickToggleColumns) {
      break;
    }
    const bool alreadyPresent = std::ranges::contains(quickToggleTypes, filler)
        || (filler == "screen_time" && std::ranges::contains(quickToggleTypes, std::string_view("screen-time")));
    if (!alreadyPresent) {
      quickToggleTypes.push_back(filler);
    }
  }

  for (const std::string_view type : quickToggleTypes) {
    if (m_shortcutPads.size() >= kMaxQuickToggles) {
      break;
    }
    auto shortcut = takeReusable(type);
    if (shortcut != nullptr && pluginsChanged && scripting::isValidPluginEntryId(type)) {
      shortcut.reset();
    }
    const bool reused = shortcut != nullptr;
    if (!reused) {
      shortcut = ShortcutRegistry::create(type, m_services);
    }
    if (shortcut == nullptr) {
      continue;
    }
    if (reused) {
      shortcut->onPanelOpen();
    }

    const bool enabled = shortcut->enabled();
    const bool isActive = shortcut->isToggle() && shortcut->active();
    const std::size_t padIdx = m_shortcutPads.size();

    Button* btnPtr = nullptr;
    Label* lblPtr = nullptr;

    auto cell = ui::column(
        {.align = FlexAlign::Center, .justify = FlexJustify::Start, .gap = 5.0F * scale},
        ui::button({
            .out = &btnPtr,
            .glyph = shortcut->displayIcon(),
            .glyphSize = 19.0F * scale,
            .enabled = enabled,
            .contentAlign = ButtonContentAlign::Center,
            .minWidth = toggleBtnSize,
            .minHeight = toggleBtnSize,
            .padding = 0.0F,
            .radius = kPillRadiusPx,
            .width = toggleBtnSize,
            .height = toggleBtnSize,
            .onClick =
                [this, padIdx] {
                  if (padIdx < m_shortcutPads.size() && m_shortcutPads[padIdx].shortcut != nullptr) {
                    m_shortcutPads[padIdx].shortcut->onClick();
                    PanelManager::instance().refresh();
                  }
                },
            .onRightClick =
                [this, padIdx] {
                  if (padIdx < m_shortcutPads.size() && m_shortcutPads[padIdx].shortcut != nullptr) {
                    m_shortcutPads[padIdx].shortcut->onRightClick();
                  }
                },
            .configure =
                [this, isActive, opacity, scale](Button& b) {
                  b.setCustomPalette(makeCircularGlassPalette(isActive, opacity, scale, m_config));
                  b.setSurfaceOpacity(1.0F);
                },
        }),
        ui::label({
            .out = &lblPtr,
            .text = shortcut->displayLabel(),
            .fontSize = 10.5F * scale,
            .color = colorSpecFromRole(ColorRole::OnSurfaceVariant),
            .maxLines = 1,
            .textAlign = TextAlign::Center,
            .ellipsize = TextEllipsize::End,
        })
    );

    if (btnPtr != nullptr && btnPtr->inputArea() != nullptr) {
      btnPtr->inputArea()->setOnAxisHandler([this, padIdx](const InputArea::PointerData& data) -> bool {
        if (data.axis != WL_POINTER_AXIS_VERTICAL_SCROLL || padIdx >= m_shortcutPads.size()) {
          return false;
        }
        const float steps = data.scrollSteps();
        if (steps == 0.0F) {
          return false;
        }
        m_shortcutPads[padIdx].shortcut->onScroll(steps > 0.0F ? -1 : 1);
        PanelManager::instance().refresh();
        return true;
      });
    }

    ShortcutPad pad;
    pad.shortcut = std::move(shortcut);
    pad.button = btnPtr;
    pad.glyph = btnPtr != nullptr ? btnPtr->glyph() : nullptr;
    pad.label = lblPtr;
    m_shortcutPads.push_back(std::move(pad));
    grid->addChild(std::move(cell));
  }

  if (!m_shortcutPads.empty()) {
    // 1-4 unique shortcuts: clean single row; 5-8: clean 2x4 grid.
    grid->setColumns(std::clamp<std::size_t>(m_shortcutPads.size(), 1, kQuickToggleColumns));
    shortcutsCard->addChild(std::move(grid));
    m_cardsStack->addChild(std::move(shortcutsCard));
  } else {
    m_shortcutsGrid = nullptr;
    m_shortcutsCard = nullptr;
  }

  // =========================================================================
  // ROW 5: Battery + Power Profile segmented pill card
  // =========================================================================
  auto powerCard = ui::row({
      .out = &m_powerCard,
      .align = FlexAlign::Center,
      .justify = FlexJustify::SpaceBetween,
      .gap = 10.0F * scale,
      .padding = cardPad,
      .fillWidth = true,
      .configure = [this, scale, opacity](Flex& card) {
        applyAnoCardStyle(card, scale, opacity, m_config);
        card.setDirection(FlexDirection::Horizontal);
        card.setAlign(FlexAlign::Center);
      },
  });

  auto batteryZone = ui::row({
      .align = FlexAlign::Center,
      .gap = 10.0F * scale,
      .flexGrow = 1.0F,
  });

  batteryZone->addChild(
      ui::column(
          {.out = &m_batteryBadge,
           .align = FlexAlign::Center,
           .justify = FlexJustify::Center,
           .radius = kPillRadiusPx,
           .width = circleBtnSize,
           .height = circleBtnSize,
           .configure =
               [](Flex& badge) {
                 badge.setSkipGlass(true);
                 badge.setFill(fixedColorSpec(Color{0.20F, 0.78F, 0.45F, 0.24F}));
                 badge.setBorder(fixedColorSpec(Color{0.30F, 0.88F, 0.55F, 0.45F}), 1.0F);
               }},
          ui::glyph({
              .out = &m_batteryGlyph,
              .glyph = "battery-charging-2",
              .glyphSize = 17.0F * scale,
              .color = fixedColorSpec(Color{0.30F, 0.88F, 0.55F, 1.0F}),
          })
      )
  );

  batteryZone->addChild(
      ui::column(
          {.align = FlexAlign::Stretch, .gap = 1.0F * scale, .flexGrow = 1.0F},
          ui::label({
              .out = &m_batteryPercent,
              .text = "AC",
              .fontSize = 13.0F * scale,
              .fontWeight = FontWeight::Bold,
              .color = colorSpecFromRole(ColorRole::OnSurface),
              .maxLines = 1,
              .ellipsize = TextEllipsize::End,
          }),
          ui::label({
              .out = &m_batteryStatus,
              .text = i18n::tr("control-center.home.battery.on-ac"),
              .fontSize = 10.5F * scale,
              .color = colorSpecFromRole(ColorRole::OnSurfaceVariant),
              .maxLines = 1,
              .ellipsize = TextEllipsize::End,
          })
      )
  );

  powerCard->addChild(std::move(batteryZone));

  auto profilePill = ui::row({
      .out = &m_profilePill,
      .align = FlexAlign::Center,
      .gap = 2.0F * scale,
      .padding = 3.0F * scale,
      .configure = [this, opacity](Flex& pill) { applyPillContainerStyle(pill, opacity, m_config); },
  });

  for (std::size_t i = 0; i < kProfileKeys.size(); ++i) {
    profilePill->addChild(
        ui::button({
            .out = &m_profileButtons[i],
            .text = i18n::tr(kProfileLabelKeys[i]),
            .fontSize = 9.5F * scale,
            .minHeight = 24.0F * scale,
            .paddingV = 3.0F * scale,
            .paddingH = 8.0F * scale,
            .radius = kPillRadiusPx,
            .onClick =
                [this, key = kProfileKeys[i]] {
                  if (m_powerProfiles != nullptr) {
                    (void)m_powerProfiles->setActiveProfile(key);
                    PanelManager::instance().refresh();
                  }
                },
            .configure =
                [this](Button& b) {
                  b.setCustomPalette(makeSegmentPillPalette(false, m_config));
                  b.setSurfaceOpacity(1.0F);
                  if (b.label() != nullptr) {
                    b.label()->setFontWeight(FontWeight::Bold);
                  }
                },
        })
    );
  }

  powerCard->addChild(std::move(profilePill));

  profilePill = nullptr;
  auto ultraActivePtr = std::make_shared<bool>(false);
  auto ultraStatePath = []() -> std::string {
    const char* rt = std::getenv("XDG_RUNTIME_DIR");
    return std::string(rt != nullptr && rt[0] != '\0' ? rt : "/tmp") + "/ultra-powersave.state";
  };
  auto readUltraState = [ultraStatePath]() -> bool {
    std::ifstream in(ultraStatePath());
    std::string line;
    return in && std::getline(in, line) && line == "on";
  };
  *ultraActivePtr = readUltraState();
  auto ultraBtnRef = std::make_shared<Button*>(nullptr);

  powerCard->addChild(
      ui::button({
          .text = "Ultra",
          .glyph = "leaf",
          .fontSize = 9.5F * scale,
          .glyphSize = 11.0F * scale,
          .minHeight = 24.0F * scale,
          .paddingV = 3.0F * scale,
          .paddingH = 8.0F * scale,
          .radius = kPillRadiusPx,
          .onClick =
              [this, ultraActivePtr, ultraBtnRef] {
                const bool next = !(*ultraActivePtr);
                *ultraActivePtr = next;
                if (*ultraBtnRef != nullptr) {
                  (*ultraBtnRef)->setCustomPalette(makeSegmentPillPalette(next, m_config));
                }
                const std::string arg = next ? "on" : "off";
                if (process::commandExists("ultra-powersave")) {
                  (void)process::runAsync({"ultra-powersave", arg});
                } else if (const char* home = std::getenv("HOME"); home != nullptr && home[0] != '\0') {
                  const std::filesystem::path localScript =
                      std::filesystem::path(home) / ".local" / "bin" / "ultra-powersave";
                  std::error_code ec;
                  if (std::filesystem::exists(localScript, ec)) {
                    (void)process::runAsync({localScript.string(), arg});
                  }
                }
              },
          .configure =
              [this, ultraActivePtr, ultraBtnRef](Button& b) {
                *ultraBtnRef = &b;
                b.setCustomPalette(makeSegmentPillPalette(*ultraActivePtr, m_config));
                b.setSurfaceOpacity(1.0F);
                if (b.label() != nullptr) {
                  b.label()->setFontWeight(FontWeight::Bold);
                }
              },
      })
  );

  m_cardsStack->addChild(std::move(powerCard));

  // =========================================================================
  // ROW 6: Bottom Session Footer card
  // =========================================================================
  auto footerCard = ui::row({
      .out = &m_footerCard,
      .align = FlexAlign::Center,
      .justify = FlexJustify::SpaceBetween,
      .gap = 8.0F * scale,
      .paddingV = 10.0F * scale,
      .paddingH = cardPad,
      .fillWidth = true,
      .configure = [this, scale, opacity](Flex& card) {
        applyAnoCardStyle(card, scale, opacity, m_config);
        card.setDirection(FlexDirection::Horizontal);
        card.setAlign(FlexAlign::Center);
      },
  });

  const auto openAvatarPicker = [this] {
    if (m_config == nullptr) {
      return;
    }
    FileDialogOptions options;
    options.mode = FileDialogMode::Open;
    options.defaultViewMode = FileDialogViewMode::Grid;
    options.title = i18n::tr("control-center.home.select-avatar");
    options.extensions = DirectoryScanner::imageExtensionFilter(false);
    options.startDirectory = avatarStartDirectory(m_accounts, m_config);

    (void)FileDialog::open(std::move(options), [this](std::optional<std::filesystem::path> pickedPath) {
      if (!pickedPath.has_value() || m_config == nullptr) {
        return;
      }
      const auto applyResult = shell::applyAvatarPath(m_accounts, m_config, pickedPath->string());
      if (applyResult.success()) {
        DeferredCall::callLater([] {
          PanelManager::instance().refresh();
          PanelManager::instance().requestRedraw();
        });
        return;
      }
      notify::error(
          "Noctalia", i18n::tr("control-center.home.avatar-error-title"),
          i18n::tr(shell::avatarApplyErrorTranslationKey(applyResult.error))
      );
    });
  };

  auto avatarArea = ui::inputArea({});
  avatarArea->setSize(circleBtnSize, circleBtnSize);
  avatarArea->setHitShape(InputArea::HitShape::Circle);
  avatarArea->setFocusable(true);
  avatarArea->setCursorShape(WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_POINTER);
  avatarArea->setOnClick([openAvatarPicker](const InputArea::PointerData&) { openAvatarPicker(); });
  avatarArea->setOnKeyDown([openAvatarPicker](const InputArea::KeyData& key) {
    if (key.pressed && KeybindMatcher::matches(KeybindAction::Validate, key.sym, key.modifiers)) {
      openAvatarPicker();
    }
  });

  auto avatarFrame = ui::column(
      {.align = FlexAlign::Center,
       .justify = FlexJustify::Center,
       .radius = kPillRadiusPx,
       .width = circleBtnSize,
       .height = circleBtnSize,
       .configure =
           [this, opacity](Flex& f) {
             f.setSkipGlass(true);
             if (isDarkGlassMode(m_config)) {
               f.setFill(fixedColorSpec(Color{1.0F, 1.0F, 1.0F, 0.08F}));
               f.setBorder(fixedColorSpec(Color{1.0F, 1.0F, 1.0F, 0.18F}), 1.0F);
             } else {
               f.setFill(shell::panel_surface::glassCardFill(opacity));
               f.setBorder(shell::panel_surface::cardBorderColor(m_config), 1.0F);
             }
           }},
      ui::glyph({
          .out = &m_userAvatarFallback,
          .glyph = "user",
          .glyphSize = 17.0F * scale,
          .color = colorSpecFromRole(ColorRole::OnSurfaceVariant),
      }),
      ui::image({
          .out = &m_userAvatar,
          .fit = ImageFit::Cover,
          .radius = circleBtnSize * 0.5F,
          .width = circleBtnSize,
          .height = circleBtnSize,
          .visible = false,
          .participatesInLayout = false,
          .configure = [](Image& img) {
            img.setZIndex(1);
            img.setHitTestVisible(false);
            img.setAsyncReadyCallback([] { PanelManager::instance().refresh(); });
          },
      })
  );
  avatarArea->addChild(std::move(avatarFrame));

  auto userInfo = ui::row(
      {.align = FlexAlign::Center, .gap = 10.0F * scale, .flexGrow = 1.0F}, std::move(avatarArea),
      ui::column(
          {.align = FlexAlign::Stretch, .gap = 1.0F * scale, .flexGrow = 1.0F},
          ui::label({
              .text = i18n::tr("control-center.home.active-session"),
              .fontSize = 9.0F * scale,
              .fontWeight = FontWeight::Bold,
              .color = colorSpecFromRole(ColorRole::OnSurfaceVariant),
              .maxLines = 1,
              .ellipsize = TextEllipsize::End,
          }),
          ui::label({
              .out = &m_userNameLabel,
              .text = sessionDisplayName(),
              .fontSize = 12.5F * scale,
              .fontWeight = FontWeight::Bold,
              .color = colorSpecFromRole(ColorRole::OnSurface),
              .maxLines = 1,
              .ellipsize = TextEllipsize::End,
          })
      )
  );
  footerCard->addChild(std::move(userInfo));

  struct FooterActionSpec {
    const char* glyph;
    std::string tooltip;
    std::function<void()> onClick;
  };
  const std::array<FooterActionSpec, 5> footerActions = {{
      {"settings", i18n::tr("control-center.home.actions.settings"),
       [this] {
         if (m_ipc != nullptr && m_ipc->hasHandler("settings-toggle")) {
           (void)m_ipc->execute("settings-toggle");
         } else {
           PanelManager::instance().openSettingsWindow();
         }
       }},
      {"lock", i18n::tr("session.actions.lock"),
       [this] {
         if (m_ipc != nullptr && m_ipc->hasHandler("session")) {
           (void)m_ipc->execute("session lock");
         } else {
           PanelManager::instance().togglePanel("session");
         }
       }},
      {"suspend", i18n::tr("session.actions.suspend"), [] { PanelManager::instance().togglePanel("session"); }},
      {"reboot", i18n::tr("session.actions.reboot"), [] { PanelManager::instance().togglePanel("session"); }},
      {"shutdown", i18n::tr("session.actions.shutdown"), [] { PanelManager::instance().togglePanel("session"); }},
  }};

  auto footerBtns = ui::row({
      .align = FlexAlign::Center,
      .gap = 6.0F * scale,
  });

  const float footerBtnSize = 30.0F * scale;
  for (std::size_t i = 0; i < footerActions.size(); ++i) {
    footerBtns->addChild(
        ui::button({
            .out = &m_footerButtons[i],
            .glyph = footerActions[i].glyph,
            .glyphSize = 15.0F * scale,
            .contentAlign = ButtonContentAlign::Center,
            .tooltip = footerActions[i].tooltip,
            .minWidth = footerBtnSize,
            .minHeight = footerBtnSize,
            .padding = 0.0F,
            .radius = kPillRadiusPx,
            .width = footerBtnSize,
            .height = footerBtnSize,
            .onClick = footerActions[i].onClick,
            .configure = [this, scale, opacity](Button& b) {
              b.setCustomPalette(makeCircularGlassPalette(false, opacity, scale, m_config));
              b.setSurfaceOpacity(1.0F);
            },
        })
    );
  }

  footerCard->addChild(std::move(footerBtns));
  m_cardsStack->addChild(std::move(footerCard));

  root->addChild(std::move(scroll));
  return root;
}

std::unique_ptr<Flex> HomeTab::createHeaderActions() { return nullptr; }

void HomeTab::setActive(bool active) { m_active = active; }

void HomeTab::onClose() {
  m_rootLayout = nullptr;
  m_scrollView = nullptr;
  m_scrollState = {};
  m_cardsStack = nullptr;

  m_connectivityCard = nullptr;
  m_focusCard = nullptr;
  m_themeCard = nullptr;
  m_playerCard = nullptr;
  m_brightnessCard = nullptr;
  m_audioCard = nullptr;
  m_shortcutsCard = nullptr;
  m_powerCard = nullptr;
  m_footerCard = nullptr;

  m_wifiIconBtn = nullptr;
  m_wifiStatus = nullptr;
  m_btIconBtn = nullptr;
  m_btStatus = nullptr;

  m_focusIconCircle = nullptr;
  m_focusIconGlyph = nullptr;
  m_focusStatus = nullptr;
  m_themeIconCircle = nullptr;
  m_themeIconGlyph = nullptr;
  m_themeStatus = nullptr;

  m_aliveGuard.reset();
  m_pendingArtDownloads.clear();
  m_lastArtUrl.clear();
  m_playerProgressRatio = 0.0F;
  m_playerArtFrame = nullptr;
  m_playerArtFallback = nullptr;
  m_playerArtImage = nullptr;
  m_playerIdentityLabel = nullptr;
  m_playerTitleLabel = nullptr;
  m_playerArtistLabel = nullptr;
  m_playerPrevBtn = nullptr;
  m_playerPlayPauseBtn = nullptr;
  m_playerNextBtn = nullptr;
  m_playerProgressRow = nullptr;
  m_playerPosLabel = nullptr;
  m_playerProgressTrack = nullptr;
  m_playerProgressFill = nullptr;
  m_playerLenLabel = nullptr;

  m_brightnessPercent = nullptr;
  m_nightLightPill = nullptr;
  m_brightnessSlider = nullptr;
  m_brightnessHoldoffUntil = {};

  m_audioPercent = nullptr;
  m_audioSinkPill = nullptr;
  m_audioMuteBtn = nullptr;
  m_audioSlider = nullptr;
  m_audioSinkList = nullptr;
  m_outputListOpen = false;
  m_audioHoldoffUntil = {};
  m_renderedSinks.clear();

  m_audioDivider = nullptr;

  m_micPercent = nullptr;
  m_micSourcePill = nullptr;
  m_micMuteBtn = nullptr;
  m_micSlider = nullptr;
  m_micSourceList = nullptr;
  m_inputListOpen = false;
  m_micHoldoffUntil = {};
  m_renderedSources.clear();

  m_shortcutsGrid = nullptr;
  for (auto& pad : m_shortcutPads) {
    if (pad.shortcut != nullptr) {
      pad.shortcut->onPanelClose();
    }
    pad.button = nullptr;
    pad.glyph = nullptr;
    pad.label = nullptr;
  }

  m_batteryBadge = nullptr;
  m_batteryGlyph = nullptr;
  m_batteryPercent = nullptr;
  m_batteryStatus = nullptr;
  m_profilePill = nullptr;
  m_profileButtons.fill(nullptr);

  m_userAvatar = nullptr;
  m_userAvatarFallback = nullptr;
  m_userNameLabel = nullptr;
  m_footerButtons.fill(nullptr);
}

void HomeTab::onPanelCardOpacityChanged(float /*opacity*/) { syncCardStyles(); }

float HomeTab::measureContentHeight(Renderer& renderer, float contentWidth) const {
  if (m_cardsStack == nullptr) {
    return 0.0F;
  }
  LayoutConstraints constraints;
  constraints.setExactWidth(contentWidth);
  return m_cardsStack->measure(renderer, constraints).height;
}

void HomeTab::doLayout(Renderer& renderer, float contentWidth, float bodyHeight) {
  if (m_rootLayout == nullptr) {
    return;
  }

  const float scale = contentScale();
  m_rootLayout->setSize(contentWidth, bodyHeight);
  m_rootLayout->layout(renderer);

  const float viewportW = (m_scrollView != nullptr && m_scrollView->contentViewportWidth() > 0.0F)
      ? m_scrollView->contentViewportWidth()
      : contentWidth;
  const float cardInnerW = std::max(1.0F, viewportW - 24.0F * scale);
  const float headerPillMaxW = std::max(72.0F * scale, std::min(195.0F * scale, cardInnerW * 0.54F));
  bool needsRelayout = false;

  for (Button* pill : {m_nightLightPill, m_audioSinkPill, m_micSourcePill}) {
    if (pill != nullptr && std::abs(pill->maxWidth() - headerPillMaxW) > 0.5F) {
      pill->setMaxWidth(headerPillMaxW);
      needsRelayout = true;
    }
  }

  const float deviceBtnMaxW = std::max(1.0F, cardInnerW - 12.0F * scale);
  for (Flex* list : {m_audioSinkList, m_micSourceList}) {
    if (list == nullptr || !list->visible()) {
      continue;
    }
    for (const auto& child : list->children()) {
      if (auto* btn = dynamic_cast<Button*>(child.get());
          btn != nullptr && std::abs(btn->maxWidth() - deviceBtnMaxW) > 0.5F) {
        btn->setMaxWidth(deviceBtnMaxW);
        needsRelayout = true;
      }
    }
  }

  // Cap quick toggle labels to their grid cell width so long captions cleanly ellipsize.
  if (m_shortcutsGrid != nullptr && !m_shortcutPads.empty()) {
    const float gridW = m_shortcutsGrid->width();
    const float innerW = std::max(1.0F, gridW - m_shortcutsGrid->paddingLeft() - m_shortcutsGrid->paddingRight());
    const std::size_t cols = std::max<std::size_t>(1, m_shortcutsGrid->columns());
    const float cellW = std::max(
        1.0F, (innerW - static_cast<float>(cols - 1) * m_shortcutsGrid->columnGap()) / static_cast<float>(cols)
    );
    for (auto& pad : m_shortcutPads) {
      if (pad.label != nullptr && std::abs(pad.label->maxWidth() - cellW) > 0.5F) {
        pad.label->setMaxWidth(cellW);
        needsRelayout = true;
      }
    }
  }

  if (needsRelayout) {
    m_rootLayout->layout(renderer);
  }

  if (m_userAvatar != nullptr) {
    m_userAvatar->layout(renderer);
  }
  if (m_playerArtImage != nullptr) {
    m_playerArtImage->layout(renderer);
  }
  if (m_playerProgressTrack != nullptr
      && m_playerProgressFill != nullptr
      && m_playerProgressRow != nullptr
      && m_playerProgressRow->visible()) {
    const float trackW = m_playerProgressTrack->width();
    const float trackH = m_playerProgressTrack->height();
    m_playerProgressFill->setPosition(0.0F, 0.0F);
    m_playerProgressFill->setSize(std::clamp(m_playerProgressRatio, 0.0F, 1.0F) * trackW, trackH);
  }

  syncOverlaySizesRecursive(m_cardsStack);
}

void HomeTab::doUpdate(Renderer& renderer) {
  if (!m_active) {
    return;
  }
  sync(renderer);
}

void HomeTab::sync(Renderer& renderer) {
  syncCardStyles();
  syncConnectivity();
  syncQuickStateCards();
  syncMediaPlayer(renderer);
  syncBrightness();
  syncAudio();
  syncShortcuts();
  syncPower();
  syncSessionFooter(renderer);
}

void HomeTab::syncCardStyles() {
  const float scale = contentScale();
  const float opacity = panelCardOpacity();
  for (Flex* card :
       {m_connectivityCard, m_playerCard, m_brightnessCard, m_audioCard, m_shortcutsCard, m_powerCard, m_footerCard}) {
    if (card != nullptr) {
      const auto dir = card->direction();
      const auto align = card->align();
      applyAnoCardStyle(*card, scale, opacity, m_config);
      card->setDirection(dir);
      card->setAlign(align);
    }
  }
  for (Flex* card : {m_focusCard, m_themeCard}) {
    if (card != nullptr) {
      applyAnoCardStyle(*card, scale, opacity, m_config);
      card->setDirection(FlexDirection::Horizontal);
      card->setAlign(FlexAlign::Center);
      if (isCardHoveredOrFocused(card)) {
        applyCardHoverBorder(*card, true, m_config);
      }
    }
  }
  if (m_audioSinkList != nullptr) {
    applyDeviceListContainerStyle(*m_audioSinkList, scale, opacity, m_config);
  }
  if (m_micSourceList != nullptr) {
    applyDeviceListContainerStyle(*m_micSourceList, scale, opacity, m_config);
  }
  if (m_audioDivider != nullptr) {
    applyAudioDividerStyle(*m_audioDivider, m_config);
  }
  if (m_profilePill != nullptr) {
    applyPillContainerStyle(*m_profilePill, opacity, m_config);
  }
  for (Button* btn : m_footerButtons) {
    if (btn != nullptr) {
      btn->setCustomPalette(makeCircularGlassPalette(false, opacity, scale, m_config));
    }
  }
}

void HomeTab::syncConnectivity() {
  const float scale = contentScale();
  const float opacity = panelCardOpacity();

  // Wi-Fi
  bool wifiOn = false;
  std::string wifiText = i18n::tr("control-center.home.wifi.unavailable");
  if (m_network != nullptr && m_network->available()) {
    const auto& st = m_network->state();
    wifiOn = st.wirelessEnabled;
    if (!wifiOn) {
      wifiText = i18n::tr("common.states.off");
    } else if (st.kind == NetworkConnectivity::Wireless && st.connected && !st.ssid.empty()) {
      wifiText = st.signalStrength > 0 ? std::format("{} · {}%", st.ssid, st.signalStrength) : st.ssid;
    } else if (st.resolving) {
      wifiText = i18n::tr("control-center.home.wifi.connecting");
    } else {
      wifiText = i18n::tr("common.states.on");
    }
  }
  if (m_wifiIconBtn != nullptr) {
    m_wifiIconBtn->setGlyph(wifiOn ? "wifi" : "wifi-off");
    m_wifiIconBtn->setCustomPalette(makeCircularGlassPalette(wifiOn, opacity, scale, m_config));
    m_wifiIconBtn->setEnabled(m_network != nullptr && m_network->available());
  }
  if (m_wifiStatus != nullptr) {
    m_wifiStatus->setText(wifiText);
  }

  // Bluetooth
  bool btOn = false;
  std::string btText = i18n::tr("control-center.home.bluetooth.no-adapter");
  if (m_bluetooth != nullptr && m_bluetooth->state().adapterPresent) {
    btOn = m_bluetooth->state().powered;
    if (!btOn) {
      btText = i18n::tr("common.states.off");
    } else {
      std::string connectedName;
      for (const auto& dev : m_bluetooth->devices()) {
        if (dev.connected) {
          connectedName = !dev.alias.empty() ? dev.alias : dev.address;
          break;
        }
      }
      btText = connectedName.empty() ? i18n::tr("common.states.on") : connectedName;
    }
  }
  if (m_btIconBtn != nullptr) {
    m_btIconBtn->setGlyph(btOn ? "bluetooth" : "bluetooth-off");
    m_btIconBtn->setCustomPalette(makeCircularGlassPalette(btOn, opacity, scale, m_config));
    m_btIconBtn->setEnabled(m_bluetooth != nullptr && m_bluetooth->state().adapterPresent);
  }
  if (m_btStatus != nullptr) {
    m_btStatus->setText(btText);
  }
}

void HomeTab::syncQuickStateCards() {
  const float opacity = panelCardOpacity();

  // Focus (DND)
  const bool dnd = m_notifications != nullptr && m_notifications->doNotDisturb();
  if (m_focusIconCircle != nullptr) {
    applyIconCircleStyle(*m_focusIconCircle, m_focusIconGlyph, dnd, opacity, m_config);
  }
  if (m_focusStatus != nullptr) {
    m_focusStatus->setText(i18n::tr(dnd ? "control-center.home.focus.active" : "common.states.off"));
  }

  // Theme (Appearance)
  const bool lightMode = m_theme != nullptr && m_theme->isLightMode();
  if (m_themeIconGlyph != nullptr) {
    m_themeIconGlyph->setGlyph(lightMode ? "sun" : "moon");
  }
  if (m_themeIconCircle != nullptr) {
    applyIconCircleStyle(*m_themeIconCircle, m_themeIconGlyph, !lightMode, opacity, m_config);
  }
  if (m_themeStatus != nullptr) {
    m_themeStatus->setText(
        i18n::tr(lightMode ? "control-center.home.appearance.light" : "control-center.home.appearance.dark")
    );
  }
}

void HomeTab::syncMediaPlayer(Renderer& renderer) {
  if (m_playerCard == nullptr) {
    return;
  }

  const auto active = m_mpris != nullptr ? m_mpris->activePlayer() : std::nullopt;
  const bool hasPlayer = active.has_value();
  if (m_playerCard->visible() != hasPlayer) {
    m_playerCard->setVisible(hasPlayer);
    m_playerCard->setParticipatesInLayout(hasPlayer);
    PanelManager::instance().requestLayout();
  }

  if (!hasPlayer) {
    if (m_playerArtImage != nullptr) {
      m_playerArtImage->clear(renderer);
      m_playerArtImage->setVisible(false);
    }
    if (m_playerArtFallback != nullptr) {
      m_playerArtFallback->setVisible(true);
    }
    m_lastArtUrl.clear();
    m_playerProgressRatio = 0.0F;
    return;
  }

  const MprisPlayerInfo& player = *active;
  const float scale = contentScale();
  const float opacity = panelCardOpacity();
  const std::string identity = player.identity.empty() ? i18n::tr("control-center.tabs.media") : player.identity;
  const std::string artists = mpris::joinArtists(player.artists);

  if (m_playerIdentityLabel != nullptr) {
    m_playerIdentityLabel->setText(toUpperAscii(identity));
  }
  if (m_playerTitleLabel != nullptr) {
    m_playerTitleLabel->setText(player.title.empty() ? i18n::tr("control-center.media.nothing-playing") : player.title);
  }
  if (m_playerArtistLabel != nullptr) {
    m_playerArtistLabel->setText(artists.empty() ? identity : artists);
  }

  const bool isPlaying = player.playbackStatus == "Playing";
  if (m_playerPrevBtn != nullptr) {
    m_playerPrevBtn->setEnabled(player.canGoPrevious);
    m_playerPrevBtn->setCustomPalette(makeCircularGlassPalette(false, opacity, scale, m_config));
  }
  if (m_playerPlayPauseBtn != nullptr) {
    m_playerPlayPauseBtn->setGlyph(isPlaying ? "media-pause" : "media-play");
    m_playerPlayPauseBtn->setEnabled(player.canControl || player.canPlay || player.canPause);
    m_playerPlayPauseBtn->setCustomPalette(makeCircularGlassPalette(isPlaying, opacity, scale, m_config));
  }
  if (m_playerNextBtn != nullptr) {
    m_playerNextBtn->setEnabled(player.canGoNext);
    m_playerNextBtn->setCustomPalette(makeCircularGlassPalette(false, opacity, scale, m_config));
  }

  // Album art (rounded 48px with disc glyph fallback)
  const std::string resolvedArtUrl = mpris::effectiveArtUrl(player);
  if (m_playerArtImage != nullptr) {
    if (resolvedArtUrl.empty()) {
      m_playerArtImage->clear(renderer);
      m_playerArtImage->setVisible(false);
      if (m_playerArtFallback != nullptr) {
        m_playerArtFallback->setVisible(true);
      }
      m_lastArtUrl.clear();
    } else {
      const std::string artPath = mpris::resolveArtworkSource(
          m_httpClient, m_pendingArtDownloads, resolvedArtUrl,
          [this] {
            m_lastArtUrl.clear();
            PanelManager::instance().refresh();
          },
          m_aliveGuard
      );
      if (!artPath.empty() && resolvedArtUrl != m_lastArtUrl) {
        const int artPx = std::max(1, static_cast<int>(std::round(48.0F * scale)));
        m_playerArtImage->setSourceFile(
            renderer, artPath, {.targetSize = artPx, .mipmap = true, .centerSquareCrop = true}
        );
        m_lastArtUrl = resolvedArtUrl;
      }
      const ImageLoadState artState = m_playerArtImage->loadState();
      const bool showArt =
          !artPath.empty() && (artState == ImageLoadState::Loading || artState == ImageLoadState::Ready);
      m_playerArtImage->setVisible(showArt);
      if (m_playerArtFallback != nullptr) {
        m_playerArtFallback->setVisible(!showArt);
      }
    }
  }

  // Sleek progress bar
  const bool knownLength = player.lengthUs > 0 && player.lengthUs < 2'147'483'000'000LL;
  const std::int64_t posUs =
      m_mpris != nullptr ? m_mpris->positionActive().value_or(player.positionUs) : player.positionUs;
  m_playerProgressRatio =
      knownLength ? std::clamp(static_cast<float>(posUs) / static_cast<float>(player.lengthUs), 0.0F, 1.0F) : 0.0F;

  if (m_playerProgressRow != nullptr && m_playerProgressRow->visible() != knownLength) {
    m_playerProgressRow->setVisible(knownLength);
    m_playerProgressRow->setParticipatesInLayout(knownLength);
    PanelManager::instance().requestLayout();
  }
  if (knownLength) {
    if (m_playerPosLabel != nullptr) {
      m_playerPosLabel->setText(formatMediaTimeUs(std::max<std::int64_t>(0, posUs)));
    }
    if (m_playerLenLabel != nullptr) {
      m_playerLenLabel->setText(formatMediaTimeUs(player.lengthUs));
    }
    if (m_playerProgressTrack != nullptr && m_playerProgressFill != nullptr) {
      const float trackW = m_playerProgressTrack->width();
      const float trackH = m_playerProgressTrack->height();
      m_playerProgressFill->setPosition(0.0F, 0.0F);
      m_playerProgressFill->setSize(m_playerProgressRatio * trackW, trackH);
    }
  }
}

void HomeTab::syncBrightness() {
  const float scale = contentScale();
  const float opacity = panelCardOpacity();

  const bool nightActive = m_nightLight != nullptr && (m_nightLight->active() || m_nightLight->enabled());
  if (m_nightLightPill != nullptr) {
    m_nightLightPill->setCustomPalette(makeCircularGlassPalette(nightActive, opacity, scale, m_config));
    m_nightLightPill->setEnabled(m_nightLight != nullptr);
  }

  const BrightnessDisplay* display = primaryControllableDisplay(m_brightness);
  const bool available = display != nullptr;
  const int pct = available ? static_cast<int>(std::lround(std::clamp(display->brightness, 0.0F, 1.0F) * 100.0F)) : 0;

  const auto now = std::chrono::steady_clock::now();
  const bool holdoff =
      (m_brightnessSlider != nullptr && m_brightnessSlider->dragging()) || now < m_brightnessHoldoffUntil;

  if (!holdoff) {
    if (m_brightnessPercent != nullptr) {
      m_brightnessPercent->setText(available ? std::format("{}%", pct) : "--");
    }
    if (m_brightnessSlider != nullptr) {
      m_brightnessSlider->setEnabled(available);
      m_updatingBrightnessSlider = true;
      m_brightnessSlider->setValue(static_cast<double>(pct));
      m_updatingBrightnessSlider = false;
    }
  }
}

void HomeTab::rebuildAudioDeviceList(
    Flex* container, const std::vector<AudioDeviceOption>& items, std::vector<AudioDeviceOption>& cache, bool isInput
) {
  if (container == nullptr || items == cache) {
    return;
  }
  cache = items;
  while (!container->children().empty()) {
    (void)container->removeChild(container->children().back().get());
  }

  const float scale = contentScale();
  if (items.empty()) {
    container->addChild(
        ui::label({
            .text =
                i18n::tr(isInput ? "control-center.audio.no-input-devices" : "control-center.audio.no-output-devices"),
            .fontSize = 11.0F * scale,
            .color = colorSpecFromRole(ColorRole::OnSurfaceVariant),
            .maxLines = 1,
            .ellipsize = TextEllipsize::End,
        })
    );
    return;
  }

  for (const auto& item : items) {
    container->addChild(
        ui::button({
            .text = item.label,
            .glyph = std::string(item.isDefault ? "check" : (isInput ? "microphone" : "volume-high")),
            .fontSize = 11.5F * scale,
            .glyphSize = 14.0F * scale,
            .contentAlign = ButtonContentAlign::Start,
            .minHeight = 28.0F * scale,
            .paddingV = 4.0F * scale,
            .paddingH = 10.0F * scale,
            .gap = 8.0F * scale,
            .radius = 10.0F * scale,
            .onClick =
                [this, id = item.id, isInput] {
                  if (m_audio != nullptr) {
                    if (isInput) {
                      m_audio->setDefaultSource(id);
                      m_inputListOpen = false;
                    } else {
                      m_audio->setDefaultSink(id);
                      m_outputListOpen = false;
                    }
                    PanelManager::instance().refresh();
                  }
                },
            .configure =
                [this, isDefault = item.isDefault](Button& b) {
                  b.setFillWidth(true);
                  b.setCustomPalette(makeDeviceOptionPalette(isDefault, m_config));
                  b.setSurfaceOpacity(1.0F);
                  if (b.label() != nullptr) {
                    b.label()->setFontWeight(isDefault ? FontWeight::Bold : FontWeight::Normal);
                    b.label()->setMaxLines(1);
                    b.label()->setEllipsize(TextEllipsize::End);
                  }
                },
        })
    );
  }
}

void HomeTab::syncAudio() {
  const float scale = contentScale();
  const float opacity = panelCardOpacity();
  const auto now = std::chrono::steady_clock::now();

  // --- Output (Вывод) ---
  const AudioNode* sink = m_audio != nullptr ? m_audio->defaultSink() : nullptr;
  const bool sinkAvailable = sink != nullptr;
  const bool sinkMuted = sinkAvailable && sink->muted;
  const int sinkPct = sinkAvailable ? static_cast<int>(std::lround(std::max(0.0F, sink->volume) * 100.0F)) : 0;

  std::vector<AudioDeviceOption> sinkOptions;
  if (m_audio != nullptr) {
    const auto& st = m_audio->state();
    sinkOptions.reserve(st.sinks.size());
    for (const auto& node : st.sinks) {
      if (node.available || node.id == st.defaultSinkId) {
        sinkOptions.push_back({
            .id = node.id,
            .label = audioDeviceLabel(node),
            .isDefault = node.id == st.defaultSinkId,
        });
      }
    }
  }

  if (m_audioSinkPill != nullptr) {
    const std::string label = truncateUtf8(
        sinkAvailable ? audioDeviceLabel(*sink) : i18n::tr("control-center.audio.output-device-prefix"), 20
    );
    m_audioSinkPill->setText(label + (m_outputListOpen ? " ▴" : " ▾"));
    m_audioSinkPill->setCustomPalette(makeCircularGlassPalette(m_outputListOpen, opacity, scale, m_config));
    m_audioSinkPill->setEnabled(!sinkOptions.empty());
  }

  if (m_audioMuteBtn != nullptr) {
    m_audioMuteBtn->setGlyph(audioVolumeGlyph(sinkAvailable ? sink->volume : 0.0F, sinkMuted, false));
    m_audioMuteBtn->setCustomPalette(makeCircularGlassPalette(sinkMuted, opacity, scale, m_config));
    m_audioMuteBtn->setEnabled(sinkAvailable);
  }

  const bool sinkHoldoff = (m_audioSlider != nullptr && m_audioSlider->dragging()) || now < m_audioHoldoffUntil;
  if (!sinkHoldoff) {
    if (m_audioPercent != nullptr) {
      m_audioPercent->setText(sinkAvailable ? (sinkMuted ? "0%" : std::format("{}%", sinkPct)) : "--");
    }
    if (m_audioSlider != nullptr) {
      m_audioSlider->setEnabled(sinkAvailable);
      m_updatingAudioSlider = true;
      m_audioSlider->setValue(static_cast<double>(std::clamp(sinkPct, 0, 100)));
      m_updatingAudioSlider = false;
    }
  }

  if (m_audioSinkList != nullptr) {
    const bool showSinks = m_outputListOpen && !sinkOptions.empty();
    if (showSinks) {
      rebuildAudioDeviceList(m_audioSinkList, sinkOptions, m_renderedSinks, false);
    }
    if (m_audioSinkList->visible() != showSinks) {
      m_audioSinkList->setVisible(showSinks);
      m_audioSinkList->setParticipatesInLayout(showSinks);
      PanelManager::instance().requestLayout();
    }
  }

  // --- Input / Mic (Ввод) ---
  const AudioNode* source = m_audio != nullptr ? m_audio->defaultSource() : nullptr;
  const bool sourceAvailable = source != nullptr;
  const bool micMuted = sourceAvailable && source->muted;
  const int micPct = sourceAvailable ? static_cast<int>(std::lround(std::max(0.0F, source->volume) * 100.0F)) : 0;

  std::vector<AudioDeviceOption> sourceOptions;
  if (m_audio != nullptr) {
    const auto& st = m_audio->state();
    sourceOptions.reserve(st.sources.size());
    for (const auto& node : st.sources) {
      if (node.available || node.id == st.defaultSourceId) {
        sourceOptions.push_back({
            .id = node.id,
            .label = audioDeviceLabel(node),
            .isDefault = node.id == st.defaultSourceId,
        });
      }
    }
  }

  if (m_micSourcePill != nullptr) {
    const std::string label = truncateUtf8(
        sourceAvailable ? audioDeviceLabel(*source) : i18n::tr("control-center.audio.input-device-prefix"), 20
    );
    m_micSourcePill->setText(label + (m_inputListOpen ? " ▴" : " ▾"));
    m_micSourcePill->setCustomPalette(makeCircularGlassPalette(m_inputListOpen, opacity, scale, m_config));
    m_micSourcePill->setEnabled(!sourceOptions.empty());
  }

  if (m_micMuteBtn != nullptr) {
    m_micMuteBtn->setGlyph(audioVolumeGlyph(sourceAvailable ? source->volume : 0.0F, micMuted, true));
    m_micMuteBtn->setCustomPalette(makeCircularGlassPalette(micMuted, opacity, scale, m_config));
    m_micMuteBtn->setEnabled(sourceAvailable);
  }

  const bool micHoldoff = (m_micSlider != nullptr && m_micSlider->dragging()) || now < m_micHoldoffUntil;
  if (!micHoldoff) {
    if (m_micPercent != nullptr) {
      m_micPercent->setText(sourceAvailable ? (micMuted ? "0%" : std::format("{}%", micPct)) : "--");
    }
    if (m_micSlider != nullptr) {
      m_micSlider->setEnabled(sourceAvailable);
      m_updatingMicSlider = true;
      m_micSlider->setValue(micMuted ? 0.0 : static_cast<double>(std::clamp(micPct, 0, 100)));
      m_updatingMicSlider = false;
    }
  }

  if (m_micSourceList != nullptr) {
    const bool showSources = m_inputListOpen && !sourceOptions.empty();
    if (showSources) {
      rebuildAudioDeviceList(m_micSourceList, sourceOptions, m_renderedSources, true);
    }
    if (m_micSourceList->visible() != showSources) {
      m_micSourceList->setVisible(showSources);
      m_micSourceList->setParticipatesInLayout(showSources);
      PanelManager::instance().requestLayout();
    }
  }
}

void HomeTab::syncShortcuts() {
  const float scale = contentScale();
  const float opacity = panelCardOpacity();
  for (auto& pad : m_shortcutPads) {
    if (pad.shortcut == nullptr) {
      continue;
    }
    const bool enabled = pad.shortcut->enabled();
    const bool on = enabled && pad.shortcut->isToggle() && pad.shortcut->active();

    if (pad.button != nullptr) {
      pad.button->setEnabled(enabled);
      pad.button->setCustomPalette(makeCircularGlassPalette(on, opacity, scale, m_config));
      pad.button->setSurfaceOpacity(1.0F);
    }
    if (pad.glyph != nullptr) {
      pad.glyph->setGlyph(pad.shortcut->displayIcon());
    }
    if (pad.label != nullptr) {
      pad.label->setText(pad.shortcut->displayLabel());
    }
  }
}

void HomeTab::syncPower() {
  // Battery badge
  if (m_upower != nullptr && m_upower->state().isPresent) {
    const auto& st = m_upower->state();
    const int pct = static_cast<int>(std::lround(std::clamp(st.percentage, 0.0, 100.0)));
    if (m_batteryPercent != nullptr) {
      m_batteryPercent->setText(std::format("{}%", pct));
    }
    if (m_batteryStatus != nullptr) {
      m_batteryStatus->setText(batteryStatusText(st));
    }
    if (m_batteryGlyph != nullptr) {
      m_batteryGlyph->setGlyph(batteryGlyphName(st.percentage, st.state, st.powerSupply));
      const bool low = pct <= 20 && st.state == BatteryState::Discharging;
      m_batteryGlyph->setColor(
          low ? fixedColorSpec(Color{0.96F, 0.36F, 0.36F, 1.0F}) : fixedColorSpec(Color{0.30F, 0.88F, 0.55F, 1.0F})
      );
      if (m_batteryBadge != nullptr) {
        m_batteryBadge->setFill(
            low ? fixedColorSpec(Color{0.96F, 0.36F, 0.36F, 0.22F}) : fixedColorSpec(Color{0.20F, 0.78F, 0.45F, 0.24F})
        );
        m_batteryBadge->setBorder(
            low ? fixedColorSpec(Color{0.96F, 0.36F, 0.36F, 0.45F}) : fixedColorSpec(Color{0.30F, 0.88F, 0.55F, 0.45F}),
            1.0F
        );
      }
    }
  } else {
    if (m_batteryPercent != nullptr) {
      m_batteryPercent->setText("AC");
    }
    if (m_batteryStatus != nullptr) {
      m_batteryStatus->setText(i18n::tr("control-center.home.battery.on-ac"));
    }
    if (m_batteryGlyph != nullptr) {
      m_batteryGlyph->setGlyph("plug");
    }
  }

  // Power profiles segmented pill
  const std::string activeProfile = m_powerProfiles != nullptr ? m_powerProfiles->activeProfile() : std::string{};
  const bool hasProfiles = m_powerProfiles != nullptr && !m_powerProfiles->profiles().empty();
  for (std::size_t i = 0; i < kProfileKeys.size(); ++i) {
    if (m_profileButtons[i] == nullptr) {
      continue;
    }
    const bool supported =
        hasProfiles && std::ranges::contains(m_powerProfiles->profiles(), std::string(kProfileKeys[i]));
    const bool active = activeProfile == kProfileKeys[i];
    m_profileButtons[i]->setEnabled(supported || m_powerProfiles != nullptr);
    m_profileButtons[i]->setCustomPalette(makeSegmentPillPalette(active, m_config));
  }
}

void HomeTab::syncSessionFooter(Renderer& renderer) {
  if (m_userNameLabel != nullptr) {
    m_userNameLabel->setText(sessionDisplayName());
  }

  if (m_userAvatar != nullptr && m_config != nullptr) {
    const std::string displayPath = shell::avatarDisplayPath(m_accounts, m_config->config());
    if (displayPath.empty()) {
      m_userAvatar->clear(renderer);
      m_userAvatar->setVisible(false);
      if (m_userAvatarFallback != nullptr) {
        m_userAvatarFallback->setVisible(true);
      }
    } else {
      warnOnOversizedAvatarSource(displayPath);
      const int avatarPx = std::max(1, static_cast<int>(std::round(m_userAvatar->width())));
      m_userAvatar->setSourceFile(renderer, displayPath, {.targetSize = avatarPx, .centerSquareCrop = true});
      const ImageLoadState st = m_userAvatar->loadState();
      const bool showAvatar = st == ImageLoadState::Loading || st == ImageLoadState::Ready;
      m_userAvatar->setVisible(showAvatar);
      if (m_userAvatarFallback != nullptr) {
        m_userAvatarFallback->setVisible(!showAvatar);
      }
    }
  }
}

void HomeTab::warnOnOversizedAvatarSource(const std::string& path) {
  if (path == m_sizeCheckedAvatarPath) {
    return;
  }
  m_sizeCheckedAvatarPath = path;

  std::error_code ec;
  const std::uintmax_t bytes = std::filesystem::file_size(path, ec);
  if (ec || bytes <= kAvatarSourceWarnBytes) {
    return;
  }
  kLog.warn(
      "avatar source '{}' is {} MiB; large images decode slowly, consider a smaller image", path,
      bytes / (1024ULL * 1024ULL)
  );
}
