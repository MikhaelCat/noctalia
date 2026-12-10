#include "shell/wayland/background_effect_globals.h"

#include "ext-background-effect-v1-client-protocol.h"
#include "wayland/surface.h"
#include "wayland/wayland_connection.h"

#include <algorithm>

namespace {

  constexpr std::uint32_t kExtBackgroundEffectManagerVersion = 1;
  // REMOVEME(wayland-protocols-1.45): Use the generated mask after requiring wayland-protocols >= 1.46;
  // version 1.45 generates zero for blur although the corrected v1 wire mask is 1.
  constexpr std::uint32_t kExtBackgroundEffectBlurCapabilityMask = 1U;

  void handleCapabilities(void* data, ext_background_effect_manager_v1* /*manager*/, std::uint32_t capabilities) {
    static_cast<BackgroundEffectGlobals*>(data)->onCapabilities(capabilities);
  }

  const ext_background_effect_manager_v1_listener kListener = {
      .capabilities = &handleCapabilities,
  };

} // namespace

BackgroundEffectGlobals::BackgroundEffectGlobals(WaylandConnection& connection) : m_connection(connection) {
  m_connection.setSurfaceBlurCallbacks(
      [this](wl_surface* surface, const std::vector<InputRect>& rects) { setSurfaceBlurRegion(surface, rects); },
      [this](wl_surface* surface) { forgetSurface(surface); }
  );
}

BackgroundEffectGlobals::~BackgroundEffectGlobals() {
  m_connection.setSurfaceBlurCallbacks(nullptr, nullptr);
  destroyAllSurfaceEffects();
}

void BackgroundEffectGlobals::onGlobal(
    wl_registry* registry, std::uint32_t name, std::string_view interface, std::uint32_t version
) {
  if (interface == ext_background_effect_manager_v1_interface.name) {
    const auto bindVersion = std::min(version, kExtBackgroundEffectManagerVersion);
    m_manager = static_cast<ext_background_effect_manager_v1*>(
        wl_registry_bind(registry, name, &ext_background_effect_manager_v1_interface, bindVersion)
    );
    ext_background_effect_manager_v1_add_listener(m_manager, &kListener, this);
  }
}

void BackgroundEffectGlobals::destroyAllSurfaceEffects() {
  for (auto& [surf, effect] : m_surfaceEffects) {
    (void)surf;
    if (effect != nullptr) {
      ext_background_effect_surface_v1_destroy(effect);
    }
  }
  m_surfaceEffects.clear();
}

void BackgroundEffectGlobals::releaseGlobals() {
  destroyAllSurfaceEffects();
  if (m_manager != nullptr) {
    ext_background_effect_manager_v1_destroy(m_manager);
    m_manager = nullptr;
    m_blurSupported = false;
  }
}

void BackgroundEffectGlobals::onCapabilities(std::uint32_t capabilities) noexcept {
  m_blurSupported = (capabilities & kExtBackgroundEffectBlurCapabilityMask) != 0U;
}

void BackgroundEffectGlobals::setSurfaceBlurRegion(wl_surface* surface, const std::vector<InputRect>& rects) {
  if (surface == nullptr || m_manager == nullptr || !m_blurSupported) {
    return;
  }
  auto* compositor = m_connection.compositor();
  if (compositor == nullptr) {
    return;
  }

  ext_background_effect_surface_v1* effect = nullptr;
  auto it = m_surfaceEffects.find(surface);
  if (it != m_surfaceEffects.end()) {
    effect = it->second;
  } else {
    effect = ext_background_effect_manager_v1_get_background_effect(m_manager, surface);
    if (effect == nullptr) {
      return;
    }
    m_surfaceEffects.emplace(surface, effect);
  }

  wl_region* region = wl_compositor_create_region(compositor);
  if (region == nullptr) {
    return;
  }
  for (const auto& r : rects) {
    if (r.width > 0 && r.height > 0) {
      wl_region_add(region, r.x, r.y, r.width, r.height);
    }
  }
  ext_background_effect_surface_v1_set_blur_region(effect, region);
  wl_region_destroy(region);
}

void BackgroundEffectGlobals::forgetSurface(wl_surface* surface) {
  auto it = m_surfaceEffects.find(surface);
  if (it == m_surfaceEffects.end()) {
    return;
  }
  if (it->second != nullptr) {
    ext_background_effect_surface_v1_destroy(it->second);
  }
  m_surfaceEffects.erase(it);
}
