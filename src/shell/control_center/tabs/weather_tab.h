#pragma once

#include "render/animation/animation_manager.h"
#include "render/core/color.h"
#include "shell/control_center/tab.h"
#include "shell/render/shell_render_styles.h"
#include "shell/render/weather_effect_rain_simulation.h"
#include "shell/render/weather_effect_snow_simulation.h"

#include <array>
#include <cstdint>
#include <string>

class Box;
class WeatherEffectNode;
class Flex;
class Glyph;
class InputArea;
class Label;
class Segmented;
class WeatherService;
class ConfigService;
struct WeatherSnapshot;

class WeatherTab : public Tab {
public:
  WeatherTab(WeatherService* weather, ConfigService* config);

  std::unique_ptr<Flex> create() override;
  void onClose() override;
  void onFrameTick(float deltaMs, Renderer& renderer) override;

private:
  enum class ForecastView : std::uint8_t {
    Daily = 0,
    Hourly = 1,
  };

  void doLayout(Renderer& renderer, float contentWidth, float bodyHeight) override;
  void doUpdate(Renderer& renderer) override;
  void sync(Renderer& renderer);
  void beginForecastSlideOut(ForecastView nextView);
  void beginForecastSlideIn();
  void applyForecastSlide(float progress, bool slidingIn);
  void cancelForecastSlide();
  void setDailyVisibleRowCount(std::size_t count);
  void setHourlyVisibleCardCount(std::size_t count);
  void syncDailyForecast(Renderer& renderer, const WeatherSnapshot& snapshot);
  void syncHourlyForecast(Renderer& renderer, const WeatherSnapshot& snapshot);
  void showLocationPrompt(bool show);
  void hideEffect();
  static std::string todayIso(std::int32_t utcOffsetSeconds);
  static std::string
  formattedDateSubtitle(std::int32_t utcOffsetSeconds, const WeatherSnapshot& snapshot, bool showLocation);
  static std::string hourLabel(const std::string& isoTime, const std::string& timeFormat);
  static std::string weekdayLabel(const std::string& isoDate);
  static WeatherEffectType effectForWeatherCode(std::int32_t code, bool isDay);

  static constexpr std::size_t kForecastRowCount = 6;

  WeatherService* m_weather = nullptr;
  ConfigService* m_config = nullptr;
  Flex* m_rootLayout = nullptr;

  // 1. Atmospheric Hero Header Card
  Flex* m_currentCard = nullptr;
  Flex* m_heroContent = nullptr;
  Flex* m_heroLeft = nullptr;
  Label* m_cityLabel = nullptr;
  Label* m_subtitleLabel = nullptr;
  Label* m_statusLabel = nullptr;
  Label* m_currentDescLabel = nullptr;
  Flex* m_hiLoPill = nullptr;
  Label* m_currentHiLoLabel = nullptr;
  Flex* m_heroRight = nullptr;
  Glyph* m_currentGlyph = nullptr;
  Label* m_currentTempLabel = nullptr;

  Flex* m_locationPrompt = nullptr;
  Glyph* m_locationPromptGlyph = nullptr;
  Label* m_locationPromptBody = nullptr;

  // 2. Main Body (Forecast Panel + 2x2 Metric Tiles)
  Flex* m_mainBody = nullptr;

  // Forecast Panel (Apple Weather Daily thermal range rows / Hourly strip)
  Flex* m_forecastSection = nullptr;
  Flex* m_forecastHeaderRow = nullptr;
  Label* m_forecastTitleLabel = nullptr;
  Segmented* m_forecastViewPicker = nullptr;
  Flex* m_forecastBodyStack = nullptr;

  // Daily thermal range rows
  Flex* m_dailyContainer = nullptr;
  std::array<Flex*, kForecastRowCount> m_dailyRows{};
  std::array<Box*, kForecastRowCount - 1> m_dailyDividers{};
  std::array<Label*, kForecastRowCount> m_dailyDayLabels{};
  std::array<Glyph*, kForecastRowCount> m_dailyGlyphs{};
  std::array<Label*, kForecastRowCount> m_dailyMinLabels{};
  std::array<Box*, kForecastRowCount> m_dailyBarTracks{};
  std::array<Box*, kForecastRowCount> m_dailyBarFills{};
  std::array<Label*, kForecastRowCount> m_dailyMaxLabels{};
  std::array<InputArea*, kForecastRowCount> m_dailyHitAreas{};
  Box* m_dailyTodayDot = nullptr;

  // Hourly cards strip
  Flex* m_hourlyContainer = nullptr;
  std::array<Flex*, kForecastRowCount> m_hourlyCards{};
  std::array<Label*, kForecastRowCount> m_hourlyTimeLabels{};
  std::array<Glyph*, kForecastRowCount> m_hourlyGlyphs{};
  std::array<Label*, kForecastRowCount> m_hourlyTempLabels{};
  std::array<Label*, kForecastRowCount> m_hourlyDescLabels{};
  std::array<InputArea*, kForecastRowCount> m_hourlyHitAreas{};

  // 3. Apple Weather 2x2 Metric Tiles
  Flex* m_metricsGrid = nullptr;
  Label* m_feelsLikeLabel = nullptr;
  Label* m_feelsLikeSubLabel = nullptr;
  Label* m_windLabel = nullptr;
  Label* m_windDirLabel = nullptr;
  Label* m_uvIndexLabel = nullptr;
  Box* m_uvBarTrack = nullptr;
  Box* m_uvBarFill = nullptr;
  Box* m_uvDot = nullptr;
  Label* m_sunriseLabel = nullptr;
  Label* m_sunsetLabel = nullptr;

  WeatherEffectNode* m_effectNode = nullptr;
  Box* m_scrimNode = nullptr;
  WeatherEffectType m_activeEffect = WeatherEffectType::None;
  ForecastView m_forecastView = ForecastView::Daily;
  int m_forecastSlideDirection = 0;
  ForecastView m_pendingForecastView = ForecastView::Daily;
  bool m_startForecastSlideIn = false;
  AnimationManager::Id m_forecastSlideAnimId = 0;
  float m_forecastBodyBaseX = 0.0F;
  float m_forecastBodyBaseY = 0.0F;

  std::array<float, kForecastRowCount> m_dailyRangeStarts{};
  std::array<float, kForecastRowCount> m_dailyRangeEnds{};
  std::array<Color, kForecastRowCount> m_dailyRangeMinColors{};
  std::array<Color, kForecastRowCount> m_dailyRangeMaxColors{};
  bool m_hasTodayTempDot = false;
  float m_todayTempFrac = 0.0F;
  float m_uvFraction = 0.0F;

  float m_shaderTime = 0.0F;
  WeatherEffectRainSimulation m_rainDrops;
  WeatherEffectSnowSimulation m_snowFlakes;
};
