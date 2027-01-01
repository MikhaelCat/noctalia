#include "shell/control_center/control_center_panel.h"

#include "compositors/compositor_platform.h"
#include "config/config_service.h"
#include "core/deferred_call.h"
#include "core/input/keybind_matcher.h"
#include "dbus/mpris/mpris_service.h"
#include "i18n/i18n.h"
#include "notification/notification_manager.h"
#include "render/core/renderer.h"
#include "render/scene/input_area.h"
#include "render/scene/node.h"
#include "shell/control_center/tabs/screen_time_tab.h"
#include "shell/panel/panel_button_style.h"
#include "shell/panel/panel_manager.h"
#include "shell/panel/panel_surface_style.h"
#include "system/dependency_service.h"
#include "system/easyeffects_service.h"
#include "system/screen_time_service.h"
#include "ui/builders.h"
#include "ui/controls/scroll_view.h"
#include "ui/scroll_into_view.h"
#include "ui/style.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <memory>
#include <optional>
#include <string_view>

using namespace control_center;

namespace {

  constexpr auto kMprisRefreshMinInterval = std::chrono::milliseconds(750);
  // Full-height cards need room for rounded-rect AA before the tab viewport clips them.
  constexpr float kTabViewportClipInset = 1.0F;

  float tabContentHeight(float viewportHeight) {
    return std::max(1.0F, std::floor(viewportHeight - kTabViewportClipInset));
  }

  void applyHeaderGlassButtonStyle(Button& button, const ConfigService* config, float scale, float opacity) {
    panel_button_style::configureHeaderIconButton(button, scale);
    if (!shell::panel_surface::isGlassMode(config)) {
      return;
    }
    button.setRadius(999.0F);
    const bool darkGlass = !shell::panel_surface::isLightGlassTheme();
    const ColorSpec normalBg =
        darkGlass ? fixedColorSpec(Color{1.0F, 1.0F, 1.0F, 0.08F}) : shell::panel_surface::glassSubtleFill(opacity);
    const ColorSpec hoverBg =
        darkGlass ? fixedColorSpec(Color{1.0F, 1.0F, 1.0F, 0.16F}) : shell::panel_surface::glassHoverFill(opacity);
    const ColorSpec border = shell::panel_surface::specularRimColor(glassSettings().panelBorderOpacity);
    const ColorSpec hoverBorder = shell::panel_surface::hoverBorderColor(config);
    button.setCustomPalette(
        Button::ButtonPalette{
            .borderWidth = 1.0F,
            .normal = {.bg = normalBg, .border = border, .label = colorSpecFromRole(ColorRole::OnSurface)},
            .hover = {.bg = hoverBg, .border = hoverBorder, .label = colorSpecFromRole(ColorRole::OnSurface)},
            .pressed =
                {.bg = colorSpecFromRole(ColorRole::Primary, 0.28F),
                 .border = hoverBorder,
                 .label = colorSpecFromRole(ColorRole::OnSurface)},
            .disabled =
                {.bg = normalBg,
                 .border = clearColorSpec(),
                 .label = scaleAlpha(colorSpecFromRole(ColorRole::OnSurfaceVariant), 0.45F)},
            .selected = std::nullopt,
        }
    );
    button.setSurfaceOpacity(1.0F);
  }

} // namespace

bool ControlCenterPanel::isSidebarHiddenTab(TabId tab) noexcept {
  switch (tab) {
  case TabId::Monitor:
  case TabId::System:
  case TabId::Power:
  case TabId::Media:
  case TabId::Audio:
  case TabId::Calendar:
  case TabId::Weather:
    return true;
  default:
    return false;
  }
}

ControlCenterPanel::ControlCenterPanel(const ControlCenterServices& services) {
  m_hasPowerServices = services.upower != nullptr || services.powerProfiles != nullptr;
  WaylandConnection* wayland = services.platform != nullptr ? &services.platform->wayland() : nullptr;
  m_config = services.config;
  m_mpris = services.mpris;
  m_notificationManager = services.notifications;
  m_dependencies = services.dependencies;
  auto homeTab = std::make_unique<HomeTab>(services);
  homeTab->setOnNavigateTab([this](std::string_view key) {
    selectTab(tabFromContext(key), true);
    PanelManager::instance().refresh();
  });
  m_tabs[tabIndex(TabId::Home)] = std::move(homeTab);
  m_tabs[tabIndex(TabId::Media)] = std::make_unique<MediaTab>(
      services.mpris, services.httpClient, services.spectrum, services.config, wayland,
      PanelManager::instance().renderContext()
  );
  m_tabs[tabIndex(TabId::Audio)] = std::make_unique<AudioTab>(
      services.audio, services.easyEffects, services.mpris, services.config, wayland,
      PanelManager::instance().renderContext()
  );
  m_tabs[tabIndex(TabId::Weather)] = std::make_unique<WeatherTab>(services.weather, services.config);
  m_tabs[tabIndex(TabId::Calendar)] =
      std::make_unique<CalendarTab>(services.config, services.calendar, services.platform);
  m_tabs[tabIndex(TabId::Notifications)] =
      std::make_unique<NotificationsTab>(services.notifications, services.platform, services.config);
  m_tabs[tabIndex(TabId::Network)] =
      std::make_unique<NetworkTab>(services.network, services.networkSecrets, services.externalIp, services.modem);
  m_tabs[tabIndex(TabId::Bluetooth)] = std::make_unique<BluetoothTab>(services.bluetooth, services.bluetoothAgent);
  m_tabs[tabIndex(TabId::Monitor)] = std::make_unique<MonitorTab>(services.brightness, services.config);
  m_tabs[tabIndex(TabId::System)] = std::make_unique<SystemTab>(services.sysmon);
  m_tabs[tabIndex(TabId::ScreenTime)] = std::make_unique<ScreenTimeTab>(services.screenTime, services.config);
  m_tabs[tabIndex(TabId::Power)] = std::make_unique<PowerTab>(services.upower, services.powerProfiles);
  m_tabContainers.fill(nullptr);
  m_tabHeaderActions.fill(nullptr);
}

float ControlCenterPanel::preferredWidth() const {
  const float baseWidth = m_config != nullptr ? static_cast<float>(m_config->config().controlCenter.width)
                                              : static_cast<float>(ControlCenterConfig::kDefaultWidth);
  return baseWidth * m_contentScale;
}

PanelPlacement ControlCenterPanel::panelPlacement() const noexcept {
  return m_config != nullptr ? m_config->config().shell.panel.controlCenterPlacement : PanelPlacement::Floating;
}

std::string ControlCenterPanel::panelScreenPosition() const {
  return m_config != nullptr ? m_config->config().shell.panel.controlCenterPosition : "top_center";
}

bool ControlCenterPanel::dismissTransientUi() {
  const std::size_t activeIdx = tabIndex(m_activeTab);
  return m_tabs[activeIdx] != nullptr && m_tabs[activeIdx]->dismissTransientUi();
}

void ControlCenterPanel::create() {
  const float scale = contentScale();

  for (auto& tab : m_tabs) {
    tab->setContentScale(scale);
    tab->setPanelCardOpacity(panelCardOpacity());
  }

  auto rootLayout = ui::row({
      .out = &m_rootLayout,
      .align = FlexAlign::Stretch,
      .gap = Style::panelPadding * scale,
      .padding = 0.0F,
  });

  auto content = ui::column({
      .out = &m_content,
      .align = FlexAlign::Stretch,
      .gap = Style::spaceMd * scale,
      .clipChildren = true,
      .flexGrow = 4.0F,
  });

  auto dismissArea = ui::inputArea({});
  dismissArea->setParticipatesInLayout(false);
  dismissArea->setZIndex(-1);
  dismissArea->setFocusable(false);
  dismissArea->setTabStop(false);
  dismissArea->setOnPress([this](const InputArea::PointerData&) {
    const std::size_t activeIdx = tabIndex(m_activeTab);
    if (m_tabs[activeIdx] != nullptr && m_tabs[activeIdx]->dismissTransientUi()) {
      PanelManager::instance().refresh();
    }
  });
  m_contentDismissArea = static_cast<InputArea*>(content->addChild(std::move(dismissArea)));

  auto header = ui::row({
      .out = &m_contentHeader,
      .align = FlexAlign::Center,
      .justify = FlexJustify::SpaceBetween,
      .gap = Style::spaceSm * scale,
  });

  header->addChild(
      ui::button({
          .out = &m_backButton,
          .glyph = "arrow-left",
          .visible = false,
          .participatesInLayout = false,
          .onClick =
              [this] {
                selectTab(TabId::Home, true);
                PanelManager::instance().refresh();
              },
          .configure = [this, scale](
                           Button& button
                       ) { applyHeaderGlassButtonStyle(button, m_config, scale, panelCardOpacity()); },
      })
  );

  header->addChild(
      ui::label({
          .out = &m_contentTitle,
          .text = i18n::tr("control-center.tabs.home"),
          .fontSize = Style::fontSizeTitle * scale,
          .fontWeight = FontWeight::Bold,
          .color = colorSpecFromRole(ColorRole::Primary),
          .maxLines = 1,
          .ellipsize = TextEllipsize::End,
          .flexGrow = 1.0F,
      })
  );

  auto headerActions = ui::row({
      .out = &m_contentHeaderActions,
      .align = FlexAlign::Center,
      .gap = Style::spaceSm * scale,
  });

  for (std::size_t i = 0; i < kTabCount; ++i) {
    auto actions = m_tabs[i]->createHeaderActions();
    m_tabHeaderActions[i] = actions.get();
    if (actions != nullptr) {
      actions->setVisible(false);
      m_contentHeaderActions->addChild(std::move(actions));
    }
  }

  if (Style::closeButtonsEnabled()) {
    m_contentHeaderActions->addChild(
        ui::button({
            .out = &m_closeButton,
            .glyph = "close",
            .onClick = [] { PanelManager::instance().close(); },
            .configure = [this, scale](
                             Button& button
                         ) { applyHeaderGlassButtonStyle(button, m_config, scale, panelCardOpacity()); },
        })
    );
  }
  header->addChild(std::move(headerActions));

  content->addChild(std::move(header));

  auto bodies = ui::column({
      .out = &m_tabBodies,
      .align = FlexAlign::Stretch,
      .gap = 0.0F,
      .clipChildren = true,
      .flexGrow = 1.0F,
  });

  for (std::size_t i = 0; i < kTabCount; ++i) {
    auto container = m_tabs[i]->create();
    container->setFlexGrow(1.0F);
    container->setParticipatesInLayout(false);
    container->setVisible(false);
    m_tabContainers[i] = container.get();
    m_tabBodies->addChild(std::move(container));
  }

  content->addChild(std::move(bodies));
  rootLayout->addChild(std::move(content));
  setRoot(std::move(rootLayout));

  if (m_animations != nullptr) {
    root()->setAnimationManager(m_animations);
  }

  syncTabVisibility();
  m_firstOpenAfterCreate = true;
  selectTab(m_activeTab);
}

void ControlCenterPanel::onPanelCardOpacityChanged(float opacity) {
  for (auto& tab : m_tabs) {
    if (tab != nullptr) {
      // Nudge opacity so tabs always re-sync glass borders/radii/fills when live sliders change.
      tab->setPanelCardOpacity(opacity > 0.5F ? opacity - 0.001F : opacity + 0.001F);
      tab->setPanelCardOpacity(opacity);
    }
  }
  if (m_backButton != nullptr) {
    applyHeaderGlassButtonStyle(*m_backButton, m_config, contentScale(), opacity);
  }
  if (m_closeButton != nullptr) {
    applyHeaderGlassButtonStyle(*m_closeButton, m_config, contentScale(), opacity);
  }
}

void ControlCenterPanel::doLayout(Renderer& renderer, float width, float height) {
  if (m_rootLayout == nullptr || m_content == nullptr || m_tabBodies == nullptr) {
    return;
  }

  m_rootLayout->setSize(width, height);
  m_rootLayout->layout(renderer);

  const float contentInnerWidth =
      std::max(0.0F, m_content->width() - (m_content->paddingLeft() + m_content->paddingRight()));
  const float bodyWidth = m_tabBodies->width();
  const float bodyHeight = m_tabBodies->height();
  const float bodyContentHeight = tabContentHeight(bodyHeight);

  if (m_contentDismissArea != nullptr) {
    m_contentDismissArea->setPosition(0.0F, 0.0F);
    m_contentDismissArea->setFrameSize(m_content->width(), m_content->height());
  }

  if (m_contentHeader != nullptr && m_contentHeader->visible()) {
    m_contentHeader->setSize(contentInnerWidth, 0.0F);
  }

  if (m_contentTitle != nullptr && m_contentHeader != nullptr && m_contentHeader->visible()) {
    const float actionsWidth = m_contentHeaderActions != nullptr ? m_contentHeaderActions->width() : 0.0F;
    const float headerGap = m_contentHeader->gap();
    const float backWidth =
        (m_backButton != nullptr && m_backButton->visible()) ? (m_backButton->width() + headerGap) : 0.0F;
    const float titleWidth = std::max(0.0F, contentInnerWidth - actionsWidth - headerGap - backWidth);
    m_contentTitle->setMaxWidth(titleWidth);
    m_contentHeader->layout(renderer);
  }

  for (auto* container : m_tabContainers) {
    if (container != nullptr && container->visible()) {
      container->setSize(bodyWidth, bodyContentHeight);
    }
  }

  layoutTabContainers(bodyWidth, bodyHeight);

  const auto layoutTab = [this, bodyWidth, bodyContentHeight, &renderer](TabId tabId) {
    const std::size_t idx = tabIndex(tabId);
    if (m_tabs[idx] == nullptr || m_tabContainers[idx] == nullptr || !m_tabContainers[idx]->visible()) {
      return;
    }
    m_tabs[idx]->layout(renderer, bodyWidth, bodyContentHeight);
  };

  if (m_tabTransitionActive) {
    layoutTab(m_tabTransitionOutgoing);
  }
  layoutTab(m_activeTab);
}

void ControlCenterPanel::doUpdate(Renderer& renderer) {
  if (!isTabFeatureAvailable(m_activeTab) || (!m_activeTabForced && !isTabVisible(m_activeTab))) {
    selectTab(firstVisibleTab());
  } else {
    syncTabVisibility();
  }
  const std::size_t activeIdx = tabIndex(m_activeTab);
  if (m_tabs[activeIdx] != nullptr) {
    m_tabs[activeIdx]->update(renderer);
  }
}

void ControlCenterPanel::onFrameTick(float deltaMs, Renderer& renderer) {
  const std::size_t activeIdx = tabIndex(m_activeTab);
  if (m_tabs[activeIdx] != nullptr) {
    m_tabs[activeIdx]->onFrameTick(deltaMs, renderer);
  }
}

void ControlCenterPanel::onOpen(std::string_view context) {
  if (m_dependencies != nullptr) {
    m_dependencies->rescan();
  }
  const bool animateTabSwitch = !m_firstOpenAfterCreate;
  m_firstOpenAfterCreate = false;
  selectTab(tabFromContext(context), animateTabSwitch);
}

bool ControlCenterPanel::isContextActive(std::string_view context) const {
  return m_activeTab == tabFromContext(context);
}

bool ControlCenterPanel::handleGlobalKey(
    std::uint32_t sym, std::uint32_t modifiers, bool pressed, bool preedit, bool /*repeat*/
) {
  if (pressed && !preedit) {
    if (KeybindMatcher::matches(KeybindAction::CategoryPrevious, sym, modifiers)) {
      cycleVisibleTabs(-1);
      return true;
    }
    if (KeybindMatcher::matches(KeybindAction::CategoryNext, sym, modifiers)) {
      cycleVisibleTabs(1);
      return true;
    }
  }
  auto& tab = m_tabs[tabIndex(m_activeTab)];
  return tab != nullptr && tab->handleKey(sym, modifiers, pressed, preedit);
}

void ControlCenterPanel::onClose() {
  if (m_tabTransitionAnimId != 0 && m_animations != nullptr) {
    m_animations->cancel(m_tabTransitionAnimId);
    m_tabTransitionAnimId = 0;
  }
  m_tabTransitionActive = false;
  m_activeTab = TabId::Home;
  for (auto& tab : m_tabs) {
    tab->setActive(false);
    tab->onClose();
  }
  m_rootLayout = nullptr;
  m_content = nullptr;
  m_contentDismissArea = nullptr;
  m_contentHeader = nullptr;
  m_contentHeaderActions = nullptr;
  m_backButton = nullptr;
  m_contentTitle = nullptr;
  m_closeButton = nullptr;
  m_tabBodies = nullptr;
  m_tabContainers.fill(nullptr);
  m_tabHeaderActions.fill(nullptr);
  clearReleasedRoot();
}

bool ControlCenterPanel::deferExternalRefresh() const {
  if (m_activeTab == TabId::Audio) {
    const auto* audioTab = dynamic_cast<const AudioTab*>(m_tabs[tabIndex(TabId::Audio)].get());
    return audioTab != nullptr && audioTab->dragging();
  }
  if (m_activeTab == TabId::Home) {
    const auto* homeTab = dynamic_cast<const HomeTab*>(m_tabs[tabIndex(TabId::Home)].get());
    return homeTab != nullptr && homeTab->dragging();
  }
  return false;
}

bool ControlCenterPanel::deferPointerRelayout() const { return deferExternalRefresh(); }

bool ControlCenterPanel::isTabFeatureAvailable(TabId tab) const {
  if (m_config == nullptr) {
    switch (tab) {
    case TabId::Power:
      return m_hasPowerServices;
    default:
      return true;
    }
  }
  const auto& cfg = m_config->config();
  switch (tab) {
  case TabId::Weather:
    return cfg.weather.enabled;
  case TabId::System:
    return cfg.system.monitor.enabled;
  case TabId::Power:
    return m_hasPowerServices;
  default:
    return true;
  }
}

bool ControlCenterPanel::isTabVisible(TabId tab) const {
  if (isSidebarHiddenTab(tab) || !isTabFeatureAvailable(tab)) {
    return false;
  }
  // Home is always shown so the panel never opens to an empty surface.
  if (tab == TabId::Home || m_config == nullptr) {
    return true;
  }
  const auto& hidden = m_config->config().controlCenter.hiddenTabs;
  return !std::ranges::contains(hidden, tabKey(tab));
}

bool ControlCenterPanel::isTabShown(TabId tab) const {
  if (tab == m_activeTab && m_activeTabForced) {
    return isTabFeatureAvailable(tab);
  }
  return isTabVisible(tab);
}

std::vector<ControlCenterPanel::TabCatalogEntry> ControlCenterPanel::hideableTabCatalog() {
  std::vector<TabCatalogEntry> out;
  out.reserve(kTabCount - 1);
  for (const auto& meta : kTabs) {
    if (meta.id == TabId::Home || isSidebarHiddenTab(meta.id)) {
      continue;
    }
    out.push_back({.key = meta.key, .titleKey = meta.titleKey});
  }
  return out;
}

std::vector<ControlCenterPanel::LauncherTabEntry> ControlCenterPanel::visibleTabsForLauncher() const {
  std::vector<LauncherTabEntry> out;
  out.reserve(kTabCount - 1);
  for (const auto& meta : kTabs) {
    if (meta.id == TabId::Home || !isTabVisible(meta.id)) {
      continue;
    }
    out.push_back({.key = meta.key, .titleKey = meta.titleKey, .glyph = meta.glyph});
  }
  return out;
}

std::string_view ControlCenterPanel::tabKey(TabId tab) {
  for (const auto& meta : kTabs) {
    if (meta.id == tab) {
      return meta.key;
    }
  }
  return {};
}

ControlCenterPanel::TabId ControlCenterPanel::firstVisibleTab() const {
  for (const auto& meta : kTabs) {
    if (isTabVisible(meta.id)) {
      return meta.id;
    }
  }
  return TabId::Home;
}

void ControlCenterPanel::syncTabVisibility() {
  for (const auto& meta : kTabs) {
    const std::size_t idx = tabIndex(meta.id);
    const bool visible = isTabShown(meta.id);
    if (!visible) {
      if (m_tabContainers[idx] != nullptr) {
        m_tabContainers[idx]->setVisible(false);
      }
      if (m_tabHeaderActions[idx] != nullptr) {
        m_tabHeaderActions[idx]->setVisible(false);
      }
    }
  }
}

void ControlCenterPanel::updateTabChrome(TabId tab) {
  for (const auto& meta : kTabs) {
    const std::size_t idx = tabIndex(meta.id);
    const bool tabEnabled = isTabShown(meta.id);
    if (m_tabs[idx] != nullptr) {
      m_tabs[idx]->setActive(tabEnabled && meta.id == tab);
    }
    if (meta.id == tab && m_contentTitle != nullptr) {
      m_contentTitle->setText(i18n::tr(meta.titleKey));
    }
    if (m_tabHeaderActions[idx] != nullptr) {
      m_tabHeaderActions[idx]->setVisible(tabEnabled && meta.id == tab);
    }
  }

  const bool showHeader = tab != TabId::Home;
  if (m_contentHeader != nullptr) {
    m_contentHeader->setVisible(showHeader);
    m_contentHeader->setParticipatesInLayout(showHeader);
  }
  if (m_backButton != nullptr) {
    m_backButton->setVisible(showHeader);
    m_backButton->setParticipatesInLayout(showHeader);
  }
  if (m_contentTitle != nullptr) {
    m_contentTitle->setVisible(showHeader);
  }
  if (m_contentHeaderActions != nullptr) {
    m_contentHeaderActions->setVisible(showHeader);
  }
}

void ControlCenterPanel::applyTabContainerVisibility(TabId activeTab) {
  for (const auto& meta : kTabs) {
    const std::size_t idx = tabIndex(meta.id);
    const bool tabEnabled = isTabShown(meta.id);
    if (m_tabContainers[idx] != nullptr) {
      m_tabContainers[idx]->setVisible(tabEnabled && meta.id == activeTab);
    }
  }
}

void ControlCenterPanel::layoutTabContainers(float bodyWidth, float bodyHeight) {
  const float travel = bodyHeight > 0.0F ? bodyHeight : 0.0F;
  const float contentHeight = tabContentHeight(bodyHeight);
  for (std::size_t i = 0; i < kTabCount; ++i) {
    auto* container = m_tabContainers[i];
    if (container == nullptr || !container->visible()) {
      continue;
    }

    container->setSize(bodyWidth, contentHeight);

    float offsetY = 0.0F;
    float opacity = 1.0F;
    const auto tabId = static_cast<TabId>(i);
    if (m_tabTransitionActive && travel > 0.0F) {
      const auto direction = static_cast<float>(m_tabTransitionDirection);
      if (tabId == m_tabTransitionOutgoing) {
        offsetY = -direction * travel * m_tabTransitionProgress;
        opacity = 1.0F - 0.3F * m_tabTransitionProgress;
      } else if (tabId == m_activeTab) {
        offsetY = direction * travel * (1.0F - m_tabTransitionProgress);
        opacity = 0.7F + 0.3F * m_tabTransitionProgress;
      }
    }

    container->setPosition(0.0F, offsetY);
    container->setOpacity(opacity);
    if (m_tabTransitionActive) {
      container->setZIndex(tabId == m_activeTab ? 1 : 0);
    } else {
      container->setZIndex(0);
    }
  }
}

void ControlCenterPanel::resetTabContainerTransforms() {
  for (auto* container : m_tabContainers) {
    if (container == nullptr) {
      continue;
    }
    container->setPosition(0.0F, 0.0F);
    container->setOpacity(1.0F);
    container->setZIndex(0);
  }
}

int ControlCenterPanel::visibleTabOrdinal(TabId tab) const {
  int ordinal = 0;
  for (const auto& meta : kTabs) {
    if (!isTabShown(meta.id)) {
      continue;
    }
    if (meta.id == tab) {
      return ordinal;
    }
    ++ordinal;
  }
  return 0;
}

void ControlCenterPanel::applyTabTransitionLayout() {
  if (m_tabBodies == nullptr) {
    return;
  }
  layoutTabContainers(m_tabBodies->width(), m_tabBodies->height());
}

void ControlCenterPanel::startTabTransition(TabId from, TabId to) {
  if (m_animations == nullptr || m_tabBodies == nullptr) {
    applyTabContainerVisibility(to);
    resetTabContainerTransforms();
    return;
  }

  m_tabTransitionActive = true;
  m_tabTransitionOutgoing = from;
  m_tabTransitionProgress = 0.0F;

  const int fromOrdinal = visibleTabOrdinal(from);
  const int toOrdinal = visibleTabOrdinal(to);
  m_tabTransitionDirection = toOrdinal >= fromOrdinal ? 1 : -1;

  for (const auto& meta : kTabs) {
    const std::size_t idx = tabIndex(meta.id);
    if (m_tabContainers[idx] == nullptr) {
      continue;
    }
    const bool show = (meta.id == from || meta.id == to) && isTabFeatureAvailable(meta.id);
    m_tabContainers[idx]->setVisible(show);
  }

  applyTabTransitionLayout();
  PanelManager::instance().requestLayout();
  PanelManager::instance().requestRedraw();
  PanelManager::instance().requestFrameTick();

  m_tabTransitionAnimId = m_animations->animate(
      0.0F, 1.0F, static_cast<float>(Style::animNormal), Easing::EaseOutCubic,
      [this](float progress) {
        m_tabTransitionProgress = progress;
        applyTabTransitionLayout();
        PanelManager::instance().requestRedraw();
      },
      [this] {
        m_tabTransitionAnimId = 0;
        finishTabTransition();
        PanelManager::instance().requestLayout();
        PanelManager::instance().requestRedraw();
      },
      m_tabBodies
  );
}

void ControlCenterPanel::finishTabTransition() {
  m_tabTransitionActive = false;
  resetTabContainerTransforms();
  applyTabContainerVisibility(m_activeTab);
}

void ControlCenterPanel::selectAdjacentVisibleTab(int direction) {
  if (direction == 0) {
    return;
  }

  const int activeOrdinal = visibleTabOrdinal(m_activeTab);
  const int targetOrdinal = activeOrdinal + direction;

  int ordinal = 0;
  for (const auto& meta : kTabs) {
    if (!isTabShown(meta.id)) {
      continue;
    }
    if (ordinal == targetOrdinal) {
      if (meta.id != m_activeTab) {
        selectTab(meta.id, true);
        PanelManager::instance().refresh();
      }
      return;
    }
    ++ordinal;
  }
}

void ControlCenterPanel::cycleVisibleTabs(int direction) {
  int visibleCount = 0;
  for (const auto& meta : kTabs) {
    if (isTabShown(meta.id)) {
      ++visibleCount;
    }
  }
  if (direction == 0 || visibleCount <= 1) {
    return;
  }

  const int activeOrdinal = visibleTabOrdinal(m_activeTab);
  int targetOrdinal = (activeOrdinal + direction) % visibleCount;
  if (targetOrdinal < 0) {
    targetOrdinal += visibleCount;
  }
  selectAdjacentVisibleTab(targetOrdinal - activeOrdinal);
}

void ControlCenterPanel::selectTab(TabId tab, bool animated) {
  if (!isTabFeatureAvailable(tab)) {
    tab = firstVisibleTab();
  }
  m_activeTabForced = !isTabVisible(tab);

  const TabId previousTab = m_activeTab;
  const bool tabChanged = tab != previousTab;

  if (m_tabTransitionAnimId != 0 && m_animations != nullptr) {
    m_animations->cancel(m_tabTransitionAnimId);
    m_tabTransitionAnimId = 0;
    finishTabTransition();
  }

  m_activeTab = tab;
  if (tab == TabId::Notifications && m_notificationManager != nullptr) {
    m_notificationManager->markNotificationHistorySeen();
  }

  updateTabChrome(tab);

  if (tabChanged && animated && m_animations != nullptr && m_tabBodies != nullptr) {
    startTabTransition(previousTab, tab);
  } else {
    m_tabTransitionActive = false;
    applyTabContainerVisibility(tab);
    resetTabContainerTransforms();
  }

  scheduleMprisRefreshFor(tab);
}

void ControlCenterPanel::scheduleMprisRefreshFor(TabId tab) {
  if (m_mpris == nullptr || m_mprisRefreshScheduled || (tab != TabId::Home && tab != TabId::Media)) {
    return;
  }

  const auto now = std::chrono::steady_clock::now();
  if (m_lastMprisRefreshAt.time_since_epoch().count() != 0 && now - m_lastMprisRefreshAt < kMprisRefreshMinInterval) {
    return;
  }

  m_lastMprisRefreshAt = now;
  m_mprisRefreshScheduled = true;
  DeferredCall::callLater([this] {
    m_mprisRefreshScheduled = false;
    if (m_mpris == nullptr || !PanelManager::instance().isOpenPanel("control-center")) {
      return;
    }
    m_mpris->refreshPlayers();
    PanelManager::instance().requestUpdateOnly();
    PanelManager::instance().requestRedraw();
  });
}

ControlCenterPanel::TabId ControlCenterPanel::tabFromContext(std::string_view context) const {
  for (const auto& tab : kTabs) {
    if (context == tab.key) {
      return tab.id;
    }
  }
  return TabId::Home;
}

std::size_t ControlCenterPanel::tabIndex(TabId id) { return static_cast<std::size_t>(id); }

float ControlCenterPanel::measureContentHeight(Renderer& renderer, float contentWidth) {
  if (m_activeTab == TabId::Home && !m_tabTransitionActive) {
    if (const auto* homeTab = dynamic_cast<const HomeTab*>(m_tabs[tabIndex(TabId::Home)].get()); homeTab != nullptr) {
      const float homeHeight = homeTab->measureContentHeight(renderer, contentWidth);
      if (homeHeight > 0.0F) {
        return homeHeight + kTabViewportClipInset;
      }
    }
  }
  const float padding = hasDecoration() ? contentScale() * Style::panelPadding : 0.0F;
  return std::max(1.0F, preferredHeight() - padding * 2.0F);
}

void ControlCenterPanel::scrollFocusedInputIntoView(InputArea* area) {
  if (area == nullptr) {
    return;
  }

  if (ScrollView* scrollView = findEnclosingScrollView(area)) {
    scrollNodeIntoScrollView(*scrollView, nullptr, *area, Style::spaceMd * contentScale());
    PanelManager::instance().requestLayout();
  }
}
