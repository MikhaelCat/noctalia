#pragma once

#include "core/frame_rate_limiter.h"
#include "core/timer_manager.h"
#include "shell/panel/panel.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

class Box;
class Button;
class Flex;
class Glyph;
class Graph;
class Label;
class ProgressBar;
class Ring;
class SystemMonitorService;

class PerformancePanel : public Panel {
public:
  explicit PerformancePanel(SystemMonitorService* monitor);
  ~PerformancePanel() override;

  void create() override;
  void onOpen(std::string_view context) override;
  void onClose() override;
  void onFrameTick(float deltaMs, Renderer& renderer) override;

  float preferredWidth() const override { return scaled(588.0F); }
  float preferredHeight() const override { return scaled(236.0F); }
  PanelPlacement panelPlacement() const noexcept override { return PanelPlacement::Floating; }
  std::string panelScreenPosition() const override { return "top_center"; }
  LayerShellKeyboard keyboardMode() const override { return LayerShellKeyboard::Exclusive; }

private:
  enum class ProcessSortMode : std::uint8_t { Cpu, Ram };

  struct ProcessSample {
    std::uint64_t ticks = 0;
    std::uint64_t startTime = 0;
  };

  struct TopProcessEntry {
    std::string name;
    std::uint32_t pid = 0;
    std::uint32_t count = 1;
    double cpuPercent = 0.0;
    std::uint64_t rssBytes = 0;
  };

  struct RingTile {
    Flex* card = nullptr;
    Box* innerDisc = nullptr;
    Ring* ring = nullptr;
    Glyph* icon = nullptr;
    Label* valueLabel = nullptr;
    Label* titleLabel = nullptr;
    Label* subLabel = nullptr;
  };

  struct ProcessCard {
    Flex* card = nullptr;
    Box* dot = nullptr;
    Label* nameLabel = nullptr;
    Label* primaryLabel = nullptr;
    Label* metaLabel = nullptr;
    Label* secondaryLabel = nullptr;
    ProgressBar* bar = nullptr;
  };

  static constexpr std::size_t kTopProcessCount = 3;

  void doLayout(Renderer& renderer, float width, float height) override;
  void doUpdate(Renderer& renderer) override;
  void onPanelCardOpacityChanged(float opacity) override;

  void retainStats(bool retain);
  void updateNetGraph(Renderer& renderer);
  void syncMetrics();
  void sampleTopProcesses();
  void syncProcessCards();
  void updateSortButtons();
  float scrollProgressForSample(std::chrono::steady_clock::time_point sampledAt) const;

  SystemMonitorService* m_monitor = nullptr;
  bool m_open = false;
  bool m_statsRetained = false;
  bool m_graphInitialized = false;
  float m_scrollProgress = 1.0F;
  double m_netSmoothMax = 1024.0;
  double m_cpuTempPeak = 0.0;
  std::uint32_t m_procCount = 0;
  std::uint64_t m_ramTotalBytes = 0;
  std::chrono::steady_clock::time_point m_lastSampleAt;
  std::chrono::steady_clock::time_point m_lastProcSampleAt;
  Timer m_refreshTimer;
  FrameRateLimiter m_redrawLimiter{std::chrono::milliseconds{100}};

  ProcessSortMode m_procSortMode = ProcessSortMode::Cpu;
  std::unordered_map<std::uint32_t, ProcessSample> m_prevProcSamples;
  std::vector<TopProcessEntry> m_topProcesses;

  Flex* m_root = nullptr;
  float m_lastWidth = 0.0F;
  float m_lastHeight = 0.0F;

  // Top row: 4 Liquid Glass chronograph ring tiles + dual-channel network oscilloscope
  RingTile m_cpuTile;
  RingTile m_tempTile;
  RingTile m_ramTile;
  RingTile m_fourthTile; // GPU when available, else primary Disk (/)

  Flex* m_netCard = nullptr;
  Box* m_netActivityDot = nullptr;
  Label* m_netRxLabel = nullptr;
  Label* m_netTxLabel = nullptr;
  Graph* m_netGraph = nullptr;

  // Process header & top-3 process cards
  Label* m_procMetaLabel = nullptr;
  Button* m_sortCpuButton = nullptr;
  Button* m_sortRamButton = nullptr;
  std::array<ProcessCard, kTopProcessCount> m_procCards{};
};
