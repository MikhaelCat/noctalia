#pragma once

#include "render/animation/animation_manager.h"
#include "render/core/async_texture_cache.h"
#include "shell/wayland/layer_surface.h"

#include <atomic>
#include <condition_variable>
#include <limits>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

class Box;
class ConfigService;
class Glyph;
class Image;
class Node;
struct PointerEvent;
class RenderContext;
class ScaledRenderer;
class WaylandConnection;
struct wl_output;

// Vitrum 1:1 skewed parallelogram accordion wallpaper switcher ("Наклон" mode)
// with Apple iOS 26 Liquid Glass rim/refraction, circular wrap-around, and fast auto-hide.
class WallpaperStripOverlay {
public:
  WallpaperStripOverlay();
  ~WallpaperStripOverlay();

  WallpaperStripOverlay(const WallpaperStripOverlay&) = delete;
  WallpaperStripOverlay& operator=(const WallpaperStripOverlay&) = delete;

  void show(
      WaylandConnection& wayland, ConfigService& config, RenderContext& renderContext, wl_output* output,
      const std::vector<std::string>& candidates, const std::string& currentPath
  );
  void hide();
  bool isOpen() const noexcept { return m_isOpen && m_surface != nullptr; }
  bool onPointerEvent(const PointerEvent& event) {
    (void)event;
    return false;
  }

private:
  struct CardSlot {
    int virtualIdx = 0;
    int realIdx = -1;
    std::string path;
    Node* root = nullptr;
    Box* shadow = nullptr;
    Box* glassHalo = nullptr;
    Box* frame = nullptr;
    Glyph* placeholderGlyph = nullptr;
    Image* image = nullptr;
  };

  void ensureSurface(wl_output* output);
  void destroySurface();
  void rebuildStage();
  void syncRendererScale();
  void syncVisibleCards();
  void updateAccordionLayout();
  void updateBlurRegion(float stripX, float stripY, float stripW, float stripH);
  void animateToRealIndex(int newRealIdx, bool immediate);
  void scheduleHide();
  void fadeOutAndClose();

  std::string resolveOrQueueThumb(const std::string& path, bool& outReady, bool highPriority = true);
  void ensureThumbWorkers();
  void thumbWorkerLoop();
  void onThumbGenerated(const std::string& videoPath, const std::string& thumbPath);
  void prewarmLookahead(int centerV);
  void releasePrewarmed();

  WaylandConnection* m_wayland = nullptr;
  ConfigService* m_config = nullptr;
  RenderContext* m_renderContext = nullptr;
  wl_output* m_output = nullptr;

  std::unique_ptr<LayerSurface> m_surface;
  std::unique_ptr<Node> m_root;
  std::unique_ptr<ScaledRenderer> m_renderer;
  AnimationManager m_animations;

  Box* m_stageShadow = nullptr;
  Box* m_stageBox = nullptr;
  Node* m_cardsContainer = nullptr;

  // Keyed by virtual strip index so circular wrap-around at 0 <-> N-1 is seamless.
  std::unordered_map<int, CardSlot> m_cardSlots;
  std::vector<std::string> m_candidates;
  int m_activeRealIdx = 0;
  int m_activeVirtualIdx = 0;
  float m_virtualPos = 0.0F;
  bool m_isOpen = false;
  bool m_closing = false;

  float m_uiScale = 1.0F;
  float m_winW = 1120.0F;
  float m_winH = 296.0F;
  float m_expandedW = 406.0F;
  float m_collapsedW = 52.0F;
  float m_cardH = 228.0F;
  float m_cardGap = 4.0F;
  float m_cardRadius = 6.0F;
  float m_stagePadX = 14.0F;
  float m_stagePadY = 10.0F;
  float m_stageRadius = 18.0F;

  std::uint32_t m_hideAnimId = 0;
  std::uint32_t m_fadeAnimId = 0;
  std::uint32_t m_scrollAnimId = 0;

  struct ThumbJob {
    std::string videoPath;
    std::string thumbPath;
    bool background = false;
  };

  std::shared_ptr<std::atomic<bool>> m_aliveToken;
  std::mutex m_thumbMutex;
  std::condition_variable m_thumbCv;
  std::deque<ThumbJob> m_thumbQueue;
  std::unordered_set<std::string> m_pendingThumbs;
  std::vector<std::thread> m_thumbWorkers;
  bool m_thumbShutdown = false;
  // Main-thread only: source path -> resolved cache path (path+mtime+size keyed), and paths whose thumbnailing failed.
  std::unordered_map<std::string, std::string> m_thumbPathCache;
  std::unordered_set<std::string> m_thumbFailed;
  int m_lastPrewarmCenter = std::numeric_limits<int>::min();
  AsyncTextureCache* m_prewarmCache = nullptr;
  std::vector<ImageDecodeRequest> m_prewarmRequests;
};
