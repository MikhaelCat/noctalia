#pragma once

#include "config/config_types.h"
#include "shell/control_center/control_center_services.h"
#include "shell/control_center/shortcut_services.h"
#include "shell/control_center/tab.h"
#include "ui/controls/scroll_view.h"

#include <array>
#include <chrono>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

class AccountsService;
class BluetoothService;
class BrightnessService;
class Button;
class ConfigService;
class Flex;
class GammaService;
class Glyph;
class GridView;
class HttpClient;
class Image;
class INetworkService;
class IpcService;
class Label;
class MprisService;
class NotificationManager;
class PipeWireService;
class PowerProfilesService;
class Shortcut;
class Slider;
class UPowerService;

namespace noctalia::theme {
  class ThemeService;
}

struct ShortcutPad {
  // Survives HomeTab::onClose(); UI pointers are nulled with the scene.
  std::unique_ptr<Shortcut> shortcut;
  Button* button = nullptr;
  Glyph* glyph = nullptr;
  Label* label = nullptr;
};

class HomeTab : public Tab {
public:
  explicit HomeTab(const ControlCenterServices& services);
  ~HomeTab() override;

  void setOnNavigateTab(std::function<void(std::string_view)> callback);
  bool dragging() const noexcept;
  float measureContentHeight(Renderer& renderer, float contentWidth) const;

  std::unique_ptr<Flex> create() override;
  std::unique_ptr<Flex> createHeaderActions() override;
  void setActive(bool active) override;
  void onClose() override;
  bool dismissTransientUi() override;

private:
  void doLayout(Renderer& renderer, float contentWidth, float bodyHeight) override;
  void doUpdate(Renderer& renderer) override;
  void onPanelCardOpacityChanged(float opacity) override;

  void navigateToTab(std::string_view key);
  void sync(Renderer& renderer);
  void syncConnectivity();
  void syncQuickStateCards();
  void syncMediaPlayer(Renderer& renderer);
  void syncBrightness();
  void syncAudio();
  void syncShortcuts();
  void syncPower();
  void syncSessionFooter(Renderer& renderer);
  void syncCardStyles();
  void warnOnOversizedAvatarSource(const std::string& path);

  INetworkService* m_network = nullptr;
  BluetoothService* m_bluetooth = nullptr;
  NotificationManager* m_notifications = nullptr;
  noctalia::theme::ThemeService* m_theme = nullptr;
  BrightnessService* m_brightness = nullptr;
  GammaService* m_nightLight = nullptr;
  PipeWireService* m_audio = nullptr;
  UPowerService* m_upower = nullptr;
  PowerProfilesService* m_powerProfiles = nullptr;
  ConfigService* m_config = nullptr;
  AccountsService* m_accounts = nullptr;
  IpcService* m_ipc = nullptr;
  MprisService* m_mpris = nullptr;
  HttpClient* m_httpClient = nullptr;
  ShortcutServices m_services;
  std::shared_ptr<int> m_aliveGuard = std::make_shared<int>(1);
  std::unordered_set<std::string> m_pendingArtDownloads;
  std::string m_lastArtUrl;
  float m_playerProgressRatio = 0.0F;

  std::function<void(std::string_view)> m_onNavigateTab;
  bool m_active = false;

  // Root & scroll
  Flex* m_rootLayout = nullptr;
  ScrollView* m_scrollView = nullptr;
  ScrollViewState m_scrollState{};
  Flex* m_cardsStack = nullptr;

  // Cards (for live opacity/theme restyling)
  Flex* m_connectivityCard = nullptr;
  Flex* m_focusCard = nullptr;
  Flex* m_themeCard = nullptr;
  Flex* m_playerCard = nullptr;
  Flex* m_brightnessCard = nullptr;
  Flex* m_audioCard = nullptr;
  Flex* m_shortcutsCard = nullptr;
  Flex* m_powerCard = nullptr;
  Flex* m_footerCard = nullptr;

  // Row 1 Left: Connectivity (Wi-Fi, Bluetooth)
  Button* m_wifiIconBtn = nullptr;
  Label* m_wifiStatus = nullptr;
  Button* m_btIconBtn = nullptr;
  Label* m_btStatus = nullptr;

  // Row 1 Right: Focus (DND) & Theme
  Flex* m_focusIconCircle = nullptr;
  Glyph* m_focusIconGlyph = nullptr;
  Label* m_focusStatus = nullptr;
  Flex* m_themeIconCircle = nullptr;
  Glyph* m_themeIconGlyph = nullptr;
  Label* m_themeStatus = nullptr;

  // Row 1.5: Studio Media Player tile (ccPlayerTile)
  Flex* m_playerArtFrame = nullptr;
  Glyph* m_playerArtFallback = nullptr;
  Image* m_playerArtImage = nullptr;
  Label* m_playerIdentityLabel = nullptr;
  Label* m_playerTitleLabel = nullptr;
  Label* m_playerArtistLabel = nullptr;
  Button* m_playerPrevBtn = nullptr;
  Button* m_playerPlayPauseBtn = nullptr;
  Button* m_playerNextBtn = nullptr;
  Flex* m_playerProgressRow = nullptr;
  Label* m_playerPosLabel = nullptr;
  Flex* m_playerProgressTrack = nullptr;
  Flex* m_playerProgressFill = nullptr;
  Label* m_playerLenLabel = nullptr;

  // Row 2: Brightness (Экран)
  Label* m_brightnessPercent = nullptr;
  Button* m_nightLightPill = nullptr;
  Slider* m_brightnessSlider = nullptr;
  bool m_updatingBrightnessSlider = false;
  std::chrono::steady_clock::time_point m_brightnessHoldoffUntil{};

  struct AudioDeviceOption {
    std::uint32_t id = 0;
    std::string label;
    bool isDefault = false;

    bool operator==(const AudioDeviceOption&) const = default;
  };

  void rebuildAudioDeviceList(
      Flex* container, const std::vector<AudioDeviceOption>& items, std::vector<AudioDeviceOption>& cache, bool isInput
  );

  // Row 3: Audio (Звук + Микрофон)
  Label* m_audioPercent = nullptr;
  Button* m_audioSinkPill = nullptr;
  Button* m_audioMuteBtn = nullptr;
  Slider* m_audioSlider = nullptr;
  Flex* m_audioSinkList = nullptr;
  bool m_outputListOpen = false;
  bool m_updatingAudioSlider = false;
  std::chrono::steady_clock::time_point m_audioHoldoffUntil{};
  std::vector<AudioDeviceOption> m_renderedSinks;

  Flex* m_audioDivider = nullptr;

  Label* m_micPercent = nullptr;
  Button* m_micSourcePill = nullptr;
  Button* m_micMuteBtn = nullptr;
  Slider* m_micSlider = nullptr;
  Flex* m_micSourceList = nullptr;
  bool m_inputListOpen = false;
  bool m_updatingMicSlider = false;
  std::chrono::steady_clock::time_point m_micHoldoffUntil{};
  std::vector<AudioDeviceOption> m_renderedSources;

  // Row 4: Quick Toggles 2x4 Grid
  GridView* m_shortcutsGrid = nullptr;
  std::vector<ShortcutPad> m_shortcutPads;
  PluginsConfig m_lastPlugins;

  // Row 5: Battery + Power Profile
  Flex* m_batteryBadge = nullptr;
  Glyph* m_batteryGlyph = nullptr;
  Label* m_batteryPercent = nullptr;
  Label* m_batteryStatus = nullptr;
  Flex* m_profilePill = nullptr;
  std::array<Button*, 3> m_profileButtons{};

  // Row 6: Session Footer
  Image* m_userAvatar = nullptr;
  Glyph* m_userAvatarFallback = nullptr;
  Label* m_userNameLabel = nullptr;
  std::array<Button*, 5> m_footerButtons{};
  std::string m_sizeCheckedAvatarPath;
};
