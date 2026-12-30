#pragma once

#include "shell/control_center/tab.h"
#include "shell/panel/panel.h"
#include "ui/controls/flex.h"

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <utility>

class TabHostPanel : public Panel {
public:
  TabHostPanel(std::unique_ptr<Tab> tab, float width, float height)
      : m_tab(std::move(tab)), m_width(width), m_height(height) {}

  void create() override {
    if (m_tab == nullptr) {
      return;
    }
    m_tab->setContentScale(contentScale());
    m_tab->setPanelCardOpacity(panelCardOpacity());
    auto tabRoot = m_tab->create();
    if (tabRoot != nullptr) {
      tabRoot->setFlexGrow(1.0F);
      m_tabRoot = tabRoot.get();
      setRoot(std::move(tabRoot));
      if (m_animations != nullptr && root() != nullptr) {
        root()->setAnimationManager(m_animations);
      }
    }
  }

  void onOpen(std::string_view /*context*/) override {
    if (m_tab != nullptr) {
      m_tab->setActive(true);
    }
  }

  void onClose() override {
    if (m_tab != nullptr) {
      m_tab->setActive(false);
      m_tab->onClose();
    }
    m_tabRoot = nullptr;
    clearReleasedRoot();
  }

  void onFrameTick(float deltaMs, Renderer& renderer) override {
    if (m_tab != nullptr) {
      m_tab->onFrameTick(deltaMs, renderer);
    }
  }

  bool dismissTransientUi() override { return m_tab != nullptr && m_tab->dismissTransientUi(); }

  bool handleGlobalKey(
      std::uint32_t sym, std::uint32_t modifiers, bool pressed, bool preedit, bool /*repeat*/
  ) override {
    return m_tab != nullptr && m_tab->handleKey(sym, modifiers, pressed, preedit);
  }

  float preferredWidth() const override { return scaled(m_width); }
  float preferredHeight() const override { return scaled(m_height); }
  PanelPlacement panelPlacement() const noexcept override { return PanelPlacement::Floating; }
  std::string panelScreenPosition() const override { return "top_center"; }
  LayerShellKeyboard keyboardMode() const override { return LayerShellKeyboard::Exclusive; }
  bool dismissOnOutsideClick() const override { return true; }
  bool hasDecoration() const override { return true; }

protected:
  void onPanelCardOpacityChanged(float opacity) override {
    if (m_tab != nullptr) {
      // Nudge opacity so tabs always re-sync glass borders/radii/fills when live sliders change.
      m_tab->setPanelCardOpacity(opacity > 0.5F ? opacity - 0.001F : opacity + 0.001F);
      m_tab->setPanelCardOpacity(opacity);
    }
  }

  void doLayout(Renderer& renderer, float width, float height) override {
    if (m_tabRoot != nullptr) {
      m_tabRoot->setSize(width, height);
    }
    if (m_tab != nullptr) {
      m_tab->layout(renderer, width, height);
    }
  }

  void doUpdate(Renderer& renderer) override {
    if (m_tab != nullptr) {
      m_tab->update(renderer);
    }
  }

private:
  std::unique_ptr<Tab> m_tab;
  Flex* m_tabRoot = nullptr;
  float m_width = 0.0F;
  float m_height = 0.0F;
};
