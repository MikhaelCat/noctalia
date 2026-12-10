#pragma once

#include "wayland/wayland_extension.h"

#include <unordered_map>
#include <vector>

class WaylandConnection;
struct InputRect;
struct wl_surface;
struct ext_background_effect_manager_v1;
struct ext_background_effect_surface_v1;

// Binds ext_background_effect_manager_v1 for compositor blur and Liquid Glass behind shell surfaces and popups.
class BackgroundEffectGlobals final : public WaylandExtension {
public:
  explicit BackgroundEffectGlobals(WaylandConnection& connection);
  ~BackgroundEffectGlobals() override;

  void onGlobal(wl_registry* registry, std::uint32_t name, std::string_view interface, std::uint32_t version) override;
  void releaseGlobals() override;

  ext_background_effect_manager_v1* manager() const noexcept { return m_manager; }
  // True once the compositor advertised the blur capability.
  bool hasBlur() const noexcept { return m_blurSupported; }

  void onCapabilities(std::uint32_t capabilities) noexcept;
  void setSurfaceBlurRegion(wl_surface* surface, const std::vector<InputRect>& rects);
  void forgetSurface(wl_surface* surface);

private:
  void destroyAllSurfaceEffects();

  WaylandConnection& m_connection;
  ext_background_effect_manager_v1* m_manager = nullptr;
  bool m_blurSupported = false;
  std::unordered_map<wl_surface*, ext_background_effect_surface_v1*> m_surfaceEffects;
};
