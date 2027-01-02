#include "shell/backdrop/backdrop_surface.h"

#include "render/backend/render_backend.h"
#include "render/render_target.h"
#include "wayland/wayland_connection.h"

#include <algorithm>
#include <stdexcept>
#include <wayland-client-protocol.h>

BackdropSurface::~BackdropSurface() {
  if (m_targetFramebuffer != nullptr) {
    m_wallpaperRenderer.makeCurrent();
    m_targetFramebuffer.reset();
  }
}

bool BackdropSurface::createWlSurface() {
  m_surface = wl_compositor_create_surface(m_connection.compositor());
  if (m_surface == nullptr) {
    return false;
  }

  initializeSurfaceScaleProtocol();

  if (m_shared == nullptr) {
    throw std::runtime_error("BackdropSurface requires a GlSharedContext");
  }
  m_wallpaperRenderer.bind(*m_shared, m_surface);
  if (auto* target = m_wallpaperRenderer.renderTarget(); target != nullptr) {
    target->setBeforePresent([this](std::uint32_t bufferWidth, std::uint32_t bufferHeight) {
      applyViewportSource(bufferWidth, bufferHeight);
    });
    target->setPresentFailed([this] { clearViewportSource(); });
  }
  return true;
}

void BackdropSurface::onConfigure(std::uint32_t width, std::uint32_t height) {
  const auto bw = bufferWidthFor(width);
  const auto bh = bufferHeightFor(height);

  m_bufW = bw;
  m_bufH = bh;

  m_wallpaperRenderer.resize(bw, bh, width, height);
  m_contentDirty = true;

  Surface::onConfigure(width, height);
}

void BackdropSurface::onScaleChanged() {
  if (width() == 0 || height() == 0) {
    return;
  }
  onConfigure(width(), height());
}

void BackdropSurface::render() {
  auto* backend = m_wallpaperRenderer.backend();
  if (m_surface == nullptr || backend == nullptr || !m_contentDirty || m_bufW == 0 || m_bufH == 0) {
    return;
  }

  m_wallpaperRenderer.makeCurrent();
  const bool blurActive = m_blurIntensity > 0.0F;
  const std::uint32_t targetW = blurActive ? std::max<std::uint32_t>(1U, (m_bufW + 3U) / 4U) : m_bufW;
  const std::uint32_t targetH = blurActive ? std::max<std::uint32_t>(1U, (m_bufH + 3U) / 4U) : m_bufH;
  const float radiusScale = blurActive ? static_cast<float>(targetW) / static_cast<float>(m_bufW) : 1.0F;
  static constexpr int kBlurRounds = 3;
  const auto options = BackdropPostProcessOptions{
      .blurRadius = m_blurIntensity * 40.0F * radiusScale,
      .blurRounds = blurActive ? kBlurRounds : 0,
      .tintColor = rgba(m_tintR, m_tintG, m_tintB, 1.0F),
      .tintIntensity = m_tintIntensity,
  };

  if (m_targetFramebuffer == nullptr
      || !m_targetFramebuffer->valid()
      || m_targetFramebuffer->width() != targetW
      || m_targetFramebuffer->height() != targetH) {
    m_targetFramebuffer = m_wallpaperRenderer.createFramebuffer(targetW, targetH);
  }
  if (m_targetFramebuffer == nullptr || !m_targetFramebuffer->valid()) {
    return;
  }
  m_wallpaperRenderer.renderBackdropContent(*m_targetFramebuffer, options);
  m_contentDirty = false;

  requestFrame();
  m_wallpaperRenderer.presentTexture(m_targetFramebuffer->colorTexture());
}

void BackdropSurface::setBlurIntensity(float v) noexcept {
  if (m_blurIntensity == v) {
    return;
  }
  m_blurIntensity = v;
  m_contentDirty = true;
}

void BackdropSurface::setTintIntensity(float v) noexcept {
  if (m_tintIntensity == v) {
    return;
  }
  m_tintIntensity = v;
  m_contentDirty = true;
}

void BackdropSurface::setTintColor(float r, float g, float b) noexcept {
  if (m_tintR == r && m_tintG == g && m_tintB == b) {
    return;
  }
  m_tintR = r;
  m_tintG = g;
  m_tintB = b;
  m_contentDirty = true;
}

void BackdropSurface::setWallpaperState(TextureId tex, float imgW, float imgH, WallpaperFillMode fillMode) {
  m_wallpaperRenderer.setTransitionState(
      tex, {}, imgW, imgH, 0.0F, 0.0F, 0.0F, WallpaperTransition::Fade, fillMode, TransitionParams{}
  );
  m_contentDirty = true;
}

void BackdropSurface::onGpuResourcesInvalidated() {
  m_targetFramebuffer.reset();
  m_wallpaperRenderer.invalidateGpuResources();
  m_contentDirty = true;
  requestRedraw();
}

void BackdropSurface::prepareForGraphicsReset() noexcept {
  if (m_targetFramebuffer != nullptr) {
    m_targetFramebuffer->abandon();
    m_targetFramebuffer.reset();
  }
  m_wallpaperRenderer.prepareForGraphicsReset();
}

void BackdropSurface::restoreAfterGraphicsReset() {
  if (m_shared == nullptr) {
    throw std::runtime_error("BackdropSurface requires a GlSharedContext");
  }
  m_wallpaperRenderer.restoreAfterGraphicsReset(*m_shared);
  m_contentDirty = true;
}

void BackdropSurface::finishGraphicsResetRecovery() noexcept { m_wallpaperRenderer.finishGraphicsResetRecovery(); }
