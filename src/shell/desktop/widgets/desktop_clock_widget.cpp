#include "shell/desktop/widgets/desktop_clock_widget.h"

#include "render/core/color.h"
#include "render/core/renderer.h"
#include "render/scene/node.h"
#include "render/scene/rect_node.h"
#include "shell/panel/panel_surface_style.h"
#include "time/time_format.h"
#include "ui/builders.h"
#include "ui/controls/box.h"
#include "ui/palette.h"
#include "ui/style.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <ctime>
#include <format>
#include <memory>
#include <numbers>
#include <string_view>
#include <utility>

namespace {

  constexpr FontWeight kClockFontWeight = FontWeight::SemiBold;
  constexpr float kSecondsPillGap = 8.0F;
  constexpr float kSecondsPillPadH = 8.0F;
  constexpr float kSecondsPillPadV = 3.0F;
  constexpr float kDateLineGap = 4.0F;
  constexpr float kSecondsTextAlpha = 0.88F;
  constexpr float kDateTextAlpha = 0.62F;

  float clockFontSize(float contentScale) { return Style::fontSizeBody * 4.25F * contentScale; }

  float secondsFontSize(float contentScale) { return Style::fontSizeBody * 1.15F * contentScale; }

  float dateFontSize(float contentScale) { return Style::fontSizeCaption * 1.05F * contentScale; }

  float analogClockSize(float contentScale) { return Style::fontSizeBody * 5.25F * contentScale; }

  bool formatIncludesDate(std::string_view fmt) noexcept {
    if (fmt.find('\n') != std::string_view::npos) {
      return true;
    }
    for (std::size_t i = 0; i + 1 < fmt.size(); ++i) {
      if (fmt[i] != '%') {
        continue;
      }
      ++i;
      if (fmt[i] == '%') {
        continue;
      }
      while (i < fmt.size() && (fmt[i] == '-' || fmt[i] == '_' || fmt[i] == '0' || fmt[i] == '^' || fmt[i] == '#')) {
        ++i;
      }
      if (i < fmt.size() && (fmt[i] == 'E' || fmt[i] == 'O')) {
        ++i;
      }
      if (i >= fmt.size()) {
        break;
      }
      switch (fmt[i]) {
        case 'a':
        case 'A':
        case 'b':
        case 'B':
        case 'h':
        case 'd':
        case 'e':
        case 'm':
        case 'y':
        case 'Y':
        case 'D':
        case 'F':
        case 'x':
        case 'c':
          return true;
        default:
          break;
      }
    }
    return false;
  }

  std::string toUpperAscii(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (char ch : text) {
      out.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(ch))));
    }
    return out;
  }

  std::string escapePangoMarkup(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (char ch : text) {
      switch (ch) {
        case '&':
          out += "&amp;";
          break;
        case '<':
          out += "&lt;";
          break;
        case '>':
          out += "&gt;";
          break;
        default:
          out.push_back(ch);
          break;
      }
    }
    return out;
  }

  std::string trackedMarkup(std::string_view text, int letterSpacing) {
    return std::format("<span letter_spacing=\"{}\">{}</span>", letterSpacing, escapePangoMarkup(text));
  }

  struct AnalogDialMetrics {
    float center = 0.0F;
    float scale = 1.0F;
    float dialRadius = 0.0F;
    float borderWidth = 0.0F;
    float faceSize = 0.0F;
    float faceOffset = 0.0F;
    float minuteLength = 0.0F;
    float minuteWidth = 0.0F;
    float hourLength = 0.0F;
    float hourWidth = 0.0F;
  };

  AnalogDialMetrics analogDialMetrics(float size, float scale) {
    const float center = size * 0.5F;
    const float borderWidth = std::max(1.0F, 1.25F * scale);
    const float hourLength = std::max(4.0F, 5.5F * scale);
    const float hourWidth = std::max(1.75F, 2.25F * scale);
    const float edgePadding = std::max(3.5F, 4.0F * scale) + hourWidth * 0.5F;
    const float dialRadius = std::max(1.0F, center - edgePadding - borderWidth * 0.5F);
    const float faceSize = dialRadius * 2.0F;
    return {
        .center = center,
        .scale = scale,
        .dialRadius = dialRadius,
        .borderWidth = borderWidth,
        .faceSize = faceSize,
        .faceOffset = center - dialRadius,
        .minuteLength = std::max(2.5F, 3.0F * scale),
        .minuteWidth = std::max(1.0F, 1.25F * scale),
        .hourLength = hourLength,
        .hourWidth = hourWidth,
    };
  }

  constexpr float kShadowAlpha = 0.32F;
  constexpr float kShadowOffset = 1.0F;
  constexpr float kHourHandReach = 0.54F;
  constexpr float kMinuteHandReach = 0.90F;
  constexpr float kSecondHandReach = 0.84F;

  float degreesToRadians(float degrees) { return degrees * (std::numbers::pi_v<float> / 180.0F); }

  struct LocalTimeParts {
    int hour = 0;
    int minute = 0;
    int second = 0;
  };

  LocalTimeParts currentLocalTimeParts(const std::string& tzName) {
    using namespace std::chrono;
    const auto now = floor<seconds>(system_clock::now());
    if (tzName.empty()) {
      const std::time_t timestamp = system_clock::to_time_t(now);
      std::tm localTime{};
#ifdef _WIN32
      localtime_s(&localTime, &timestamp);
#else
      ::tzset();
      localtime_r(&timestamp, &localTime);
#endif
      return {
          .hour = localTime.tm_hour,
          .minute = localTime.tm_min,
          .second = localTime.tm_sec,
      };
    }

    const time_zone* tz = nullptr;
    try {
      tz = locate_zone(tzName);
    } catch (...) {
    }

    if (tz == nullptr) {
      return currentLocalTimeParts("");
    }

    const auto local = tz->to_local(now);
    const auto localDays = floor<days>(local);
    hh_mm_ss time{floor<seconds>(local - localDays)};
    return {
        .hour = static_cast<int>(time.hours().count()),
        .minute = static_cast<int>(time.minutes().count()),
        .second = static_cast<int>(time.seconds().count()),
    };
  }

  Color resolvedColor(const ColorSpec& spec) { return resolveColorSpec(spec); }

  RectNode* addHand(Node& pivot, float width, float length, const Color& color) {
    auto hand = std::make_unique<RectNode>();
    hand->setSize(width, length);
    hand->setPosition(-width * 0.5F, -length);
    RoundedRectStyle style;
    style.fill = color;
    style.radius = width * 0.5F;
    hand->setStyle(style);
    return static_cast<RectNode*>(pivot.addChild(std::move(hand)));
  }

  Node* addHandPivot(Node& parent, float center, float width, float length, const Color& color) {
    auto pivot = ui::node({});
    pivot->setPosition(center, center);
    pivot->setSize(0.0F, 0.0F);
    pivot->setParticipatesInLayout(false);
    auto* pivotPtr = static_cast<Node*>(parent.addChild(std::move(pivot)));
    addHand(*pivotPtr, width, length, color);
    return pivotPtr;
  }

  void addTickMark(
      Node& parent, float center, float angleRad, float width, float length, float dialRadius, const Color& color
  ) {
    auto pivot = ui::node({});
    pivot->setPosition(center, center);
    pivot->setRotation(angleRad);
    pivot->setParticipatesInLayout(false);
    auto* pivotPtr = parent.addChild(std::move(pivot));

    auto mark = std::make_unique<RectNode>();
    mark->setSize(width, length);
    mark->setPosition(-width * 0.5F, -dialRadius);
    RoundedRectStyle style;
    style.fill = color;
    style.radius = width * 0.5F;
    mark->setStyle(style);
    pivotPtr->addChild(std::move(mark));
  }

  void buildAnalogTicks(Node& ticksRoot, const AnalogDialMetrics& metrics, const Color& color) {
    const Color hourTickColor(color.r, color.g, color.b, color.a * 0.78F);
    const Color minuteTickColor(color.r, color.g, color.b, color.a * 0.30F);
    for (int minute = 0; minute < 60; ++minute) {
      const bool hourMark = (minute % 5) == 0;
      const float angle = degreesToRadians(static_cast<float>(minute) * 6.0F);
      addTickMark(
          ticksRoot, metrics.center, angle, hourMark ? metrics.hourWidth : metrics.minuteWidth,
          hourMark ? metrics.hourLength : metrics.minuteLength, metrics.dialRadius,
          hourMark ? hourTickColor : minuteTickColor
      );
    }
  }

  void layoutAnalogTicks(Node& ticksRoot, const AnalogDialMetrics& metrics, const Color& color) {
    const Color hourTickColor(color.r, color.g, color.b, color.a * 0.78F);
    const Color minuteTickColor(color.r, color.g, color.b, color.a * 0.30F);
    for (std::size_t minute = 0; minute < ticksRoot.children().size(); ++minute) {
      const bool hourMark = (minute % 5) == 0;
      const float width = hourMark ? metrics.hourWidth : metrics.minuteWidth;
      const float length = hourMark ? metrics.hourLength : metrics.minuteLength;
      const float angle = degreesToRadians(static_cast<float>(minute) * 6.0F);

      auto* pivot = ticksRoot.children()[minute].get();
      pivot->setPosition(metrics.center, metrics.center);
      pivot->setRotation(angle);

      auto* mark = static_cast<RectNode*>(pivot->children().front().get());
      mark->setSize(width, length);
      mark->setPosition(-width * 0.5F, -metrics.dialRadius);
      RoundedRectStyle style = mark->style();
      style.fill = hourMark ? hourTickColor : minuteTickColor;
      style.radius = width * 0.5F;
      mark->setStyle(style);
    }
  }

  void layoutAnalogGlowRing(RectNode& glowRing, const AnalogDialMetrics& metrics, const Color& accentColor) {
    const float glowExpand = std::max(2.0F, 2.5F * metrics.scale);
    const float glowRadius = metrics.dialRadius + glowExpand;
    const float glowSize = glowRadius * 2.0F;
    glowRing.setSize(glowSize, glowSize);
    glowRing.setPosition(metrics.center - glowRadius, metrics.center - glowRadius);
    RoundedRectStyle glowStyle = glowRing.style();
    glowStyle.fill = withAlpha(accentColor, 0.05F);
    glowStyle.border = withAlpha(accentColor, 0.26F);
    glowStyle.borderWidth = std::max(1.5F, 2.0F * metrics.scale);
    glowStyle.softness = std::max(2.5F, 3.5F * metrics.scale);
    glowStyle.radius = glowRadius;
    glowRing.setStyle(glowStyle);
  }

  void layoutAnalogFace(RectNode& face, const AnalogDialMetrics& metrics) {
    face.setSize(metrics.faceSize, metrics.faceSize);
    face.setPosition(metrics.faceOffset, metrics.faceOffset);
    RoundedRectStyle faceStyle = face.style();
    faceStyle.fill = resolveColorSpec(shell::panel_surface::specularRimColor(0.06F));
    faceStyle.border = resolveColorSpec(shell::panel_surface::specularRimColor(0.24F));
    faceStyle.borderWidth = std::max(1.0F, metrics.borderWidth);
    faceStyle.radius = metrics.dialRadius;
    face.setStyle(faceStyle);
  }

} // namespace

DesktopClockWidget::Style DesktopClockWidget::styleFromSetting(std::string_view value) {
  if (value == "analog") {
    return Style::Analog;
  }
  return Style::Digital;
}

DesktopClockWidget::DesktopClockWidget(Options options)
    : m_style(options.style), m_format(std::move(options.format)), m_color(options.color), m_shadow(options.shadow),
      m_showCircle(options.showCircle), m_showSeconds(options.showSeconds), m_timezone(std::move(options.timezone)),
      m_centerText(options.centerText), m_showsSeconds(m_showSeconds || formatShowsSeconds(m_format)) {}

bool DesktopClockWidget::shouldShowSecondsPill() const noexcept {
  return m_style == Style::Digital && m_showSeconds && !formatShowsSeconds(m_format);
}

bool DesktopClockWidget::shouldShowDateLine() const noexcept {
  return m_style == Style::Digital && !formatIncludesDate(m_format);
}

void DesktopClockWidget::create() {
  auto rootNode = ui::node({});

  auto digitalRoot = ui::node({});
  m_digitalRoot = digitalRoot.get();
  auto label = ui::label({
      .out = &m_label,
      .fontSize = clockFontSize(contentScale()),
      .fontWeight = kClockFontWeight,
      .fontFeatures = "tnum",
      .color = m_color,
  });
  m_digitalRoot->addChild(std::move(label));

  auto secondsPill = ui::box({
      .out = &m_secondsPill,
      .fill = shell::panel_surface::specularRimColor(0.08F),
      .border = shell::panel_surface::specularRimColor(0.18F),
      .borderWidth = 1.0F,
      .visible = shouldShowSecondsPill(),
      .configure = [](Box& box) { box.setSkipGlass(true); },
  });
  m_digitalRoot->addChild(std::move(secondsPill));

  auto secondsLabel = ui::label({
      .out = &m_secondsLabel,
      .fontSize = secondsFontSize(contentScale()),
      .fontWeight = FontWeight::SemiBold,
      .fontFeatures = "tnum",
      .color = scaleAlpha(m_color, kSecondsTextAlpha),
      .maxLines = 1,
      .textAlign = TextAlign::Center,
      .visible = shouldShowSecondsPill(),
  });
  m_digitalRoot->addChild(std::move(secondsLabel));

  auto dateLabel = ui::label({
      .out = &m_dateLabel,
      .fontSize = dateFontSize(contentScale()),
      .fontWeight = FontWeight::Medium,
      .color = scaleAlpha(m_color, kDateTextAlpha),
      .maxLines = 1,
      .visible = shouldShowDateLine(),
  });
  m_dateLabel->setUseMarkup(true);
  m_digitalRoot->addChild(std::move(dateLabel));
  rootNode->addChild(std::move(digitalRoot));

  auto analogRoot = ui::node({});
  m_analogRoot = analogRoot.get();
  m_analogRoot->setVisible(m_style == Style::Analog);

  const float scale = contentScale();
  const float size = analogClockSize(scale);
  m_analogRoot->setSize(size, size);

  const Color handColor = resolvedColor(m_color);
  const Color accentColor = colorForRole(ColorRole::Primary);
  const Color secondColor = withAlpha(accentColor, 0.92F);
  const AnalogDialMetrics metrics = analogDialMetrics(size, scale);

  auto glowRing = std::make_unique<RectNode>();
  m_glowRing = glowRing.get();
  layoutAnalogGlowRing(*m_glowRing, metrics, accentColor);
  m_analogRoot->addChild(std::move(glowRing));

  auto face = std::make_unique<RectNode>();
  m_face = face.get();
  layoutAnalogFace(*m_face, metrics);
  m_analogRoot->addChild(std::move(face));

  auto ticksRoot = ui::node({});
  m_ticksRoot = ticksRoot.get();
  m_ticksRoot->setParticipatesInLayout(false);
  buildAnalogTicks(*m_ticksRoot, metrics, handColor);
  m_analogRoot->addChild(std::move(ticksRoot));

  const float hourWidth = std::max(2.2F, 2.65F * scale);
  const float minuteWidth = std::max(1.75F, 2.0F * scale);
  const float secondWidth = std::max(1.0F, 1.25F * scale);
  m_hourPivot = addHandPivot(*m_analogRoot, metrics.center, hourWidth, metrics.dialRadius * kHourHandReach, handColor);
  m_minutePivot =
      addHandPivot(*m_analogRoot, metrics.center, minuteWidth, metrics.dialRadius * kMinuteHandReach, handColor);
  m_secondPivot =
      addHandPivot(*m_analogRoot, metrics.center, secondWidth, metrics.dialRadius * kSecondHandReach, secondColor);

  auto hub = std::make_unique<RectNode>();
  m_hub = hub.get();
  const float hubSize = std::max(4.5F, 5.5F * scale);
  hub->setSize(hubSize, hubSize);
  hub->setPosition(metrics.center - hubSize * 0.5F, metrics.center - hubSize * 0.5F);
  RoundedRectStyle hubStyle;
  hubStyle.fill = secondColor;
  hubStyle.radius = hubSize * 0.5F;
  hub->setStyle(hubStyle);
  m_analogRoot->addChild(std::move(hub));

  rootNode->addChild(std::move(analogRoot));
  setRoot(std::move(rootNode));
  syncDigitalTextAlign();
  syncStyleVisibility();
  syncCircleVisibility();
  syncSecondHandVisibility();
  applyShadow();
  syncAnalogColors();
  m_paletteConn = paletteChanged().connect([this] {
    syncAnalogColors();
    if (m_secondsPill != nullptr) {
      m_secondsPill->setFill(shell::panel_surface::specularRimColor(0.08F));
      m_secondsPill->setBorder(shell::panel_surface::specularRimColor(0.18F), 1.0F);
    }
    requestRedraw();
  });
  updateAnalogHands();
}

bool DesktopClockWidget::wantsSecondTicks() const { return m_showsSeconds; }

std::string DesktopClockWidget::formatText() const {
  if (!m_timezone.empty()) {
    return formatTimezoneTime(m_format.c_str(), m_timezone);
  }
  return formatLocalTime(m_format.c_str());
}

std::string DesktopClockWidget::formatDateText() const {
  const std::string raw =
      !m_timezone.empty() ? formatTimezoneTime("%a · %b %d", m_timezone) : formatLocalTime("%a · %b %d");
  return toUpperAscii(raw);
}

void DesktopClockWidget::syncStyleVisibility() {
  if (m_digitalRoot != nullptr) {
    m_digitalRoot->setVisible(m_style == Style::Digital);
  }
  if (m_analogRoot != nullptr) {
    m_analogRoot->setVisible(m_style == Style::Analog);
  }
}

void DesktopClockWidget::syncCircleVisibility() {
  if (m_glowRing != nullptr) {
    m_glowRing->setVisible(m_showCircle);
  }
  if (m_face != nullptr) {
    m_face->setVisible(m_showCircle);
  }
  if (m_ticksRoot != nullptr) {
    m_ticksRoot->setVisible(m_showCircle);
  }
}

void DesktopClockWidget::syncSecondHandVisibility() {
  if (m_secondPivot != nullptr) {
    m_secondPivot->setVisible(m_showSeconds);
  }
  const bool showPill = shouldShowSecondsPill();
  if (m_secondsPill != nullptr) {
    m_secondsPill->setVisible(showPill);
  }
  if (m_secondsLabel != nullptr) {
    m_secondsLabel->setVisible(showPill);
  }
}

void DesktopClockWidget::syncDigitalTextAlign() {
  if (m_label != nullptr) {
    m_label->setTextAlign(m_centerText ? TextAlign::Center : TextAlign::Start);
  }
  if (m_dateLabel != nullptr) {
    m_dateLabel->setTextAlign(m_centerText ? TextAlign::Center : TextAlign::Start);
  }
}

void DesktopClockWidget::syncAnalogColors() {
  if (m_face == nullptr || m_analogRoot == nullptr) {
    return;
  }

  const Color handColor = resolvedColor(m_color);
  const Color accentColor = colorForRole(ColorRole::Primary);
  const Color secondColor = withAlpha(accentColor, 0.92F);
  const float scale = contentScale();
  const AnalogDialMetrics metrics = analogDialMetrics(m_analogRoot->width(), scale);

  if (m_glowRing != nullptr) {
    layoutAnalogGlowRing(*m_glowRing, metrics, accentColor);
  }
  layoutAnalogFace(*m_face, metrics);

  const auto applyHandColor = [](Node* pivot, const Color& color) {
    if (pivot == nullptr || pivot->children().empty()) {
      return;
    }
    auto* hand = static_cast<RectNode*>(pivot->children().front().get());
    RoundedRectStyle style = hand->style();
    style.fill = color;
    hand->setStyle(style);
  };
  applyHandColor(m_hourPivot, handColor);
  applyHandColor(m_minutePivot, handColor);
  applyHandColor(m_secondPivot, secondColor);

  if (m_hub != nullptr) {
    RoundedRectStyle hubStyle = m_hub->style();
    hubStyle.fill = secondColor;
    m_hub->setStyle(hubStyle);
  }

  if (m_ticksRoot != nullptr && m_showCircle) {
    layoutAnalogTicks(*m_ticksRoot, metrics, handColor);
  }
}

void DesktopClockWidget::layoutAnalog(Renderer& /*renderer*/, float size) {
  if (m_analogRoot == nullptr || m_face == nullptr) {
    return;
  }

  m_analogRoot->setSize(size, size);

  const float scale = contentScale();
  const AnalogDialMetrics metrics = analogDialMetrics(size, scale);
  const Color handColor = resolvedColor(m_color);
  const Color accentColor = colorForRole(ColorRole::Primary);
  const Color secondColor = withAlpha(accentColor, 0.92F);

  if (m_glowRing != nullptr) {
    layoutAnalogGlowRing(*m_glowRing, metrics, accentColor);
  }
  layoutAnalogFace(*m_face, metrics);

  if (m_hourPivot != nullptr) {
    m_hourPivot->setPosition(metrics.center, metrics.center);
  }
  if (m_minutePivot != nullptr) {
    m_minutePivot->setPosition(metrics.center, metrics.center);
  }
  if (m_secondPivot != nullptr) {
    m_secondPivot->setPosition(metrics.center, metrics.center);
  }

  const float hourWidth = std::max(2.2F, 2.65F * scale);
  const float minuteWidth = std::max(1.75F, 2.0F * scale);
  const float secondWidth = std::max(1.0F, 1.25F * scale);
  const auto resizeHand = [](Node* pivot, float width, float length) {
    if (pivot == nullptr || pivot->children().empty()) {
      return;
    }
    auto* hand = static_cast<RectNode*>(pivot->children().front().get());
    hand->setSize(width, length);
    hand->setPosition(-width * 0.5F, -length);
    RoundedRectStyle style = hand->style();
    style.radius = width * 0.5F;
    hand->setStyle(style);
  };
  resizeHand(m_hourPivot, hourWidth, metrics.dialRadius * kHourHandReach);
  resizeHand(m_minutePivot, minuteWidth, metrics.dialRadius * kMinuteHandReach);
  resizeHand(m_secondPivot, secondWidth, metrics.dialRadius * kSecondHandReach);

  if (m_hub != nullptr) {
    const float hubSize = std::max(4.5F, 5.5F * scale);
    m_hub->setSize(hubSize, hubSize);
    m_hub->setPosition(metrics.center - hubSize * 0.5F, metrics.center - hubSize * 0.5F);
    RoundedRectStyle hubStyle = m_hub->style();
    hubStyle.fill = secondColor;
    hubStyle.radius = hubSize * 0.5F;
    m_hub->setStyle(hubStyle);
  }

  if (m_ticksRoot != nullptr && m_showCircle) {
    layoutAnalogTicks(*m_ticksRoot, metrics, handColor);
  }
}

void DesktopClockWidget::layoutDigital(Renderer& renderer) {
  if (m_label == nullptr) {
    return;
  }

  const float scale = contentScale();
  m_label->setFontSize(clockFontSize(scale));
  if (m_secondsLabel != nullptr) {
    m_secondsLabel->setFontSize(secondsFontSize(scale));
  }
  if (m_dateLabel != nullptr) {
    m_dateLabel->setFontSize(dateFontSize(scale));
  }
  applyShadow();
  update(renderer);
  m_label->measure(renderer);

  const bool showPill = shouldShowSecondsPill() && m_secondsPill != nullptr && m_secondsLabel != nullptr;
  const bool showDate = shouldShowDateLine() && m_dateLabel != nullptr && !m_lastDateText.empty();

  float timeRowW = m_label->width();
  float timeRowH = m_label->height();
  float pillW = 0.0F;
  float pillH = 0.0F;
  const float pillGap = kSecondsPillGap * scale;

  if (showPill) {
    m_secondsLabel->measure(renderer);
    const float padH = std::round(kSecondsPillPadH * scale);
    const float padV = std::round(kSecondsPillPadV * scale);
    pillW = std::round(std::max(m_stableSecondsWidth, m_secondsLabel->width()) + 2.0F * padH);
    pillH = std::round(m_secondsLabel->height() + 2.0F * padV);
    m_secondsPill->setVisible(true);
    m_secondsLabel->setVisible(true);
    m_secondsPill->setSize(pillW, pillH);
    m_secondsPill->setRadius(pillH * 0.5F);
    m_secondsPill->setBorder(shell::panel_surface::specularRimColor(0.18F), 1.0F);
    timeRowW += pillGap + pillW;
    timeRowH = std::max(timeRowH, pillH);
  } else {
    if (m_secondsPill != nullptr) {
      m_secondsPill->setVisible(false);
    }
    if (m_secondsLabel != nullptr) {
      m_secondsLabel->setVisible(false);
    }
  }

  float dateW = 0.0F;
  float dateH = 0.0F;
  if (showDate) {
    m_dateLabel->setVisible(true);
    m_dateLabel->measure(renderer);
    dateW = m_dateLabel->width();
    dateH = m_dateLabel->height();
  } else if (m_dateLabel != nullptr) {
    m_dateLabel->setVisible(false);
  }

  const float totalW = std::max(timeRowW, dateW);
  const float timeRowX = m_centerText ? std::round((totalW - timeRowW) * 0.5F) : 0.0F;
  m_label->setPosition(timeRowX, 0.0F);

  if (showPill) {
    const float pillX = std::round(timeRowX + m_label->width() + pillGap);
    const float pillY = std::round((m_label->height() - pillH) * 0.62F);
    m_secondsPill->setPosition(pillX, pillY);
    m_secondsLabel->setPosition(
        std::round(pillX + (pillW - m_secondsLabel->width()) * 0.5F),
        std::round(pillY + (pillH - m_secondsLabel->height()) * 0.5F)
    );
  }

  float totalH = timeRowH;
  if (showDate) {
    const float dateY = std::round(timeRowH + kDateLineGap * scale);
    const float dateX = m_centerText ? std::round((totalW - dateW) * 0.5F) : 0.0F;
    m_dateLabel->setPosition(dateX, dateY);
    totalH = dateY + dateH;
  }

  if (m_digitalRoot != nullptr) {
    m_digitalRoot->setSize(totalW, totalH);
  }
  if (root() != nullptr && m_digitalRoot != nullptr) {
    // Include the shadow offset so a tight widget box fits the shadow instead of clipping it.
    const float shadowPad = m_shadow ? kShadowOffset * scale : 0.0F;
    root()->setSize(m_digitalRoot->width() + shadowPad, m_digitalRoot->height() + shadowPad);
  }
}

void DesktopClockWidget::updateAnalogHands() {
  const LocalTimeParts time = currentLocalTimeParts(m_timezone);
  const int second = m_showSeconds ? time.second : 0;
  if (time.hour == m_lastHour && time.minute == m_lastMinute && second == m_lastSecond) {
    return;
  }

  m_lastHour = time.hour;
  m_lastMinute = time.minute;
  m_lastSecond = second;

  const float hourAngle = degreesToRadians(
      (static_cast<float>(time.hour % 12)
       + static_cast<float>(time.minute) / 60.0F
       + static_cast<float>(second) / 3600.0F)
      * 30.0F
  );
  const float minuteAngle =
      degreesToRadians((static_cast<float>(time.minute) + static_cast<float>(second) / 60.0F) * 6.0F);
  const float secondAngle = degreesToRadians(static_cast<float>(second) * 6.0F);

  if (m_hourPivot != nullptr) {
    m_hourPivot->setRotation(hourAngle);
  }
  if (m_minutePivot != nullptr) {
    m_minutePivot->setRotation(minuteAngle);
  }
  if (m_secondPivot != nullptr) {
    m_secondPivot->setRotation(secondAngle);
  }
}

bool DesktopClockWidget::applySetting(
    const std::string& key, const WidgetSettingValue& value,
    const std::unordered_map<std::string, WidgetSettingValue>& allSettings, Renderer& renderer
) {
  if (key == "clock_style") {
    if (const auto* v = std::get_if<std::string>(&value)) {
      m_style = styleFromSetting(*v);
      m_showsSeconds = m_showSeconds || formatShowsSeconds(m_format);
      syncStyleVisibility();
      syncCircleVisibility();
      syncSecondHandVisibility();
      m_lastHour = m_lastMinute = m_lastSecond = -1;
      requestLayout();
      (void)allSettings;
      (void)renderer;
      return true;
    }
    return false;
  }
  if (key == "timezone") {
    if (const auto* v = std::get_if<std::string>(&value)) {
      m_timezone = *v;
      m_lastText.clear();
      m_lastSecondsText.clear();
      m_lastDateText.clear();
      m_lastHour = m_lastMinute = m_lastSecond = -1;
      requestUpdate();
      return true;
    }
    return false;
  }
  if (key == "format") {
    if (const auto* v = std::get_if<std::string>(&value)) {
      m_format = *v;
      m_showsSeconds = m_showSeconds || formatShowsSeconds(m_format);
      m_lastText.clear();
      m_lastDateText.clear();
      syncSecondHandVisibility();
      requestLayout();
      return true;
    }
    return false;
  }
  if (key == "color") {
    if (const auto* v = std::get_if<std::string>(&value); v != nullptr) {
      m_color = colorSpecFromConfigString(*v, key);
      if (m_label != nullptr) {
        m_label->setColor(m_color);
      }
      if (m_secondsLabel != nullptr) {
        m_secondsLabel->setColor(scaleAlpha(m_color, kSecondsTextAlpha));
      }
      if (m_dateLabel != nullptr) {
        m_dateLabel->setColor(scaleAlpha(m_color, kDateTextAlpha));
      }
      syncAnalogColors();
      requestRedraw();
      return true;
    }
    return false;
  }
  if (key == "shadow") {
    if (const auto* v = std::get_if<bool>(&value)) {
      m_shadow = *v;
      applyShadow();
      syncAnalogColors();
      requestLayout();
      return true;
    }
    return false;
  }
  if (key == "circle") {
    if (const auto* v = std::get_if<bool>(&value)) {
      m_showCircle = *v;
      syncCircleVisibility();
      syncAnalogColors();
      requestLayout();
      return true;
    }
    return false;
  }
  if (key == "show_seconds") {
    if (const auto* v = std::get_if<bool>(&value)) {
      m_showSeconds = *v;
      m_showsSeconds = m_showSeconds || formatShowsSeconds(m_format);
      m_lastHour = m_lastMinute = m_lastSecond = -1;
      m_lastSecondsText.clear();
      syncSecondHandVisibility();
      requestLayout();
      return true;
    }
    return false;
  }
  if (key == "center_text") {
    if (const auto* v = std::get_if<bool>(&value)) {
      m_centerText = *v;
      syncDigitalTextAlign();
      m_stableSample.clear();
      requestLayout();
      return true;
    }
    return false;
  }
  return DesktopWidget::applySetting(key, value, allSettings, renderer);
}

void DesktopClockWidget::onFontFamilyChanged(const std::string& family, Renderer& /*renderer*/) {
  if (m_label != nullptr) {
    m_label->setFontFamily(family);
  }
  if (m_secondsLabel != nullptr) {
    m_secondsLabel->setFontFamily(family);
  }
  if (m_dateLabel != nullptr) {
    m_dateLabel->setFontFamily(family);
  }
}

void DesktopClockWidget::doLayout(Renderer& renderer) {
  if (root() == nullptr) {
    return;
  }

  if (m_style == Style::Analog) {
    layoutAnalog(renderer, analogClockSize(contentScale()));
    if (m_analogRoot != nullptr && root() != nullptr) {
      root()->setSize(m_analogRoot->width(), m_analogRoot->height());
    }
    return;
  }

  layoutDigital(renderer);
}

void DesktopClockWidget::updateStableDigitalWidth(Renderer& renderer, const std::string& text) {
  if (m_label == nullptr) {
    return;
  }

  const float fontSize = clockFontSize(contentScale());
  const float secFontSize = secondsFontSize(contentScale());

  // Re-pick the widest digit only when the font identity (size or family) changes.
  if (fontSize != m_metricsFontSize || m_fontFamily != m_metricsFontFamily) {
    m_metricsFontSize = fontSize;
    m_metricsFontFamily = m_fontFamily;
    float widest = -1.0F;
    for (char digit = '0'; digit <= '9'; ++digit) {
      const std::string glyph(1, digit);
      const float advance = renderer.measureText(glyph, fontSize, {kClockFontWeight, m_fontFamily, "tnum"}).width;
      if (advance > widest) {
        widest = advance;
        m_widestDigit = digit;
      }
    }
    const std::string secSample(2, m_widestDigit);
    m_stableSecondsWidth =
        renderer.measureText(secSample, secFontSize, {FontWeight::SemiBold, m_fontFamily, "tnum"}).width;
    if (m_secondsLabel != nullptr) {
      m_secondsLabel->setMinWidth(m_stableSecondsWidth);
      m_secondsLabel->setMaxWidth(m_stableSecondsWidth);
    }
    m_stableSample.clear(); // force a width recompute below
  }

  // Normalize digits to the widest glyph: the result's width is invariant across
  // seconds (and minutes), so the box keeps a constant size and never reflows.
  std::string sample = text;
  for (char& ch : sample) {
    if (ch >= '0' && ch <= '9') {
      ch = m_widestDigit;
    }
  }
  if (sample == m_stableSample) {
    return;
  }
  m_stableSample = sample;

  const float width = renderer.measureText(sample, fontSize, {kClockFontWeight, m_fontFamily, "tnum"}).width;
  if (std::abs(width - m_stableWidth) > 0.5F) {
    m_stableWidth = width;
    m_label->setMinWidth(m_stableWidth);
    m_label->setMaxWidth(m_stableWidth);
    // Re-arm layout only when the change surfaces outside layout (a non-digit field like the
    // date/AM-PM rolling over on the Update tick). During layout() the new width already
    // apply in this same pass, and its two box-fit passes (base then fitted scale) each measure a
    // different width; re-arming here would loop forever. The nested update() inside doLayout opens
    // an Update phase scope, so guard on isLayingOut() rather than the phase.
    if (!isLayingOut()) {
      requestLayout();
    }
  }
}

void DesktopClockWidget::doUpdate(Renderer& renderer) {
  if (m_style == Style::Analog) {
    updateAnalogHands();
    return;
  }

  if (m_label == nullptr) {
    return;
  }

  const float scale = contentScale();
  m_label->setFontSize(clockFontSize(scale));
  const std::string text = formatText();
  updateStableDigitalWidth(renderer, text);
  if (text != m_lastText) {
    m_lastText = text;
    m_label->setText(m_lastText);
    m_label->measure(renderer);
  }

  if (shouldShowSecondsPill() && m_secondsLabel != nullptr) {
    m_secondsLabel->setFontSize(secondsFontSize(scale));
    const LocalTimeParts time = currentLocalTimeParts(m_timezone);
    const std::string secText = std::format("{:02d}", time.second);
    if (secText != m_lastSecondsText) {
      m_lastSecondsText = secText;
      m_secondsLabel->setText(m_lastSecondsText);
      m_secondsLabel->measure(renderer);
    }
  }

  if (shouldShowDateLine() && m_dateLabel != nullptr) {
    m_dateLabel->setFontSize(dateFontSize(scale));
    const std::string dateText = formatDateText();
    if (dateText != m_lastDateText) {
      m_lastDateText = dateText;
      m_dateLabel->setText(trackedMarkup(m_lastDateText, 1600));
      m_dateLabel->measure(renderer);
      if (!isLayingOut()) {
        requestLayout();
      }
    }
  }
}

void DesktopClockWidget::applyShadow() {
  const ColorSpec shadow = colorSpecFromRole(ColorRole::Shadow, kShadowAlpha);
  const float offset = kShadowOffset * contentScale();
  const auto applyToLabel = [this, shadow, offset](Label* label) {
    if (label == nullptr) {
      return;
    }
    if (m_shadow) {
      label->setShadow(shadow, offset, offset);
    } else {
      label->clearShadow();
    }
  };
  applyToLabel(m_label);
  applyToLabel(m_secondsLabel);
  applyToLabel(m_dateLabel);
}
