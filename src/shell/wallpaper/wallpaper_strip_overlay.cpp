#include "shell/wallpaper/wallpaper_strip_overlay.h"

#include "config/config_service.h"
#include "config/config_types.h"
#include "core/deferred_call.h"
#include "render/core/glass_settings.h"
#include "render/core/renderer.h"
#include "render/render_context.h"
#include "render/scene/node.h"
#include "shell/panel/panel_surface_style.h"
#include "ui/controls/box.h"
#include "ui/controls/glyph.h"
#include "ui/controls/image.h"
#include "ui/palette.h"
#include "ui/surface_shadow.h"
#include "wayland/wayland_connection.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <sys/stat.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vector>

namespace {

  // Exact proportions from the Vitrum "Наклон" (Skewed Accordion) reference video:
  // Center active card is full 16:9 (406 x 228), flanked on left & right by 5 narrow
  // skewed vertical parallelogram slices (52 x 228) that expand smoothly like an accordion.
  constexpr float kBaseExpandedW = 406.0F;
  constexpr float kBaseCollapsedW = 52.0F;
  constexpr float kBaseCardH = 228.0F;
  constexpr float kBaseCardGap = 4.5F;
  constexpr float kBaseCardRadius = 6.0F;
  constexpr float kCardShearX = -0.088F; // ~-5 deg parallelogram slant (top right, bottom left)

  constexpr float kBaseStagePadX = 14.0F;
  constexpr float kBaseStagePadY = 10.0F;
  constexpr float kBaseStageRadius = 18.0F;
  constexpr float kShadowPad = 26.0F;
  constexpr float kBottomMargin = 42.0F;

  constexpr int kSideSlats = 5;
  constexpr int kInstantiateRadius = 8;
  constexpr int kPrewarmRadius = 18;
  constexpr std::size_t kThumbWorkerCount = 4;

  // Note: animate() scales by global shell.animation.speed, while animateTimer() uses real wall-clock ms.
  constexpr float kScrollDurationMs = 190.0F;
  constexpr float kFadeInDurationMs = 175.0F;
  constexpr float kFadeOutDurationMs = 195.0F;
  constexpr float kHideDelayMs = 380.0F;

  float hermite01(float x) noexcept {
    const float t = std::clamp(x, 0.0F, 1.0F);
    return t * t * (3.0F - 2.0F * t);
  }

  float smoothstepRange(float edge0, float edge1, float x) noexcept {
    if (edge1 <= edge0) {
      return x >= edge1 ? 1.0F : 0.0F;
    }
    return hermite01((x - edge0) / (edge1 - edge0));
  }

  int wrapIndex(int idx, int total) noexcept {
    if (total <= 0) {
      return 0;
    }
    const int r = idx % total;
    return r < 0 ? (r + total) : r;
  }

  bool isVideoFile(const std::string& path) {
    auto ext = std::filesystem::path(path).extension().string();
    std::ranges::transform(ext, ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return ext == ".mp4" || ext == ".webm" || ext == ".mkv" || ext == ".mov" || ext == ".avi";
  }

  std::string fnv1aThumbFilename(const std::string& path, std::uint64_t salt = 0) {
    std::uint64_t h = 0xcbf29ce484222325ULL;
    for (char ch : path) {
      const auto c = static_cast<unsigned char>(ch);
      h ^= static_cast<std::uint64_t>(c);
      h *= 0x100000001b3ULL;
    }
    h ^= salt;
    h *= 0x100000001b3ULL;
    std::array<char, 32> buf{};
    std::snprintf(buf.data(), buf.size(), "fnv_%016llx.jpg", static_cast<unsigned long long>(h));
    return std::string(buf.data());
  }

  const std::filesystem::path& thumbCacheDir() {
    static const std::filesystem::path dir = [] {
      const char* xdgCache = std::getenv("XDG_CACHE_HOME");
      if (xdgCache != nullptr && *xdgCache != '\0') {
        return std::filesystem::path(xdgCache) / "noctalia" / "thumbs";
      }
      const char* home = std::getenv("HOME");
      return std::filesystem::path(home != nullptr ? home : "/tmp") / ".cache" / "noctalia" / "thumbs";
    }();
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    return dir;
  }

  bool runFfmpegThumbnailer(const std::string& videoPath, const std::string& outThumbPath) {
    const std::string tmpPath = outThumbPath + ".tmp." + std::to_string(::getpid());
    const pid_t pid = ::fork();
    if (pid < 0) {
      return false;
    }
    if (pid == 0) {
      if (std::FILE* devnull = std::fopen("/dev/null", "w")) {
        ::dup2(::fileno(devnull), STDOUT_FILENO);
        ::dup2(::fileno(devnull), STDERR_FILENO);
        std::fclose(devnull);
      }
      std::array<char*, 10> argv{
          const_cast<char*>("ffmpegthumbnailer"),
          const_cast<char*>("-i"),
          const_cast<char*>(videoPath.c_str()),
          const_cast<char*>("-o"),
          const_cast<char*>(tmpPath.c_str()),
          const_cast<char*>("-s"),
          const_cast<char*>("420"),
          const_cast<char*>("-q"),
          const_cast<char*>("6"),
          nullptr,
      };
      ::execvp("ffmpegthumbnailer", argv.data());
      ::_exit(127);
    }
    int status = 0;
    if (::waitpid(pid, &status, 0) < 0 || !WIFEXITED(status) || WEXITSTATUS(status) != 0) {
      std::error_code ec;
      std::filesystem::remove(tmpPath, ec);
      return false;
    }
    std::error_code ec;
    if (!std::filesystem::exists(tmpPath, ec) || std::filesystem::file_size(tmpPath, ec) == 0) {
      std::filesystem::remove(tmpPath, ec);
      return false;
    }
    std::filesystem::rename(tmpPath, outThumbPath, ec);
    if (ec) {
      std::filesystem::remove(tmpPath, ec);
      return false;
    }
    return true;
  }

} // namespace

WallpaperStripOverlay::WallpaperStripOverlay() : m_aliveToken(std::make_shared<std::atomic<bool>>(true)) {}

WallpaperStripOverlay::~WallpaperStripOverlay() {
  if (m_aliveToken != nullptr) {
    m_aliveToken->store(false);
  }
  {
    std::lock_guard<std::mutex> lock(m_thumbMutex);
    m_thumbShutdown = true;
    m_thumbQueue.clear();
  }
  m_thumbCv.notify_all();
  for (auto& worker : m_thumbWorkers) {
    if (worker.joinable()) {
      worker.join();
    }
  }
  m_thumbWorkers.clear();
  hide();
}

void WallpaperStripOverlay::hide() {
  m_isOpen = false;
  m_closing = false;
  destroySurface();
}

void WallpaperStripOverlay::destroySurface() {
  m_animations.cancelAll();
  m_hideAnimId = 0;
  m_fadeAnimId = 0;
  m_scrollAnimId = 0;

  releasePrewarmed();
  m_cardSlots.clear();
  m_stageShadow = nullptr;
  m_stageBox = nullptr;
  m_cardsContainer = nullptr;

  if (m_surface != nullptr) {
    m_surface->setClosedCallback(nullptr);
    m_surface->setConfigureCallback(nullptr);
    m_surface->setScaleChangedCallback(nullptr);
    m_surface->setSceneRoot(nullptr);
    m_surface.reset();
  }
  m_root.reset();
  m_renderer.reset();
}

void WallpaperStripOverlay::ensureThumbWorkers() {
  if (!m_thumbWorkers.empty()) {
    return;
  }
  m_thumbWorkers.reserve(kThumbWorkerCount);
  for (std::size_t i = 0; i < kThumbWorkerCount; ++i) {
    m_thumbWorkers.emplace_back([this] { thumbWorkerLoop(); });
  }
}

void WallpaperStripOverlay::thumbWorkerLoop() {
  while (true) {
    ThumbJob job;
    {
      std::unique_lock<std::mutex> lock(m_thumbMutex);
      m_thumbCv.wait(lock, [this] { return m_thumbShutdown || !m_thumbQueue.empty(); });
      if (m_thumbShutdown) {
        return;
      }
      job = std::move(m_thumbQueue.front());
      m_thumbQueue.pop_front();
    }

    const bool ok = runFfmpegThumbnailer(job.videoPath, job.thumbPath);
    std::weak_ptr<std::atomic<bool>> weakAlive = m_aliveToken;
    DeferredCall::callLater([this, weakAlive, videoPath = std::move(job.videoPath),
                             thumbPath = std::move(job.thumbPath), ok] {
      auto alive = weakAlive.lock();
      if (!alive || !alive->load()) {
        return;
      }
      {
        std::lock_guard<std::mutex> lock(m_thumbMutex);
        m_pendingThumbs.erase(videoPath);
      }
      if (ok) {
        onThumbGenerated(videoPath, thumbPath);
      } else {
        m_thumbFailed.insert(videoPath);
      }
    });
  }
}

std::string WallpaperStripOverlay::resolveOrQueueThumb(const std::string& path, bool& outReady, bool highPriority) {
  std::error_code ec;
  std::string thumbStr;
  if (const auto it = m_thumbPathCache.find(path); it != m_thumbPathCache.end()) {
    thumbStr = it->second;
  } else {
    struct stat st{};
    if (::stat(path.c_str(), &st) != 0) {
      outReady = false;
      return {};
    }
    const std::uint64_t salt =
        static_cast<std::uint64_t>(st.st_mtim.tv_sec) * 1000003ULL ^ static_cast<std::uint64_t>(st.st_size);
    thumbStr = (thumbCacheDir() / fnv1aThumbFilename(path, salt)).string();
    m_thumbPathCache.emplace(path, thumbStr);
  }
  {
    struct stat tst{};
    if (::stat(thumbStr.c_str(), &tst) == 0 && tst.st_size > 0) {
      outReady = true;
      return thumbStr;
    }
  }
  const std::filesystem::path thumb(thumbStr);
  if (m_thumbFailed.contains(path)) {
    outReady = !isVideoFile(path);
    return outReady ? path : std::string{};
  }

  // Queue 420px JPEG thumbnail generation for both videos and large images so
  // fast scrolling never stalls AsyncTextureCache on 15-25MB 4K PNG/JPG decodes.
  ensureThumbWorkers();
  {
    std::lock_guard<std::mutex> lock(m_thumbMutex);
    if (m_pendingThumbs.insert(path).second) {
      ThumbJob job{.videoPath = path, .thumbPath = thumb.string(), .background = !highPriority};
      if (highPriority) {
        m_thumbQueue.push_front(std::move(job));
      } else {
        m_thumbQueue.push_back(std::move(job));
      }
      m_thumbCv.notify_one();
    }
  }

  // For visible non-video images not yet in thumb cache, allow direct fallback only when
  // file size is reasonable (< 2MB); larger images finish faster via the 420px thumb worker.
  if (!isVideoFile(path) && highPriority) {
    const auto sz = std::filesystem::file_size(path, ec);
    if (!ec && sz > 0 && sz <= 2 * 1024 * 1024) {
      outReady = true;
      return path;
    }
  }

  outReady = false;
  return {};
}

void WallpaperStripOverlay::onThumbGenerated(const std::string& videoPath, const std::string& thumbPath) {
  if (!m_isOpen || m_surface == nullptr || m_renderer == nullptr) {
    return;
  }
  bool changed = false;
  for (auto& [vIdx, slot] : m_cardSlots) {
    (void)vIdx;
    if (slot.path == videoPath && slot.image != nullptr) {
      slot.image->setSourceFile(*m_renderer, thumbPath, ImageSourceOptions{.targetSize = 420, .oversample = 1.0F});
      if (slot.placeholderGlyph != nullptr) {
        slot.placeholderGlyph->setVisible(false);
      }
      changed = true;
    }
  }
  if (changed) {
    m_surface->requestRedraw();
  }
}

void WallpaperStripOverlay::releasePrewarmed() {
  if (m_prewarmCache != nullptr) {
    for (const auto& req : m_prewarmRequests) {
      m_prewarmCache->release(req);
    }
  }
  m_prewarmRequests.clear();
  m_prewarmCache = nullptr;
  m_lastPrewarmCenter = std::numeric_limits<int>::min();
}

void WallpaperStripOverlay::prewarmLookahead(int centerV) {
  if (m_renderer == nullptr || m_candidates.empty() || centerV == m_lastPrewarmCenter) {
    return;
  }
  m_lastPrewarmCenter = centerV;
  {
    // Drop queued (not yet running) foreground jobs from the previous position; they get re-queued
    // below if still near the new center. Background prefill jobs are kept.
    std::lock_guard<std::mutex> lock(m_thumbMutex);
    for (auto it = m_thumbQueue.begin(); it != m_thumbQueue.end();) {
      if (!it->background) {
        m_pendingThumbs.erase(it->videoPath);
        it = m_thumbQueue.erase(it);
      } else {
        ++it;
      }
    }
  }
  AsyncTextureCache* cache = m_renderer->asyncTextureCache();
  if (cache == nullptr) {
    return;
  }

  const float scale = m_renderer->renderScale() > 0.0F ? m_renderer->renderScale() : 1.0F;
  const int prewarmPx = std::max(1, static_cast<int>(std::round(m_cardH * scale)));
  const int total = static_cast<int>(m_candidates.size());

  std::vector<ImageDecodeRequest> nextRequests;
  nextRequests.reserve(static_cast<std::size_t>(kPrewarmRadius * 2 + 1));

  // Walk outward from centerV so nearest upcoming cards always decode/thumbnail first.
  for (int dist = 0; dist <= kPrewarmRadius; ++dist) {
    const int offsets[2] = {dist, -dist};
    const int count = dist == 0 ? 1 : 2;
    for (int i = 0; i < count; ++i) {
      const int realIdx = wrapIndex(centerV + offsets[i], total);
      const std::string& path = m_candidates[static_cast<std::size_t>(realIdx)];
      bool ready = false;
      const std::string thumbPath = resolveOrQueueThumb(path, ready, dist <= kInstantiateRadius + 4);
      if (ready && !thumbPath.empty()) {
        ImageDecodeRequest req{
            .path = thumbPath,
            .targetSize = prewarmPx,
            .generation = cache->generation(thumbPath),
        };
        cache->acquire(req);
        nextRequests.push_back(std::move(req));
      }
    }
  }

  if (m_prewarmCache != nullptr) {
    for (const auto& oldReq : m_prewarmRequests) {
      m_prewarmCache->release(oldReq);
    }
  }
  m_prewarmCache = cache;
  m_prewarmRequests = std::move(nextRequests);
}

void WallpaperStripOverlay::syncRendererScale() {
  if (m_renderContext == nullptr) {
    return;
  }
  float renderScale = 1.0F;
  if (m_surface != nullptr && m_surface->effectiveBufferScale() > 0.0F) {
    renderScale = m_surface->effectiveBufferScale();
  } else if (m_wayland != nullptr && m_output != nullptr) {
    if (const auto* out = m_wayland->findOutputByWl(m_output)) {
      renderScale = std::max(1.0F, out->configuredScale());
    }
  }
  m_renderer = std::make_unique<ScaledRenderer>(*m_renderContext, renderScale);
  if (m_root != nullptr) {
    m_root->rebindRenderer(*m_renderer);
  }
}

void WallpaperStripOverlay::ensureSurface(wl_output* output) {
  if (m_wayland == nullptr || m_renderContext == nullptr || m_config == nullptr) {
    return;
  }
  m_uiScale = std::max(0.5F, m_config->config().accessibility.uiScale);

  float maxScreenW = 1920.0F;
  if (const auto* out = m_wayland->findOutputByWl(output)) {
    if (out->effectiveLogicalWidth() > 0) {
      maxScreenW = static_cast<float>(out->effectiveLogicalWidth());
    }
  } else if (!m_wayland->outputs().empty()) {
    const auto& fallbackOut = m_wayland->outputs().front();
    if (fallbackOut.effectiveLogicalWidth() > 0) {
      maxScreenW = static_cast<float>(fallbackOut.effectiveLogicalWidth());
    }
  }

  m_expandedW = std::round(kBaseExpandedW * m_uiScale);
  m_collapsedW = std::round(kBaseCollapsedW * m_uiScale);
  m_cardH = std::round(kBaseCardH * m_uiScale);
  m_cardGap = std::max(3.0F, std::round(kBaseCardGap * m_uiScale));
  m_cardRadius = std::max(4.0F, std::round(kBaseCardRadius * m_uiScale));
  m_stagePadX = std::round(kBaseStagePadX * m_uiScale);
  m_stagePadY = std::round(kBaseStagePadY * m_uiScale);
  m_stageRadius = shell::panel_surface::isGlassMode(m_config)
      ? std::round(shell::panel_surface::cornerRadius(m_config, m_uiScale))
      : std::round(kBaseStageRadius * m_uiScale);

  const float shadowPad = std::round(kShadowPad * m_uiScale);
  const float shearOverhang = std::ceil(std::abs(kCardShearX) * m_cardH) + 8.0F;
  const float nominalStripW =
      m_expandedW + static_cast<float>(kSideSlats * 2) * (m_collapsedW + m_cardGap) + m_collapsedW;
  m_winW = std::min(maxScreenW - 24.0F, std::ceil(nominalStripW + (m_stagePadX + shadowPad + shearOverhang) * 2.0F));
  m_winH = std::ceil(m_cardH + (m_stagePadY + shadowPad) * 2.0F + 10.0F * m_uiScale);

  if (m_surface != nullptr && m_output == output) {
    return;
  }

  destroySurface();
  m_output = output;

  LayerSurfaceConfig cfg{
      .nameSpace = "noctalia-wallpaper-strip",
      .layer = LayerShellLayer::Overlay,
      .anchor = LayerShellAnchor::Bottom,
      .width = static_cast<std::uint32_t>(m_winW),
      .height = static_cast<std::uint32_t>(m_winH),
      .exclusiveZone = -1,
      .marginBottom = static_cast<std::int32_t>(std::round(kBottomMargin * m_uiScale)),
      .keyboard = LayerShellKeyboard::None,
      .defaultWidth = static_cast<std::uint32_t>(m_winW),
      .defaultHeight = static_cast<std::uint32_t>(m_winH),
      .prewarmBlur = true,
  };

  m_surface = std::make_unique<LayerSurface>(*m_wayland, std::move(cfg));
  m_surface->setRenderContext(m_renderContext);
  m_surface->setAnimationManager(&m_animations);
  m_surface->setClickThrough(true);

  m_surface->setScaleChangedCallback([this](float /*scale*/) {
    if (!m_isOpen || m_surface == nullptr) {
      return;
    }
    syncRendererScale();
    m_surface->requestRedraw();
  });

  m_surface->setClosedCallback([this] { DeferredCall::callLater([this] { hide(); }); });

  m_surface->initialize(output);
  syncRendererScale();
  rebuildStage();
}

void WallpaperStripOverlay::rebuildStage() {
  if (m_surface == nullptr || m_config == nullptr || m_renderer == nullptr) {
    return;
  }

  auto root = std::make_unique<Node>();
  root->setSize(m_winW, m_winH);
  root->setTransformOrigin(m_winW * 0.5F, m_winH * 0.80F);

  // Subtle airy Liquid Glass lens cradle hugging the skewed accordion slats:
  // gives real niri IOR=1.50 refraction + specular rim around the deck without a heavy grey slab.
  auto stageShadow = std::make_unique<Box>();
  stageShadow->setZIndex(0);
  m_stageShadow = static_cast<Box*>(root->addChild(std::move(stageShadow)));

  auto stageBox = std::make_unique<Box>();
  if (shell::panel_surface::isGlassMode(m_config)) {
    shell::panel_surface::applyGlassSurfaceChrome(*stageBox, m_config, m_uiScale);
    stageBox->setRadius(m_stageRadius);
  } else {
    const float glassAlpha = std::clamp(glassTintOpacity() * 0.45F, 0.10F, 0.20F);
    stageBox->setFill(colorSpecFromRole(ColorRole::Surface, glassAlpha));
    stageBox->setBorder(shell::panel_surface::specularRimColor(0.24F), 1.0F);
    stageBox->setRadius(m_stageRadius);
  }
  stageBox->setShearX(kCardShearX);
  stageBox->setZIndex(1);
  m_stageBox = static_cast<Box*>(root->addChild(std::move(stageBox)));

  auto cardsContainer = std::make_unique<Node>();
  cardsContainer->setPosition(0.0F, 0.0F);
  cardsContainer->setSize(m_winW, m_winH);
  cardsContainer->setClipChildren(false);
  cardsContainer->setZIndex(10);
  m_cardsContainer = root->addChild(std::move(cardsContainer));

  m_root = std::move(root);
  m_surface->setSceneRoot(m_root.get());
}

void WallpaperStripOverlay::updateBlurRegion(float stripX, float stripY, float stripW, float stripH) {
  if (m_surface == nullptr) {
    return;
  }
  const int bx = static_cast<int>(std::lround(stripX));
  const int by = static_cast<int>(std::lround(stripY));
  const int bw = std::max(1, static_cast<int>(std::lround(stripW)));
  const int bh = std::max(1, static_cast<int>(std::lround(stripH)));
  if (glassSettings().glassModeActive) {
    m_surface->setBlurRegion({InputRect{bx, by, bw, bh}});
  } else {
    m_surface->setBlurRegion(Surface::tessellateRoundedRect(bx, by, bw, bh, m_stageRadius));
  }
}

void WallpaperStripOverlay::syncVisibleCards() {
  if (m_cardsContainer == nullptr || m_renderer == nullptr || m_candidates.empty()) {
    return;
  }

  const int total = static_cast<int>(m_candidates.size());
  const int centerV = static_cast<int>(std::lround(m_virtualPos));
  const int minV = centerV - kInstantiateRadius;
  const int maxV = centerV + kInstantiateRadius;

  for (auto it = m_cardSlots.begin(); it != m_cardSlots.end();) {
    if (it->first < minV - 1 || it->first > maxV + 1) {
      if (it->second.root != nullptr) {
        m_cardsContainer->removeChild(it->second.root);
      }
      it = m_cardSlots.erase(it);
    } else {
      ++it;
    }
  }

  const ShadowStyle cardShadowCfg{.direction = ShadowDirection::Down, .alpha = 0.52F};
  const auto cardShadowStyle =
      surface_shadow::style(cardShadowCfg, 1.0F, surface_shadow::Shape{.radius = Radii(m_cardRadius)});

  for (int vIdx = minV; vIdx <= maxV; ++vIdx) {
    const int realIdx = wrapIndex(vIdx, total);
    const std::string& path = m_candidates[static_cast<std::size_t>(realIdx)];

    auto existing = m_cardSlots.find(vIdx);
    if (existing != m_cardSlots.end()) {
      if (existing->second.path == path) {
        continue;
      }
      if (existing->second.root != nullptr) {
        m_cardsContainer->removeChild(existing->second.root);
      }
      m_cardSlots.erase(existing);
    }

    CardSlot slot;
    slot.virtualIdx = vIdx;
    slot.realIdx = realIdx;
    slot.path = path;

    auto cardRoot = std::make_unique<Node>();
    cardRoot->setSize(m_collapsedW, m_cardH);
    // GPU parallelogram shear matching Vitrum's "Наклон" accordion mode 1:1.
    cardRoot->setShearX(kCardShearX);

    auto shadow = std::make_unique<Box>();
    shadow->setStyle(cardShadowStyle);
    shadow->setZIndex(0);
    slot.shadow = static_cast<Box*>(cardRoot->addChild(std::move(shadow)));

    // Frosted Liquid Glass active halo around the expanded center 16:9 card.
    auto halo = std::make_unique<Box>();
    halo->setFill(shell::panel_surface::glassHoverFill(glassSettings().panelCardOpacity));
    halo->setBorder(shell::panel_surface::selectedBorderColor(m_config), 1.0F);
    halo->setRadius(m_cardRadius + 3.0F);
    halo->setZIndex(1);
    slot.glassHalo = static_cast<Box*>(cardRoot->addChild(std::move(halo)));

    auto frame = std::make_unique<Box>();
    frame->setPosition(0.0F, 0.0F);
    frame->setSize(m_collapsedW, m_cardH);
    frame->setFill(
        shell::panel_surface::isGlassMode(m_config)
            ? shell::panel_surface::glassCardFill(glassSettings().panelCardOpacity)
            : colorSpecFromRole(ColorRole::Surface, 0.85F)
    );
    frame->setRadius(m_cardRadius);
    frame->setZIndex(2);
    slot.frame = static_cast<Box*>(cardRoot->addChild(std::move(frame)));

    auto glyph = std::make_unique<Glyph>();
    glyph->setGlyph("photo");
    glyph->setGlyphSize(std::round(24.0F * m_uiScale));
    glyph->setColor(colorSpecFromRole(ColorRole::OnSurfaceVariant));
    glyph->measure(*m_renderer);
    glyph->setZIndex(3);
    slot.placeholderGlyph = static_cast<Glyph*>(cardRoot->addChild(std::move(glyph)));

    bool thumbReady = false;
    const std::string thumbPath = resolveOrQueueThumb(path, thumbReady);

    auto img = std::make_unique<Image>();
    img->setPosition(0.0F, 0.0F);
    img->setSize(m_collapsedW, m_cardH);
    img->setFit(ImageFit::Cover);
    img->setRadius(m_cardRadius);
    img->setZIndex(4);
    Glyph* glyphPtr = slot.placeholderGlyph;
    Surface* surfPtr = m_surface.get();
    std::weak_ptr<std::atomic<bool>> weakAlive = m_aliveToken;
    img->setAsyncReadyCallback([weakAlive, glyphPtr, surfPtr] {
      auto alive = weakAlive.lock();
      if (!alive || !alive->load()) {
        return;
      }
      if (glyphPtr != nullptr) {
        glyphPtr->setVisible(false);
      }
      if (surfPtr != nullptr) {
        surfPtr->requestRedraw();
      }
    });
    if (thumbReady && !thumbPath.empty()) {
      const bool immediateReady =
          img->setSourceFile(*m_renderer, thumbPath, ImageSourceOptions{.targetSize = 420, .oversample = 1.0F});
      if (immediateReady && slot.placeholderGlyph != nullptr) {
        slot.placeholderGlyph->setVisible(false);
      }
    }
    slot.image = static_cast<Image*>(cardRoot->addChild(std::move(img)));

    slot.root = m_cardsContainer->addChild(std::move(cardRoot));
    m_cardSlots.emplace(vIdx, std::move(slot));
  }

  prewarmLookahead(centerV);
}

void WallpaperStripOverlay::updateAccordionLayout() {
  if (m_cardSlots.empty()) {
    return;
  }

  const int centerV = static_cast<int>(std::lround(m_virtualPos));
  const int minV = centerV - kInstantiateRadius;
  const int maxV = centerV + kInstantiateRadius;

  struct LayoutItem {
    int vIdx = 0;
    float width = 0.0F;
    float gapAfter = 0.0F;
    float expand = 0.0F;
    float edgeVis = 0.0F;
    float absRel = 0.0F;
  };

  std::vector<LayoutItem> items;
  items.reserve(static_cast<std::size_t>(maxV - minV + 1));

  // Symmetric Hermite expansion & outer-edge taper guarantees mathematically constant
  // total strip width at every sub-frame as the 16:9 window ripples across the slanted slats.
  const float outerCenter = static_cast<float>(kSideSlats) + 0.5F;
  float totalW = 0.0F;
  for (int vIdx = minV; vIdx <= maxV; ++vIdx) {
    const float rel = static_cast<float>(vIdx) - m_virtualPos;
    const float absRel = std::abs(rel);
    const float edgeVis = 1.0F - smoothstepRange(outerCenter - 0.5F, outerCenter + 0.5F, absRel);
    if (edgeVis <= 0.002F) {
      if (auto it = m_cardSlots.find(vIdx); it != m_cardSlots.end() && it->second.root != nullptr) {
        it->second.root->setVisible(false);
      }
      continue;
    }

    const float expand = hermite01(1.0F - absRel);
    const float baseW = m_collapsedW + (m_expandedW - m_collapsedW) * expand;
    const float w = std::max(2.0F, baseW * edgeVis);
    items.push_back(
        LayoutItem{
            .vIdx = vIdx,
            .width = w,
            .gapAfter = m_cardGap * edgeVis,
            .expand = expand,
            .edgeVis = edgeVis,
            .absRel = absRel,
        }
    );
  }

  if (items.empty()) {
    return;
  }
  items.back().gapAfter = 0.0F;
  for (const auto& item : items) {
    totalW += item.width + item.gapAfter;
  }

  const float startX = (m_winW - totalW) * 0.5F;
  const float baseY = std::round((m_winH - m_cardH) * 0.5F);
  const float cardBlurR = static_cast<float>(surface_shadow::kBlurRadius);
  const float haloPad = std::max(2.0F, std::round(2.5F * m_uiScale));

  // Position the subtle Liquid Glass cradle right behind the accordion deck.
  const float stageX = startX - m_stagePadX;
  const float stageY = baseY - m_stagePadY;
  const float stageW = totalW + m_stagePadX * 2.0F;
  const float stageH = m_cardH + m_stagePadY * 2.0F;
  if (m_stageBox != nullptr) {
    m_stageBox->setPosition(std::round(stageX), std::round(stageY));
    m_stageBox->setSize(std::round(stageW), std::round(stageH));
    m_stageBox->setTransformOrigin(stageW * 0.5F, stageH * 0.5F);
  }
  if (m_stageShadow != nullptr) {
    const ShadowStyle shadowCfg{.direction = ShadowDirection::Down, .alpha = 0.42F};
    const auto shadowOff = shadowDirectionOffset(shadowCfg.direction);
    m_stageShadow->setPosition(
        std::round(stageX + static_cast<float>(shadowOff.x) - cardBlurR),
        std::round(stageY + static_cast<float>(shadowOff.y) - cardBlurR)
    );
    m_stageShadow->setSize(std::round(stageW + cardBlurR * 2.0F), std::round(stageH + cardBlurR * 2.0F));
    m_stageShadow->setStyle(
        surface_shadow::style(shadowCfg, 0.75F, surface_shadow::Shape{.radius = Radii(m_stageRadius)})
    );
    m_stageShadow->setShearX(kCardShearX);
    m_stageShadow->setTransformOrigin((stageW + cardBlurR * 2.0F) * 0.5F, (stageH + cardBlurR * 2.0F) * 0.5F);
  }
  updateBlurRegion(stageX, stageY, stageW, stageH);

  float cursorX = startX;
  for (const auto& item : items) {
    auto it = m_cardSlots.find(item.vIdx);
    if (it == m_cardSlots.end() || it->second.root == nullptr) {
      cursorX += item.width + item.gapAfter;
      continue;
    }

    CardSlot& slot = it->second;
    const float w = std::round(item.width);
    const float liftY = -std::round(3.5F * m_uiScale * item.expand);
    // Center card is 100% crisp; side slats gently dim from 0.88 down to 0.48 toward the outer edges.
    const float distDim = std::clamp(1.0F - 0.095F * item.absRel, 0.48F, 1.0F);
    const float opacity = std::clamp(distDim * (0.35F + 0.65F * item.edgeVis), 0.0F, 1.0F);
    const std::int32_t z = 100 - static_cast<std::int32_t>(std::round(item.absRel * 15.0F));

    slot.root->setVisible(true);
    slot.root->setPosition(std::round(cursorX), baseY + liftY);
    slot.root->setSize(w, m_cardH);
    slot.root->setTransformOrigin(w * 0.5F, m_cardH * 0.5F);
    slot.root->setOpacity(opacity);
    slot.root->setZIndex(z);

    if (slot.shadow != nullptr) {
      slot.shadow->setPosition(-cardBlurR, 2.0F - cardBlurR);
      slot.shadow->setSize(w + cardBlurR * 2.0F, m_cardH + cardBlurR * 2.0F);
      slot.shadow->setOpacity(0.45F + 0.55F * item.expand);
    }
    if (slot.glassHalo != nullptr) {
      slot.glassHalo->setVisible(item.expand > 0.03F);
      slot.glassHalo->setPosition(-haloPad, -haloPad);
      slot.glassHalo->setSize(w + haloPad * 2.0F, m_cardH + haloPad * 2.0F);
      slot.glassHalo->setOpacity(item.expand);
    }
    if (slot.frame != nullptr) {
      slot.frame->setSize(w, m_cardH);
      const float rimAlpha = 0.16F + 0.36F * item.expand;
      slot.frame->setBorder(shell::panel_surface::specularRimColor(rimAlpha), 1.0F);
    }
    if (slot.image != nullptr) {
      slot.image->setSize(w, m_cardH);
      const float rimAlpha = 0.18F + 0.38F * item.expand;
      slot.image->setBorder(Color{1.0F, 1.0F, 1.0F, rimAlpha}, 1.0F);
      // Slight saturation & clarity boost on the active 16:9 center card, slightly muted on narrow side slats.
      slot.image->setSaturation(0.88F + 0.16F * item.expand);
    }
    if (slot.placeholderGlyph != nullptr && slot.placeholderGlyph->visible()) {
      slot.placeholderGlyph->setPosition(
          std::round((w - slot.placeholderGlyph->width()) * 0.5F),
          std::round((m_cardH - slot.placeholderGlyph->height()) * 0.5F)
      );
    }

    cursorX += item.width + item.gapAfter;
  }
}

void WallpaperStripOverlay::animateToRealIndex(int newRealIdx, bool immediate) {
  if (m_candidates.empty()) {
    return;
  }
  const int total = static_cast<int>(m_candidates.size());
  newRealIdx = wrapIndex(newRealIdx, total);

  // Shortest-path circular delta on the playlist ring so wrapping 0 <-> total-1
  // glides 1 slat left/right instead of rewinding across all 197 wallpapers.
  int delta = newRealIdx - m_activeRealIdx;
  if (delta > total / 2) {
    delta -= total;
  } else if (delta < -total / 2) {
    delta += total;
  }

  m_activeRealIdx = newRealIdx;
  m_activeVirtualIdx += delta;

  if (m_scrollAnimId != 0) {
    m_animations.cancel(m_scrollAnimId);
    m_scrollAnimId = 0;
  }

  const float targetPos = static_cast<float>(m_activeVirtualIdx);
  if (immediate || std::abs(targetPos - m_virtualPos) < 0.005F) {
    m_virtualPos = targetPos;
    syncVisibleCards();
    updateAccordionLayout();
    if (m_surface != nullptr) {
      m_surface->requestRedraw();
    }
    return;
  }

  float startPos = m_virtualPos;
  const bool rapidBurst = std::abs(targetPos - startPos) > 1.5F;
  // During ultra-fast held-key bursts (28 steps/sec), keep the lag lead within 2.0 slats
  // and tighten scroll duration so the accordion stays locked to key repeat without stalling.
  if (std::abs(targetPos - startPos) > 2.2F) {
    startPos = targetPos + (targetPos > startPos ? -1.8F : 1.8F);
    m_virtualPos = startPos;
  }

  syncVisibleCards();
  updateAccordionLayout();
  if (m_surface != nullptr) {
    m_surface->requestRedraw();
  }

  m_scrollAnimId = m_animations.animate(
      startPos, targetPos, rapidBurst ? 95.0F : kScrollDurationMs, Easing::EaseOutCubic,
      [this](float pos) {
        m_virtualPos = pos;
        syncVisibleCards();
        updateAccordionLayout();
        if (m_surface != nullptr) {
          m_surface->requestRedraw();
        }
      },
      [this, targetPos] {
        m_scrollAnimId = 0;
        m_virtualPos = targetPos;
        syncVisibleCards();
        updateAccordionLayout();
        if (m_surface != nullptr) {
          m_surface->requestRedraw();
        }
      }
  );
}

void WallpaperStripOverlay::show(
    WaylandConnection& wayland, ConfigService& config, RenderContext& renderContext, wl_output* output,
    const std::vector<std::string>& candidates, const std::string& currentPath
) {
  if (candidates.empty()) {
    return;
  }

  m_wayland = &wayland;
  m_config = &config;
  m_renderContext = &renderContext;

  if (m_hideAnimId != 0) {
    m_animations.cancel(m_hideAnimId);
    m_hideAnimId = 0;
  }
  if (m_fadeAnimId != 0) {
    m_animations.cancel(m_fadeAnimId);
    m_fadeAnimId = 0;
  }
  m_closing = false;

  const bool wasOpen = m_isOpen && m_surface != nullptr && m_output == output;
  m_candidates = candidates;

  int targetRealIdx = 0;
  for (std::size_t i = 0; i < m_candidates.size(); ++i) {
    if (m_candidates[i] == currentPath) {
      targetRealIdx = static_cast<int>(i);
      break;
    }
  }

  m_isOpen = true;
  ensureSurface(output);
  if (m_surface == nullptr || m_root == nullptr) {
    return;
  }

  if (!wasOpen) {
    m_activeRealIdx = targetRealIdx;
    m_activeVirtualIdx = targetRealIdx;
    m_virtualPos = static_cast<float>(targetRealIdx);
    m_lastPrewarmCenter = std::numeric_limits<int>::min();
    m_cardSlots.clear();
    if (m_cardsContainer != nullptr) {
      while (!m_cardsContainer->children().empty()) {
        m_cardsContainer->removeChild(m_cardsContainer->children().back().get());
      }
    }
    animateToRealIndex(targetRealIdx, true);

    m_root->setOpacity(0.0F);
    m_root->setScale(0.95F);
    m_fadeAnimId = m_animations.animate(
        0.0F, 1.0F, kFadeInDurationMs, Easing::EaseOutCubic,
        [this](float t) {
          if (m_root != nullptr && m_surface != nullptr) {
            const float clamped = std::clamp(t, 0.0F, 1.0F);
            m_root->setOpacity(clamped);
            m_root->setScale(0.95F + 0.05F * clamped);
            m_surface->requestRedraw();
          }
        },
        [this] {
          m_fadeAnimId = 0;
          if (m_root != nullptr) {
            m_root->setOpacity(1.0F);
            m_root->setScale(1.0F);
          }
        }
    );
  } else {
    if (m_root->opacity() < 0.99F) {
      const float fromAlpha = m_root->opacity();
      m_fadeAnimId = m_animations.animate(
          fromAlpha, 1.0F, 75.0F, Easing::EaseOutCubic,
          [this](float alpha) {
            if (m_root != nullptr && m_surface != nullptr) {
              const float clamped = std::clamp(alpha, 0.0F, 1.0F);
              m_root->setOpacity(clamped);
              m_root->setScale(0.96F + 0.04F * clamped);
              m_surface->requestRedraw();
            }
          },
          [this] { m_fadeAnimId = 0; }
      );
    }
    animateToRealIndex(targetRealIdx, false);
  }

  m_surface->requestRedraw();
  scheduleHide();
}

void WallpaperStripOverlay::scheduleHide() {
  if (m_hideAnimId != 0) {
    m_animations.cancel(m_hideAnimId);
    m_hideAnimId = 0;
  }
  m_hideAnimId = m_animations.animateTimer(
      1.0F, 0.0F, kHideDelayMs, Easing::Linear, [](float /*v*/) {},
      [this] {
        m_hideAnimId = 0;
        fadeOutAndClose();
      }
  );
}

void WallpaperStripOverlay::fadeOutAndClose() {
  if (!m_isOpen || m_surface == nullptr || m_root == nullptr) {
    return;
  }
  if (m_closing) {
    return;
  }
  m_closing = true;
  if (m_hideAnimId != 0) {
    m_animations.cancel(m_hideAnimId);
    m_hideAnimId = 0;
  }
  if (m_fadeAnimId != 0) {
    m_animations.cancel(m_fadeAnimId);
    m_fadeAnimId = 0;
  }
  const float startOpacity = m_root->opacity();
  std::weak_ptr<std::atomic<bool>> weakAlive = m_aliveToken;
  m_fadeAnimId = m_animations.animate(
      startOpacity, 0.0F, kFadeOutDurationMs, Easing::EaseOutCubic,
      [this](float v) {
        if (m_root != nullptr && m_surface != nullptr) {
          const float clamped = std::clamp(v, 0.0F, 1.0F);
          m_root->setOpacity(clamped);
          m_root->setScale(0.96F + 0.04F * clamped);
          m_surface->requestRedraw();
        }
      },
      [this, weakAlive] {
        m_fadeAnimId = 0;
        if (m_surface != nullptr) {
          m_surface->setBlurRegion({});
        }
        DeferredCall::callLater([this, weakAlive] {
          auto alive = weakAlive.lock();
          if (alive && alive->load() && m_closing) {
            hide();
          }
        });
      }
  );
}
