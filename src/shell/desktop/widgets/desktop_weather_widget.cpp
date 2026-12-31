#include "shell/desktop/widgets/desktop_weather_widget.h"

#include "i18n/i18n.h"
#include "render/core/renderer.h"
#include "render/scene/node.h"
#include "shell/panel/panel_surface_style.h"
#include "system/weather_service.h"
#include "time/time_format.h"
#include "ui/builders.h"
#include "ui/controls/box.h"
#include "ui/palette.h"
#include "ui/style.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <ctime>
#include <format>
#include <memory>

namespace {

  constexpr float kMaxSubtitleWidth = 112.0F;
  constexpr float kGlyphTempGap = 12.0F;
  constexpr float kTempSubtitleGap = 14.0F;
  constexpr float kSubtitleLineGap = 2.0F;
  constexpr float kPillSectionGap = 10.0F;
  constexpr float kPillPadH = 12.0F;
  constexpr float kSummaryPillPadV = 5.0F;
  constexpr float kForecastPillPadV = 7.0F;
  constexpr float kForecastPillRadius = 12.0F;
  constexpr float kColumnGap = 8.0F;
  constexpr float kForecastRowHeight = 22.0F;
  constexpr float kForecastDayWidth = 36.0F;
  constexpr float kForecastGlyphSlotWidth = 24.0F;

  constexpr float kConditionAlpha = 0.88F;
  constexpr float kLocationAlpha = 0.62F;
  constexpr float kSummaryAlpha = 0.82F;
  constexpr float kForecastDayAlpha = 0.78F;
  constexpr float kForecastMinAlpha = 0.62F;
  constexpr float kForecastSepAlpha = 0.40F;
  constexpr float kForecastMaxAlpha = 0.94F;

  float temperatureFontSize(float contentScale) { return Style::fontSizeBody * 2.35F * contentScale; }
  float conditionFontSize(float contentScale) { return Style::fontSizeCaption * 1.05F * contentScale; }
  float locationFontSize(float contentScale) { return Style::fontSizeCaption * 0.92F * contentScale; }
  float glyphFontSize(float contentScale) { return Style::fontSizeBody * 2.55F * contentScale; }
  float summaryFontSize(float contentScale) { return Style::fontSizeCaption * 0.95F * contentScale; }
  float forecastFontSize(float contentScale) { return Style::fontSizeCaption * contentScale; }
  float forecastGlyphFontSize(float contentScale) { return Style::fontSizeBody * 1.15F * contentScale; }

  std::string todayIso(std::int32_t utcOffsetSeconds) {
    const auto now = std::chrono::system_clock::now() + std::chrono::seconds{utcOffsetSeconds};
    const std::time_t time = std::chrono::system_clock::to_time_t(now);
    std::tm tm{};
    gmtime_r(&time, &tm);
    return formatStrftime("%Y-%m-%d", tm);
  }

  std::string weekdayAbbrev(const std::string& isoDate) {
    if (isoDate.size() != 10) {
      return isoDate;
    }

    std::tm tm{};
    tm.tm_year = std::stoi(isoDate.substr(0, 4)) - 1900;
    tm.tm_mon = std::stoi(isoDate.substr(5, 2)) - 1;
    tm.tm_mday = std::stoi(isoDate.substr(8, 2));
    if (std::mktime(&tm) == -1) {
      return isoDate;
    }

    const std::string weekday = formatStrftime("%a", tm);
    return weekday.empty() ? isoDate : weekday;
  }

} // namespace

namespace {

  constexpr float kShadowAlpha = 0.30F;
  constexpr float kShadowOffset = 1.0F;

} // namespace

DesktopWeatherWidget::DesktopWeatherWidget(const WeatherService* weather, Options options)
    : m_weather(weather), m_color(options.color), m_shadow(options.shadow), m_showForecast(options.showForecast),
      m_forecastDays(std::clamp(options.forecastDays, 1, static_cast<int>(kMaxForecastRows))) {}

void DesktopWeatherWidget::create() {
  auto rootNode = ui::node({});

  auto metricsPill = ui::box({
      .out = &m_metricsPill,
      .fill = shell::panel_surface::specularRimColor(0.08F),
      .border = shell::panel_surface::specularRimColor(0.16F),
      .borderWidth = 1.0F,
      .visible = false,
      .configure = [](Box& box) { box.setSkipGlass(true); },
  });
  rootNode->addChild(std::move(metricsPill));

  auto glyph = ui::glyph({
      .out = &m_glyph,
      .glyph = "weather-cloud",
      .glyphSize = glyphFontSize(contentScale()),
      .color = m_color,
  });
  rootNode->addChild(std::move(glyph));

  auto temperature = ui::label({
      .out = &m_temperature,
      .fontSize = temperatureFontSize(contentScale()),
      .fontWeight = FontWeight::Bold,
      .fontFeatures = "tnum",
      .color = m_color,
      .maxLines = 1,
      .textAlign = TextAlign::Start,
  });
  rootNode->addChild(std::move(temperature));

  auto condition = ui::label({
      .out = &m_condition,
      .fontSize = conditionFontSize(contentScale()),
      .fontWeight = FontWeight::Medium,
      .color = scaleAlpha(m_color, kConditionAlpha),
      .maxLines = 1,
      .textAlign = TextAlign::Start,
  });
  rootNode->addChild(std::move(condition));

  auto location = ui::label({
      .out = &m_location,
      .fontSize = locationFontSize(contentScale()),
      .fontWeight = FontWeight::Normal,
      .color = scaleAlpha(m_color, kLocationAlpha),
      .maxLines = 1,
      .textAlign = TextAlign::Start,
      .visible = false,
  });
  rootNode->addChild(std::move(location));

  auto summaryLabel = ui::label({
      .out = &m_summaryLabel,
      .fontSize = summaryFontSize(contentScale()),
      .fontWeight = FontWeight::Medium,
      .fontFeatures = "tnum",
      .color = scaleAlpha(m_color, kSummaryAlpha),
      .maxLines = 1,
      .textAlign = TextAlign::Center,
      .visible = false,
  });
  rootNode->addChild(std::move(summaryLabel));

  for (auto& row : m_forecastRows) {
    auto day = ui::label({
        .out = &row.day,
        .fontSize = forecastFontSize(contentScale()),
        .fontWeight = FontWeight::Medium,
        .color = scaleAlpha(m_color, kForecastDayAlpha),
        .maxLines = 1,
        .textAlign = TextAlign::Start,
        .visible = false,
    });
    rootNode->addChild(std::move(day));

    auto forecastGlyph = ui::glyph({
        .out = &row.glyph,
        .glyph = "weather-cloud",
        .glyphSize = forecastGlyphFontSize(contentScale()),
        .color = m_color,
        .visible = false,
    });
    rootNode->addChild(std::move(forecastGlyph));

    auto minTemps = ui::label({
        .out = &row.minTemps,
        .fontSize = forecastFontSize(contentScale()),
        .fontFeatures = "tnum",
        .color = scaleAlpha(m_color, kForecastMinAlpha),
        .maxLines = 1,
        .textAlign = TextAlign::Start,
        .visible = false,
    });
    rootNode->addChild(std::move(minTemps));

    auto sep = ui::label({
        .out = &row.sep,
        .text = std::string("/"),
        .fontSize = forecastFontSize(contentScale()),
        .color = scaleAlpha(m_color, kForecastSepAlpha),
        .textAlign = TextAlign::Start,
        .visible = false,
    });
    rootNode->addChild(std::move(sep));

    auto maxTemps = ui::label({
        .out = &row.maxTemps,
        .fontSize = forecastFontSize(contentScale()),
        .fontWeight = FontWeight::SemiBold,
        .fontFeatures = "tnum",
        .color = scaleAlpha(m_color, kForecastMaxAlpha),
        .maxLines = 1,
        .textAlign = TextAlign::Start,
        .visible = false,
    });
    rootNode->addChild(std::move(maxTemps));
  }

  setRoot(std::move(rootNode));
  applyShadow();
}

bool DesktopWeatherWidget::applySetting(
    const std::string& key, const WidgetSettingValue& value,
    const std::unordered_map<std::string, WidgetSettingValue>& allSettings, Renderer& renderer
) {
  if (key == "color") {
    if (const auto* v = std::get_if<std::string>(&value)) {
      m_color = colorSpecFromConfigString(*v, key);
      if (m_glyph != nullptr) {
        m_glyph->setColor(m_color);
      }
      if (m_temperature != nullptr) {
        m_temperature->setColor(m_color);
      }
      if (m_condition != nullptr) {
        m_condition->setColor(scaleAlpha(m_color, kConditionAlpha));
      }
      if (m_location != nullptr) {
        m_location->setColor(scaleAlpha(m_color, kLocationAlpha));
      }
      if (m_summaryLabel != nullptr) {
        m_summaryLabel->setColor(scaleAlpha(m_color, kSummaryAlpha));
      }
      for (auto& row : m_forecastRows) {
        if (row.glyph != nullptr) {
          row.glyph->setColor(m_color);
        }
        if (row.day != nullptr) {
          row.day->setColor(scaleAlpha(m_color, kForecastDayAlpha));
        }
        if (row.minTemps != nullptr) {
          row.minTemps->setColor(scaleAlpha(m_color, kForecastMinAlpha));
        }
        if (row.sep != nullptr) {
          row.sep->setColor(scaleAlpha(m_color, kForecastSepAlpha));
        }
        if (row.maxTemps != nullptr) {
          row.maxTemps->setColor(scaleAlpha(m_color, kForecastMaxAlpha));
        }
      }
      return true;
    }
    return false;
  }
  if (key == "shadow") {
    if (const auto* v = std::get_if<bool>(&value)) {
      m_shadow = *v;
      applyShadow();
      requestLayout();
      return true;
    }
    return false;
  }
  if (key == "show_forecast") {
    if (const auto* v = std::get_if<bool>(&value)) {
      m_showForecast = *v;
      sync();
      syncForecast(renderer);
      layout(renderer);
      (void)allSettings;
      return true;
    }
    return false;
  }
  if (key == "forecast_days") {
    if (const auto* v = std::get_if<std::int64_t>(&value)) {
      m_forecastDays = std::clamp(static_cast<int>(*v), 1, static_cast<int>(kMaxForecastRows));
      syncForecast(renderer);
      layout(renderer);
      (void)allSettings;
      return true;
    }
    return false;
  }
  return DesktopWidget::applySetting(key, value, allSettings, renderer);
}

void DesktopWeatherWidget::onFontFamilyChanged(const std::string& family, Renderer& /*renderer*/) {
  if (m_temperature != nullptr) {
    m_temperature->setFontFamily(family);
  }
  if (m_condition != nullptr) {
    m_condition->setFontFamily(family);
  }
  if (m_location != nullptr) {
    m_location->setFontFamily(family);
  }
  if (m_summaryLabel != nullptr) {
    m_summaryLabel->setFontFamily(family);
  }
  for (const auto& row : m_forecastRows) {
    if (row.day != nullptr) {
      row.day->setFontFamily(family);
    }
    if (row.minTemps != nullptr) {
      row.minTemps->setFontFamily(family);
    }
    if (row.sep != nullptr) {
      row.sep->setFontFamily(family);
    }
    if (row.maxTemps != nullptr) {
      row.maxTemps->setFontFamily(family);
    }
  }
}

void DesktopWeatherWidget::doLayout(Renderer& renderer) {
  if (root() == nullptr || m_glyph == nullptr || m_temperature == nullptr || m_condition == nullptr) {
    return;
  }

  const float scale = contentScale();
  const int forecastRowCount = m_showForecast ? std::clamp(m_forecastDays, 1, static_cast<int>(kMaxForecastRows)) : 0;

  // Glyph::measure keeps an existing width, so size the box explicitly at every scale; otherwise
  // the glyph stays at its first-layout width and the scaled icon spills outside its box.
  const float glyphBox = std::round(glyphFontSize(scale));
  m_glyph->setGlyphSize(glyphBox);
  m_glyph->setSize(glyphBox, glyphBox);
  applyShadow();

  sync();
  syncForecast(renderer);

  m_glyph->measure(renderer);

  m_temperature->setFontSize(temperatureFontSize(scale));
  m_temperature->setMaxLines(1);
  m_temperature->measure(renderer);

  const float maxSubtitleWidth = kMaxSubtitleWidth * scale;
  m_condition->setFontSize(conditionFontSize(scale));
  m_condition->setMaxWidth(maxSubtitleWidth);
  m_condition->setMaxLines(1);
  m_condition->measure(renderer);

  const bool hasCondition = !m_condition->text().empty();
  const bool hasLocation = m_location != nullptr && !m_location->text().empty();
  if (m_location != nullptr) {
    m_location->setVisible(hasLocation);
    m_location->setFontSize(locationFontSize(scale));
    m_location->setMaxWidth(maxSubtitleWidth);
    m_location->setMaxLines(1);
    if (hasLocation) {
      m_location->measure(renderer);
    }
  }

  const bool hasSubtitle = hasCondition || hasLocation;
  const float subtitleGap = (hasCondition && hasLocation) ? kSubtitleLineGap * scale : 0.0F;
  const float subtitleW =
      std::max(hasCondition ? m_condition->width() : 0.0F, hasLocation ? m_location->width() : 0.0F);
  const float subtitleH = (hasCondition ? m_condition->height() : 0.0F)
      + subtitleGap
      + (hasLocation ? m_location->height() : 0.0F);

  const float tempX = glyphBox + kGlyphTempGap * scale;
  const float subtitleX = tempX + m_temperature->width() + kTempSubtitleGap * scale;
  const float topRowWidth = hasSubtitle ? (subtitleX + subtitleW) : (tempX + m_temperature->width());
  const float topRowHeight = std::max({m_glyph->height(), m_temperature->height(), subtitleH});

  // Measure forecast rows or compact min-max summary pill content.
  const float dayWidth = kForecastDayWidth * scale;
  const float forecastGlyphSlot = kForecastGlyphSlotWidth * scale;
  const float tempsX = dayWidth + forecastGlyphSlot + kColumnGap * scale;
  float minColWidth = 0.0F;
  float sepWidth = 0.0F;
  float maxColWidth = 0.0F;
  int visibleForecastRows = 0;

  for (int i = 0; i < forecastRowCount; ++i) {
    auto& row = m_forecastRows[static_cast<std::size_t>(i)];
    if (row.day == nullptr
        || row.glyph == nullptr
        || row.minTemps == nullptr
        || row.sep == nullptr
        || row.maxTemps == nullptr) {
      continue;
    }
    row.day->setFontSize(forecastFontSize(scale));
    row.day->setMaxWidth(dayWidth);
    row.minTemps->setFontSize(forecastFontSize(scale));
    row.sep->setFontSize(forecastFontSize(scale));
    row.maxTemps->setFontSize(forecastFontSize(scale));
    const float forecastGlyphBox = std::round(forecastGlyphFontSize(scale));
    row.glyph->setGlyphSize(forecastGlyphBox);
    row.glyph->setSize(forecastGlyphBox, forecastGlyphBox);
    row.day->measure(renderer);
    row.minTemps->measure(renderer);
    row.sep->measure(renderer);
    row.maxTemps->measure(renderer);
    row.glyph->measure(renderer);
    if (row.minTemps->visible()) {
      ++visibleForecastRows;
      minColWidth = std::max(minColWidth, row.minTemps->width());
      sepWidth = std::max(sepWidth, row.sep->width());
      maxColWidth = std::max(maxColWidth, row.maxTemps->width());
    }
  }

  const float sepX = tempsX + minColWidth + kColumnGap * scale;
  const float maxTempsX = sepX + sepWidth + kColumnGap * scale;
  const float forecastContentWidth = visibleForecastRows > 0 ? maxTempsX + maxColWidth : 0.0F;

  const bool showSummaryPill = !m_showForecast && m_summaryLabel != nullptr && !m_lastSummary.empty();
  const bool showForecastPill = m_showForecast && visibleForecastRows > 0;
  const bool showPill = showSummaryPill || showForecastPill;

  float pillContentW = 0.0F;
  float pillContentH = 0.0F;
  const float pillPadH = std::round(kPillPadH * scale);
  float pillPadV = 0.0F;

  if (showSummaryPill) {
    m_summaryLabel->setVisible(true);
    m_summaryLabel->setFontSize(summaryFontSize(scale));
    m_summaryLabel->measure(renderer);
    pillPadV = std::round(kSummaryPillPadV * scale);
    pillContentW = m_summaryLabel->width();
    pillContentH = m_summaryLabel->height();
  } else if (m_summaryLabel != nullptr) {
    m_summaryLabel->setVisible(false);
  }

  if (showForecastPill) {
    pillPadV = std::round(kForecastPillPadV * scale);
    pillContentW = forecastContentWidth;
    pillContentH = static_cast<float>(visibleForecastRows) * (kForecastRowHeight * scale);
  }

  const float pillW = showPill ? std::round(pillContentW + 2.0F * pillPadH) : 0.0F;
  const float pillH = showPill ? std::round(pillContentH + 2.0F * pillPadV) : 0.0F;

  const float width = std::max(topRowWidth, pillW);
  const float topRowX = std::round((width - topRowWidth) * 0.5F);

  m_glyph->setPosition(topRowX, std::round((topRowHeight - m_glyph->height()) * 0.5F));
  m_temperature->setPosition(topRowX + tempX, std::round((topRowHeight - m_temperature->height()) * 0.5F));

  if (hasSubtitle) {
    float subY = std::round((topRowHeight - subtitleH) * 0.5F);
    if (hasCondition) {
      m_condition->setPosition(topRowX + subtitleX, subY);
      subY += std::round(m_condition->height() + subtitleGap);
    }
    if (hasLocation && m_location != nullptr) {
      m_location->setPosition(topRowX + subtitleX, subY);
    }
  }

  float totalHeight = topRowHeight;
  if (showPill && m_metricsPill != nullptr) {
    const float pillY = std::round(topRowHeight + kPillSectionGap * scale);
    const float finalPillW = std::max(pillW, width);
    const float pillX = std::round((width - finalPillW) * 0.5F);
    m_metricsPill->setVisible(true);
    m_metricsPill->setPosition(pillX, pillY);
    m_metricsPill->setSize(finalPillW, pillH);
    m_metricsPill->setFill(shell::panel_surface::specularRimColor(0.08F));
    m_metricsPill->setBorder(shell::panel_surface::specularRimColor(0.16F), 1.0F);
    m_metricsPill->setRadius(showSummaryPill ? pillH * 0.5F : std::round(kForecastPillRadius * scale));

    if (showSummaryPill && m_summaryLabel != nullptr) {
      m_summaryLabel->setPosition(
          std::round(pillX + (finalPillW - m_summaryLabel->width()) * 0.5F),
          std::round(pillY + (pillH - m_summaryLabel->height()) * 0.5F)
      );
    } else if (showForecastPill) {
      const float rowHeight = kForecastRowHeight * scale;
      const float forecastX = std::round(pillX + (finalPillW - forecastContentWidth) * 0.5F);
      const float forecastStartY = pillY + pillPadV;
      int rowSlot = 0;
      for (int i = 0; i < forecastRowCount; ++i) {
        auto& row = m_forecastRows[static_cast<std::size_t>(i)];
        if (row.day == nullptr
            || row.glyph == nullptr
            || row.minTemps == nullptr
            || row.sep == nullptr
            || row.maxTemps == nullptr
            || !row.day->visible()) {
          continue;
        }
        const float rowY = forecastStartY + static_cast<float>(rowSlot) * rowHeight;
        ++rowSlot;
        row.day->setPosition(forecastX, std::round(rowY + (rowHeight - row.day->height()) * 0.5F));
        row.glyph->setPosition(
            forecastX + dayWidth + std::round((forecastGlyphSlot - row.glyph->width()) * 0.5F),
            std::round(rowY + (rowHeight - row.glyph->height()) * 0.5F)
        );
        row.minTemps->setPosition(
            forecastX + tempsX + minColWidth - row.minTemps->width(),
            std::round(rowY + (rowHeight - row.minTemps->height()) * 0.5F)
        );
        row.sep->setPosition(forecastX + sepX, std::round(rowY + (rowHeight - row.sep->height()) * 0.5F));
        row.maxTemps->setPosition(
            forecastX + maxTempsX + maxColWidth - row.maxTemps->width(),
            std::round(rowY + (rowHeight - row.maxTemps->height()) * 0.5F)
        );
      }
    }
    totalHeight = pillY + pillH;
  } else if (m_metricsPill != nullptr) {
    m_metricsPill->setVisible(false);
  }

  // Include the shadow offset so a tight widget box fits the shadow instead of clipping it.
  const float shadowPad = m_shadow ? kShadowOffset * scale : 0.0F;
  root()->setSize(std::round(width + shadowPad), std::round(totalHeight + shadowPad));
}

void DesktopWeatherWidget::doUpdate(Renderer& renderer) {
  bool changed = sync();
  if (m_showForecast) {
    changed = syncForecast(renderer) || changed;
  }
  if (changed) {
    requestLayout();
  }
}

void DesktopWeatherWidget::applyShadow() {
  const ColorSpec shadow = colorSpecFromRole(ColorRole::Shadow, kShadowAlpha);
  const auto applyToLabel = [this, shadow](Label* label) {
    if (label == nullptr) {
      return;
    }
    if (m_shadow) {
      const float offset = kShadowOffset * contentScale();
      label->setShadow(shadow, offset, offset);
    } else {
      label->clearShadow();
    }
  };

  if (m_glyph == nullptr || m_temperature == nullptr || m_condition == nullptr) {
    return;
  }
  if (m_shadow) {
    const float offset = kShadowOffset * contentScale();
    m_glyph->setShadow(shadow, offset, offset);
    m_temperature->setShadow(shadow, offset, offset);
    m_condition->setShadow(shadow, offset, offset);
  } else {
    m_glyph->clearShadow();
    m_temperature->clearShadow();
    m_condition->clearShadow();
  }
  applyToLabel(m_location);
  applyToLabel(m_summaryLabel);

  for (const auto& row : m_forecastRows) {
    applyToLabel(row.day);
    applyToLabel(row.minTemps);
    applyToLabel(row.sep);
    applyToLabel(row.maxTemps);
    if (row.glyph != nullptr) {
      if (m_shadow) {
        const float offset = kShadowOffset * contentScale();
        row.glyph->setShadow(shadow, offset, offset);
      } else {
        row.glyph->clearShadow();
      }
    }
  }
}

bool DesktopWeatherWidget::sync() {
  if (m_glyph == nullptr || m_temperature == nullptr || m_condition == nullptr) {
    return false;
  }

  std::string glyphName = "weather-cloud";
  std::string temperatureText = "--";
  std::string conditionText;
  std::string locationText;
  std::string summaryText;

  if (m_weather == nullptr || !m_weather->enabled()) {
    temperatureText = i18n::tr("desktop-widgets.weather.off");
  } else if (!m_weather->locationConfigured()) {
    temperatureText = i18n::tr("desktop-widgets.weather.no-location");
  } else if (m_weather->hasData()) {
    const auto& snapshot = m_weather->snapshot();
    glyphName = WeatherService::glyphForCode(snapshot.current.weatherCode, snapshot.current.isDay);
    const int temp = static_cast<int>(std::lround(m_weather->displayTemperature(snapshot.current.temperatureC)));
    const char* unit = m_weather->displayTemperatureUnit();
    temperatureText = std::format("{}{}", temp, unit);
    conditionText = WeatherService::shortDescriptionForCode(snapshot.current.weatherCode);
    locationText = snapshot.locationName;

    if (!snapshot.forecastDays.empty()) {
      const auto& today = snapshot.forecastDays.front();
      const int minTemp = static_cast<int>(std::lround(m_weather->displayTemperature(today.temperatureMinC)));
      const int maxTemp = static_cast<int>(std::lround(m_weather->displayTemperature(today.temperatureMaxC)));
      if (snapshot.current.relativeHumidityPercent > 0) {
        summaryText = std::format(
            "↓ {}{}  ·  ↑ {}{}  ·  {}%", minTemp, unit, maxTemp, unit, snapshot.current.relativeHumidityPercent
        );
      } else {
        summaryText = std::format("↓ {}{}  ·  ↑ {}{}", minTemp, unit, maxTemp, unit);
      }
    } else if (snapshot.current.relativeHumidityPercent > 0) {
      summaryText = std::format("{}%", snapshot.current.relativeHumidityPercent);
    }
  } else if (m_weather->loading()) {
    temperatureText = i18n::tr("desktop-widgets.weather.loading");
  } else if (!m_weather->error().empty()) {
    temperatureText = i18n::tr("desktop-widgets.weather.error");
  }

  bool changed = false;

  if (glyphName != m_lastGlyph) {
    m_lastGlyph = glyphName;
    m_glyph->setGlyph(glyphName);
    changed = true;
  }

  if (temperatureText != m_lastTemperature) {
    m_lastTemperature = temperatureText;
    m_temperature->setText(temperatureText);
    changed = true;
  }

  if (conditionText != m_lastCondition) {
    m_lastCondition = conditionText;
    m_condition->setText(conditionText);
    changed = true;
  }

  if (m_location != nullptr && locationText != m_lastLocation) {
    m_lastLocation = locationText;
    m_location->setText(locationText);
    changed = true;
  }

  if (m_summaryLabel != nullptr && summaryText != m_lastSummary) {
    m_lastSummary = summaryText;
    m_summaryLabel->setText(summaryText);
    changed = true;
  }

  return changed;
}

bool DesktopWeatherWidget::syncForecast(Renderer& renderer) {
  const int rowCount = m_showForecast ? std::clamp(m_forecastDays, 1, static_cast<int>(kMaxForecastRows)) : 0;
  const bool hasWeatherData = m_weather != nullptr && m_weather->hasData();
  bool changed = false;

  for (std::size_t i = 0; i < kMaxForecastRows; ++i) {
    auto& row = m_forecastRows[i];
    if (row.day == nullptr
        || row.glyph == nullptr
        || row.minTemps == nullptr
        || row.sep == nullptr
        || row.maxTemps == nullptr) {
      continue;
    }

    const bool visible = hasWeatherData && static_cast<int>(i) < rowCount;
    if (row.day->visible() != visible) {
      changed = true;
    }
    row.day->setVisible(visible);
    row.glyph->setVisible(visible);
    row.minTemps->setVisible(visible);
    row.sep->setVisible(visible);
    row.maxTemps->setVisible(visible);
    if (!visible) {
      continue;
    }

    const auto& snapshot = m_weather->snapshot();
    const bool firstForecastIsToday =
        !snapshot.forecastDays.empty() && snapshot.forecastDays.front().dateIso == todayIso(snapshot.utcOffsetSeconds);
    const std::size_t forecastStart = firstForecastIsToday ? 1 : 0;
    const std::size_t dayIndex = forecastStart + i;
    if (dayIndex >= snapshot.forecastDays.size()) {
      row.day->setVisible(false);
      row.glyph->setVisible(false);
      row.minTemps->setVisible(false);
      row.sep->setVisible(false);
      row.maxTemps->setVisible(false);
      changed = true;
      continue;
    }

    const auto& day = snapshot.forecastDays[dayIndex];
    const std::string dayText = weekdayAbbrev(day.dateIso);
    const std::string_view glyphName = WeatherService::glyphForCode(day.weatherCode, true);
    const int minTemp = static_cast<int>(std::lround(m_weather->displayTemperature(day.temperatureMinC)));
    const int maxTemp = static_cast<int>(std::lround(m_weather->displayTemperature(day.temperatureMaxC)));
    const std::string minText = std::format("{}", minTemp);
    const std::string maxText = std::format("{}{}", maxTemp, m_weather->displayTemperatureUnit());

    if (dayText != row.lastDay) {
      row.lastDay = dayText;
      row.day->setText(dayText);
      row.day->measure(renderer);
      changed = true;
    }
    if (glyphName != row.lastGlyph) {
      row.lastGlyph = glyphName;
      row.glyph->setGlyph(glyphName);
      row.glyph->measure(renderer);
      changed = true;
    }
    if (minText != row.lastMinTemps) {
      row.lastMinTemps = minText;
      row.minTemps->setText(minText);
      row.minTemps->measure(renderer);
      changed = true;
    }
    if (maxText != row.lastMaxTemps) {
      row.lastMaxTemps = maxText;
      row.maxTemps->setText(maxText);
      row.maxTemps->measure(renderer);
      changed = true;
    }
  }

  return changed;
}
