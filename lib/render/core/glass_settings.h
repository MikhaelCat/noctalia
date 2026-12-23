#pragma once

// Process-wide optical parameters for the Apple iOS 26 Liquid Glass shader in RectProgram
// and shell surface styling. ConfigService syncs [shell.glass] here on load/reload, and
// Palette syncs lightTheme whenever the active theme polarity changes.
struct GlassSettings {
  float strength = 1.0F;         // overall optical rim, Fresnel and volume intensity (0 disables)
  float tint = 0.35F;            // adaptive legibility tint behind clear glass (~0.35 iOS default)
  float refraction = 1.0F;       // meniscus lens bending band and internal caustic concentration
  float bevel = 1.0F;            // physical meniscus bevel thickness multiplier (0.25 .. 2.0)
  float dispersion = 1.0F;       // three-wavelength RGB chromatic dispersion at grazing edges
  float specular = 1.0F;         // anisotropic Blinn-Phong specular rim & counter-reflection intensity
  bool adaptiveContrast = true;  // automatic light/dark polarity & contrast floor adaptation
  bool lightTheme = false;       // updated automatically from resolved theme polarity
  bool glassModeActive = false;  // true when shell.panel.transparency_mode == "glass"
  bool popups = true;            // context menus, dropdowns, tray menus and tooltips use Liquid Glass
  bool settingsWindow = true;    // Settings window uses Liquid Glass when glassModeActive
  float islandOpacity = 0.18F;        // floating bar glass island fill alpha (0.0 .. 1.0)
  float islandBorderOpacity = 0.09F;  // floating bar glass island border alpha (0.0 .. 1.0)
  float islandBorderWidth = 0.85F;    // floating bar glass island border width in px
  float islandRadius = 15.0F;         // floating bar glass island corner radius in px
};

inline GlassSettings& glassSettings() noexcept {
  static GlassSettings settings;
  return settings;
}
