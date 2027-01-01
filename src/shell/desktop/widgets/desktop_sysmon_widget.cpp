#include "shell/desktop/widgets/desktop_sysmon_widget.h"

#include "config/config_service.h"
#include "render/core/renderer.h"
#include "render/scene/node.h"
#include "render/text/glyph_registry.h"
#include "shell/panel/panel_surface_style.h"
#include "shell/visuals/graph.h"
#include "system/format_units.h"
#include "system/system_monitor_service.h"
#include "ui/builders.h"
#include "ui/controls/box.h"
#include "ui/controls/ring.h"
#include "ui/style.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <utility>
#include <vector>

namespace {

  constexpr float kBaseWidth = 200.0F;
  constexpr float kBaseHeight = 76.0F;
  constexpr float kGraphLineWidth = 1.75F;
  constexpr float kShadowAlpha = 0.28F;
  constexpr float kPillPadH = 10.0F;
  constexpr float kPillPadV = 4.0F;
  constexpr float kDialSize = 72.0F;
  constexpr float kInnerDiscSize = 52.0F;
  constexpr float kRingThickness = 4.5F;
  constexpr double kBytesPerMb = 1000.0 * 1000.0;
  constexpr double kFreqFallbackCeilingMhz = 5000.0;

  // Ano Shell Liquid Glass semantic accents (matching PerformancePanel)
  constexpr Color kCyanAccent{0.220F, 0.741F, 0.973F, 1.0F};     // #38bdf8 (CPU / NetRx)
  constexpr Color kBlueAccent{0.376F, 0.647F, 0.980F, 1.0F};     // #60a5fa (Thermal mid)
  constexpr Color kLavenderAccent{0.655F, 0.545F, 0.980F, 1.0F}; // #a78bfa (RAM / Swap / NetTx)
  constexpr Color kEmeraldAccent{0.204F, 0.827F, 0.600F, 1.0F};  // #34d399 (GPU / VRAM)
  constexpr Color kAmberAccent{1.000F, 0.624F, 0.039F, 1.0F};    // #ff9f0a
  constexpr Color kRedAccent{1.000F, 0.271F, 0.227F, 1.0F};      // #ff453a

  bool isNetStat(DesktopSysmonStat stat) noexcept {
    return stat == DesktopSysmonStat::NetRx || stat == DesktopSysmonStat::NetTx;
  }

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

  double gradientFactor(double value, double activityThreshold, double criticalThreshold) {
    constexpr double kActivityOnset = 0.25;
    const double clampedValue = std::max(value, 0.0);
    const double clampedCritical = std::max(criticalThreshold, 0.0);
    if (clampedCritical <= 0.0 || clampedValue <= 0.0) {
      return 0.0;
    }

    const double clampedActivity = std::clamp(activityThreshold, 0.0, clampedCritical);
    if (clampedValue <= clampedActivity) {
      return 0.0;
    }
    if (clampedValue >= clampedCritical) {
      return 1.0;
    }
    const double t = (clampedValue - clampedActivity) / (clampedCritical - clampedActivity);
    return kActivityOnset + (1.0 - kActivityOnset) * t;
  }

  bool needsCpuTemp(DesktopSysmonStat stat) { return stat == DesktopSysmonStat::CpuTemp; }
  bool needsGpuTemp(DesktopSysmonStat stat) { return stat == DesktopSysmonStat::GpuTemp; }
  bool needsGpuUsage(DesktopSysmonStat stat) { return stat == DesktopSysmonStat::GpuUsage; }
  bool needsGpuVram(DesktopSysmonStat stat) {
    return stat == DesktopSysmonStat::GpuVram || stat == DesktopSysmonStat::GpuVramUsed;
  }

} // namespace

DesktopSysmonWidget::DesktopSysmonWidget(SystemMonitorService* monitor, Options options)
    : m_monitor(monitor), m_config(options.config), m_stat(options.stat), m_stat2(options.stat2),
      m_displayMode(options.displayMode), m_gaugeLayout(options.gaugeLayout), m_lineColor(options.lineColor),
      m_lineColor2(options.lineColor2), m_highlightColor(options.highlightColor),
      m_networkInterface(std::move(options.networkInterface)), m_networkSpeedUnit(options.networkSpeedUnit),
      m_networkSpeedLabelStyle(options.networkSpeedLabelStyle),
      m_networkSpeedDecimalPlaces(options.networkSpeedDecimalPlaces), m_showLabel(options.showLabel),
      m_labelMinWidth(options.labelMinWidth), m_shadow(options.shadow) {
  if (m_monitor != nullptr) {
    if (needsCpuTemp(m_stat)) {
      m_monitor->retainCpuTemp();
    }
    if (needsGpuTemp(m_stat)) {
      m_monitor->retainGpuTemp();
    }
    if (needsGpuUsage(m_stat)) {
      m_monitor->retainGpuUsage();
    }
    if (needsGpuVram(m_stat)) {
      m_monitor->retainGpuVram();
    }
    if (m_stat2.has_value() && needsCpuTemp(*m_stat2)) {
      m_monitor->retainCpuTemp();
    }
    if (m_stat2.has_value() && needsGpuTemp(*m_stat2)) {
      m_monitor->retainGpuTemp();
    }
    if (m_stat2.has_value() && needsGpuUsage(*m_stat2)) {
      m_monitor->retainGpuUsage();
    }
    if (m_stat2.has_value() && needsGpuVram(*m_stat2)) {
      m_monitor->retainGpuVram();
    }
  }
}

DesktopSysmonWidget::~DesktopSysmonWidget() {
  if (m_monitor != nullptr) {
    if (needsCpuTemp(m_stat)) {
      m_monitor->releaseCpuTemp();
    }
    if (needsGpuTemp(m_stat)) {
      m_monitor->releaseGpuTemp();
    }
    if (needsGpuUsage(m_stat)) {
      m_monitor->releaseGpuUsage();
    }
    if (needsGpuVram(m_stat)) {
      m_monitor->releaseGpuVram();
    }
    if (m_stat2.has_value() && needsCpuTemp(*m_stat2)) {
      m_monitor->releaseCpuTemp();
    }
    if (m_stat2.has_value() && needsGpuTemp(*m_stat2)) {
      m_monitor->releaseGpuTemp();
    }
    if (m_stat2.has_value() && needsGpuUsage(*m_stat2)) {
      m_monitor->releaseGpuUsage();
    }
    if (m_stat2.has_value() && needsGpuVram(*m_stat2)) {
      m_monitor->releaseGpuVram();
    }
  }
}

void DesktopSysmonWidget::create() {
  auto rootNode = ui::node({});
  const ColorSpec shadow = colorSpecFromRole(ColorRole::Shadow, kShadowAlpha);

  if (m_displayMode == DesktopSysmonDisplayMode::Graph) {
    auto pill1 = ui::box({
        .out = &m_pill1,
        .configure = [](Box& box) { box.setSkipGlass(true); },
    });
    rootNode->addChild(std::move(pill1));
    if (m_stat2.has_value()) {
      auto pill2 = ui::box({
          .out = &m_pill2,
          .configure = [](Box& box) { box.setSkipGlass(true); },
      });
      rootNode->addChild(std::move(pill2));
    }

    auto graph = std::make_unique<Graph>();
    graph->setLineWidth(kGraphLineWidth);
    graph->setFillOpacity(0.24F);
    m_graph = static_cast<Graph*>(rootNode->addChild(std::move(graph)));

    auto glyph = ui::glyph({
        .out = &m_glyph,
        .glyph = glyphName(m_stat),
    });
    rootNode->addChild(std::move(glyph));

    if (m_stat2.has_value()) {
      auto glyph2 = ui::glyph({
          .out = &m_glyph2,
          .glyph = glyphName(*m_stat2),
      });
      rootNode->addChild(std::move(glyph2));
    }

    if (m_showLabel) {
      auto label = ui::label({
          .out = &m_label,
          .fontWeight = FontWeight::SemiBold,
          .fontFeatures = "tnum",
          .minWidth = m_labelMinWidth > 0.0F ? std::optional<float>{m_labelMinWidth} : std::nullopt,
      });
      if (m_shadow) {
        label->setShadow(shadow, 0.0F, 1.0F);
      }
      rootNode->addChild(std::move(label));

      if (m_stat2.has_value()) {
        if (isNetworkGraph()) {
          auto sep = ui::label({
              .out = &m_netSepLabel,
              .text = "/",
              .fontWeight = FontWeight::Medium,
              .color = colorSpecFromRole(ColorRole::OnSurfaceVariant),
          });
          if (m_shadow) {
            sep->setShadow(shadow, 0.0F, 1.0F);
          }
          rootNode->addChild(std::move(sep));
        }

        auto label2 = ui::label({
            .out = &m_label2,
            .fontWeight = FontWeight::SemiBold,
            .fontFeatures = "tnum",
        });
        if (m_shadow) {
          label2->setShadow(shadow, 0.0F, 1.0F);
        }
        rootNode->addChild(std::move(label2));
      }
    }
  } else {
    // Ano Shell circular chronograph Ring gauge + inner translucent glass disc
    auto ring = std::make_unique<Ring>();
    ring->setThickness(kRingThickness);
    ring->setTrack(shell::panel_surface::specularRimColor(0.11F));
    ring->setProgress(0.0F);
    m_gaugeRing = static_cast<Ring*>(rootNode->addChild(std::move(ring)));

    auto disc = ui::box({
        .out = &m_gaugeDisc,
        .configure = [](Box& box) { box.setSkipGlass(true); },
    });
    rootNode->addChild(std::move(disc));

    auto glyph = ui::glyph({
        .out = &m_glyph,
        .glyph = glyphName(m_stat),
    });
    rootNode->addChild(std::move(glyph));

    if (m_showLabel) {
      auto label = ui::label({
          .out = &m_label,
          .fontWeight = FontWeight::Bold,
          .fontFeatures = "tnum",
          .minWidth = m_labelMinWidth > 0.0F ? std::optional<float>{m_labelMinWidth} : std::nullopt,
          .textAlign = TextAlign::Center,
      });
      if (m_shadow) {
        label->setShadow(shadow, 0.0F, 1.0F);
      }
      rootNode->addChild(std::move(label));
    }

    auto subLabel = ui::label({
        .out = &m_subLabel,
        .text = statSubLabel(m_stat),
        .fontWeight = FontWeight::Bold,
        .color = colorSpecFromRole(ColorRole::OnSurfaceVariant),
        .textAlign = TextAlign::Center,
    });
    if (m_shadow) {
      subLabel->setShadow(shadow, 0.0F, 1.0F);
    }
    rootNode->addChild(std::move(subLabel));
  }

  setRoot(std::move(rootNode));
}

bool DesktopSysmonWidget::needsFrameTick() const {
  if (m_displayMode == DesktopSysmonDisplayMode::Gauge) {
    if (m_monitor == nullptr || !m_monitor->isRunning()) {
      return false;
    }
    const auto latestSampleAt = m_monitor->latest().sampledAt;
    return latestSampleAt != std::chrono::steady_clock::time_point{} && latestSampleAt != m_lastSampleAt;
  }
  return !m_graphTickThrottled && m_scrollProgress < 1.0F;
}

void DesktopSysmonWidget::onFrameTick(float deltaMs, Renderer& renderer) {
  (void)deltaMs;
  if (m_displayMode == DesktopSysmonDisplayMode::Gauge) {
    if (m_monitor == nullptr || !m_monitor->isRunning()) {
      return;
    }
    const auto latestSampleAt = m_monitor->latest().sampledAt;
    if (latestSampleAt == std::chrono::steady_clock::time_point{} || latestSampleAt == m_lastSampleAt) {
      return;
    }
    if (!m_redrawLimiter.shouldStep([this] { requestFrameTick(); })) {
      return;
    }
    m_lastSampleAt = latestSampleAt;
    syncLabel();
    syncGaugeProgress(currentNormalized());
    syncValueColor();
    return;
  }

  if (!m_redrawLimiter.shouldStep([this] {
        m_graphTickThrottled = false;
        requestFrameTick();
      })) {
    m_graphTickThrottled = true;
    return;
  }
  m_graphTickThrottled = false;
  if (m_monitor != nullptr) {
    if (m_monitor->isRunning()) {
      const auto latestSampleAt = m_monitor->latest().sampledAt;
      if (latestSampleAt != std::chrono::steady_clock::time_point{} && latestSampleAt != m_lastSampleAt) {
        updateGraph(renderer);
        syncLabel();
      }
    } else {
      clearGraph();
      syncLabel();
    }
  }

  m_scrollProgress = scrollProgressForSample(m_lastSampleAt);
  if (m_graph != nullptr) {
    m_graph->setScroll(m_scrollProgress);
  }
  requestRedraw();
}

bool DesktopSysmonWidget::applySetting(
    const std::string& key, const WidgetSettingValue& value,
    const std::unordered_map<std::string, WidgetSettingValue>& allSettings, Renderer& renderer
) {
  if (key == "display" || key == "stat" || key == "stat2" || key == "show_label") {
    (void)value;
    (void)allSettings;
    (void)renderer;
    return false;
  }
  if (key == "gauge_layout") {
    if (const auto* v = std::get_if<std::string>(&value)) {
      m_gaugeLayout = *v == "vertical" ? DesktopSysmonGaugeLayout::Vertical : DesktopSysmonGaugeLayout::Horizontal;
      requestLayout();
      return true;
    }
    return false;
  }
  if (key == "highlight_color") {
    if (const auto* v = std::get_if<std::string>(&value)) {
      m_highlightColor = colorSpecFromConfigString(*v, key);
      syncValueColor();
      requestRedraw();
      return true;
    }
    return false;
  }
  if (key == "label_min_width") {
    if (const auto* v = std::get_if<std::int64_t>(&value)) {
      m_labelMinWidth = static_cast<float>(*v);
      if (m_label != nullptr) {
        m_label->setMinWidth(m_labelMinWidth > 0.0F ? m_labelMinWidth * m_contentScale : 0.0F);
      }
      requestLayout();
      return true;
    }
    return false;
  }
  if (key == "network_speed_unit") {
    if (const auto* v = std::get_if<std::string>(&value)) {
      m_networkSpeedUnit = FormatUnits::decimalByteRateUnitFromString(*v);
      syncLabel();
      requestRedraw();
      return true;
    }
    return false;
  }
  if (key == "network_speed_compact") {
    if (const auto* v = std::get_if<bool>(&value)) {
      m_networkSpeedLabelStyle = *v ? FormatUnits::ByteRateLabelStyle::Compact : FormatUnits::ByteRateLabelStyle::Full;
      syncLabel();
      requestRedraw();
      return true;
    }
    return false;
  }
  if (key == "network_speed_decimal_places") {
    if (const auto* v = std::get_if<std::int64_t>(&value)) {
      const auto decimalPlaces = std::clamp(
          *v, static_cast<std::int64_t>(FormatUnits::kMinCompactByteRateDecimalPlaces),
          static_cast<std::int64_t>(FormatUnits::kMaxCompactByteRateDecimalPlaces)
      );
      m_networkSpeedDecimalPlaces = static_cast<int>(decimalPlaces);
      syncLabel();
      requestRedraw();
      return true;
    }
    return false;
  }
  if (key == "color") {
    if (const auto* v = std::get_if<std::string>(&value)) {
      m_lineColor = colorSpecFromConfigString(*v, key);
      syncValueColor();
      if (m_displayMode == DesktopSysmonDisplayMode::Graph) {
        layout(renderer);
      } else {
        requestRedraw();
      }
      return true;
    }
    return false;
  }
  if (key == "color2") {
    if (const auto* v = std::get_if<std::string>(&value)) {
      m_lineColor2 = colorSpecFromConfigString(*v, key);
      layout(renderer);
      return true;
    }
    return false;
  }
  if (key == "shadow") {
    if (const auto* v = std::get_if<bool>(&value)) {
      m_shadow = *v;
      const ColorSpec shadow = colorSpecFromRole(ColorRole::Shadow, kShadowAlpha);
      for (Glyph* glyph : {m_glyph, m_glyph2}) {
        if (glyph != nullptr) {
          if (m_shadow) {
            glyph->setShadow(shadow, 0.0F, 1.0F);
          } else {
            glyph->clearShadow();
          }
        }
      }
      for (Label* label : {m_label, m_label2, m_subLabel, m_netSepLabel}) {
        if (label != nullptr) {
          if (m_shadow) {
            label->setShadow(shadow, 0.0F, 1.0F);
          } else {
            label->clearShadow();
          }
        }
      }
      return true;
    }
    return false;
  }
  return DesktopWidget::applySetting(key, value, allSettings, renderer);
}

void DesktopSysmonWidget::onFontFamilyChanged(const std::string& family, Renderer& /*renderer*/) {
  for (Label* label : {m_label, m_label2, m_subLabel, m_netSepLabel}) {
    if (label != nullptr) {
      label->setFontFamily(family);
    }
  }
}

void DesktopSysmonWidget::doLayout(Renderer& renderer) {
  if (root() == nullptr || m_glyph == nullptr) {
    return;
  }

  if (m_displayMode == DesktopSysmonDisplayMode::Gauge) {
    layoutGaugeMode(renderer);
    return;
  }
  layoutGraphMode(renderer);
}

void DesktopSysmonWidget::layoutGaugeMode(Renderer& renderer) {
  if (m_gaugeRing == nullptr || m_gaugeDisc == nullptr || m_glyph == nullptr) {
    return;
  }

  const float scale = m_contentScale;
  const float dialSize = std::round(kDialSize * scale);
  const float discSize = std::round(kInnerDiscSize * scale);
  const float ringThickness = std::max(2.5F, kRingThickness * scale);
  const float subGap = std::round(Style::spaceXs * scale);
  const ColorSpec shadow = colorSpecFromRole(ColorRole::Shadow, kShadowAlpha);

  if (m_shadow) {
    m_glyph->setShadow(shadow, 0.0F, 1.0F);
  } else {
    m_glyph->clearShadow();
  }

  if (m_label != nullptr) {
    m_glyph->setGlyphSize(12.0F * scale);
    m_glyph->measure(renderer);

    m_label->setFontSize(13.5F * scale);
    m_label->setMinWidth(m_labelMinWidth > 0.0F ? m_labelMinWidth * scale : 0.0F);
    m_label->measure(renderer);
  } else {
    m_glyph->setGlyphSize(20.0F * scale);
    m_glyph->measure(renderer);
  }

  float subW = 0.0F;
  float subH = 0.0F;
  if (m_subLabel != nullptr) {
    m_subLabel->setFontSize(9.5F * scale);
    m_subLabel->measure(renderer);
    subW = m_subLabel->width();
    subH = m_subLabel->height();
  }

  const float contentW = std::max(dialSize, subW);
  const float dialX = std::round((contentW - dialSize) * 0.5F);
  const float dialY = 0.0F;

  m_gaugeRing->setPosition(dialX, dialY);
  m_gaugeRing->setSize(dialSize, dialSize);
  m_gaugeRing->setThickness(ringThickness);

  const float discInset = std::round((dialSize - discSize) * 0.5F);
  m_gaugeDisc->setPosition(dialX + discInset, dialY + discInset);
  m_gaugeDisc->setSize(discSize, discSize);
  m_gaugeDisc->setRadius(discSize * 0.5F);

  if (m_label != nullptr) {
    const float innerGap = std::round(1.0F * scale);
    const float stackH = m_glyph->height() + innerGap + m_label->height();
    const float stackY = dialY + std::round((dialSize - stackH) * 0.5F);
    m_glyph->setPosition(dialX + std::round((dialSize - m_glyph->width()) * 0.5F), stackY);
    m_label->setPosition(
        dialX + std::round((dialSize - m_label->width()) * 0.5F), stackY + m_glyph->height() + innerGap
    );
  } else {
    m_glyph->setPosition(
        dialX + std::round((dialSize - m_glyph->width()) * 0.5F),
        dialY + std::round((dialSize - m_glyph->height()) * 0.5F)
    );
  }

  float totalH = dialSize;
  if (m_subLabel != nullptr) {
    m_subLabel->setPosition(std::round((contentW - subW) * 0.5F), dialSize + subGap);
    totalH += subGap + subH;
  }

  root()->setSize(contentW, totalH);
  syncGaugeProgress(currentNormalized());
  syncValueColor();
}

void DesktopSysmonWidget::layoutGraphMode(Renderer& renderer) {
  const float scale = m_contentScale;
  const float fontSize = Style::fontSizeCaption * scale;
  const float glyphSize = Style::baseGlyphSize * scale;
  const float groupGap = Style::spaceXs * scale;
  const float legendGap = Style::spaceSm * scale;
  const float pillPadH = std::round(kPillPadH * scale);
  const float pillPadV = std::round(kPillPadV * scale);
  const ColorSpec shadow = colorSpecFromRole(ColorRole::Shadow, kShadowAlpha);
  const ColorSpec color1 = effectiveGraphColor1();
  const ColorSpec color2 = effectiveGraphColor2();

  m_graph->setColor(color1);
  if (m_stat2.has_value()) {
    m_graph->setColor2(color2);
  }
  m_graph->setLineWidth(kGraphLineWidth * scale);

  const float totalW = kBaseWidth * scale;
  const float chartH = kBaseHeight * scale;
  const float pillBorderW = std::max(1.0F, std::round(scale));

  if (isNetworkGraph() && m_showLabel && m_label != nullptr) {
    // Sleek ↓ / ↑ Liquid Glass speed pill header above the smooth sparkline graph.
    if (m_glyph != nullptr) {
      m_glyph->setVisible(false);
    }
    if (m_glyph2 != nullptr) {
      m_glyph2->setVisible(false);
    }
    if (m_pill2 != nullptr) {
      m_pill2->setVisible(false);
    }

    m_label->setFontSize(fontSize);
    m_label->setColor(color1);
    m_label->measure(renderer);

    float innerW = m_label->width();
    float innerH = m_label->height();

    if (m_label2 != nullptr) {
      m_label2->setFontSize(fontSize);
      m_label2->setColor(color2);
      m_label2->measure(renderer);

      if (m_netSepLabel != nullptr) {
        m_netSepLabel->setVisible(true);
        m_netSepLabel->setFontSize(fontSize);
        m_netSepLabel->setColor(colorSpecFromRole(ColorRole::OnSurfaceVariant));
        m_netSepLabel->measure(renderer);
        innerW += groupGap + m_netSepLabel->width() + groupGap + m_label2->width();
        innerH = std::max({innerH, m_netSepLabel->height(), m_label2->height()});
      } else {
        innerW += legendGap + m_label2->width();
        innerH = std::max(innerH, m_label2->height());
      }
    }

    const float pillW = innerW + 2.0F * pillPadH;
    const float pillH = innerH + 2.0F * pillPadV;
    const float contentW = std::max(totalW, pillW);
    const float pillX = std::round((contentW - pillW) * 0.5F);
    const float pillY = 0.0F;

    if (m_pill1 != nullptr) {
      m_pill1->setVisible(true);
      m_pill1->setPosition(pillX, pillY);
      m_pill1->setSize(pillW, pillH);
      m_pill1->setFill(
          shell::panel_surface::isGlassMode() ? shell::panel_surface::specularRimColor(0.08F)
                                              : scaleAlpha(colorSpecFromRole(ColorRole::SurfaceContainer), 0.52F)
      );
      m_pill1->setBorder(shell::panel_surface::specularRimColor(0.16F), pillBorderW);
      m_pill1->setRadius(pillH * 0.5F);
    }

    float curX = pillX + pillPadH;
    m_label->setPosition(curX, pillY + std::round((pillH - m_label->height()) * 0.5F));
    curX += m_label->width();
    if (m_label2 != nullptr) {
      if (m_netSepLabel != nullptr) {
        curX += groupGap;
        m_netSepLabel->setPosition(curX, pillY + std::round((pillH - m_netSepLabel->height()) * 0.5F));
        curX += m_netSepLabel->width() + groupGap;
      } else {
        curX += legendGap;
      }
      m_label2->setPosition(curX, pillY + std::round((pillH - m_label2->height()) * 0.5F));
    }

    const float graphY = pillH + Style::spaceSm * scale;
    m_graph->setPosition(0.0F, graphY);
    m_graph->setSize(contentW, chartH);
    m_graph->sync(renderer);

    root()->setSize(contentW, graphY + chartH);
    return;
  }

  if (m_netSepLabel != nullptr) {
    m_netSepLabel->setVisible(false);
  }
  if (m_glyph != nullptr) {
    m_glyph->setVisible(true);
  }
  if (m_glyph2 != nullptr) {
    m_glyph2->setVisible(true);
  }

  auto measureGroup = [&](Glyph* glyph, Label* label, const ColorSpec& color, float& width, float& height) {
    glyph->setGlyphSize(glyphSize);
    glyph->setColor(color);
    if (m_shadow) {
      glyph->setShadow(shadow, 0.0F, 1.0F);
    }
    glyph->measure(renderer);
    width = glyph->width();
    height = glyph->height();
    if (label != nullptr) {
      label->setFontSize(fontSize);
      label->setColor(color);
      label->measure(renderer);
      width += groupGap + label->width();
      height = std::max(height, label->height());
    }
  };

  float w1 = 0.0F, h1 = 0.0F;
  measureGroup(m_glyph, m_label, color1, w1, h1);
  const float pillW1 = w1 + 2.0F * pillPadH;
  const float pillH1 = h1 + 2.0F * pillPadV;

  float w2 = 0.0F, h2 = 0.0F;
  float pillW2 = 0.0F;
  float pillH2 = 0.0F;
  if (m_glyph2 != nullptr) {
    measureGroup(m_glyph2, m_label2, color2, w2, h2);
    pillW2 = w2 + 2.0F * pillPadH;
    pillH2 = h2 + 2.0F * pillPadV;
  }

  const float headerW = (m_glyph2 != nullptr) ? (pillW1 + legendGap + pillW2) : pillW1;
  const float headerH = std::max(pillH1, pillH2);
  const float contentW = std::max(totalW, headerW);

  m_graph->setPosition(0.0F, 0.0F);
  m_graph->setSize(contentW, chartH);
  m_graph->sync(renderer);

  const float headerY = chartH + Style::spaceMd * scale;
  float x = std::round((contentW - headerW) * 0.5F);
  const ColorSpec pillBorder = shell::panel_surface::specularRimColor(0.14F);

  auto placeGroup = [&](Box* pill, Glyph* glyph, Label* label, const ColorSpec& color, float pillW, float pillH) {
    const float pillY = headerY + std::round((headerH - pillH) * 0.5F);
    if (pill != nullptr) {
      pill->setVisible(true);
      pill->setPosition(x, pillY);
      pill->setSize(pillW, pillH);
      pill->setFill(scaleAlpha(color, 0.14F));
      pill->setBorder(pillBorder, pillBorderW);
      pill->setRadius(pillH * 0.5F);
    }
    float innerX = x + pillPadH;
    glyph->setPosition(innerX, pillY + std::round((pillH - glyph->height()) * 0.5F));
    innerX += glyph->width();
    if (label != nullptr) {
      innerX += groupGap;
      label->setPosition(innerX, pillY + std::round((pillH - label->height()) * 0.5F));
    }
    x += pillW;
  };

  placeGroup(m_pill1, m_glyph, m_label, color1, pillW1, pillH1);
  if (m_glyph2 != nullptr) {
    x += legendGap;
    placeGroup(m_pill2, m_glyph2, m_label2, color2, pillW2, pillH2);
  }

  root()->setSize(contentW, headerY + headerH);
}

void DesktopSysmonWidget::doUpdate(Renderer& renderer) {
  if (m_monitor == nullptr) {
    return;
  }

  if (m_displayMode == DesktopSysmonDisplayMode::Gauge) {
    m_lastSampleAt = m_monitor->isRunning() ? m_monitor->latest().sampledAt : std::chrono::steady_clock::time_point{};
    syncLabel();
    syncGaugeProgress(currentNormalized());
    syncValueColor();
    return;
  }

  if (m_monitor->isRunning()) {
    updateGraph(renderer);
  } else {
    clearGraph();
  }
  syncLabel();
}

void DesktopSysmonWidget::syncGaugeProgress(double normalized) {
  if (m_gaugeRing == nullptr) {
    return;
  }

  m_gaugeRing->setProgress(static_cast<float>(std::clamp(normalized, 0.0, 1.0)));
  requestRedraw();
}

void DesktopSysmonWidget::syncValueColor() {
  const Color accentColor = resolveGaugeAccentColor();
  if (m_glyph != nullptr) {
    m_glyph->setColor(fixedColorSpec(accentColor));
  }
  if (m_label != nullptr) {
    if (m_displayMode == DesktopSysmonDisplayMode::Gauge) {
      m_label->setColor(colorSpecFromRole(ColorRole::OnSurface));
    } else {
      m_label->setColor(accentColor);
    }
  }
  if (m_gaugeRing != nullptr) {
    m_gaugeRing->setFill(fixedColorSpec(accentColor));
    m_gaugeRing->setTrack(shell::panel_surface::specularRimColor(0.11F));
  }
  if (m_gaugeDisc != nullptr) {
    m_gaugeDisc->setFill(fixedColorSpec(withAlpha(accentColor, 0.11F)));
    m_gaugeDisc->setBorder(fixedColorSpec(withAlpha(accentColor, 0.28F)), std::max(0.75F, 0.75F * m_contentScale));
  }
}

bool DesktopSysmonWidget::isNetworkGraph() const noexcept {
  return m_displayMode == DesktopSysmonDisplayMode::Graph
      && (isNetStat(m_stat) || (m_stat2.has_value() && isNetStat(*m_stat2)));
}

ColorSpec DesktopSysmonWidget::effectiveGraphColor1() const {
  if (isNetworkGraph() && m_lineColor == colorSpecFromRole(ColorRole::Primary)) {
    return fixedColorSpec(m_stat == DesktopSysmonStat::NetTx ? kLavenderAccent : kCyanAccent);
  }
  return m_lineColor;
}

ColorSpec DesktopSysmonWidget::effectiveGraphColor2() const {
  if (isNetworkGraph() && m_stat2.has_value() && m_lineColor2 == colorSpecFromRole(ColorRole::Secondary)) {
    return fixedColorSpec(*m_stat2 == DesktopSysmonStat::NetRx ? kCyanAccent : kLavenderAccent);
  }
  return m_lineColor2;
}

Color DesktopSysmonWidget::resolveGaugeAccentColor() const {
  const bool useSemanticDefault = m_lineColor == colorSpecFromRole(ColorRole::Primary);
  if (!useSemanticDefault) {
    return currentValueColor(m_lineColor);
  }

  const double ratio = currentNormalized();
  switch (m_stat) {
  case DesktopSysmonStat::CpuUsage:
  case DesktopSysmonStat::CpuFreq:
    return usageTint(ratio, kCyanAccent);
  case DesktopSysmonStat::CpuTemp:
    return thermalTint(currentGradientValue());
  case DesktopSysmonStat::GpuTemp:
    return thermalTint(currentGradientValue());
  case DesktopSysmonStat::RamPct:
  case DesktopSysmonStat::SwapPct:
    return usageTint(ratio, kLavenderAccent);
  case DesktopSysmonStat::GpuUsage:
  case DesktopSysmonStat::GpuVram:
  case DesktopSysmonStat::GpuVramUsed:
    return usageTint(ratio, kEmeraldAccent);
  case DesktopSysmonStat::NetRx:
    return kCyanAccent;
  case DesktopSysmonStat::NetTx:
    return kLavenderAccent;
  }
  return kCyanAccent;
}

Color DesktopSysmonWidget::currentValueColor(ColorSpec baseColor) const {
  const Color base = resolveColorSpec(baseColor);
  if (m_config == nullptr) {
    return base;
  }
  const Color highlight = resolveColorSpec(m_highlightColor);
  const auto [activityThreshold, criticalThreshold] = currentThresholds();
  const auto factor = static_cast<float>(gradientFactor(currentGradientValue(), activityThreshold, criticalThreshold));
  return lerpHsvChromaWeighted(base, highlight, factor);
}

std::pair<double, double> DesktopSysmonWidget::currentThresholds() const {
  if (m_config == nullptr) {
    return {0.0, 100.0};
  }
  const auto& monitorConfig = m_config->config().system.monitor;
  switch (m_stat) {
  case DesktopSysmonStat::CpuUsage:
    return {monitorConfig.cpuUsageActivityThreshold, monitorConfig.cpuUsageCriticalThreshold};
  case DesktopSysmonStat::CpuTemp:
    return {monitorConfig.cpuTempActivityThreshold, monitorConfig.cpuTempCriticalThreshold};
  case DesktopSysmonStat::CpuFreq:
    return {monitorConfig.cpuFreqActivityThreshold, monitorConfig.cpuFreqCriticalThreshold};
  case DesktopSysmonStat::GpuTemp:
    return {monitorConfig.gpuTempActivityThreshold, monitorConfig.gpuTempCriticalThreshold};
  case DesktopSysmonStat::GpuUsage:
    return {monitorConfig.gpuUsageActivityThreshold, monitorConfig.gpuUsageCriticalThreshold};
  case DesktopSysmonStat::GpuVram:
  case DesktopSysmonStat::GpuVramUsed:
    return {monitorConfig.gpuVramActivityThreshold, monitorConfig.gpuVramCriticalThreshold};
  case DesktopSysmonStat::RamPct:
    return {monitorConfig.ramPctActivityThreshold, monitorConfig.ramPctCriticalThreshold};
  case DesktopSysmonStat::SwapPct:
    return {monitorConfig.swapPctActivityThreshold, monitorConfig.swapPctCriticalThreshold};
  case DesktopSysmonStat::NetRx:
    return {monitorConfig.netRxActivityThreshold, monitorConfig.netRxCriticalThreshold};
  case DesktopSysmonStat::NetTx:
    return {monitorConfig.netTxActivityThreshold, monitorConfig.netTxCriticalThreshold};
  }
  return {monitorConfig.cpuUsageActivityThreshold, monitorConfig.cpuUsageCriticalThreshold};
}

double DesktopSysmonWidget::currentGradientValue() const {
  if (m_monitor == nullptr || !m_monitor->isRunning()) {
    return 0.0;
  }

  const auto stats = m_monitor->latest();
  switch (m_stat) {
  case DesktopSysmonStat::CpuUsage:
    return std::max(stats.cpuUsagePercent, 0.0);
  case DesktopSysmonStat::CpuTemp:
    return stats.cpuTempC.value_or(0.0);
  case DesktopSysmonStat::CpuFreq:
    return stats.cpuFreqAvailable ? stats.cpuFreqMhz / 1000.0 : 0.0;
  case DesktopSysmonStat::GpuTemp:
    return stats.gpuTempC.value_or(0.0);
  case DesktopSysmonStat::GpuUsage:
    return stats.gpuUsagePercent.value_or(0.0);
  case DesktopSysmonStat::GpuVram:
  case DesktopSysmonStat::GpuVramUsed:
    if (stats.gpuVramUsedBytes.has_value() && stats.gpuVramTotalBytes.has_value() && *stats.gpuVramTotalBytes > 0) {
      return 100.0 * static_cast<double>(*stats.gpuVramUsedBytes) / static_cast<double>(*stats.gpuVramTotalBytes);
    }
    return 0.0;
  case DesktopSysmonStat::RamPct:
    return std::max(stats.ramUsagePercent, 0.0);
  case DesktopSysmonStat::SwapPct:
    if (stats.swapTotalMb > 0) {
      return 100.0 * static_cast<double>(stats.swapUsedMb) / static_cast<double>(stats.swapTotalMb);
    }
    return 0.0;
  case DesktopSysmonStat::NetRx:
    return std::max(m_monitor->netRxBytesPerSec(m_networkInterface) / kBytesPerMb, 0.0);
  case DesktopSysmonStat::NetTx:
    return std::max(m_monitor->netTxBytesPerSec(m_networkInterface) / kBytesPerMb, 0.0);
  }
  return 0.0;
}

double DesktopSysmonWidget::currentNormalized() const {
  if (m_monitor == nullptr || !m_monitor->isRunning()) {
    return 0.0;
  }
  return std::clamp(
      normalizedFromStats(m_stat, m_monitor->latest(), m_gaugeTempMin, m_gaugeTempMax, m_networkInterface), 0.0, 1.0
  );
}

void DesktopSysmonWidget::syncLabel() {
  if (m_label == nullptr) {
    return;
  }

  const auto formatForGraphOrGauge = [this](DesktopSysmonStat stat) {
    std::string val = formatValueFor(stat);
    if (isNetworkGraph()) {
      if (stat == DesktopSysmonStat::NetRx) {
        return std::string("↓ ") + val;
      }
      if (stat == DesktopSysmonStat::NetTx) {
        return std::string("↑ ") + val;
      }
    }
    return val;
  };

  std::string text = formatForGraphOrGauge(m_stat);
  if (text != m_lastRawValue) {
    m_lastRawValue = text;
    m_label->setText(text);
    requestRedraw();
  }

  if (m_label2 != nullptr && m_stat2.has_value()) {
    std::string text2 = formatForGraphOrGauge(*m_stat2);
    if (text2 != m_lastRawValue2) {
      m_lastRawValue2 = text2;
      m_label2->setText(text2);
      requestRedraw();
    }
  }
}

double DesktopSysmonWidget::normalizedFromStats(
    DesktopSysmonStat stat, const SystemStats& stats, double& tempMin, double& tempMax,
    std::string_view networkInterface
) {
  switch (stat) {
  case DesktopSysmonStat::CpuUsage:
    return stats.cpuUsagePercent / 100.0;

  case DesktopSysmonStat::CpuTemp:
    if (stats.cpuTempC.has_value()) {
      const double temp = *stats.cpuTempC;
      tempMin = std::min(tempMin, temp);
      tempMax = std::max(tempMax, temp);
      const double range = tempMax - tempMin;
      if (range <= 0.0) {
        return 0.5;
      }
      return std::clamp((temp - tempMin) / range, 0.0, 1.0);
    }
    return 0.0;

  case DesktopSysmonStat::CpuFreq: {
    const double maxMhz = stats.cpuMaxFreqMhz.value_or(0.0);
    return stats.cpuFreqAvailable
        ? std::clamp(stats.cpuFreqMhz / (maxMhz > 0.0 ? maxMhz : kFreqFallbackCeilingMhz), 0.0, 1.0)
        : 0.0;
  }

  case DesktopSysmonStat::GpuTemp:
    if (stats.gpuTempC.has_value()) {
      const double temp = *stats.gpuTempC;
      tempMin = std::min(tempMin, temp);
      tempMax = std::max(tempMax, temp);
      const double range = tempMax - tempMin;
      if (range <= 0.0) {
        return 0.5;
      }
      return std::clamp((temp - tempMin) / range, 0.0, 1.0);
    }
    return 0.0;

  case DesktopSysmonStat::GpuUsage:
    if (stats.gpuUsagePercent.has_value()) {
      return *stats.gpuUsagePercent / 100.0;
    }
    return 0.0;

  case DesktopSysmonStat::GpuVram:
  case DesktopSysmonStat::GpuVramUsed:
    if (stats.gpuVramUsedBytes.has_value() && stats.gpuVramTotalBytes.has_value() && *stats.gpuVramTotalBytes > 0) {
      return static_cast<double>(*stats.gpuVramUsedBytes) / static_cast<double>(*stats.gpuVramTotalBytes);
    }
    return 0.0;

  case DesktopSysmonStat::RamPct:
    return stats.ramUsagePercent / 100.0;

  case DesktopSysmonStat::SwapPct:
    if (stats.swapTotalMb > 0) {
      return static_cast<double>(stats.swapUsedMb) / static_cast<double>(stats.swapTotalMb);
    }
    return 0.0;

  case DesktopSysmonStat::NetRx: {
    const double value = networkInterface.empty() ? stats.netRxBytesPerSec : [&stats, networkInterface] {
      if (const auto it = stats.netThroughputByInterface.find(std::string(networkInterface));
          it != stats.netThroughputByInterface.end()) {
        return it->second.rxBytesPerSec;
      }
      return 0.0;
    }();
    tempMax = std::max(tempMax, value);
    return tempMax > 0.0 ? std::clamp(value / tempMax, 0.0, 1.0) : 0.0;
  }

  case DesktopSysmonStat::NetTx: {
    const double value = networkInterface.empty() ? stats.netTxBytesPerSec : [&stats, networkInterface] {
      if (const auto it = stats.netThroughputByInterface.find(std::string(networkInterface));
          it != stats.netThroughputByInterface.end()) {
        return it->second.txBytesPerSec;
      }
      return 0.0;
    }();
    tempMax = std::max(tempMax, value);
    return tempMax > 0.0 ? std::clamp(value / tempMax, 0.0, 1.0) : 0.0;
  }
  }

  return 0.0;
}

std::string DesktopSysmonWidget::formatValueFor(DesktopSysmonStat stat) const {
  if (m_monitor == nullptr || !m_monitor->isRunning()) {
    return "--";
  }

  const auto stats = m_monitor->latest();

  switch (stat) {
  case DesktopSysmonStat::CpuUsage:
    return std::format("{:.0F}%", stats.cpuUsagePercent);

  case DesktopSysmonStat::CpuTemp:
    if (stats.cpuTempC.has_value()) {
      return std::format("{:.0F}°C", *stats.cpuTempC);
    }
    return "--";

  case DesktopSysmonStat::CpuFreq:
    if (stats.cpuFreqAvailable) {
      return std::format("{:.1f} GHz", stats.cpuFreqMhz / 1000.0);
    }
    return "--";

  case DesktopSysmonStat::GpuTemp:
    if (stats.gpuTempC.has_value()) {
      return std::format("{:.0F}°C", *stats.gpuTempC);
    }
    return "--";

  case DesktopSysmonStat::GpuUsage:
    if (stats.gpuUsagePercent.has_value()) {
      return std::format("{:.0F}%", *stats.gpuUsagePercent);
    }
    return "--";

  case DesktopSysmonStat::GpuVram:
    if (stats.gpuVramUsedBytes.has_value() && stats.gpuVramTotalBytes.has_value() && *stats.gpuVramTotalBytes > 0) {
      return std::format(
          "{:.0F}%",
          100.0 * static_cast<double>(*stats.gpuVramUsedBytes) / static_cast<double>(*stats.gpuVramTotalBytes)
      );
    }
    return "--";

  case DesktopSysmonStat::GpuVramUsed:
    if (stats.gpuVramUsedBytes.has_value()) {
      return FormatUnits::formatBinaryBytesAsGib(*stats.gpuVramUsedBytes);
    }
    return "--";

  case DesktopSysmonStat::RamPct:
    return std::format("{:.0F}%", stats.ramUsagePercent);

  case DesktopSysmonStat::SwapPct:
    if (stats.swapTotalMb > 0) {
      return std::format(
          "{:.0F}%", 100.0 * static_cast<double>(stats.swapUsedMb) / static_cast<double>(stats.swapTotalMb)
      );
    }
    return "--";

  case DesktopSysmonStat::NetRx:
    return FormatUnits::formatDecimalBytesPerSecond(
        m_monitor->netRxBytesPerSec(m_networkInterface), m_networkSpeedUnit, m_networkSpeedLabelStyle,
        m_networkSpeedDecimalPlaces
    );

  case DesktopSysmonStat::NetTx:
    return FormatUnits::formatDecimalBytesPerSecond(
        m_monitor->netTxBytesPerSec(m_networkInterface), m_networkSpeedUnit, m_networkSpeedLabelStyle,
        m_networkSpeedDecimalPlaces
    );
  }

  return "--";
}

void DesktopSysmonWidget::clearGraph() {
  if (m_graph == nullptr || !m_graphInitialized) {
    return;
  }

  m_graph->setValues({});
  m_graph->setValues2({});
  m_graphInitialized = false;
  m_lastSampleAt = {};
  m_scrollProgress = 1.0F;
  requestRedraw();
}

void DesktopSysmonWidget::updateGraph(Renderer& renderer) {
  if (m_graph == nullptr || m_monitor == nullptr || !m_monitor->isRunning()) {
    return;
  }

  const auto hist = m_monitor->history();
  if (hist.size() < 4) {
    return;
  }

  const auto latestSampleAt = hist.back().sampledAt;
  const bool newData = latestSampleAt != m_lastSampleAt;
  if (!newData && m_graphInitialized) {
    return;
  }

  const auto n = hist.size();
  std::vector<float> data1(n);
  for (std::size_t i = 0; i < n; ++i) {
    data1[i] = static_cast<float>(
        std::clamp(normalizedFromStats(m_stat, hist[i], m_tempMin1, m_tempMax1, m_networkInterface), 0.0, 1.0)
    );
  }
  m_graph->setValues(std::move(data1));

  if (m_stat2.has_value()) {
    std::vector<float> data2(n);
    for (std::size_t i = 0; i < n; ++i) {
      data2[i] = static_cast<float>(
          std::clamp(normalizedFromStats(*m_stat2, hist[i], m_tempMin2, m_tempMax2, m_networkInterface), 0.0, 1.0)
      );
    }
    m_graph->setValues2(std::move(data2));
  }

  m_graph->sync(renderer);
  m_graphInitialized = true;
  m_lastSampleAt = latestSampleAt;
  m_scrollProgress = scrollProgressForSample(m_lastSampleAt);
  m_graph->setScroll(m_scrollProgress);
  requestRedraw();
}

float DesktopSysmonWidget::scrollProgressForSample(std::chrono::steady_clock::time_point sampledAt) const {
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

const char* DesktopSysmonWidget::glyphName(DesktopSysmonStat stat) {
  switch (stat) {
  case DesktopSysmonStat::CpuUsage:
    return "cpu-usage";
  case DesktopSysmonStat::CpuTemp:
    return "cpu-temperature";
  case DesktopSysmonStat::CpuFreq:
    return "performance";
  case DesktopSysmonStat::GpuTemp:
    return "temperature";
  case DesktopSysmonStat::GpuUsage:
    return "gpu-usage";
  case DesktopSysmonStat::GpuVram:
  case DesktopSysmonStat::GpuVramUsed:
  case DesktopSysmonStat::RamPct:
    return "memory";
  case DesktopSysmonStat::SwapPct:
    return "storage";
  case DesktopSysmonStat::NetRx:
    return "download";
  case DesktopSysmonStat::NetTx:
    return "upload";
  }
  return "cpu-usage";
}

const char* DesktopSysmonWidget::statSubLabel(DesktopSysmonStat stat) {
  switch (stat) {
  case DesktopSysmonStat::CpuUsage:
    return "CPU";
  case DesktopSysmonStat::CpuTemp:
    return "TEMP";
  case DesktopSysmonStat::CpuFreq:
    return "FREQ";
  case DesktopSysmonStat::GpuTemp:
    return "GPU °C";
  case DesktopSysmonStat::GpuUsage:
    return "GPU";
  case DesktopSysmonStat::GpuVram:
  case DesktopSysmonStat::GpuVramUsed:
    return "VRAM";
  case DesktopSysmonStat::RamPct:
    return "RAM";
  case DesktopSysmonStat::SwapPct:
    return "SWAP";
  case DesktopSysmonStat::NetRx:
    return "DOWN";
  case DesktopSysmonStat::NetTx:
    return "UP";
  }
  return "CPU";
}
