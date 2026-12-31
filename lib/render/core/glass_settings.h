#pragma once

#include <cstdint>
#include <functional>
#include <utility>
#include <vector>

// Process-wide optical parameters for the Apple iOS 26 Liquid Glass shader in RectProgram
// and shell surface styling. ConfigService syncs [shell.glass] here on load/reload, and
// Palette syncs lightTheme whenever the active theme polarity changes.
struct GlassSettings {
  float strength = 1.0F;             // overall optical rim, Fresnel and volume intensity (0 disables)
  float tint = 0.20F;                // adaptive legibility tint behind clear glass (~0.20 crystal clear)
  float refraction = 1.0F;           // meniscus lens bending band and internal caustic concentration
  float bevel = 1.0F;                // physical meniscus bevel thickness multiplier (0.25 .. 2.0)
  float dispersion = 1.0F;           // three-wavelength RGB chromatic dispersion at grazing edges
  float specular = 1.0F;             // anisotropic Blinn-Phong specular rim & counter-reflection intensity
  bool adaptiveContrast = true;      // automatic light/dark polarity & contrast floor adaptation
  bool lightTheme = false;           // updated automatically from resolved theme polarity
  bool glassModeActive = false;      // true when shell.panel.transparency_mode == "glass"
  bool dock = true;                  // dock uses clear Liquid Glass when glassModeActive
  bool notifications = true;         // notification toasts use Liquid Glass when glassModeActive
  bool osd = true;                   // OSD overlays use Liquid Glass when glassModeActive
  bool popups = true;                // context menus, dropdowns, tray menus and tooltips use Liquid Glass
  bool settingsWindow = true;        // Settings window uses Liquid Glass when glassModeActive
  float islandOpacity = 0.14F;       // floating bar glass island fill alpha (0.0 .. 1.0)
  float islandBorderOpacity = 0.11F; // floating bar glass island border alpha (0.0 .. 1.0)
  float islandBorderWidth = 0.85F;   // floating bar glass island border width in px
  float islandRadius = 15.0F;        // floating bar glass island corner radius in px
  float panelCardOpacity = 0.15F;    // translucency of cards, inputs & rows inside glass panels (0.0 .. 1.0)
  float panelBorderOpacity = 0.20F;  // crisp 1px specular border highlight alpha on glass panels/cards (0.0 .. 1.0)
  float panelBorderWidth = 1.0F;     // glass panel border stroke width in px (0.0 .. 4.0)
  float panelRadius = 18.0F;         // floating glass panel corner radius in px (0.0 .. 36.0)

  bool operator==(const GlassSettings&) const = default;
};

inline GlassSettings& glassSettings() noexcept {
  static GlassSettings settings;
  return settings;
}

using GlassSettingsListenerId = std::uint64_t;

inline std::vector<std::pair<GlassSettingsListenerId, std::function<void()>>>& glassSettingsListeners() {
  static std::vector<std::pair<GlassSettingsListenerId, std::function<void()>>> listeners;
  return listeners;
}

inline GlassSettingsListenerId addGlassSettingsListener(std::function<void()> callback) {
  static GlassSettingsListenerId nextId = 1;
  const GlassSettingsListenerId id = nextId++;
  glassSettingsListeners().emplace_back(id, std::move(callback));
  return id;
}

inline void removeGlassSettingsListener(GlassSettingsListenerId id) {
  auto& listeners = glassSettingsListeners();
  std::erase_if(listeners, [id](const auto& entry) { return entry.first == id; });
}

inline void notifyGlassSettingsChanged() {
  const auto snapshot = glassSettingsListeners();
  for (const auto& [id, cb] : snapshot) {
    if (cb) {
      cb();
    }
  }
}
