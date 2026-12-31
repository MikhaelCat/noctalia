#include "shell/performance/performance_panel.h"

#include "i18n/i18n.h"
#include "shell/panel/panel_manager.h"
#include "shell/panel/panel_surface_style.h"
#include "shell/visuals/graph.h"
#include "system/format_units.h"
#include "system/system_monitor_service.h"
#include "ui/builders.h"
#include "ui/controls/box.h"
#include "ui/controls/button.h"
#include "ui/controls/flex.h"
#include "ui/controls/glyph.h"
#include "ui/controls/label.h"
#include "ui/controls/progress_bar.h"
#include "ui/controls/ring.h"
#include "ui/controls/separator.h"
#include "ui/palette.h"
#include "ui/style.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <dirent.h>
#include <fcntl.h>
#include <format>
#include <unistd.h>
#include <utility>

namespace {

  // Layout geometry matching Ano Shell's Liquid Glass Performance HUD
  constexpr float kTopRowHeight = 104.0F;
  constexpr float kTileWidth = 88.0F;
  constexpr float kTileRadius = 16.0F;
  constexpr float kDialSize = 54.0F;
  constexpr float kInnerDiscSize = 38.0F;
  constexpr float kRingThickness = 4.0F;
  constexpr float kNetGraphHeight = 34.0F;
  constexpr float kNetGraphLineWidth = 1.25F;
  constexpr float kNetGraphFillOpacity = 0.24F;
  constexpr float kProcHeaderHeight = 24.0F;
  constexpr float kProcCardHeight = 52.0F;
  constexpr float kProcCardRadius = 12.0F;
  constexpr float kProcBarHeight = 3.0F;
  constexpr float kSectionGap = 8.0F;
  constexpr float kTileGap = 8.0F;

  constexpr auto kRefreshInterval = std::chrono::milliseconds(1000);
  constexpr auto kProcessSampleInterval = std::chrono::milliseconds(2000);

  // Liquid Glass semantic accents (macOS/iOS 27 / Ano Shell palette)
  constexpr Color kCyanAccent{0.220F, 0.741F, 0.973F, 1.0F};     // #38bdf8
  constexpr Color kBlueAccent{0.376F, 0.647F, 0.980F, 1.0F};     // #60a5fa
  constexpr Color kLavenderAccent{0.655F, 0.545F, 0.980F, 1.0F}; // #a78bfa
  constexpr Color kEmeraldAccent{0.204F, 0.827F, 0.600F, 1.0F};  // #34d399
  constexpr Color kAmberAccent{1.000F, 0.624F, 0.039F, 1.0F};    // #ff9f0a
  constexpr Color kRedAccent{1.000F, 0.271F, 0.227F, 1.0F};      // #ff453a

  ColorSpec tintFill(Color tint, float alpha = 0.085F) noexcept { return fixedColorSpec(withAlpha(tint, alpha)); }

  ColorSpec tintBorder(Color tint, float alpha = 0.24F) noexcept { return fixedColorSpec(withAlpha(tint, alpha)); }

  ColorSpec glassTrackSpec() noexcept { return shell::panel_surface::specularRimColor(0.11F); }

  ColorSpec subtleGlassFill(float alpha = 0.065F) noexcept {
    if (shell::panel_surface::isLightGlassTheme()) {
      return fixedColorSpec(rgba(0.14F, 0.17F, 0.24F, alpha));
    }
    return fixedColorSpec(rgba(1.0F, 1.0F, 1.0F, alpha));
  }

  ColorSpec subtleGlassBorder(float alpha = 0.14F) noexcept { return shell::panel_surface::specularRimColor(alpha); }

  Color usageTint(double ratio, Color baseColor) noexcept {
    if (ratio >= 0.85) {
      return kRedAccent;
    }
    if (ratio >= 0.65) {
      return kAmberAccent;
    }
    return baseColor;
  }

  Color thermalTint(double tempC) noexcept {
    if (tempC >= 85.0) {
      return kRedAccent;
    }
    if (tempC >= 70.0) {
      return kAmberAccent;
    }
    if (tempC > 0.0 && tempC < 55.0) {
      return kCyanAccent;
    }
    return kBlueAccent;
  }

  Button::ButtonPalette makeSortPillPalette(float scale) {
    return Button::ButtonPalette{
        .borderWidth = 0.75F * scale,
        .normal =
            {
                .bg = fixedColorSpec(rgba(0.0F, 0.0F, 0.0F, 0.0F)),
                .border = fixedColorSpec(rgba(0.0F, 0.0F, 0.0F, 0.0F)),
                .label = colorSpecFromRole(ColorRole::OnSurfaceVariant),
            },
        .hover =
            {
                .bg = subtleGlassFill(0.08F),
                .border = subtleGlassBorder(0.12F),
                .label = colorSpecFromRole(ColorRole::OnSurface),
            },
        .pressed =
            {
                .bg = fixedColorSpec(withAlpha(kCyanAccent, 0.22F)),
                .border = fixedColorSpec(withAlpha(kCyanAccent, 0.42F)),
                .label = colorSpecFromRole(ColorRole::OnSurface),
            },
        .disabled =
            {
                .bg = fixedColorSpec(rgba(0.0F, 0.0F, 0.0F, 0.0F)),
                .border = fixedColorSpec(rgba(0.0F, 0.0F, 0.0F, 0.0F)),
                .label = scaleAlpha(colorSpecFromRole(ColorRole::OnSurfaceVariant), 0.5F),
            },
        .selected =
            Button::ButtonStateColors{
                .bg = fixedColorSpec(withAlpha(kCyanAccent, 0.24F)),
                .border = fixedColorSpec(withAlpha(kCyanAccent, 0.48F)),
                .label = colorSpecFromRole(ColorRole::OnSurface),
            },
    };
  }

  std::string formatCpuFrequency(double mhz, bool available) {
    if (!available || mhz <= 0.0) {
      return "--";
    }
    if (mhz >= 1000.0) {
      return std::format("{:.1F} GHz", mhz / 1000.0);
    }
    return std::format("{:.0F} MHz", mhz);
  }

  std::string formatCompactRam(std::uint64_t usedMb, std::uint64_t totalMb) {
    if (totalMb == 0) {
      return "--";
    }
    const double usedGib = static_cast<double>(usedMb) / 1024.0;
    const double totalGib = static_cast<double>(totalMb) / 1024.0;
    return std::format("{:.1F}/{:.0F}G", usedGib, totalGib);
  }

  std::string formatCompactGib(std::uint64_t bytes) {
    constexpr double kMib = 1024.0 * 1024.0;
    constexpr double kGib = 1024.0 * 1024.0 * 1024.0;
    const auto dbytes = static_cast<double>(bytes);
    if (dbytes >= kGib) {
      return std::format("{:.1F}G", dbytes / kGib);
    }
    return std::format("{:.0F}M", dbytes / kMib);
  }

  std::string formatGpuSub(const SystemStats& stats) {
    if (stats.gpuVramUsedBytes.has_value() && stats.gpuVramTotalBytes.has_value() && *stats.gpuVramTotalBytes > 0) {
      constexpr double kGib = 1024.0 * 1024.0 * 1024.0;
      const double used = static_cast<double>(*stats.gpuVramUsedBytes) / kGib;
      const double total = static_cast<double>(*stats.gpuVramTotalBytes) / kGib;
      return std::format("{:.1F}/{:.0F}G", used, total);
    }
    if (stats.gpuTempC.has_value()) {
      return std::format("{:.0F}°C", *stats.gpuTempC);
    }
    if (stats.gpuVramUsedBytes.has_value()) {
      return formatCompactGib(*stats.gpuVramUsedBytes);
    }
    return "GPU";
  }

  std::string formatPercentCompact(double pct) {
    if (pct >= 10.0) {
      return std::format("{:.0F}%", pct);
    }
    return std::format("{:.1F}%", pct);
  }

  bool parseUnsigned(std::string_view text, std::uint32_t& out) noexcept {
    if (text.empty()) {
      return false;
    }
    const char* begin = text.data();
    const char* end = begin + text.size();
    const auto [ptr, ec] = std::from_chars(begin, end, out);
    return ec == std::errc{} && ptr == end;
  }

  struct ParsedProcStat {
    std::string name;
    std::uint64_t ticks = 0;
    std::uint64_t startTime = 0;
    std::uint64_t rssPages = 0;
  };

  bool readProcStat(const char* statPath, ParsedProcStat& out) {
    const int fd = ::open(statPath, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
      return false;
    }
    char buf[1024];
    const ssize_t n = ::read(fd, buf, sizeof(buf));
    ::close(fd);
    if (n <= 0) {
      return false;
    }

    const std::string_view line(buf, static_cast<std::size_t>(n));
    const std::size_t openParen = line.find('(');
    const std::size_t closeParen = line.rfind(')');
    if (openParen == std::string_view::npos || closeParen == std::string_view::npos || closeParen <= openParen + 1) {
      return false;
    }
    if (closeParen + 2 >= line.size()) {
      return false;
    }

    out.name.assign(line.data() + openParen + 1, closeParen - openParen - 1);

    std::string_view rest = line.substr(closeParen + 2);
    std::uint64_t utime = 0;
    std::uint64_t stime = 0;
    std::uint64_t startTime = 0;
    std::int64_t rss = 0;

    // Tokens after ') ': 0=state, ..., 11=utime, 12=stime, ..., 19=starttime, ..., 21=rss.
    for (int idx = 0; idx <= 21; ++idx) {
      while (!rest.empty() && (rest.front() == ' ' || rest.front() == '\t')) {
        rest.remove_prefix(1);
      }
      if (rest.empty()) {
        return false;
      }
      const std::size_t sep = rest.find_first_of(" \t\n");
      const std::string_view token = sep == std::string_view::npos ? rest : rest.substr(0, sep);
      rest = sep == std::string_view::npos ? std::string_view{} : rest.substr(sep + 1);

      if (idx == 11) {
        const auto [p, ec] = std::from_chars(token.data(), token.data() + token.size(), utime);
        if (ec != std::errc{} || p != token.data() + token.size()) {
          return false;
        }
      } else if (idx == 12) {
        const auto [p, ec] = std::from_chars(token.data(), token.data() + token.size(), stime);
        if (ec != std::errc{} || p != token.data() + token.size()) {
          return false;
        }
      } else if (idx == 19) {
        const auto [p, ec] = std::from_chars(token.data(), token.data() + token.size(), startTime);
        if (ec != std::errc{} || p != token.data() + token.size()) {
          return false;
        }
      } else if (idx == 21) {
        const auto [p, ec] = std::from_chars(token.data(), token.data() + token.size(), rss);
        if (ec != std::errc{} || p != token.data() + token.size()) {
          return false;
        }
      }
    }

    out.ticks = utime + stime;
    out.startTime = startTime;
    out.rssPages = rss > 0 ? static_cast<std::uint64_t>(rss) : 0;
    return true;
  }

  template <typename TileStruct>
  std::unique_ptr<Flex> buildRingTile(
      TileStruct& out, std::string_view glyphName, std::string_view title, Color initialTint, float scale
  ) {
    auto dial = ui::node({.width = kDialSize * scale, .height = kDialSize * scale});

    // Outer circular gauge ring
    auto ring = std::make_unique<Ring>();
    ring->setSize(kDialSize * scale, kDialSize * scale);
    ring->setThickness(kRingThickness * scale);
    ring->setTrack(glassTrackSpec());
    ring->setFill(fixedColorSpec(initialTint));
    ring->setProgress(0.0F);
    out.ring = ring.get();
    dial->addChild(std::move(ring));

    // Inner crystalline glass disc
    const float discInset = (kDialSize - kInnerDiscSize) * 0.5F * scale;
    auto disc = ui::box({
        .out = &out.innerDisc,
        .fill = fixedColorSpec(withAlpha(initialTint, 0.10F)),
        .border = fixedColorSpec(withAlpha(initialTint, 0.28F)),
        .borderWidth = 0.75F * scale,
        .radius = (kInnerDiscSize * 0.5F) * scale,
        .width = kInnerDiscSize * scale,
        .height = kInnerDiscSize * scale,
        .configure = [](Box& box) { box.setSkipGlass(true); },
    });
    disc->setPosition(discInset, discInset);
    dial->addChild(std::move(disc));

    // Centered icon + tabular percentage inside the ring
    auto centerOverlay = ui::column(
        {
            .align = FlexAlign::Center,
            .justify = FlexJustify::Center,
            .gap = 0.5F * scale,
            .width = kDialSize * scale,
            .height = kDialSize * scale,
        },
        ui::glyph({
            .out = &out.icon,
            .glyph = std::string(glyphName),
            .glyphSize = 10.5F * scale,
            .color = fixedColorSpec(initialTint),
        }),
        ui::label({
            .out = &out.valueLabel,
            .text = "--%",
            .fontSize = 11.5F * scale,
            .fontWeight = FontWeight::Bold,
            .fontFeatures = "tnum",
            .color = colorSpecFromRole(ColorRole::OnSurface),
            .maxLines = 1,
            .textAlign = TextAlign::Center,
        })
    );
    centerOverlay->setPosition(0.0F, 0.0F);
    dial->addChild(std::move(centerOverlay));

    return ui::column(
        {
            .out = &out.card,
            .align = FlexAlign::Center,
            .justify = FlexJustify::Center,
            .gap = 2.5F * scale,
            .paddingV = 7.0F * scale,
            .paddingH = 6.0F * scale,
            .fill = tintFill(initialTint, 0.085F),
            .radius = kTileRadius * scale,
            .border = tintBorder(initialTint, 0.24F),
            .borderWidth = 1.0F * scale,
            .clipChildren = true,
            .width = kTileWidth * scale,
            .height = kTopRowHeight * scale,
            .configure = [](Flex& card) { card.setSkipGlass(true); },
        },
        std::move(dial),
        ui::label({
            .out = &out.titleLabel,
            .text = std::string(title),
            .fontSize = 9.5F * scale,
            .fontWeight = FontWeight::Bold,
            .color = colorSpecFromRole(ColorRole::OnSurface),
            .maxLines = 1,
            .textAlign = TextAlign::Center,
        }),
        ui::label({
            .out = &out.subLabel,
            .text = "--",
            .fontSize = 8.8F * scale,
            .fontWeight = FontWeight::Medium,
            .fontFeatures = "tnum",
            .color = colorSpecFromRole(ColorRole::OnSurfaceVariant),
            .maxWidth = (kTileWidth - 10.0F) * scale,
            .maxLines = 1,
            .textAlign = TextAlign::Center,
            .ellipsize = TextEllipsize::End,
        })
    );
  }

  template <typename TileStruct> void applyTileTint(TileStruct& tile, Color tint, float scale) {
    if (tile.card != nullptr) {
      tile.card->setFill(tintFill(tint, 0.085F));
      tile.card->setBorder(tintBorder(tint, 0.24F), 1.0F * scale);
    }
    if (tile.innerDisc != nullptr) {
      tile.innerDisc->setFill(fixedColorSpec(withAlpha(tint, 0.10F)));
      tile.innerDisc->setBorder(fixedColorSpec(withAlpha(tint, 0.28F)), 0.75F * scale);
    }
    if (tile.ring != nullptr) {
      tile.ring->setFill(fixedColorSpec(tint));
    }
    if (tile.icon != nullptr) {
      tile.icon->setColor(fixedColorSpec(tint));
    }
  }

} // namespace

PerformancePanel::PerformancePanel(SystemMonitorService* monitor) : m_monitor(monitor) {}

PerformancePanel::~PerformancePanel() {
  m_refreshTimer.stop();
  retainStats(false);
}

void PerformancePanel::create() {
  const float sc = contentScale();

  auto root = ui::column({
      .out = &m_root,
      .align = FlexAlign::Stretch,
      .gap = kSectionGap * sc,
  });

  // --- Top Row: 4 Liquid Glass Chronograph Ring Tiles + Dual-Channel Network Oscilloscope ---
  {
    auto topRow = ui::row({
        .align = FlexAlign::Stretch,
        .gap = kTileGap * sc,
        .height = kTopRowHeight * sc,
    });

    topRow->addChild(buildRingTile(m_cpuTile, "cpu-usage", i18n::tr("bar.widgets.sysmon.cpu"), kCyanAccent, sc));
    topRow->addChild(buildRingTile(m_tempTile, "cpu-temperature", "TEMP", kCyanAccent, sc));
    topRow->addChild(buildRingTile(m_ramTile, "memory", i18n::tr("bar.widgets.sysmon.ram"), kLavenderAccent, sc));
    topRow->addChild(buildRingTile(m_fourthTile, "storage", i18n::tr("bar.widgets.sysmon.disk"), kEmeraldAccent, sc));

    // Network oscilloscope card
    auto netCard = ui::column({
        .out = &m_netCard,
        .align = FlexAlign::Stretch,
        .gap = 2.0F * sc,
        .paddingV = 8.0F * sc,
        .paddingH = 10.0F * sc,
        .fill = tintFill(kCyanAccent, 0.085F),
        .radius = kTileRadius * sc,
        .border = tintBorder(kCyanAccent, 0.24F),
        .borderWidth = 1.0F * sc,
        .clipChildren = true,
        .height = kTopRowHeight * sc,
        .flexGrow = 1.0F,
        .configure = [](Flex& card) { card.setSkipGlass(true); },
    });

    // Header: NETWORK + live activity dot
    netCard->addChild(
        ui::row(
            {.align = FlexAlign::Center, .gap = 4.0F * sc},
            ui::label({
                .text = i18n::tr("control-center.system.titles.network"),
                .fontSize = 8.5F * sc,
                .fontWeight = FontWeight::Bold,
                .color = colorSpecFromRole(ColorRole::OnSurfaceVariant),
                .maxLines = 1,
                .flexGrow = 1.0F,
            }),
            ui::box({
                .out = &m_netActivityDot,
                .fill = fixedColorSpec(kEmeraldAccent),
                .radius = 3.0F * sc,
                .width = 6.0F * sc,
                .height = 6.0F * sc,
                .configure = [](Box& box) { box.setSkipGlass(true); },
            })
        )
    );

    // Download speed line (cyan)
    netCard->addChild(
        ui::row(
            {.align = FlexAlign::Center, .gap = 4.0F * sc},
            ui::glyph({
                .glyph = "download-speed",
                .glyphSize = 10.5F * sc,
                .color = fixedColorSpec(kCyanAccent),
            }),
            ui::label({
                .out = &m_netRxLabel,
                .text = "0 B/s",
                .fontSize = 11.0F * sc,
                .fontWeight = FontWeight::Bold,
                .fontFeatures = "tnum",
                .color = colorSpecFromRole(ColorRole::OnSurface),
                .maxLines = 1,
                .ellipsize = TextEllipsize::End,
                .flexGrow = 1.0F,
            })
        )
    );

    // Upload speed line (lavender)
    netCard->addChild(
        ui::row(
            {.align = FlexAlign::Center, .gap = 4.0F * sc},
            ui::glyph({
                .glyph = "upload-speed",
                .glyphSize = 9.5F * sc,
                .color = fixedColorSpec(kLavenderAccent),
            }),
            ui::label({
                .out = &m_netTxLabel,
                .text = "0 B/s",
                .fontSize = 9.5F * sc,
                .fontWeight = FontWeight::Medium,
                .fontFeatures = "tnum",
                .color = colorSpecFromRole(ColorRole::OnSurfaceVariant),
                .maxLines = 1,
                .ellipsize = TextEllipsize::End,
                .flexGrow = 1.0F,
            })
        )
    );

    // Dual-channel network sparkline
    auto netGraph = std::make_unique<Graph>();
    netGraph->setFillOpacity(kNetGraphFillOpacity);
    netGraph->setColor(fixedColorSpec(kCyanAccent));
    netGraph->setColor2(fixedColorSpec(kLavenderAccent));
    netGraph->setLineWidth(kNetGraphLineWidth * sc);
    m_netGraph = netGraph.get();
    netCard->addChild(std::move(netGraph));

    topRow->addChild(std::move(netCard));
    root->addChild(std::move(topRow));
  }

  // --- Hairline Glass Divider ---
  root->addChild(
      ui::separator({
          .color = shell::panel_surface::specularRimColor(0.14F),
          .thickness = 1.0F * sc,
          .spacing = 0.0F,
          .gradientEdges = true,
      })
  );

  // --- Processes Header Row: Icon + PROCESSES + Count/Load Pill | CPU/RAM Glass Pill Toggle + Close ---
  {
    const auto sortPalette = makeSortPillPalette(sc);

    auto sortPill = ui::row(
        {
            .align = FlexAlign::Center,
            .gap = 2.0F * sc,
            .padding = 2.0F * sc,
            .fill = subtleGlassFill(0.065F),
            .radius = 10.0F * sc,
            .border = subtleGlassBorder(0.14F),
            .borderWidth = 0.75F * sc,
            .configure = [](Flex& pill) { pill.setSkipGlass(true); },
        },
        ui::button({
            .out = &m_sortCpuButton,
            .text = i18n::tr("bar.widgets.sysmon.cpu"),
            .fontSize = 9.0F * sc,
            .selected = true,
            .customPalette = sortPalette,
            .minWidth = 34.0F * sc,
            .minHeight = 18.0F * sc,
            .paddingV = 1.5F * sc,
            .paddingH = 7.0F * sc,
            .radius = 8.0F * sc,
            .onClick =
                [this] {
                  if (m_procSortMode != ProcessSortMode::Cpu) {
                    m_procSortMode = ProcessSortMode::Cpu;
                    updateSortButtons();
                    m_lastProcSampleAt = {};
                    PanelManager::instance().refreshPanel("performance");
                  }
                },
        }),
        ui::button({
            .out = &m_sortRamButton,
            .text = i18n::tr("bar.widgets.sysmon.ram"),
            .fontSize = 9.0F * sc,
            .selected = false,
            .customPalette = sortPalette,
            .minWidth = 34.0F * sc,
            .minHeight = 18.0F * sc,
            .paddingV = 1.5F * sc,
            .paddingH = 7.0F * sc,
            .radius = 8.0F * sc,
            .onClick =
                [this] {
                  if (m_procSortMode != ProcessSortMode::Ram) {
                    m_procSortMode = ProcessSortMode::Ram;
                    updateSortButtons();
                    m_lastProcSampleAt = {};
                    PanelManager::instance().refreshPanel("performance");
                  }
                },
        })
    );

    auto metaPill = ui::row(
        {
            .align = FlexAlign::Center,
            .paddingV = 2.0F * sc,
            .paddingH = 8.0F * sc,
            .fill = subtleGlassFill(0.065F),
            .radius = 9.0F * sc,
            .border = subtleGlassBorder(0.13F),
            .borderWidth = 0.75F * sc,
            .configure = [](Flex& pill) { pill.setSkipGlass(true); },
        },
        ui::label({
            .out = &m_procMetaLabel,
            .text = "-- · load --",
            .fontSize = 9.2F * sc,
            .fontWeight = FontWeight::Medium,
            .fontFeatures = "tnum",
            .color = colorSpecFromRole(ColorRole::OnSurfaceVariant),
            .maxLines = 1,
            .ellipsize = TextEllipsize::End,
        })
    );

    auto procHeader = ui::row(
        {
            .align = FlexAlign::Center,
            .gap = 6.0F * sc,
            .height = kProcHeaderHeight * sc,
        },
        ui::glyph({
            .glyph = "performance",
            .glyphSize = 13.0F * sc,
            .color = fixedColorSpec(kCyanAccent),
        }),
        ui::label({
            .text = "PROCESSES",
            .fontSize = 9.8F * sc,
            .fontWeight = FontWeight::Bold,
            .color = colorSpecFromRole(ColorRole::OnSurface),
            .maxLines = 1,
        }),
        std::move(metaPill),
        ui::spacer(),
        std::move(sortPill),
        ui::button({
            .glyph = "close",
            .glyphSize = 10.5F * sc,
            .variant = ButtonVariant::Ghost,
            .minWidth = 22.0F * sc,
            .minHeight = 22.0F * sc,
            .padding = 3.0F * sc,
            .radius = 11.0F * sc,
            .onClick = [] { PanelManager::instance().closePanelById("performance"); },
        })
    );

    root->addChild(std::move(procHeader));
  }

  // --- Bottom Row: Top 3 Liquid Glass Process Cards ---
  {
    auto procRow = ui::row({
        .align = FlexAlign::Stretch,
        .gap = kTileGap * sc,
        .height = kProcCardHeight * sc,
    });

    for (std::size_t i = 0; i < kTopProcessCount; ++i) {
      auto& pc = m_procCards[i];

      auto bar = std::make_unique<ProgressBar>();
      bar->setFill(fixedColorSpec(kCyanAccent));
      bar->setTrack(glassTrackSpec());
      bar->setRadius((kProcBarHeight * 0.5F) * sc);
      bar->setProgress(0.0F);
      pc.bar = bar.get();

      auto card = ui::column(
          {
              .out = &pc.card,
              .align = FlexAlign::Stretch,
              .justify = FlexJustify::SpaceBetween,
              .gap = 3.0F * sc,
              .paddingV = 7.0F * sc,
              .paddingH = 10.0F * sc,
              .fill = tintFill(kCyanAccent, 0.075F),
              .radius = kProcCardRadius * sc,
              .border = tintBorder(kCyanAccent, 0.22F),
              .borderWidth = 1.0F * sc,
              .clipChildren = true,
              .height = kProcCardHeight * sc,
              .flexGrow = 1.0F,
              .configure = [](Flex& c) { c.setSkipGlass(true); },
          },
          // Top line: status dot + process name + right-aligned bold % / RAM value
          ui::row(
              {.align = FlexAlign::Center, .gap = 5.0F * sc},
              ui::box({
                  .out = &pc.dot,
                  .fill = fixedColorSpec(kCyanAccent),
                  .radius = 2.75F * sc,
                  .width = 5.5F * sc,
                  .height = 5.5F * sc,
                  .configure = [](Box& box) { box.setSkipGlass(true); },
              }),
              ui::label({
                  .out = &pc.nameLabel,
                  .text = "--",
                  .fontSize = 10.5F * sc,
                  .fontWeight = FontWeight::SemiBold,
                  .color = colorSpecFromRole(ColorRole::OnSurface),
                  .maxLines = 1,
                  .ellipsize = TextEllipsize::End,
                  .flexGrow = 1.0F,
              }),
              ui::label({
                  .out = &pc.primaryLabel,
                  .text = "--",
                  .fontSize = 10.5F * sc,
                  .fontWeight = FontWeight::Bold,
                  .fontFeatures = "tnum",
                  .color = fixedColorSpec(kCyanAccent),
                  .maxLines = 1,
              })
          ),
          // Middle line: #pid or ×count + secondary stat
          ui::row(
              {.align = FlexAlign::Center, .gap = 4.0F * sc},
              ui::label({
                  .out = &pc.metaLabel,
                  .text = "",
                  .fontSize = 8.8F * sc,
                  .fontWeight = FontWeight::Medium,
                  .fontFeatures = "tnum",
                  .color = scaleAlpha(colorSpecFromRole(ColorRole::OnSurface), 0.48F),
                  .maxLines = 1,
                  .ellipsize = TextEllipsize::End,
                  .flexGrow = 1.0F,
              }),
              ui::label({
                  .out = &pc.secondaryLabel,
                  .text = "",
                  .fontSize = 8.8F * sc,
                  .fontWeight = FontWeight::Medium,
                  .fontFeatures = "tnum",
                  .color = colorSpecFromRole(ColorRole::OnSurfaceVariant),
                  .maxLines = 1,
              })
          ),
          std::move(bar)
      );

      procRow->addChild(std::move(card));
    }

    root->addChild(std::move(procRow));
  }

  setRoot(std::move(root));
}

void PerformancePanel::onOpen(std::string_view /*context*/) {
  m_open = true;
  m_lastSampleAt = {};
  m_lastProcSampleAt = {};
  m_netSmoothMax = 1024.0;
  m_cpuTempPeak = 0.0;
  m_procCount = 0;
  m_prevProcSamples.clear();
  m_topProcesses.clear();
  retainStats(true);
  sampleTopProcesses();
  updateSortButtons();

  m_refreshTimer.startRepeating(kRefreshInterval, [this] {
    if (!m_open) {
      return;
    }
    PanelManager::instance().refreshPanel("performance");
  });
  PanelManager::instance().requestAnimationFrameForPanel("performance");
}

void PerformancePanel::onClose() {
  m_open = false;
  m_refreshTimer.stop();
  m_redrawLimiter.reset();
  retainStats(false);

  m_root = nullptr;
  m_lastWidth = 0.0F;
  m_lastHeight = 0.0F;
  m_cpuTile = {};
  m_tempTile = {};
  m_ramTile = {};
  m_fourthTile = {};
  m_netCard = nullptr;
  m_netActivityDot = nullptr;
  m_netRxLabel = nullptr;
  m_netTxLabel = nullptr;
  m_netGraph = nullptr;
  m_procMetaLabel = nullptr;
  m_sortCpuButton = nullptr;
  m_sortRamButton = nullptr;
  for (auto& card : m_procCards) {
    card = {};
  }

  m_graphInitialized = false;
  m_lastSampleAt = {};
  m_lastProcSampleAt = {};
  m_scrollProgress = 1.0F;
  m_netSmoothMax = 1024.0;
  m_cpuTempPeak = 0.0;
  m_procCount = 0;
  m_ramTotalBytes = 0;
  std::unordered_map<std::uint32_t, ProcessSample>{}.swap(m_prevProcSamples);
  m_topProcesses.clear();
  m_topProcesses.shrink_to_fit();
  clearReleasedRoot();
}

void PerformancePanel::onFrameTick(float /*deltaMs*/, Renderer& /*renderer*/) {
  if (!m_open || m_monitor == nullptr || !m_monitor->isRunning()) {
    m_redrawLimiter.reset();
    return;
  }

  if (!m_redrawLimiter.shouldStep([] { PanelManager::instance().requestAnimationFrameForPanel("performance"); })) {
    return;
  }

  const auto latestSampleAt = m_monitor->latestSampledAt();
  if (latestSampleAt != std::chrono::steady_clock::time_point{} && latestSampleAt != m_lastSampleAt) {
    PanelManager::instance().refreshPanel("performance");
  }

  m_scrollProgress = scrollProgressForSample(m_lastSampleAt);
  if (m_netGraph != nullptr) {
    m_netGraph->setScroll(m_scrollProgress);
  }
  if (m_monitor->historySampleInterval().count() > 0) {
    PanelManager::instance().requestAnimationFrameForPanel("performance");
  }
}

void PerformancePanel::onPanelCardOpacityChanged(float /*opacity*/) {
  // Liquid Glass tiles use calibrated translucent tint fills that remain legible across panel opacity modes.
}

void PerformancePanel::doLayout(Renderer& renderer, float width, float height) {
  if (m_root == nullptr) {
    return;
  }
  m_lastWidth = width;
  m_lastHeight = height;
  const float sc = contentScale();

  const float ringsTotalWidth = (kTileWidth * 4.0F + kTileGap * 4.0F) * sc;
  const float netCardWidth = std::max(80.0F * sc, width - ringsTotalWidth);
  const float netGraphWidth = std::max(40.0F * sc, netCardWidth - 20.0F * sc);

  if (m_netGraph != nullptr) {
    m_netGraph->setSize(netGraphWidth, kNetGraphHeight * sc);
    m_netGraph->setLineWidth(kNetGraphLineWidth * sc);
  }
  const float netLabelMaxW = std::max(1.0F, netGraphWidth - 16.0F * sc);
  if (m_netRxLabel != nullptr) {
    m_netRxLabel->setMaxWidth(netLabelMaxW);
  }
  if (m_netTxLabel != nullptr) {
    m_netTxLabel->setMaxWidth(netLabelMaxW);
  }

  const float procCardWidth =
      std::max(60.0F * sc, (width - kTileGap * sc * static_cast<float>(kTopProcessCount - 1)) / static_cast<float>(kTopProcessCount));
  const float procBarWidth = std::max(30.0F * sc, procCardWidth - 20.0F * sc);
  const float procNameMaxW = std::max(1.0F, procBarWidth - 52.0F * sc);
  const float procMetaMaxW = std::max(1.0F, procBarWidth - 58.0F * sc);
  for (auto& pc : m_procCards) {
    if (pc.nameLabel != nullptr) {
      pc.nameLabel->setMaxWidth(procNameMaxW);
    }
    if (pc.metaLabel != nullptr) {
      pc.metaLabel->setMaxWidth(procMetaMaxW);
    }
    if (pc.bar != nullptr) {
      pc.bar->setSize(procBarWidth, kProcBarHeight * sc);
    }
  }

  m_root->setSize(width, height);
  m_root->layout(renderer);
}

void PerformancePanel::doUpdate(Renderer& renderer) {
  if (!m_open) {
    return;
  }

  if (m_monitor != nullptr && m_monitor->isRunning()) {
    updateNetGraph(renderer);
  } else if (m_netGraph != nullptr) {
    m_netGraph->setValues({});
    m_netGraph->setValues2({});
    m_netGraph->sync(renderer);
    m_graphInitialized = false;
  }

  syncMetrics();

  const auto now = std::chrono::steady_clock::now();
  if (m_lastProcSampleAt == std::chrono::steady_clock::time_point{}
      || (now - m_lastProcSampleAt) >= kProcessSampleInterval) {
    sampleTopProcesses();
  }
  syncProcessCards();

  if (m_root != nullptr && m_root->layoutDirty() && m_lastWidth > 0.0F && m_lastHeight > 0.0F) {
    UiPhaseScope layoutPhase(UiPhase::Layout);
    doLayout(renderer, m_lastWidth, m_lastHeight);
  }
}

void PerformancePanel::retainStats(bool retain) {
  if (m_monitor == nullptr || retain == m_statsRetained) {
    return;
  }
  m_statsRetained = retain;
  if (retain) {
    m_monitor->retainCpuTemp();
    m_monitor->retainGpuTemp();
    m_monitor->retainGpuUsage();
    m_monitor->retainGpuVram();
    m_monitor->retainDiskPath("/");
    return;
  }
  m_monitor->releaseCpuTemp();
  m_monitor->releaseGpuTemp();
  m_monitor->releaseGpuUsage();
  m_monitor->releaseGpuVram();
  m_monitor->releaseDiskPath("/");
}

void PerformancePanel::updateNetGraph(Renderer& renderer) {
  if (m_netGraph == nullptr || m_monitor == nullptr || !m_monitor->isRunning()) {
    return;
  }

  const auto hist = m_monitor->netHistory(48);
  if (hist.size() < 4) {
    return;
  }

  const auto latestSampleAt = hist.back().sampledAt;
  if (latestSampleAt == m_lastSampleAt && m_graphInitialized) {
    return;
  }

  double peak = 1024.0;
  for (const auto& sample : hist) {
    peak = std::max({peak, sample.rxBytesPerSec, sample.txBytesPerSec});
  }
  m_netSmoothMax = m_netSmoothMax + (peak - m_netSmoothMax) * 0.35;
  const double ceiling = std::max(1024.0, m_netSmoothMax);

  const std::size_t n = hist.size();
  std::vector<float> rxNorm(n);
  std::vector<float> txNorm(n);
  for (std::size_t i = 0; i < n; ++i) {
    rxNorm[i] = static_cast<float>(std::clamp(hist[i].rxBytesPerSec / ceiling, 0.0, 1.0));
    txNorm[i] = static_cast<float>(std::clamp(hist[i].txBytesPerSec / ceiling, 0.0, 1.0));
  }

  m_netGraph->setValues(std::move(rxNorm));
  m_netGraph->setValues2(std::move(txNorm));
  m_netGraph->sync(renderer);

  m_graphInitialized = true;
  m_lastSampleAt = latestSampleAt;
  m_scrollProgress = scrollProgressForSample(m_lastSampleAt);
  m_netGraph->setScroll(m_scrollProgress);
}

void PerformancePanel::syncMetrics() {
  if (m_monitor == nullptr || !m_monitor->isRunning()) {
    return;
  }

  const float sc = contentScale();
  const auto stats = m_monitor->latest();
  m_ramTotalBytes = stats.ramTotalMb * 1024ULL * 1024ULL;

  // --- Process header count + load pill ---
  if (m_procMetaLabel != nullptr) {
    if (m_procCount > 0) {
      m_procMetaLabel->setText(std::format("{} · load {:.2F}", m_procCount, stats.loadAvg1));
    } else {
      m_procMetaLabel->setText(std::format("load {:.2F}", stats.loadAvg1));
    }
  }

  // --- Tile 1: CPU ---
  {
    const double cpuRatio = std::clamp(stats.cpuUsagePercent / 100.0, 0.0, 1.0);
    const Color tint = usageTint(cpuRatio, kCyanAccent);
    applyTileTint(m_cpuTile, tint, sc);
    if (m_cpuTile.ring != nullptr) {
      m_cpuTile.ring->setProgress(static_cast<float>(cpuRatio));
    }
    if (m_cpuTile.valueLabel != nullptr) {
      m_cpuTile.valueLabel->setText(std::format("{:.0F}%", stats.cpuUsagePercent));
    }
    if (m_cpuTile.subLabel != nullptr) {
      m_cpuTile.subLabel->setText(formatCpuFrequency(stats.cpuFreqMhz, stats.cpuFreqAvailable));
    }
  }

  // --- Tile 2: TEMP ---
  {
    const double tempC = stats.cpuTempC.value_or(0.0);
    if (tempC > m_cpuTempPeak) {
      m_cpuTempPeak = tempC;
    }
    const double tempRatio = tempC > 0.0 ? std::clamp((tempC - 35.0) / 60.0, 0.0, 1.0) : 0.0;
    const Color tint = thermalTint(tempC);
    applyTileTint(m_tempTile, tint, sc);
    if (m_tempTile.ring != nullptr) {
      m_tempTile.ring->setProgress(static_cast<float>(tempRatio));
    }
    if (m_tempTile.valueLabel != nullptr) {
      m_tempTile.valueLabel->setText(tempC > 0.0 ? std::format("{:.0F}°", tempC) : "--");
    }
    if (m_tempTile.subLabel != nullptr) {
      m_tempTile.subLabel->setText(m_cpuTempPeak > 0.0 ? std::format("Max {:.0F}°", m_cpuTempPeak) : "CPU");
    }
  }

  // --- Tile 3: RAM ---
  {
    const double ramRatio = std::clamp(stats.ramUsagePercent / 100.0, 0.0, 1.0);
    const Color tint = usageTint(ramRatio, kLavenderAccent);
    applyTileTint(m_ramTile, tint, sc);
    if (m_ramTile.ring != nullptr) {
      m_ramTile.ring->setProgress(static_cast<float>(ramRatio));
    }
    if (m_ramTile.valueLabel != nullptr) {
      m_ramTile.valueLabel->setText(std::format("{:.0F}%", stats.ramUsagePercent));
    }
    if (m_ramTile.subLabel != nullptr) {
      m_ramTile.subLabel->setText(formatCompactRam(stats.ramUsedMb, stats.ramTotalMb));
    }
  }

  // --- Tile 4: GPU (if available) else DISK (/) ---
  {
    const bool hasGpu = stats.gpuUsagePercent.has_value() || stats.gpuVramUsedBytes.has_value();
    if (hasGpu) {
      double gpuPct = 0.0;
      if (stats.gpuUsagePercent.has_value()) {
        gpuPct = *stats.gpuUsagePercent;
      } else if (stats.gpuVramUsedBytes.has_value() && stats.gpuVramTotalBytes.has_value()
                 && *stats.gpuVramTotalBytes > 0) {
        gpuPct = (static_cast<double>(*stats.gpuVramUsedBytes) / static_cast<double>(*stats.gpuVramTotalBytes)) * 100.0;
      }
      const double gpuRatio = std::clamp(gpuPct / 100.0, 0.0, 1.0);
      const Color tint = usageTint(gpuRatio, kEmeraldAccent);
      applyTileTint(m_fourthTile, tint, sc);
      if (m_fourthTile.icon != nullptr) {
        m_fourthTile.icon->setGlyph("gpu-usage");
      }
      if (m_fourthTile.titleLabel != nullptr) {
        m_fourthTile.titleLabel->setText("GPU");
      }
      if (m_fourthTile.ring != nullptr) {
        m_fourthTile.ring->setProgress(static_cast<float>(gpuRatio));
      }
      if (m_fourthTile.valueLabel != nullptr) {
        m_fourthTile.valueLabel->setText(std::format("{:.0F}%", gpuPct));
      }
      if (m_fourthTile.subLabel != nullptr) {
        m_fourthTile.subLabel->setText(formatGpuSub(stats));
      }
    } else {
      const auto disk = m_monitor->diskStats("/");
      const double diskPct = disk.has_value() ? static_cast<double>(disk->usagePercent) : 0.0;
      const double diskRatio = std::clamp(diskPct / 100.0, 0.0, 1.0);
      const Color tint = usageTint(diskRatio, kEmeraldAccent);
      applyTileTint(m_fourthTile, tint, sc);
      if (m_fourthTile.icon != nullptr) {
        m_fourthTile.icon->setGlyph("storage");
      }
      if (m_fourthTile.titleLabel != nullptr) {
        m_fourthTile.titleLabel->setText("DISK");
      }
      if (m_fourthTile.ring != nullptr) {
        m_fourthTile.ring->setProgress(static_cast<float>(diskRatio));
      }
      if (m_fourthTile.valueLabel != nullptr) {
        m_fourthTile.valueLabel->setText(disk.has_value() ? std::format("{:.0F}%", diskPct) : "--%");
      }
      if (m_fourthTile.subLabel != nullptr) {
        m_fourthTile.subLabel->setText(disk.has_value() ? formatCompactGib(disk->availableBytes) : "--");
      }
    }
  }

  // --- Network Oscilloscope Card ---
  if (m_netRxLabel != nullptr) {
    m_netRxLabel->setText(FormatUnits::formatDecimalBytesPerSecond(stats.netRxBytesPerSec));
  }
  if (m_netTxLabel != nullptr) {
    m_netTxLabel->setText(FormatUnits::formatDecimalBytesPerSecond(stats.netTxBytesPerSec));
  }
  if (m_netActivityDot != nullptr) {
    const bool active = stats.netRxBytesPerSec > 128.0 || stats.netTxBytesPerSec > 128.0;
    m_netActivityDot->setFill(fixedColorSpec(active ? kCyanAccent : kEmeraldAccent));
  }
}

void PerformancePanel::sampleTopProcesses() {
  const auto now = std::chrono::steady_clock::now();
  const double elapsedSec = m_lastProcSampleAt != std::chrono::steady_clock::time_point{}
      ? std::chrono::duration<double>(now - m_lastProcSampleAt).count()
      : 0.0;
  m_lastProcSampleAt = now;

  static const double clkTck = [] {
    const long raw = sysconf(_SC_CLK_TCK);
    return raw > 0 ? static_cast<double>(raw) : 100.0;
  }();
  static const std::uint64_t pageSize = [] {
    const long raw = sysconf(_SC_PAGESIZE);
    return raw > 0 ? static_cast<std::uint64_t>(raw) : 4096ULL;
  }();
  const long numCpusRaw = sysconf(_SC_NPROCESSORS_ONLN);
  const double numCpus = numCpusRaw > 0 ? static_cast<double>(numCpusRaw) : 1.0;

  std::unordered_map<std::uint32_t, ProcessSample> nextSamples;
  nextSamples.reserve(std::max<std::size_t>(128, m_prevProcSamples.size()));

  std::unordered_map<std::string, TopProcessEntry> grouped;
  grouped.reserve(128);

  std::uint32_t totalProcs = 0;
  DIR* procDir = ::opendir("/proc");
  if (procDir != nullptr) {
    ParsedProcStat parsed;
    char statPath[64];
    while (const dirent* entry = ::readdir(procDir)) {
      const char first = entry->d_name[0];
      if (first < '0' || first > '9') {
        continue;
      }
      std::uint32_t pid = 0;
      if (!parseUnsigned(entry->d_name, pid)) {
        continue;
      }

      const int pathLen = std::snprintf(statPath, sizeof(statPath), "/proc/%s/stat", entry->d_name);
      if (pathLen <= 0 || static_cast<std::size_t>(pathLen) >= sizeof(statPath)) {
        continue;
      }
      if (!readProcStat(statPath, parsed)) {
        continue;
      }

      ++totalProcs;
      nextSamples.emplace(pid, ProcessSample{.ticks = parsed.ticks, .startTime = parsed.startTime});

      double cpuPct = 0.0;
      if (elapsedSec > 0.05) {
        if (const auto it = m_prevProcSamples.find(pid);
            it != m_prevProcSamples.end() && it->second.startTime == parsed.startTime
            && parsed.ticks >= it->second.ticks) {
          const double deltaTicks = static_cast<double>(parsed.ticks - it->second.ticks);
          cpuPct = std::clamp((deltaTicks / clkTck) / (elapsedSec * numCpus) * 100.0, 0.0, 100.0);
        }
      }

      const std::uint64_t rssBytes = parsed.rssPages * pageSize;
      if (rssBytes == 0 && cpuPct <= 0.0) {
        continue;
      }

      if (const auto it = grouped.find(parsed.name); it != grouped.end()) {
        it->second.count += 1;
        it->second.cpuPercent = std::min(100.0, it->second.cpuPercent + cpuPct);
        it->second.rssBytes += rssBytes;
      } else {
        auto key = parsed.name;
        grouped.emplace(
            std::move(key),
            TopProcessEntry{
                .name = std::move(parsed.name),
                .pid = pid,
                .count = 1,
                .cpuPercent = cpuPct,
                .rssBytes = rssBytes,
            }
        );
      }
    }
    ::closedir(procDir);
  }

  m_procCount = totalProcs;
  m_prevProcSamples = std::move(nextSamples);

  std::vector<TopProcessEntry> entries;
  entries.reserve(grouped.size());
  for (auto& [_, entry] : grouped) {
    entries.push_back(std::move(entry));
  }

  auto comparator = [mode = m_procSortMode](const TopProcessEntry& a, const TopProcessEntry& b) {
    if (mode == ProcessSortMode::Ram) {
      if (a.rssBytes != b.rssBytes) {
        return a.rssBytes > b.rssBytes;
      }
      return a.cpuPercent > b.cpuPercent;
    }
    if (std::abs(a.cpuPercent - b.cpuPercent) > 0.05) {
      return a.cpuPercent > b.cpuPercent;
    }
    return a.rssBytes > b.rssBytes;
  };

  if (entries.size() > kTopProcessCount) {
    std::partial_sort(
        entries.begin(), entries.begin() + static_cast<std::ptrdiff_t>(kTopProcessCount), entries.end(), comparator
    );
    entries.resize(kTopProcessCount);
  } else {
    std::sort(entries.begin(), entries.end(), comparator);
  }

  m_topProcesses = std::move(entries);
}

void PerformancePanel::syncProcessCards() {
  const float sc = contentScale();

  for (std::size_t i = 0; i < kTopProcessCount; ++i) {
    const auto& pc = m_procCards[i];
    if (pc.card == nullptr) {
      continue;
    }
    if (i >= m_topProcesses.size()) {
      pc.card->setVisible(false);
      continue;
    }

    const auto& proc = m_topProcesses[i];
    pc.card->setVisible(true);

    const double ramShare = m_ramTotalBytes > 0
        ? std::clamp(static_cast<double>(proc.rssBytes) / static_cast<double>(m_ramTotalBytes), 0.0, 1.0)
        : 0.0;
    const double cpuShare = std::clamp(proc.cpuPercent / 100.0, 0.0, 1.0);
    const bool ramMode = m_procSortMode == ProcessSortMode::Ram;
    const double barRatio = ramMode ? ramShare : (cpuShare > 0.005 ? cpuShare : ramShare);

    Color tint = ramMode ? kLavenderAccent : kCyanAccent;
    if (ramMode) {
      if (ramShare >= 0.35) {
        tint = kRedAccent;
      } else if (ramShare >= 0.18) {
        tint = kAmberAccent;
      }
    } else {
      if (proc.cpuPercent >= 50.0) {
        tint = kRedAccent;
      } else if (proc.cpuPercent >= 20.0) {
        tint = kAmberAccent;
      }
    }

    pc.card->setFill(tintFill(tint, 0.075F));
    pc.card->setBorder(tintBorder(tint, 0.22F), 1.0F * sc);
    if (pc.dot != nullptr) {
      pc.dot->setFill(fixedColorSpec(tint));
    }
    if (pc.nameLabel != nullptr) {
      pc.nameLabel->setText(proc.name);
    }
    if (pc.primaryLabel != nullptr) {
      pc.primaryLabel->setColor(fixedColorSpec(tint));
      pc.primaryLabel->setText(ramMode ? formatCompactGib(proc.rssBytes) : formatPercentCompact(proc.cpuPercent));
    }
    if (pc.metaLabel != nullptr) {
      pc.metaLabel->setText(proc.count > 1 ? std::format("×{}", proc.count) : std::format("#{}", proc.pid));
    }
    if (pc.secondaryLabel != nullptr) {
      pc.secondaryLabel->setText(
          ramMode ? (formatPercentCompact(proc.cpuPercent) + " CPU") : formatCompactGib(proc.rssBytes)
      );
    }
    if (pc.bar != nullptr) {
      pc.bar->setFill(fixedColorSpec(tint));
      pc.bar->setProgress(static_cast<float>(barRatio));
    }
  }
}

void PerformancePanel::updateSortButtons() {
  if (m_sortCpuButton != nullptr) {
    m_sortCpuButton->setSelected(m_procSortMode == ProcessSortMode::Cpu);
  }
  if (m_sortRamButton != nullptr) {
    m_sortRamButton->setSelected(m_procSortMode == ProcessSortMode::Ram);
  }
}

float PerformancePanel::scrollProgressForSample(std::chrono::steady_clock::time_point sampledAt) const {
  if (sampledAt == std::chrono::steady_clock::time_point{}) {
    return 1.0F;
  }
  const auto sampleInterval = m_monitor != nullptr ? m_monitor->historySampleInterval()
                                                   : std::chrono::steady_clock::duration{std::chrono::seconds(1)};
  if (sampleInterval.count() <= 0) {
    return 1.0F;
  }
  const auto elapsed = std::chrono::steady_clock::now() - sampledAt;
  const auto clamped = std::clamp(elapsed, std::chrono::steady_clock::duration::zero(), sampleInterval);
  return std::chrono::duration<float>(clamped).count() / std::chrono::duration<float>(sampleInterval).count();
}
