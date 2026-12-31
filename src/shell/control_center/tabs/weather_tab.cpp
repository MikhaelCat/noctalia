#include "shell/control_center/tabs/weather_tab.h"

#include "config/config_service.h"
#include "core/log.h"
#include "i18n/i18n.h"
#include "render/animation/animation.h"
#include "render/animation/animation_manager.h"
#include "render/scene/input_area.h"
#include "render/scene/tooltip_content.h"
#include "shell/panel/panel_manager.h"
#include "shell/panel/panel_surface_style.h"
#include "shell/render/weather_effect_node.h"
#include "system/weather_service.h"
#include "time/time_format.h"
#include "ui/builders.h"
#include "ui/controls/box.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <ctime>
#include <format>
#include <memory>
#include <optional>
#include <string_view>
#include <utility>

using namespace control_center;

namespace {

  constexpr Logger kLog("weather_tab");

  // NOCTALIA_WEATHER_EFFECT=sun|snow|rain|cloud|fog|stars forces that effect regardless of the
  // current weather and the effects setting, for testing the shaders.
  std::optional<WeatherEffectType> weatherEffectOverride() {
    static const std::optional<WeatherEffectType> value = [] -> std::optional<WeatherEffectType> {
      const char* env = std::getenv("NOCTALIA_WEATHER_EFFECT");
      if (env == nullptr || env[0] == '\0') {
        return std::nullopt;
      }
      static constexpr std::array<std::pair<std::string_view, WeatherEffectType>, 6> kNames = {{
          {"sun", WeatherEffectType::Sun},
          {"snow", WeatherEffectType::Snow},
          {"rain", WeatherEffectType::Rain},
          {"cloud", WeatherEffectType::Cloud},
          {"fog", WeatherEffectType::Fog},
          {"stars", WeatherEffectType::Stars},
      }};
      const std::string_view name(env);
      for (const auto& [key, type] : kNames) {
        if (key == name) {
          return type;
        }
      }
      kLog.warn("ignoring NOCTALIA_WEATHER_EFFECT={}: expected sun, snow, rain, cloud, fog, or stars", name);
      return std::nullopt;
    }();
    return value;
  }

  constexpr float kHeroGlyphSize = 76.0F;
  constexpr float kHeroTempFontSize = 56.0F;
  constexpr float kCityFontSize = 24.0F;

  std::string windDirectionLabel(int degrees) {
    static constexpr std::array<const char*, 8> kDirs = {"N", "NE", "E", "SE", "S", "SW", "W", "NW"};
    const int normalized = ((degrees % 360) + 360) % 360;
    const int index = static_cast<int>(std::lround(normalized / 45.0)) % 8;
    return kDirs[static_cast<std::size_t>(index)];
  }

  // Apple Weather-inspired luminous icy-to-warm thermal spectrum.
  Color thermalColorForCelsius(double tempC) {
    struct Stop {
      double temp;
      Color color;
    };
    static constexpr std::array<Stop, 7> kStops = {{
        {-20.0, rgbHex(0x4A8CFF)}, // Deep sapphire
        {-10.0, rgbHex(0x38BDF8)}, // Electric cyan
        {-2.0, rgbHex(0x67E8F9)},  // Glacial aqua
        {2.0, rgbHex(0xA5F3FC)},   // Frost-mint
        {12.0, rgbHex(0x5EEAD4)},  // Cool mint-teal
        {20.0, rgbHex(0xFCD34D)},  // Warm amber
        {30.0, rgbHex(0xFB923C)},  // Warm coral
    }};
    if (tempC <= kStops.front().temp) {
      return kStops.front().color;
    }
    if (tempC >= kStops.back().temp) {
      return kStops.back().color;
    }
    for (std::size_t i = 0; i + 1 < kStops.size(); ++i) {
      if (tempC >= kStops[i].temp && tempC <= kStops[i + 1].temp) {
        const float t = static_cast<float>((tempC - kStops[i].temp) / (kStops[i + 1].temp - kStops[i].temp));
        return ::lerpColor(kStops[i].color, kStops[i + 1].color, t);
      }
    }
    return kStops.back().color;
  }

  Color relativeThermalColor(float frac, double weekMinC, double weekMaxC) {
    struct Stop {
      float pos;
      Color color;
    };
    static constexpr std::array<Stop, 4> kWinterStops = {{
        {0.00F, rgbHex(0x4A8CFF)}, // Deep sapphire
        {0.35F, rgbHex(0x38BDF8)}, // Electric cyan
        {0.70F, rgbHex(0x67E8F9)}, // Glacial aqua
        {1.00F, rgbHex(0xA5F3FC)}, // Frost-mint
    }};
    static constexpr std::array<Stop, 4> kWinterThawStops = {{
        {0.00F, rgbHex(0x4A8CFF)}, // Deep sapphire
        {0.35F, rgbHex(0x38BDF8)}, // Electric cyan
        {0.72F, rgbHex(0x67E8F9)}, // Glacial aqua
        {1.00F, rgbHex(0xFCD34D)}, // Amber near 0C+
    }};
    static constexpr std::array<Stop, 4> kWarmStops = {{
        {0.00F, rgbHex(0x5EEAD4)}, // Mint-teal
        {0.38F, rgbHex(0xA7F3D0)}, // Soft warm mint
        {0.72F, rgbHex(0xFCD34D)}, // Warm amber
        {1.00F, rgbHex(0xFB923C)}, // Coral-orange
    }};

    const float clamped = std::clamp(frac, 0.0F, 1.0F);
    const auto sampleStops = [clamped](const std::array<Stop, 4>& stops) -> Color {
      for (std::size_t i = 0; i + 1 < stops.size(); ++i) {
        if (clamped >= stops[i].pos && clamped <= stops[i + 1].pos) {
          const float t = (clamped - stops[i].pos) / (stops[i + 1].pos - stops[i].pos);
          return ::lerpColor(stops[i].color, stops[i + 1].color, t);
        }
      }
      return stops.back().color;
    };

    if (weekMaxC <= 0.0) {
      return sampleStops(kWinterStops);
    }
    if (weekMaxC <= 5.0 && weekMinC < 0.0) {
      return sampleStops(kWinterThawStops);
    }
    if (weekMinC >= 12.0) {
      return sampleStops(kWarmStops);
    }
    const double mappedTemp = weekMinC + static_cast<double>(clamped) * (weekMaxC - weekMinC);
    return thermalColorForCelsius(mappedTemp);
  }

  Color blendedThermalColor(double tempC, float weekFrac, double weekMinC, double weekMaxC) {
    const Color absColor = thermalColorForCelsius(tempC);
    const Color relColor = relativeThermalColor(weekFrac, weekMinC, weekMaxC);
    return ::lerpColor(absColor, relColor, 0.55F);
  }

  std::string localizedWeekdayAbbrev(int wday) {
    if (wday < 0 || wday > 6) {
      return {};
    }
    struct LangWeekdays {
      std::string_view lang;
      std::array<const char*, 7> names;
    };
    static constexpr std::array<LangWeekdays, 17> kTable = {{
        {"ru", {"Вс", "Пн", "Вт", "Ср", "Чт", "Пт", "Сб"}},
        {"en", {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"}},
        {"uk", {"Нд", "Пн", "Вт", "Ср", "Чт", "Пт", "Сб"}},
        {"be", {"Нд", "Пн", "Аў", "Ср", "Чц", "Пт", "Сб"}},
        {"de", {"So", "Mo", "Di", "Mi", "Do", "Fr", "Sa"}},
        {"fr", {"Dim", "Lun", "Mar", "Mer", "Jeu", "Ven", "Sam"}},
        {"es", {"Dom", "Lun", "Mar", "Mié", "Jue", "Vie", "Sáb"}},
        {"it", {"Dom", "Lun", "Mar", "Mer", "Gio", "Ven", "Sab"}},
        {"pt", {"Dom", "Seg", "Ter", "Qua", "Qui", "Sex", "Sáb"}},
        {"pl", {"Nd", "Pn", "Wt", "Śr", "Cz", "Pt", "Sb"}},
        {"cs", {"Ne", "Po", "Út", "St", "Čt", "Pá", "So"}},
        {"nl", {"Zo", "Ma", "Di", "Wo", "Do", "Vr", "Za"}},
        {"sv", {"Sön", "Mån", "Tis", "Ons", "Tor", "Fre", "Lör"}},
        {"tr", {"Paz", "Pzt", "Sal", "Çar", "Per", "Cum", "Cmt"}},
        {"ja", {"日", "月", "火", "水", "木", "金", "土"}},
        {"ko", {"일", "월", "화", "수", "목", "금", "토"}},
        {"zh", {"周日", "周一", "周二", "周三", "周四", "周五", "周六"}},
    }};

    const std::string_view lang = i18n::Service::instance().language();
    if (lang == "be-Latn") {
      return {};
    }
    const auto idx = static_cast<std::size_t>(wday);
    for (const auto& entry : kTable) {
      if (lang == entry.lang
          || (lang.size() > entry.lang.size()
              && lang.starts_with(entry.lang)
              && (lang[entry.lang.size()] == '-' || lang[entry.lang.size()] == '_'))) {
        return entry.names[idx];
      }
    }
    return {};
  }

  void applyAppleGlassCard(Flex& card, const ConfigService* config, float scale, float opacity) {
    applySectionCardStyle(card, scale, opacity);
    shell::panel_surface::applyGlassCardChrome(card, config, scale, opacity);
  }

  ColorSpec subtleTrackFill(const ConfigService* config) {
    if (shell::panel_surface::isLightGlassTheme()) {
      return fixedColorSpec(Color{0.0F, 0.0F, 0.0F, 0.08F});
    }
    if (shell::panel_surface::isGlassMode(config)) {
      return fixedColorSpec(Color{1.0F, 1.0F, 1.0F, 0.10F});
    }
    return colorSpecFromRole(ColorRole::SurfaceContainerHigh, 0.65F);
  }

} // namespace

WeatherTab::WeatherTab(WeatherService* weather, ConfigService* config) : m_weather(weather), m_config(config) {
  m_dailyRows.fill(nullptr);
  m_dailyDividers.fill(nullptr);
  m_dailyDayLabels.fill(nullptr);
  m_dailyGlyphs.fill(nullptr);
  m_dailyMinLabels.fill(nullptr);
  m_dailyBarTracks.fill(nullptr);
  m_dailyBarFills.fill(nullptr);
  m_dailyMaxLabels.fill(nullptr);
  m_dailyHitAreas.fill(nullptr);
  m_hourlyCards.fill(nullptr);
  m_hourlyTimeLabels.fill(nullptr);
  m_hourlyGlyphs.fill(nullptr);
  m_hourlyTempLabels.fill(nullptr);
  m_hourlyDescLabels.fill(nullptr);
  m_hourlyHitAreas.fill(nullptr);
  m_dailyRangeStarts.fill(0.0F);
  m_dailyRangeEnds.fill(1.0F);
  m_dailyRangeMinColors.fill(rgbHex(0x38C6F4));
  m_dailyRangeMaxColors.fill(rgbHex(0xFBBF24));
}

std::unique_ptr<Flex> WeatherTab::create() {
  const float scale = contentScale();
  const bool glassMode = shell::panel_surface::isGlassMode(m_config);
  const float cardRadius =
      glassMode ? shell::panel_surface::cardCornerRadius(m_config, scale) : Style::scaledRadiusXl(scale);
  const float opacity = panelCardOpacity();

  auto tab = ui::column({
      .out = &m_rootLayout,
      .align = FlexAlign::Stretch,
      .gap = Style::spaceMd * scale,
  });

  // 1. Atmospheric Hero Header Card (WeatherEffectNode + subtle gradient scrim + editorial layout)
  auto currentCard = ui::row({
      .out = &m_currentCard,
      .align = FlexAlign::Center,
      .justify = FlexJustify::SpaceBetween,
      .clipChildren = true,
      .flexGrow = 0.0F,
      .configure = [this, scale, opacity](Flex& card) {
        applyAppleGlassCard(card, m_config, scale, opacity);
        card.setDirection(FlexDirection::Horizontal);
        card.setAlign(FlexAlign::Center);
        card.setJustify(FlexJustify::SpaceBetween);
        card.setPadding(Style::spaceMd * scale, Style::spaceLg * scale);
      },
  });

  auto effectNode = std::make_unique<WeatherEffectNode>();
  effectNode->setParticipatesInLayout(false);
  effectNode->setZIndex(-1);
  effectNode->setVisible(false);
  effectNode->setRadius(cardRadius);
  m_effectNode = static_cast<WeatherEffectNode*>(currentCard->addChild(std::move(effectNode)));

  auto scrimNode = std::make_unique<Box>();
  scrimNode->setParticipatesInLayout(false);
  scrimNode->setZIndex(-1);
  scrimNode->setVisible(false);
  scrimNode->setSkipGlass(true);
  RoundedRectStyle scrimStyle;
  scrimStyle.fillMode = FillMode::LinearGradient;
  scrimStyle.gradientDirection = GradientDirection::Vertical;
  const Color scrimBase = colorForRole(ColorRole::Surface);
  scrimStyle.gradientStops = {{
      {0.0F, Color{scrimBase.r, scrimBase.g, scrimBase.b, 0.34F}},
      {0.55F, Color{scrimBase.r, scrimBase.g, scrimBase.b, 0.44F}},
      {1.0F, Color{scrimBase.r, scrimBase.g, scrimBase.b, 0.56F}},
      {1.0F, Color{scrimBase.r, scrimBase.g, scrimBase.b, 0.56F}},
  }};
  scrimStyle.radius = cardRadius;
  scrimStyle.skipGlass = true;
  scrimNode->setStyle(scrimStyle);
  m_scrimNode = static_cast<Box*>(currentCard->addChild(std::move(scrimNode)));

  auto heroContent = ui::row({
      .out = &m_heroContent,
      .align = FlexAlign::Center,
      .justify = FlexJustify::SpaceBetween,
      .gap = Style::spaceLg * scale,
      .fillWidth = true,
      .flexGrow = 1.0F,
  });

  auto heroLeft = ui::column({
      .out = &m_heroLeft,
      .align = FlexAlign::Start,
      .justify = FlexJustify::Center,
      .gap = 3.0F * scale,
      .flexGrow = 1.0F,
  });

  heroLeft->addChild(
      ui::label({
          .out = &m_cityLabel,
          .text = i18n::tr("control-center.weather.waiting"),
          .fontSize = kCityFontSize * scale,
          .fontWeight = FontWeight::Bold,
          .color = colorSpecFromRole(ColorRole::OnSurface),
          .maxLines = 1,
          .ellipsize = TextEllipsize::End,
      })
  );

  heroLeft->addChild(
      ui::label({
          .out = &m_subtitleLabel,
          .text = " ",
          .fontSize = 12.5F * scale,
          .color = colorSpecFromRole(ColorRole::OnSurfaceVariant),
          .maxLines = 1,
          .ellipsize = TextEllipsize::End,
      })
  );

  heroLeft->addChild(
      ui::label({
          .out = &m_statusLabel,
          .text = " ",
          .fontSize = Style::fontSizeMini * scale,
          .color = colorSpecFromRole(ColorRole::OnSurfaceVariant),
          .maxLines = 1,
          .ellipsize = TextEllipsize::End,
          .visible = false,
      })
  );

  auto descAndRangeRow = ui::row({
      .align = FlexAlign::Center,
      .gap = Style::spaceSm * scale,
      .configure = [scale](Flex& row) { row.setPadding(2.0F * scale, 0.0F, 0.0F, 0.0F); },
  });

  descAndRangeRow->addChild(
      ui::label({
          .out = &m_currentDescLabel,
          .text = i18n::tr("control-center.weather.waiting"),
          .fontSize = 14.5F * scale,
          .fontWeight = FontWeight::Medium,
          .color = colorSpecFromRole(ColorRole::OnSurface),
          .maxLines = 1,
          .ellipsize = TextEllipsize::End,
      })
  );

  auto hiLoPill = ui::row({
      .out = &m_hiLoPill,
      .align = FlexAlign::Center,
      .justify = FlexJustify::Center,
      .configure = [this, scale, opacity](Flex& pill) {
        pill.setSkipGlass(true);
        pill.setPadding(2.5F * scale, 9.0F * scale);
        pill.setRadius(999.0F * scale);
        if (shell::panel_surface::isGlassMode(m_config)) {
          pill.setFill(shell::panel_surface::glassSubtleFill(opacity));
          pill.setBorder(shell::panel_surface::specularRimColor(0.16F), 1.0F);
        } else {
          pill.setFill(colorSpecFromRole(ColorRole::SurfaceContainerHigh, 0.72F));
          pill.setBorder(colorSpecFromRole(ColorRole::OutlineVariant, 0.45F), 1.0F);
        }
      },
  });
  hiLoPill->addChild(
      ui::label({
          .out = &m_currentHiLoLabel,
          .text = "-- / --",
          .fontSize = 12.5F * scale,
          .fontWeight = FontWeight::Bold,
          .color = colorSpecFromRole(ColorRole::OnSurface),
          .maxLines = 1,
      })
  );
  descAndRangeRow->addChild(std::move(hiLoPill));
  heroLeft->addChild(std::move(descAndRangeRow));
  heroContent->addChild(std::move(heroLeft));

  auto heroRight = ui::row({
      .out = &m_heroRight,
      .align = FlexAlign::Center,
      .justify = FlexJustify::End,
      .gap = Style::spaceMd * scale,
      .flexGrow = 0.0F,
  });

  heroRight->addChild(
      ui::glyph({
          .out = &m_currentGlyph,
          .glyph = "weather-cloud",
          .glyphSize = kHeroGlyphSize * scale,
          .color = colorSpecFromRole(ColorRole::Primary),
      })
  );
  heroRight->addChild(
      ui::label({
          .out = &m_currentTempLabel,
          .text = "--°",
          .fontSize = kHeroTempFontSize * scale,
          .fontWeight = FontWeight::Bold,
          .color = colorSpecFromRole(ColorRole::OnSurface),
          .maxLines = 1,
      })
  );

  heroContent->addChild(std::move(heroRight));
  currentCard->addChild(std::move(heroContent));

  auto locationPrompt = ui::row(
      {.out = &m_locationPrompt,
       .align = FlexAlign::Center,
       .justify = FlexJustify::Center,
       .gap = Style::spaceMd * scale,
       .fillWidth = true,
       .fillHeight = true,
       .flexGrow = 1.0F,
       .visible = false},
      ui::glyph({
          .out = &m_locationPromptGlyph,
          .glyph = "map-pin-off",
          .glyphSize = Style::controlHeightLg * scale,
          .color = colorSpecFromRole(ColorRole::OnSurfaceVariant),
      }),
      ui::column(
          {.align = FlexAlign::Stretch, .justify = FlexJustify::Center, .gap = Style::spaceXs * scale},
          ui::label({
              .text = i18n::tr("control-center.weather.no-location-title"),
              .fontSize = Style::fontSizeBody * 1.1F * scale,
              .fontWeight = FontWeight::Bold,
              .color = colorSpecFromRole(ColorRole::OnSurface),
              .maxLines = 1,
          }),
          ui::label({
              .out = &m_locationPromptBody,
              .text = i18n::tr("control-center.weather.no-location-body"),
              .fontSize = Style::fontSizeBody * scale,
              .color = colorSpecFromRole(ColorRole::OnSurfaceVariant),
              .maxLines = 2,
          })
      )
  );
  currentCard->addChild(std::move(locationPrompt));
  tab->addChild(std::move(currentCard));

  // 2. Main Body: Left Forecast Panel + Right 2x2 Metric Tiles
  auto mainBody = ui::row({
      .out = &m_mainBody,
      .align = FlexAlign::Stretch,
      .gap = Style::spaceMd * scale,
      .fillWidth = true,
      .flexGrow = 1.0F,
  });

  // 2A. Signature Apple Weather Forecast Card
  auto forecastSection = ui::column({
      .out = &m_forecastSection,
      .align = FlexAlign::Stretch,
      .gap = Style::spaceSm * scale,
      .clipChildren = true,
      .flexGrow = 1.55F,
      .configure = [this, scale, opacity](Flex& card) {
        applyAppleGlassCard(card, m_config, scale, opacity);
        card.setDirection(FlexDirection::Vertical);
        card.setAlign(FlexAlign::Stretch);
        card.setPadding(Style::spaceMd * scale, Style::spaceMd * scale);
        card.setGap(Style::spaceSm * scale);
      },
  });

  auto forecastHeaderRow = ui::row({
      .out = &m_forecastHeaderRow,
      .align = FlexAlign::Center,
      .justify = FlexJustify::SpaceBetween,
      .gap = Style::spaceSm * scale,
      .flexGrow = 0.0F,
  });

  forecastHeaderRow->addChild(
      ui::label({
          .out = &m_forecastTitleLabel,
          .text = i18n::tr("control-center.tabs.weather"),
          .fontSize = Style::fontSizeTitle * scale,
          .fontWeight = FontWeight::Bold,
          .color = colorSpecFromRole(ColorRole::OnSurface),
          .maxLines = 1,
      })
  );

  forecastHeaderRow->addChild(
      ui::segmented({
          .out = &m_forecastViewPicker,
          .options =
              std::vector<ui::SegmentedOption>{
                  {.label = i18n::tr("control-center.weather.forecast-view.daily")},
                  {.label = i18n::tr("control-center.weather.forecast-view.hourly")},
              },
          .selectedIndex = static_cast<std::size_t>(m_forecastView),
          .fontSize = Style::fontSizeCaption,
          .scale = scale,
          .compact = true,
          .surfaceOpacity = opacity,
          .surfaceRole = ColorRole::Surface,
          .equalSegmentWidths = false,
          .onChange = [this](std::size_t idx) {
            const ForecastView nextView = idx == 1 ? ForecastView::Hourly : ForecastView::Daily;
            if (m_forecastView == nextView) {
              return;
            }
            beginForecastSlideOut(nextView);
          },
      })
  );
  if (m_forecastViewPicker != nullptr) {
    m_forecastViewPicker->setSkipGlass(true);
  }
  forecastSection->addChild(std::move(forecastHeaderRow));

  // Subtle hairline divider
  auto divider = ui::box({
      .fill = shell::panel_surface::isGlassMode(m_config) ? shell::panel_surface::specularRimColor(0.10F)
                                                          : colorSpecFromRole(ColorRole::OutlineVariant, 0.35F),
      .height = 1.0F,
  });
  divider->setSkipGlass(true);
  forecastSection->addChild(std::move(divider));

  auto forecastBodyStack = ui::column({
      .out = &m_forecastBodyStack,
      .align = FlexAlign::Stretch,
      .fillWidth = true,
      .flexGrow = 1.0F,
  });

  // Daily Container: 6 Apple-style horizontal thermal range rows
  auto dailyContainer = ui::column({
      .out = &m_dailyContainer,
      .align = FlexAlign::Stretch,
      .justify = FlexJustify::SpaceBetween,
      .gap = 2.0F * scale,
      .fillWidth = true,
      .flexGrow = 1.0F,
      .visible = m_forecastView == ForecastView::Daily,
  });

  for (std::size_t i = 0; i < kForecastRowCount; ++i) {
    auto row = ui::row({
        .out = &m_dailyRows[i],
        .align = FlexAlign::Center,
        .gap = Style::spaceSm * scale,
        .flexGrow = 1.0F,
        .configure = [scale](Flex& r) {
          r.setPadding(3.0F * scale, 4.0F * scale);
          r.setRadius(Style::radiusMd * scale);
          r.setSkipGlass(true);
        },
    });

    row->addChild(
        ui::label({
            .out = &m_dailyDayLabels[i],
            .text = i18n::tr("control-center.weather.forecast-placeholder.day"),
            .fontSize = 13.5F * scale,
            .fontWeight = i == 0 ? FontWeight::Bold : FontWeight::Medium,
            .color = colorSpecFromRole(ColorRole::OnSurface),
            .maxLines = 1,
            .ellipsize = TextEllipsize::End,
            .configure = [scale](Label& lbl) {
              const float dayWidth = 72.0F * scale;
              lbl.setMinWidth(dayWidth);
              lbl.setMaxWidth(dayWidth);
            },
        })
    );

    auto iconCell = ui::row({
        .align = FlexAlign::Center,
        .justify = FlexJustify::Center,
        .flexGrow = 0.0F,
        .configure = [scale](Flex& cell) {
          cell.setSkipGlass(true);
          const float iconCellWidth = 28.0F * scale;
          cell.setMinWidth(iconCellWidth);
          cell.setMaxWidth(iconCellWidth);
        },
    });
    iconCell->addChild(
        ui::glyph({
            .out = &m_dailyGlyphs[i],
            .glyph = "weather-cloud",
            .glyphSize = 20.0F * scale,
            .color = colorSpecFromRole(ColorRole::Primary),
        })
    );
    row->addChild(std::move(iconCell));

    row->addChild(
        ui::label({
            .out = &m_dailyMinLabels[i],
            .text = "--°",
            .fontSize = 13.5F * scale,
            .fontWeight = FontWeight::Medium,
            .color = colorSpecFromRole(ColorRole::OnSurfaceVariant),
            .maxLines = 1,
            .textAlign = TextAlign::End,
            .configure = [scale](Label& lbl) {
              const float tempWidth = 44.0F * scale;
              lbl.setMinWidth(tempWidth);
              lbl.setMaxWidth(tempWidth);
            },
        })
    );

    auto barTrack = ui::box({
        .out = &m_dailyBarTracks[i],
        .fill = subtleTrackFill(m_config),
        .radius = 2.5F * scale,
        .height = 5.0F * scale,
        .flexGrow = 1.0F,
    });
    barTrack->clearBorder();
    barTrack->setSkipGlass(true);

    auto barFill = ui::box({
        .out = &m_dailyBarFills[i],
        .radius = 2.5F * scale,
        .participatesInLayout = false,
    });
    barFill->setSkipGlass(true);
    barTrack->addChild(std::move(barFill));

    if (i == 0) {
      auto todayDot = ui::box({
          .out = &m_dailyTodayDot,
          .fill = fixedColorSpec(rgbHex(0xFFFFFF)),
          .border = fixedColorSpec(Color{0.08F, 0.10F, 0.16F, 0.80F}),
          .borderWidth = 1.5F * scale,
          .radius = 4.0F * scale,
          .visible = false,
          .participatesInLayout = false,
      });
      todayDot->setZIndex(2);
      todayDot->setSkipGlass(true);
      barTrack->addChild(std::move(todayDot));
    }

    row->addChild(std::move(barTrack));

    row->addChild(
        ui::label({
            .out = &m_dailyMaxLabels[i],
            .text = "--°",
            .fontSize = 13.5F * scale,
            .fontWeight = FontWeight::Bold,
            .color = colorSpecFromRole(ColorRole::OnSurface),
            .maxLines = 1,
            .textAlign = TextAlign::End,
            .configure = [scale](Label& lbl) {
              const float tempWidth = 44.0F * scale;
              lbl.setMinWidth(tempWidth);
              lbl.setMaxWidth(tempWidth);
            },
        })
    );

    auto hitArea = ui::inputArea({});
    hitArea->setAcceptedButtons(0);
    hitArea->setParticipatesInLayout(false);
    hitArea->setZIndex(3);
    m_dailyHitAreas[i] = static_cast<InputArea*>(row->addChild(std::move(hitArea)));

    dailyContainer->addChild(std::move(row));

    if (i + 1 < kForecastRowCount) {
      auto rowDivider = ui::box({
          .out = &m_dailyDividers[i],
          .fill = shell::panel_surface::isGlassMode(m_config) ? shell::panel_surface::specularRimColor(0.08F)
                                                              : colorSpecFromRole(ColorRole::OutlineVariant, 0.25F),
          .height = 1.0F,
      });
      rowDivider->setSkipGlass(true);
      dailyContainer->addChild(std::move(rowDivider));
    }
  }
  forecastBodyStack->addChild(std::move(dailyContainer));

  // Hourly Container: 6 clean glass cards
  auto hourlyContainer = ui::row({
      .out = &m_hourlyContainer,
      .align = FlexAlign::Stretch,
      .gap = Style::spaceSm * scale,
      .fillWidth = true,
      .flexGrow = 1.0F,
      .visible = m_forecastView == ForecastView::Hourly,
  });

  for (std::size_t i = 0; i < kForecastRowCount; ++i) {
    auto card = ui::column({
        .out = &m_hourlyCards[i],
        .align = FlexAlign::Center,
        .justify = FlexJustify::SpaceBetween,
        .gap = Style::spaceXs * scale,
        .flexGrow = 1.0F,
        .configure = [this, scale, opacity](Flex& dayCard) {
          dayCard.setSkipGlass(true);
          dayCard.setDirection(FlexDirection::Vertical);
          dayCard.setAlign(FlexAlign::Center);
          dayCard.setJustify(FlexJustify::SpaceBetween);
          dayCard.setPadding(Style::spaceSm * scale, Style::spaceXs * scale);
          dayCard.setGap(Style::spaceXs * scale);
          if (shell::panel_surface::isGlassMode(m_config)) {
            dayCard.setFill(shell::panel_surface::glassSubtleFill(opacity));
            dayCard.setRadius(shell::panel_surface::itemCornerRadius(m_config, scale));
            dayCard.setBorder(shell::panel_surface::specularRimColor(0.14F), 1.0F);
          } else {
            dayCard.setFill(colorSpecFromRole(ColorRole::SurfaceContainerHigh, opacity));
            dayCard.setStyleRadius(Style::radiusLg, scale);
          }
        },
    });

    card->addChild(
        ui::label({
            .out = &m_hourlyTimeLabels[i],
            .text = "--:--",
            .fontSize = 12.5F * scale,
            .fontWeight = FontWeight::Bold,
            .color = colorSpecFromRole(ColorRole::Primary),
            .maxLines = 1,
            .textAlign = TextAlign::Center,
            .ellipsize = TextEllipsize::End,
        })
    );

    card->addChild(
        ui::glyph({
            .out = &m_hourlyGlyphs[i],
            .glyph = "weather-cloud",
            .glyphSize = 30.0F * scale,
            .color = colorSpecFromRole(ColorRole::Primary),
        })
    );

    card->addChild(
        ui::label({
            .out = &m_hourlyTempLabels[i],
            .text = "--°",
            .fontSize = 16.0F * scale,
            .fontWeight = FontWeight::Bold,
            .color = colorSpecFromRole(ColorRole::OnSurface),
            .maxLines = 1,
            .textAlign = TextAlign::Center,
        })
    );

    card->addChild(
        ui::label({
            .out = &m_hourlyDescLabels[i],
            .text = i18n::tr("control-center.weather.forecast-placeholder.description"),
            .fontSize = Style::fontSizeMini * scale,
            .color = colorSpecFromRole(ColorRole::OnSurfaceVariant),
            .maxLines = 2,
            .textAlign = TextAlign::Center,
            .ellipsize = TextEllipsize::End,
        })
    );

    auto hitArea = ui::inputArea({});
    hitArea->setAcceptedButtons(0);
    hitArea->setParticipatesInLayout(false);
    hitArea->setZIndex(2);
    m_hourlyHitAreas[i] = static_cast<InputArea*>(card->addChild(std::move(hitArea)));

    hourlyContainer->addChild(std::move(card));
  }
  forecastBodyStack->addChild(std::move(hourlyContainer));

  forecastSection->addChild(std::move(forecastBodyStack));
  mainBody->addChild(std::move(forecastSection));

  // 2B. Apple Weather 2x2 Metric Tiles Grid
  auto metricsGrid = ui::column({
      .out = &m_metricsGrid,
      .align = FlexAlign::Stretch,
      .gap = Style::spaceSm * scale,
      .flexGrow = 1.0F,
  });

  auto makeTileHeader = [&](std::string_view iconName, std::string_view labelText, ColorRole iconColor) {
    return ui::row(
        {.align = FlexAlign::Center, .gap = 5.0F * scale, .flexGrow = 0.0F},
        ui::glyph({
            .glyph = std::string(iconName),
            .glyphSize = 14.0F * scale,
            .color = colorSpecFromRole(iconColor),
        }),
        ui::label({
            .text = std::string(labelText),
            .fontSize = 11.5F * scale,
            .fontWeight = FontWeight::Medium,
            .color = colorSpecFromRole(ColorRole::OnSurfaceVariant),
            .maxLines = 1,
            .ellipsize = TextEllipsize::End,
        })
    );
  };

  auto makeMetricTile = [&](std::unique_ptr<Flex> content) {
    auto tile = ui::column({
        .align = FlexAlign::Stretch,
        .justify = FlexJustify::SpaceBetween,
        .gap = 4.0F * scale,
        .flexGrow = 1.0F,
        .configure = [this, scale, opacity](Flex& card) {
          applyAppleGlassCard(card, m_config, scale, opacity);
          card.setDirection(FlexDirection::Vertical);
          card.setAlign(FlexAlign::Stretch);
          card.setJustify(FlexJustify::SpaceBetween);
          card.setPadding(Style::spaceSm * scale, Style::spaceMd * scale);
        },
    });
    tile->addChild(std::move(content));
    return tile;
  };

  // Top 2x2 Row: Feels Like + Wind
  auto topMetricsRow = ui::row({
      .align = FlexAlign::Stretch,
      .gap = Style::spaceSm * scale,
      .flexGrow = 1.0F,
  });

  // Tile 1: Feels Like
  auto feelsContent = ui::column(
      {.align = FlexAlign::Stretch, .justify = FlexJustify::SpaceBetween, .gap = 4.0F * scale, .flexGrow = 1.0F},
      makeTileHeader("thermometer", i18n::tr("control-center.weather.details.feels-like"), ColorRole::Primary),
      ui::label({
          .out = &m_feelsLikeLabel,
          .text = "--",
          .fontSize = 24.0F * scale,
          .fontWeight = FontWeight::Bold,
          .color = colorSpecFromRole(ColorRole::OnSurface),
          .maxLines = 1,
      }),
      ui::label({
          .out = &m_feelsLikeSubLabel,
          .text = " ",
          .fontSize = 11.5F * scale,
          .color = colorSpecFromRole(ColorRole::OnSurfaceVariant),
          .maxLines = 1,
          .ellipsize = TextEllipsize::End,
      })
  );
  topMetricsRow->addChild(makeMetricTile(std::move(feelsContent)));

  // Tile 2: Wind
  auto windContent = ui::column(
      {.align = FlexAlign::Stretch, .justify = FlexJustify::SpaceBetween, .gap = 4.0F * scale, .flexGrow = 1.0F},
      makeTileHeader("wind", i18n::tr("control-center.weather.details.wind"), ColorRole::Tertiary),
      ui::label({
          .out = &m_windLabel,
          .text = "--",
          .fontSize = 20.0F * scale,
          .fontWeight = FontWeight::Bold,
          .color = colorSpecFromRole(ColorRole::OnSurface),
          .maxLines = 1,
      }),
      ui::label({
          .out = &m_windDirLabel,
          .text = "--",
          .fontSize = 12.0F * scale,
          .fontWeight = FontWeight::Medium,
          .color = colorSpecFromRole(ColorRole::Primary),
          .maxLines = 1,
      })
  );
  topMetricsRow->addChild(makeMetricTile(std::move(windContent)));
  metricsGrid->addChild(std::move(topMetricsRow));

  // Bottom 2x2 Row: UV Index (with severity bar) + Sunrise/Sunset
  auto bottomMetricsRow = ui::row({
      .align = FlexAlign::Stretch,
      .gap = Style::spaceSm * scale,
      .flexGrow = 1.0F,
  });

  // Tile 3: UV Index + mini color-coded severity bar
  auto uvTrack = ui::box({
      .out = &m_uvBarTrack,
      .fill = subtleTrackFill(m_config),
      .radius = 2.5F * scale,
      .height = 5.0F * scale,
  });
  uvTrack->clearBorder();
  uvTrack->setSkipGlass(true);

  auto uvFill = ui::box({
      .out = &m_uvBarFill,
      .participatesInLayout = false,
  });
  RoundedRectStyle uvStyle;
  uvStyle.fillMode = FillMode::LinearGradient;
  uvStyle.gradientDirection = GradientDirection::Horizontal;
  uvStyle.gradientStops = {{
      {0.0F, rgbHex(0x4ADE80)},
      {0.33F, rgbHex(0xFACC15)},
      {0.66F, rgbHex(0xFB923C)},
      {1.0F, rgbHex(0xEF4444)},
  }};
  uvStyle.radius = 2.5F * scale;
  uvStyle.skipGlass = true;
  uvFill->setStyle(uvStyle);
  uvFill->setSkipGlass(true);
  uvTrack->addChild(std::move(uvFill));

  auto uvDot = ui::box({
      .out = &m_uvDot,
      .fill = fixedColorSpec(rgbHex(0xFFFFFF)),
      .border = fixedColorSpec(Color{0.08F, 0.10F, 0.16F, 0.80F}),
      .borderWidth = 1.5F * scale,
      .radius = 4.0F * scale,
      .participatesInLayout = false,
  });
  uvDot->setZIndex(2);
  uvDot->setSkipGlass(true);
  uvTrack->addChild(std::move(uvDot));

  auto uvContent = ui::column(
      {.align = FlexAlign::Stretch, .justify = FlexJustify::SpaceBetween, .gap = 4.0F * scale, .flexGrow = 1.0F},
      makeTileHeader("sun", i18n::tr("control-center.weather.details.uv-index"), ColorRole::Secondary),
      ui::label({
          .out = &m_uvIndexLabel,
          .text = "--",
          .fontSize = 24.0F * scale,
          .fontWeight = FontWeight::Bold,
          .color = colorSpecFromRole(ColorRole::OnSurface),
          .maxLines = 1,
      }),
      std::move(uvTrack)
  );
  bottomMetricsRow->addChild(makeMetricTile(std::move(uvContent)));

  // Tile 4: Sunrise / Sunset paired cleanly
  auto sunContent = ui::column(
      {.align = FlexAlign::Stretch, .justify = FlexJustify::SpaceBetween, .gap = 4.0F * scale, .flexGrow = 1.0F},
      makeTileHeader("weather-sunrise", i18n::tr("control-center.weather.details.sunrise"), ColorRole::Tertiary),
      ui::label({
          .out = &m_sunriseLabel,
          .text = "--",
          .fontSize = 20.0F * scale,
          .fontWeight = FontWeight::Bold,
          .color = colorSpecFromRole(ColorRole::OnSurface),
          .maxLines = 1,
      }),
      ui::row(
          {.align = FlexAlign::Center, .justify = FlexJustify::SpaceBetween, .gap = 4.0F * scale},
          ui::row(
              {.align = FlexAlign::Center, .gap = 4.0F * scale},
              ui::glyph({
                  .glyph = "weather-sunset",
                  .glyphSize = 13.0F * scale,
                  .color = colorSpecFromRole(ColorRole::Tertiary),
              }),
              ui::label({
                  .text = i18n::tr("control-center.weather.details.sunset"),
                  .fontSize = 11.5F * scale,
                  .color = colorSpecFromRole(ColorRole::OnSurfaceVariant),
                  .maxLines = 1,
              })
          ),
          ui::label({
              .out = &m_sunsetLabel,
              .text = "--",
              .fontSize = 12.5F * scale,
              .fontWeight = FontWeight::Bold,
              .color = colorSpecFromRole(ColorRole::OnSurface),
              .maxLines = 1,
          })
      )
  );
  bottomMetricsRow->addChild(makeMetricTile(std::move(sunContent)));
  metricsGrid->addChild(std::move(bottomMetricsRow));

  mainBody->addChild(std::move(metricsGrid));
  tab->addChild(std::move(mainBody));

  return tab;
}

void WeatherTab::cancelForecastSlide() {
  const bool wasAnimating = m_forecastSlideAnimId != 0;
  if (wasAnimating && m_forecastSection != nullptr) {
    AnimationManager* animations = m_forecastSection->animationManager();
    if (animations != nullptr) {
      animations->cancel(m_forecastSlideAnimId);
    }
    m_forecastSlideAnimId = 0;
  }
  m_startForecastSlideIn = false;
  if (wasAnimating && m_forecastBodyStack != nullptr) {
    m_forecastBodyStack->setPosition(m_forecastBodyBaseX, m_forecastBodyBaseY);
    m_forecastBodyStack->setOpacity(1.0F);
  }
}

void WeatherTab::applyForecastSlide(float progress, bool slidingIn) {
  if (m_forecastBodyStack == nullptr || m_forecastSection == nullptr) {
    return;
  }

  const float travel = m_forecastSection->width();
  if (travel <= 0.0F) {
    return;
  }

  const auto direction = static_cast<float>(m_forecastSlideDirection);
  const float baseX = m_forecastBodyBaseX;
  const float baseY = m_forecastBodyBaseY;
  if (slidingIn) {
    m_forecastBodyStack->setPosition(baseX + direction * travel * (1.0F - progress), baseY);
    m_forecastBodyStack->setOpacity(0.7F + 0.3F * progress);
  } else {
    m_forecastBodyStack->setPosition(baseX - direction * travel * progress, baseY);
    m_forecastBodyStack->setOpacity(1.0F - 0.3F * progress);
  }
}

void WeatherTab::beginForecastSlideOut(ForecastView nextView) {
  cancelForecastSlide();

  AnimationManager* animations = m_forecastSection != nullptr ? m_forecastSection->animationManager() : nullptr;
  if (animations == nullptr || m_forecastBodyStack == nullptr) {
    m_forecastView = nextView;
    PanelManager::instance().refresh();
    return;
  }

  m_forecastBodyBaseX = m_forecastBodyStack->x();
  m_forecastBodyBaseY = m_forecastBodyStack->y();
  m_forecastSlideDirection = nextView == ForecastView::Hourly ? 1 : -1;
  m_pendingForecastView = nextView;

  PanelManager::instance().requestFrameTick();
  m_forecastSlideAnimId = animations->animate(
      0.0F, 1.0F, static_cast<float>(Style::animFast), Easing::EaseOutCubic,
      [this](float progress) {
        applyForecastSlide(progress, false);
        PanelManager::instance().requestRedraw();
      },
      [this] {
        m_forecastSlideAnimId = 0;
        m_forecastView = m_pendingForecastView;
        m_startForecastSlideIn = true;
        PanelManager::instance().refresh();
      },
      m_forecastSection
  );
}

void WeatherTab::beginForecastSlideIn() {
  AnimationManager* animations = m_forecastSection != nullptr ? m_forecastSection->animationManager() : nullptr;
  if (animations == nullptr || m_forecastBodyStack == nullptr) {
    return;
  }

  applyForecastSlide(0.0F, true);
  PanelManager::instance().requestFrameTick();
  m_forecastSlideAnimId = animations->animate(
      0.0F, 1.0F, static_cast<float>(Style::animFast), Easing::EaseOutCubic,
      [this](float progress) {
        applyForecastSlide(progress, true);
        PanelManager::instance().requestRedraw();
      },
      [this] {
        m_forecastSlideAnimId = 0;
        if (m_forecastBodyStack != nullptr) {
          m_forecastBodyStack->setPosition(m_forecastBodyBaseX, m_forecastBodyBaseY);
          m_forecastBodyStack->setOpacity(1.0F);
        }
      },
      m_forecastSection
  );
}

void WeatherTab::doLayout(Renderer& renderer, float contentWidth, float bodyHeight) {
  if (m_rootLayout == nullptr || m_forecastSection == nullptr || m_mainBody == nullptr) {
    return;
  }

  const bool slidingOut =
      m_forecastSlideAnimId != 0 && !m_startForecastSlideIn && m_pendingForecastView != m_forecastView;
  const bool preserveSlidePos = m_forecastSlideAnimId != 0 && m_forecastBodyStack != nullptr;
  const float savedStackX = preserveSlidePos ? m_forecastBodyStack->x() : 0.0F;
  const float savedStackY = preserveSlidePos ? m_forecastBodyStack->y() : 0.0F;
  const float scale = contentScale();

  if (slidingOut) {
    m_rootLayout->layout(renderer);
    if (preserveSlidePos) {
      m_forecastBodyStack->setPosition(savedStackX, savedStackY);
    }
    return;
  }

  m_rootLayout->setSize(contentWidth, bodyHeight);

  const bool compactWidth = contentWidth < 620.0F * scale;

  m_mainBody->setDirection(compactWidth ? FlexDirection::Vertical : FlexDirection::Horizontal);
  m_forecastSection->setFlexGrow(compactWidth ? 1.2F : 1.55F);
  if (m_metricsGrid != nullptr) {
    m_metricsGrid->setFlexGrow(compactWidth ? 0.85F : 1.0F);
  }

  if (m_currentCard != nullptr) {
    const float heroHeight = std::clamp(bodyHeight * 0.28F, 126.0F * scale, 148.0F * scale);
    m_currentCard->setMinHeight(heroHeight);
  }
  if (m_currentGlyph != nullptr) {
    m_currentGlyph->setGlyphSize(compactWidth ? 56.0F * scale : kHeroGlyphSize * scale);
  }
  if (m_currentTempLabel != nullptr) {
    m_currentTempLabel->setFontSize(compactWidth ? 40.0F * scale : kHeroTempFontSize * scale);
  }

  m_rootLayout->layout(renderer);

  if (m_locationPrompt != nullptr
      && m_locationPrompt->visible()
      && m_locationPromptBody != nullptr
      && m_currentCard != nullptr) {
    const float cardPadding = m_currentCard->paddingLeft() + m_currentCard->paddingRight();
    const float glyphWidth = m_locationPromptGlyph != nullptr ? m_locationPromptGlyph->width() : 0.0F;
    const float promptGap = Style::spaceMd * scale;
    const float textWidth = std::max(1.0F, m_currentCard->width() - cardPadding - glyphWidth - promptGap);
    m_locationPromptBody->setMaxWidth(textWidth);
  }

  if (m_forecastView == ForecastView::Hourly && m_hourlyContainer != nullptr) {
    std::size_t visibleHourlyCards = 0;
    for (std::size_t i = 0; i < kForecastRowCount; ++i) {
      if (m_hourlyCards[i] != nullptr && m_hourlyCards[i]->visible()) {
        ++visibleHourlyCards;
      }
    }
    if (visibleHourlyCards > 0) {
      const float containerWidth = m_hourlyContainer->width();
      const float gap = m_hourlyContainer->gap();
      const float totalGaps = gap * static_cast<float>(visibleHourlyCards - 1);
      const float cardWidth = std::max(1.0F, (containerWidth - totalGaps) / static_cast<float>(visibleHourlyCards));
      for (std::size_t i = 0; i < kForecastRowCount; ++i) {
        if (m_hourlyCards[i] == nullptr || !m_hourlyCards[i]->visible()) {
          continue;
        }
        const float cardInnerWidth =
            std::max(1.0F, cardWidth - m_hourlyCards[i]->paddingLeft() - m_hourlyCards[i]->paddingRight());
        if (m_hourlyTimeLabels[i] != nullptr) {
          m_hourlyTimeLabels[i]->setMaxWidth(cardInnerWidth);
        }
        if (m_hourlyDescLabels[i] != nullptr) {
          m_hourlyDescLabels[i]->setMaxWidth(cardInnerWidth);
        }
      }
    }
  }

  m_rootLayout->layout(renderer);

  if (preserveSlidePos) {
    m_forecastBodyBaseX = m_forecastBodyStack->x();
    m_forecastBodyBaseY = m_forecastBodyStack->y();
    m_forecastBodyStack->setPosition(savedStackX, savedStackY);
  }

  if (m_effectNode != nullptr && m_currentCard != nullptr) {
    m_effectNode->setPosition(0.0F, 0.0F);
    m_effectNode->setFrameSize(m_currentCard->width(), m_currentCard->height());
  }
  if (m_scrimNode != nullptr && m_currentCard != nullptr) {
    m_scrimNode->setPosition(0.0F, 0.0F);
    m_scrimNode->setFrameSize(m_currentCard->width(), m_currentCard->height());
  }

  // Position proportional thermal range bars & Today's current-temp dot
  for (std::size_t i = 0; i < kForecastRowCount; ++i) {
    if (m_dailyBarTracks[i] != nullptr
        && m_dailyBarFills[i] != nullptr
        && m_dailyRows[i] != nullptr
        && m_dailyRows[i]->visible()) {
      const float trackW = m_dailyBarTracks[i]->width();
      const float trackH = m_dailyBarTracks[i]->height();
      const float startFrac = m_dailyRangeStarts[i];
      const float endFrac = m_dailyRangeEnds[i];
      const float minPillW = std::min(trackW, 18.0F * scale);
      const float pillW = std::max(minPillW, (endFrac - startFrac) * trackW);
      const float pillX = std::min(startFrac * trackW, std::max(0.0F, trackW - pillW));

      RoundedRectStyle fillStyle;
      fillStyle.fillMode = FillMode::LinearGradient;
      fillStyle.gradientDirection = GradientDirection::Horizontal;
      const Color cMin = m_dailyRangeMinColors[i];
      const Color cMax = m_dailyRangeMaxColors[i];
      fillStyle.gradientStops = {{
          {0.0F, cMin},
          {1.0F, cMax},
          {1.0F, cMax},
          {1.0F, cMax},
      }};
      fillStyle.radius = trackH * 0.5F;
      fillStyle.skipGlass = true;
      m_dailyBarFills[i]->setStyle(fillStyle);
      m_dailyBarFills[i]->setPosition(pillX, 0.0F);
      m_dailyBarFills[i]->setFrameSize(pillW, trackH);

      if (i == 0 && m_dailyTodayDot != nullptr) {
        if (m_hasTodayTempDot) {
          const float dotSize = trackH + 3.0F * scale;
          const float dotX =
              std::clamp(m_todayTempFrac * trackW - dotSize * 0.5F, 0.0F, std::max(0.0F, trackW - dotSize));
          const float dotY = (trackH - dotSize) * 0.5F;
          m_dailyTodayDot->setVisible(true);
          m_dailyTodayDot->setRadius(dotSize * 0.5F);
          m_dailyTodayDot->setPosition(dotX, dotY);
          m_dailyTodayDot->setFrameSize(dotSize, dotSize);
        } else {
          m_dailyTodayDot->setVisible(false);
        }
      }
    }

    if (m_dailyRows[i] != nullptr && m_dailyHitAreas[i] != nullptr) {
      const bool visible = m_dailyRows[i]->visible();
      m_dailyHitAreas[i]->setVisible(visible);
      m_dailyHitAreas[i]->setPosition(0.0F, 0.0F);
      m_dailyHitAreas[i]->setSize(visible ? m_dailyRows[i]->width() : 0.0F, visible ? m_dailyRows[i]->height() : 0.0F);
    }

    if (m_hourlyCards[i] != nullptr && m_hourlyHitAreas[i] != nullptr) {
      const bool visible = m_hourlyCards[i]->visible();
      m_hourlyHitAreas[i]->setVisible(visible);
      m_hourlyHitAreas[i]->setPosition(0.0F, 0.0F);
      m_hourlyHitAreas[i]->setSize(
          visible ? m_hourlyCards[i]->width() : 0.0F, visible ? m_hourlyCards[i]->height() : 0.0F
      );
    }
  }

  // Position UV severity bar & indicator dot
  if (m_uvBarTrack != nullptr && m_uvBarFill != nullptr) {
    const float uvTrackW = m_uvBarTrack->width();
    const float uvTrackH = m_uvBarTrack->height();
    m_uvBarFill->setPosition(0.0F, 0.0F);
    m_uvBarFill->setFrameSize(uvTrackW, uvTrackH);
    if (m_uvDot != nullptr) {
      const float dotSize = uvTrackH + 3.0F * scale;
      const float dotX = std::clamp(m_uvFraction * uvTrackW - dotSize * 0.5F, 0.0F, std::max(0.0F, uvTrackW - dotSize));
      const float dotY = (uvTrackH - dotSize) * 0.5F;
      m_uvDot->setRadius(dotSize * 0.5F);
      m_uvDot->setPosition(dotX, dotY);
      m_uvDot->setFrameSize(dotSize, dotSize);
    }
  }

  if (m_startForecastSlideIn) {
    m_startForecastSlideIn = false;
    if (m_forecastBodyStack != nullptr) {
      m_forecastBodyBaseX = m_forecastBodyStack->x();
      m_forecastBodyBaseY = m_forecastBodyStack->y();
    }
    beginForecastSlideIn();
  }
}

void WeatherTab::doUpdate(Renderer& renderer) { sync(renderer); }

void WeatherTab::setDailyVisibleRowCount(std::size_t count) {
  const std::size_t visibleCount = std::min(count, kForecastRowCount);
  for (std::size_t i = 0; i < kForecastRowCount; ++i) {
    if (m_dailyRows[i] != nullptr) {
      m_dailyRows[i]->setVisible(i < visibleCount);
    }
    if (i + 1 < kForecastRowCount && m_dailyDividers[i] != nullptr) {
      m_dailyDividers[i]->setVisible(i + 1 < visibleCount);
    }
    if (m_dailyHitAreas[i] != nullptr) {
      m_dailyHitAreas[i]->setVisible(i < visibleCount);
      if (i >= visibleCount) {
        m_dailyHitAreas[i]->clearTooltip();
      }
    }
  }
}

void WeatherTab::setHourlyVisibleCardCount(std::size_t count) {
  const std::size_t visibleCount = std::min(count, kForecastRowCount);
  for (std::size_t i = 0; i < kForecastRowCount; ++i) {
    if (m_hourlyCards[i] != nullptr) {
      m_hourlyCards[i]->setVisible(i < visibleCount);
    }
    if (m_hourlyHitAreas[i] != nullptr) {
      m_hourlyHitAreas[i]->setVisible(i < visibleCount);
      if (i >= visibleCount) {
        m_hourlyHitAreas[i]->clearTooltip();
      }
    }
  }
}

void WeatherTab::showLocationPrompt(bool show) {
  if (m_locationPrompt != nullptr) {
    m_locationPrompt->setVisible(show);
  }
  if (m_heroContent != nullptr) {
    m_heroContent->setVisible(!show);
  }
}

void WeatherTab::onClose() {
  cancelForecastSlide();
  m_rootLayout = nullptr;
  m_currentCard = nullptr;
  m_heroContent = nullptr;
  m_heroLeft = nullptr;
  m_cityLabel = nullptr;
  m_subtitleLabel = nullptr;
  m_statusLabel = nullptr;
  m_currentDescLabel = nullptr;
  m_hiLoPill = nullptr;
  m_currentHiLoLabel = nullptr;
  m_heroRight = nullptr;
  m_currentGlyph = nullptr;
  m_currentTempLabel = nullptr;
  m_locationPrompt = nullptr;
  m_locationPromptGlyph = nullptr;
  m_locationPromptBody = nullptr;
  m_mainBody = nullptr;
  m_forecastSection = nullptr;
  m_forecastHeaderRow = nullptr;
  m_forecastTitleLabel = nullptr;
  m_forecastViewPicker = nullptr;
  m_forecastBodyStack = nullptr;
  m_dailyContainer = nullptr;
  m_dailyRows.fill(nullptr);
  m_dailyDividers.fill(nullptr);
  m_dailyDayLabels.fill(nullptr);
  m_dailyGlyphs.fill(nullptr);
  m_dailyMinLabels.fill(nullptr);
  m_dailyBarTracks.fill(nullptr);
  m_dailyBarFills.fill(nullptr);
  m_dailyMaxLabels.fill(nullptr);
  m_dailyHitAreas.fill(nullptr);
  m_dailyTodayDot = nullptr;
  m_hourlyContainer = nullptr;
  m_hourlyCards.fill(nullptr);
  m_hourlyTimeLabels.fill(nullptr);
  m_hourlyGlyphs.fill(nullptr);
  m_hourlyTempLabels.fill(nullptr);
  m_hourlyDescLabels.fill(nullptr);
  m_hourlyHitAreas.fill(nullptr);
  m_metricsGrid = nullptr;
  m_feelsLikeLabel = nullptr;
  m_feelsLikeSubLabel = nullptr;
  m_windLabel = nullptr;
  m_windDirLabel = nullptr;
  m_uvIndexLabel = nullptr;
  m_uvBarTrack = nullptr;
  m_uvBarFill = nullptr;
  m_uvDot = nullptr;
  m_sunriseLabel = nullptr;
  m_sunsetLabel = nullptr;
  m_effectNode = nullptr;
  m_scrimNode = nullptr;
  m_activeEffect = WeatherEffectType::None;
  m_shaderTime = 0.0F;
  m_rainDrops.reset();
  m_snowFlakes.reset();
}

void WeatherTab::sync(Renderer& renderer) {
  if (m_cityLabel == nullptr
      || m_subtitleLabel == nullptr
      || m_statusLabel == nullptr
      || m_currentGlyph == nullptr
      || m_currentTempLabel == nullptr
      || m_currentDescLabel == nullptr) {
    return;
  }

  showLocationPrompt(false);

  const bool showLocation = m_config == nullptr || m_config->config().shell.showLocation;

  auto resetMetrics = [&] {
    if (m_feelsLikeLabel != nullptr) {
      m_feelsLikeLabel->setText("--");
    }
    if (m_feelsLikeSubLabel != nullptr) {
      m_feelsLikeSubLabel->setText(" ");
    }
    if (m_windLabel != nullptr) {
      m_windLabel->setText("--");
    }
    if (m_windDirLabel != nullptr) {
      m_windDirLabel->setText("--");
    }
    if (m_uvIndexLabel != nullptr) {
      m_uvIndexLabel->setText("--");
    }
    m_uvFraction = 0.0F;
    if (m_sunriseLabel != nullptr) {
      m_sunriseLabel->setText("--");
    }
    if (m_sunsetLabel != nullptr) {
      m_sunsetLabel->setText("--");
    }
    m_hasTodayTempDot = false;
    setDailyVisibleRowCount(0);
    setHourlyVisibleCardCount(0);
  };

  if (m_weather == nullptr || !m_weather->enabled()) {
    m_cityLabel->setText(i18n::tr("control-center.tabs.weather"));
    m_subtitleLabel->setText(i18n::tr("control-center.weather.location-unavailable"));
    m_subtitleLabel->setVisible(false);
    m_statusLabel->setText("");
    m_statusLabel->setVisible(false);
    m_currentGlyph->setColor(colorSpecFromRole(ColorRole::OnSurfaceVariant));
    m_currentTempLabel->setText("--°");
    if (m_currentHiLoLabel != nullptr) {
      m_currentHiLoLabel->setText("-- / --");
    }
    m_currentDescLabel->setText(i18n::tr("control-center.weather.disabled"));
    resetMetrics();
    hideEffect();
    return;
  }

  if (!m_weather->locationConfigured()) {
    m_cityLabel->setText(i18n::tr("control-center.tabs.weather"));
    m_subtitleLabel->setText(" ");
    m_subtitleLabel->setVisible(false);
    m_statusLabel->setText("");
    m_statusLabel->setVisible(false);
    showLocationPrompt(true);
    resetMetrics();
    hideEffect();
    return;
  }

  const auto& snapshot = m_weather->snapshot();
  if (!snapshot.valid) {
    m_cityLabel->setText(
        showLocation && !snapshot.locationName.empty() ? snapshot.locationName : i18n::tr("control-center.tabs.weather")
    );
    m_subtitleLabel->setText(" ");
    m_subtitleLabel->setVisible(false);
    m_statusLabel->setText(m_weather->error());
    m_statusLabel->setColor(colorSpecFromRole(ColorRole::Error));
    m_statusLabel->setVisible(!m_weather->error().empty());
    m_currentGlyph->setColor(colorSpecFromRole(ColorRole::OnSurfaceVariant));
    m_currentTempLabel->setText(std::format("--{}", m_weather->displayTemperatureUnit()));
    if (m_currentHiLoLabel != nullptr) {
      m_currentHiLoLabel->setText("-- / --");
    }
    m_currentDescLabel->setText(
        m_weather->loading() ? i18n::tr("control-center.weather.fetching")
                             : i18n::tr("control-center.weather.data-unavailable")
    );
    resetMetrics();
    hideEffect();
    return;
  }

  m_cityLabel->setText(
      showLocation ? (snapshot.locationName.empty() ? i18n::tr("location.locations.current") : snapshot.locationName)
                   : i18n::tr("control-center.tabs.weather")
  );
  m_subtitleLabel->setText(formattedDateSubtitle(snapshot.utcOffsetSeconds, snapshot, showLocation));
  m_subtitleLabel->setVisible(true);

  const std::string status = m_weather->loading() ? i18n::tr("control-center.weather.refreshing") : std::string{};
  m_statusLabel->setText(status);
  m_statusLabel->setColor(colorSpecFromRole(ColorRole::OnSurfaceVariant));
  m_statusLabel->setVisible(!status.empty());

  m_currentGlyph->setGlyph(WeatherService::glyphForCode(snapshot.current.weatherCode, snapshot.current.isDay));
  m_currentGlyph->setColor(colorSpecFromRole(snapshot.current.isDay ? ColorRole::Primary : ColorRole::Secondary));
  const auto* unit = m_weather->displayTemperatureUnit();
  m_currentTempLabel->setText(
      std::format(
          "{}{}", static_cast<int>(std::lround(m_weather->displayTemperature(snapshot.current.temperatureC))), unit
      )
  );
  if (m_currentHiLoLabel != nullptr) {
    if (!snapshot.forecastDays.empty()) {
      m_currentHiLoLabel->setText(
          std::format(
              "↑ {}{}   ↓ {}{}",
              static_cast<int>(
                  std::lround(m_weather->displayTemperature(snapshot.forecastDays.front().temperatureMaxC))
              ),
              unit,
              static_cast<int>(
                  std::lround(m_weather->displayTemperature(snapshot.forecastDays.front().temperatureMinC))
              ),
              unit
          )
      );
    } else {
      m_currentHiLoLabel->setText("-- / --");
    }
  }
  m_currentDescLabel->setText(WeatherService::descriptionForCode(snapshot.current.weatherCode));

  // Metric Tile 1: Feels Like + Humidity
  if (m_feelsLikeLabel != nullptr) {
    const auto& apparent = snapshot.current.apparentTemperatureC;
    m_feelsLikeLabel->setText(
        apparent.has_value()
            ? std::format("{}{}", static_cast<int>(std::lround(m_weather->displayTemperature(*apparent))), unit)
            : std::string("--")
    );
  }
  if (m_feelsLikeSubLabel != nullptr) {
    m_feelsLikeSubLabel->setText(
        std::format(
            "{}: {}%", i18n::tr("control-center.weather.hourly.tooltip.humidity"),
            snapshot.current.relativeHumidityPercent
        )
    );
  }

  // Metric Tile 2: Wind + Direction
  if (m_windLabel != nullptr) {
    const bool imperial = m_weather->useImperial();
    const double windSpeed = imperial ? snapshot.current.windSpeedKmh * 0.621371 : snapshot.current.windSpeedKmh;
    const char* windUnit =
        imperial ? "mph" : (snapshot.currentUnits.windSpeed.empty() ? "km/h" : snapshot.currentUnits.windSpeed.c_str());
    m_windLabel->setText(std::format("{} {}", static_cast<int>(std::lround(windSpeed)), windUnit));
  }
  if (m_windDirLabel != nullptr) {
    m_windDirLabel->setText(
        std::format(
            "{} ({}°)", windDirectionLabel(snapshot.current.windDirectionDeg), snapshot.current.windDirectionDeg
        )
    );
  }

  // Metric Tile 3: UV Index + Severity Bar
  if (m_uvIndexLabel != nullptr) {
    m_uvIndexLabel->setText(std::format("{:.1F}", snapshot.current.uvIndex));
  }
  m_uvFraction = std::clamp(static_cast<float>(snapshot.current.uvIndex / 11.0), 0.0F, 1.0F);

  // Metric Tile 4: Sunrise / Sunset
  const std::string timeFormat = m_config != nullptr && !m_config->config().shell.timeFormat.empty()
      ? m_config->config().shell.timeFormat
      : std::string("%H:%M");
  if (m_sunriseLabel != nullptr) {
    m_sunriseLabel->setText(
        !snapshot.forecastDays.empty() ? formatIsoTime(snapshot.forecastDays.front().sunriseIso, timeFormat.c_str())
                                       : std::string("--")
    );
  }
  if (m_sunsetLabel != nullptr) {
    m_sunsetLabel->setText(
        !snapshot.forecastDays.empty() ? formatIsoTime(snapshot.forecastDays.front().sunsetIso, timeFormat.c_str())
                                       : std::string("--")
    );
  }

  if (m_forecastViewPicker != nullptr) {
    m_forecastViewPicker->setSelectedIndexSilently(
        static_cast<std::size_t>(m_forecastSlideAnimId != 0 ? m_pendingForecastView : m_forecastView)
    );
  }
  if (m_dailyContainer != nullptr) {
    m_dailyContainer->setVisible(m_forecastView == ForecastView::Daily);
  }
  if (m_hourlyContainer != nullptr) {
    m_hourlyContainer->setVisible(m_forecastView == ForecastView::Hourly);
  }

  if (m_forecastView == ForecastView::Hourly) {
    syncHourlyForecast(renderer, snapshot);
  } else {
    syncDailyForecast(renderer, snapshot);
  }

  if (m_effectNode != nullptr) {
    const WeatherEffectType newEffect = weatherEffectOverride().value_or(
        m_weather->effectsEnabled() ? effectForWeatherCode(snapshot.current.weatherCode, snapshot.current.isDay)
                                    : WeatherEffectType::None
    );
    if (newEffect != m_activeEffect) {
      m_activeEffect = newEffect;
      m_shaderTime = 0.0F;
      m_rainDrops.reset();
      m_snowFlakes.reset();
    }
    m_effectNode->setEffectType(m_activeEffect);
    m_effectNode->setBgColor(colorForRole(ColorRole::Surface));
    m_effectNode->setAccentColor(colorForRole(ColorRole::Primary));
    const float effectRadius = shell::panel_surface::isGlassMode(m_config)
        ? shell::panel_surface::cardCornerRadius(m_config, contentScale())
        : Style::scaledRadiusXl(contentScale());
    m_effectNode->setRadius(effectRadius);
    m_effectNode->setVisible(m_activeEffect != WeatherEffectType::None);
    if (m_scrimNode != nullptr) {
      m_scrimNode->setRadius(effectRadius);
      m_scrimNode->setVisible(m_activeEffect != WeatherEffectType::None);
    }
  }
}

void WeatherTab::syncDailyForecast(Renderer& renderer, const WeatherSnapshot& snapshot) {
  const bool firstForecastIsToday =
      !snapshot.forecastDays.empty() && snapshot.forecastDays.front().dateIso == todayIso(snapshot.utcOffsetSeconds);
  const std::size_t visibleForecastCount = std::min(kForecastRowCount, snapshot.forecastDays.size());

  setDailyVisibleRowCount(visibleForecastCount);
  if (visibleForecastCount == 0) {
    m_hasTodayTempDot = false;
    return;
  }

  double weekMinC = snapshot.forecastDays[0].temperatureMinC;
  double weekMaxC = snapshot.forecastDays[0].temperatureMaxC;
  for (std::size_t i = 1; i < visibleForecastCount; ++i) {
    weekMinC = std::min(weekMinC, snapshot.forecastDays[i].temperatureMinC);
    weekMaxC = std::max(weekMaxC, snapshot.forecastDays[i].temperatureMaxC);
  }
  if (firstForecastIsToday) {
    weekMinC = std::min(weekMinC, snapshot.current.temperatureC);
    weekMaxC = std::max(weekMaxC, snapshot.current.temperatureC);
  }
  const double spanC = std::max(1.0, weekMaxC - weekMinC);

  m_hasTodayTempDot = firstForecastIsToday;
  m_todayTempFrac = firstForecastIsToday
      ? std::clamp(static_cast<float>((snapshot.current.temperatureC - weekMinC) / spanC), 0.0F, 1.0F)
      : 0.0F;

  const std::string timeFormat = m_config != nullptr && !m_config->config().shell.timeFormat.empty()
      ? m_config->config().shell.timeFormat
      : std::string("%H:%M");
  const auto* unit = m_weather->displayTemperatureUnit();

  for (std::size_t i = 0; i < kForecastRowCount; ++i) {
    if (i >= visibleForecastCount) {
      continue;
    }

    const auto& day = snapshot.forecastDays[i];
    const std::string condition = WeatherService::shortDescriptionForCode(day.weatherCode);
    const std::string tempHigh =
        std::format("{}{}", static_cast<int>(std::lround(m_weather->displayTemperature(day.temperatureMaxC))), unit);
    const std::string tempLow =
        std::format("{}{}", static_cast<int>(std::lround(m_weather->displayTemperature(day.temperatureMinC))), unit);
    const std::string sunrise =
        day.sunriseIso.empty() ? std::string("--") : formatIsoTime(day.sunriseIso, timeFormat.c_str());
    const std::string sunset =
        day.sunsetIso.empty() ? std::string("--") : formatIsoTime(day.sunsetIso, timeFormat.c_str());
    const std::vector<TooltipRow> tooltipRows{
        {i18n::tr("control-center.weather.daily.tooltip.condition"), condition},
        {i18n::tr("control-center.weather.daily.tooltip.low"), tempLow},
        {i18n::tr("control-center.weather.daily.tooltip.high"), tempHigh},
        {i18n::tr("control-center.weather.daily.tooltip.sunrise"), sunrise},
        {i18n::tr("control-center.weather.daily.tooltip.sunset"), sunset},
    };
    if (m_dailyHitAreas[i] != nullptr) {
      m_dailyHitAreas[i]->setTooltip(tooltipRows);
    }

    if (m_dailyDayLabels[i] != nullptr) {
      const bool isTodayRow = (i == 0 && firstForecastIsToday);
      m_dailyDayLabels[i]->setText(isTodayRow ? i18n::tr("control-center.calendar.today") : weekdayLabel(day.dateIso));
      m_dailyDayLabels[i]->setFontWeight(isTodayRow ? FontWeight::Bold : FontWeight::Medium);
      m_dailyDayLabels[i]->measure(renderer);
    }
    if (m_dailyGlyphs[i] != nullptr) {
      m_dailyGlyphs[i]->setGlyph(WeatherService::glyphForCode(day.weatherCode, true));
      m_dailyGlyphs[i]->setColor(colorSpecFromRole(ColorRole::Primary));
      m_dailyGlyphs[i]->measure(renderer);
    }
    if (m_dailyMinLabels[i] != nullptr) {
      m_dailyMinLabels[i]->setText(tempLow);
      m_dailyMinLabels[i]->measure(renderer);
    }
    if (m_dailyMaxLabels[i] != nullptr) {
      m_dailyMaxLabels[i]->setText(tempHigh);
      m_dailyMaxLabels[i]->measure(renderer);
    }

    const float startFrac = std::clamp(static_cast<float>((day.temperatureMinC - weekMinC) / spanC), 0.0F, 1.0F);
    const float endFrac = std::clamp(static_cast<float>((day.temperatureMaxC - weekMinC) / spanC), startFrac, 1.0F);
    m_dailyRangeStarts[i] = startFrac;
    m_dailyRangeEnds[i] = endFrac;
    m_dailyRangeMinColors[i] = blendedThermalColor(day.temperatureMinC, startFrac, weekMinC, weekMaxC);
    m_dailyRangeMaxColors[i] = blendedThermalColor(day.temperatureMaxC, endFrac, weekMinC, weekMaxC);
  }
}

void WeatherTab::syncHourlyForecast(Renderer& renderer, const WeatherSnapshot& snapshot) {
  const std::size_t visibleForecastCount = std::min(kForecastRowCount, snapshot.forecastHours.size());
  const bool imperial = m_weather != nullptr && m_weather->useImperial();
  const char* windUnit =
      imperial ? "mph" : (snapshot.hourlyUnits.windSpeed.empty() ? "km/h" : snapshot.hourlyUnits.windSpeed.c_str());
  const std::string timeFormat = m_config != nullptr && !m_config->config().shell.timeFormat.empty()
      ? m_config->config().shell.timeFormat
      : std::string("%H:%M");

  setHourlyVisibleCardCount(visibleForecastCount);
  for (std::size_t i = 0; i < kForecastRowCount; ++i) {
    if (i >= visibleForecastCount) {
      continue;
    }

    const auto& hour = snapshot.forecastHours[i];
    const int displayTemp = static_cast<int>(std::lround(m_weather->displayTemperature(hour.temperatureC)));
    const double displayWind = imperial ? hour.windSpeedKmh * 0.621371 : hour.windSpeedKmh;
    const std::string displayWindText = std::format("{} {}", static_cast<int>(std::lround(displayWind)), windUnit);
    const std::string condition = WeatherService::shortDescriptionForCode(hour.weatherCode);
    const std::vector<TooltipRow> tooltipRows{
        {i18n::tr("control-center.weather.hourly.tooltip.condition"), condition},
        {i18n::tr("control-center.weather.hourly.tooltip.rain"),
         std::format("{}%", hour.precipitationProbabilityPercent)},
        {i18n::tr("control-center.weather.hourly.tooltip.humidity"), std::format("{}%", hour.relativeHumidityPercent)},
        {i18n::tr("control-center.weather.hourly.tooltip.wind"), displayWindText},
    };
    if (m_hourlyHitAreas[i] != nullptr) {
      m_hourlyHitAreas[i]->setTooltip(tooltipRows);
    }
    if (m_hourlyGlyphs[i] != nullptr) {
      m_hourlyGlyphs[i]->setGlyph(WeatherService::glyphForCode(hour.weatherCode, hour.isDay));
      m_hourlyGlyphs[i]->setColor(colorSpecFromRole(hour.isDay ? ColorRole::Primary : ColorRole::Secondary));
      m_hourlyGlyphs[i]->measure(renderer);
    }
    if (m_hourlyTimeLabels[i] != nullptr) {
      m_hourlyTimeLabels[i]->setText(hourLabel(hour.timeIso, timeFormat));
      m_hourlyTimeLabels[i]->measure(renderer);
    }
    if (m_hourlyTempLabels[i] != nullptr) {
      m_hourlyTempLabels[i]->setText(std::format("{}{}", displayTemp, m_weather->displayTemperatureUnit()));
      m_hourlyTempLabels[i]->measure(renderer);
    }
    if (m_hourlyDescLabels[i] != nullptr) {
      m_hourlyDescLabels[i]->setText(
          i18n::tr(
              "control-center.weather.hourly.summary", "condition", condition, "precip",
              hour.precipitationProbabilityPercent
          )
      );
      m_hourlyDescLabels[i]->measure(renderer);
    }
  }
}

std::string WeatherTab::todayIso(std::int32_t utcOffsetSeconds) {
  const auto now = std::chrono::system_clock::now() + std::chrono::seconds{utcOffsetSeconds};
  const std::time_t time = std::chrono::system_clock::to_time_t(now);
  std::tm tm{};
  gmtime_r(&time, &tm);

  return formatStrftime("%Y-%m-%d", tm);
}

std::string
WeatherTab::formattedDateSubtitle(std::int32_t utcOffsetSeconds, const WeatherSnapshot& snapshot, bool showLocation) {
  const auto now = std::chrono::system_clock::now() + std::chrono::seconds{utcOffsetSeconds};
  const std::time_t time = std::chrono::system_clock::to_time_t(now);
  std::tm tm{};
  gmtime_r(&time, &tm);

  std::string dateStr = formatStrftime("%A, %b %d", tm);
  if (!showLocation) {
    return dateStr;
  }

  std::string tzCity = snapshot.timezone;
  if (const auto slash = tzCity.rfind('/'); slash != std::string::npos) {
    tzCity = tzCity.substr(slash + 1);
  }
  std::string tzStr;
  if (!snapshot.timezoneAbbreviation.empty() && !tzCity.empty()) {
    tzStr = std::format("{} ({})", snapshot.timezoneAbbreviation, tzCity);
  } else if (!snapshot.timezone.empty()) {
    tzStr = snapshot.timezone;
  }

  if (tzStr.empty()) {
    return dateStr;
  }
  return dateStr.empty() ? tzStr : std::format("{}  •  {}", dateStr, tzStr);
}

std::string WeatherTab::hourLabel(const std::string& isoTime, const std::string& timeFormat) {
  if (isoTime.size() < 16) {
    return isoTime;
  }
  const std::string formatted = formatIsoTime(isoTime, timeFormat.empty() ? "%H:%M" : timeFormat.c_str());
  return formatted.empty() ? isoTime : formatted;
}

std::string WeatherTab::weekdayLabel(const std::string& isoDate) {
  if (isoDate.size() != 10) {
    return isoDate;
  }

  std::tm tm{};
  tm.tm_year = std::stoi(isoDate.substr(0, 4)) - 1900;
  tm.tm_mon = std::stoi(isoDate.substr(5, 2)) - 1;
  tm.tm_mday = std::stoi(isoDate.substr(8, 2));
  tm.tm_isdst = -1;
  if (std::mktime(&tm) == -1) {
    return isoDate;
  }

  if (std::string localized = localizedWeekdayAbbrev(tm.tm_wday); !localized.empty()) {
    return localized;
  }

  std::string weekday = formatStrftime("%a", tm);
  if (weekday.empty()) {
    return isoDate;
  }
  return weekday;
}

void WeatherTab::hideEffect() {
  m_activeEffect = WeatherEffectType::None;
  m_shaderTime = 0.0F;
  m_rainDrops.reset();
  m_snowFlakes.reset();
  if (m_effectNode != nullptr) {
    m_effectNode->setEffectType(WeatherEffectType::None);
    m_effectNode->setVisible(false);
  }
  if (m_scrimNode != nullptr) {
    m_scrimNode->setVisible(false);
  }
}

void WeatherTab::onFrameTick(float deltaMs, Renderer& renderer) {
  if (m_effectNode == nullptr || !m_effectNode->visible() || m_activeEffect == WeatherEffectType::None) {
    return;
  }
  const float deltaSeconds = deltaMs * 0.001F;
  m_shaderTime += deltaSeconds;
  m_effectNode->setTime(m_shaderTime);

  if (m_activeEffect == WeatherEffectType::Rain) {
    m_rainDrops.update(deltaSeconds);
    m_effectNode->setParticles(renderer.textureManager(), m_rainDrops.particles());
  } else if (m_activeEffect == WeatherEffectType::Snow) {
    m_snowFlakes.update(deltaSeconds);
    m_effectNode->setParticles(renderer.textureManager(), m_snowFlakes.particles());
  }
}

WeatherEffectType WeatherTab::effectForWeatherCode(std::int32_t code, bool isDay) {
  if ((code >= 51 && code <= 67) || (code >= 80 && code <= 82)) {
    return WeatherEffectType::Rain;
  }
  if ((code >= 71 && code <= 77) || (code >= 85 && code <= 86)) {
    return WeatherEffectType::Snow;
  }
  if (code == 3) {
    return WeatherEffectType::Cloud;
  }
  if (code >= 40 && code <= 49) {
    return WeatherEffectType::Fog;
  }
  if (code <= 2 && isDay) {
    return WeatherEffectType::Sun;
  }
  if (code <= 2 && !isDay) {
    return WeatherEffectType::Stars;
  }
  // Interim stand-in: thunderstorms have no dedicated lightning effect yet, and
  // a flat None card is strictly worse than the closest visual approximation.
  if (code >= 95 && code <= 99) {
    return WeatherEffectType::Rain;
  }
  return WeatherEffectType::None;
}
