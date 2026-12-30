#include "config/config_types.h"
#include "config/schema/ranges.h"
#include "i18n/i18n.h"
#include "shell/app_icon_colorization_settings.h"
#include "shell/control_center/shortcut_registry.h"
#include "shell/settings/settings_registry.h"
#include "shell/settings/settings_registry_common.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace settings::registry {

  void addCalendarSettings(std::vector<SettingEntry>& entries, const Config& cfg) {
    using i18n::tr;
    const SettingVisibility calendarOn = [](const Config& c) { return c.calendar.enabled; };
    entries.push_back(makeEntry(
        SettingsSection::Calendar, "general", tr("settings.schema.services.calendar.label"),
        tr("settings.schema.services.calendar.description"), {"calendar", "enabled"},
        ToggleSetting{cfg.calendar.enabled}, "calendar events caldav google"
    ));
    {
      auto e = makeEntry(
          SettingsSection::Calendar, "general", tr("settings.schema.services.calendar-event-date-format.label"),
          tr("settings.schema.services.calendar-event-date-format.description"), {"calendar", "event_date_format"},
          TextSetting{.value = cfg.calendar.eventDateFormat, .placeholder = "%A %e %B", .browseFileExtensions = {}},
          "calendar date format strftime chrono"
      );
      e.visibleWhen = calendarOn;
      entries.push_back(std::move(e));
    }
    {
      auto e = makeEntry(
          SettingsSection::Calendar, "general", tr("settings.schema.services.calendar-event-time-format.label"),
          tr("settings.schema.services.calendar-event-time-format.description"), {"calendar", "event_time_format"},
          TextSetting{.value = cfg.calendar.eventTimeFormat, .placeholder = "%H:%M", .browseFileExtensions = {}},
          "calendar time format strftime chrono"
      );
      e.visibleWhen = calendarOn;
      entries.push_back(std::move(e));
    }
    {
      auto e = makeEntry(
          SettingsSection::Calendar, "general", tr("settings.schema.services.calendar-dedupe-events.label"),
          tr("settings.schema.services.calendar-dedupe-events.description"), {"calendar", "dedupe_events"},
          ToggleSetting{cfg.calendar.dedupeEvents}, "calendar events duplicate merge"
      );
      e.visibleWhen = calendarOn;
      entries.push_back(std::move(e));
    }
    {
      auto e = makeEntry(
          SettingsSection::Calendar, "general", tr("settings.schema.services.calendar-dedupe-ignore-patterns.label"),
          tr("settings.schema.services.calendar-dedupe-ignore-patterns.description"),
          {"calendar", "dedupe_ignore_patterns"}, ListSetting{.items = cfg.calendar.dedupeIgnorePatterns},
          "calendar events duplicate merge regex title"
      );
      e.visibleWhen = [](const Config& c) { return c.calendar.enabled && c.calendar.dedupeEvents; };
      entries.push_back(std::move(e));
    }
    // Week numbers are a grid decoration, so they stay available when event syncing is off.
    entries.push_back(makeEntry(
        SettingsSection::Calendar, "general", tr("settings.schema.services.calendar-week-numbers.label"),
        tr("settings.schema.services.calendar-week-numbers.description"),
        {"control_center", "calendar", "show_week_numbers"},
        ToggleSetting{cfg.controlCenter.calendarTab.showWeekNumbers}, "calendar week numbers iso"
    ));
    entries.push_back(makeEntry(
        SettingsSection::Calendar, "general", tr("settings.schema.services.calendar-show-events-location.label"),
        tr("settings.schema.services.calendar-show-events-location.description"),
        {"control_center", "calendar", "show_events_location"},
        ToggleSetting{cfg.controlCenter.calendarTab.showEventsLocation}, "calendar events location display"
    ));
    entries.push_back(makeEntry(
        SettingsSection::Calendar, "general", tr("settings.schema.services.calendar-hide-past-events.label"),
        tr("settings.schema.services.calendar-hide-past-events.description"),
        {"control_center", "calendar", "hide_past_events"}, ToggleSetting{cfg.controlCenter.calendarTab.hidePastEvents},
        "calendar past events today finished hide"
    ));
    {
      auto e = makeEntry(
          SettingsSection::Calendar, "general", tr("settings.schema.services.calendar-past-events-threshold.label"),
          tr("settings.schema.services.calendar-past-events-threshold.description"),
          {"control_center", "calendar", "past_events_threshold_minutes"},
          sliderFor(
              cfg.controlCenter.calendarTab.pastEventsThresholdMinutes,
              noctalia::config::schema::kPastEventsThresholdMinutesRange, true
          ),
          "calendar past events threshold minutes hide old finished"
      );
      e.visibleWhen = [](const Config& c) { return c.controlCenter.calendarTab.hidePastEvents; };
      entries.push_back(std::move(e));
    }
  }

  void addServiceSettings(std::vector<SettingEntry>& entries, const Config& cfg, const RegistryEnvironment& env) {
    using i18n::tr;
    entries.push_back(makeEntry(
        SettingsSection::Services, "audio", tr("settings.schema.services.audio-overdrive.label"),
        tr("settings.schema.services.audio-overdrive.description"), {"audio", "enable_overdrive"},
        ToggleSetting{cfg.audio.enableOverdrive}, "volume"
    ));
    entries.push_back(makeEntry(
        SettingsSection::Services, "audio", tr("settings.schema.shared.colorize-icons.label"),
        tr("settings.schema.shared.colorize-icons.description"), {"audio", "colorize_icons"},
        ToggleSetting{cfg.audio.colorizeIcons}, "audio mixer application icons colorize tint"
    ));
    {
      // A rate set in TOML that is not a preset gets its own option instead of showing as unknown.
      std::vector<int> frameRates{30, 60, 100, 120, 144, 165, 240};
      if (!std::ranges::contains(frameRates, cfg.audio.spectrumFrameRate)) {
        frameRates.insert(
            std::ranges::upper_bound(frameRates, cfg.audio.spectrumFrameRate), cfg.audio.spectrumFrameRate
        );
      }
      std::vector<SelectOption> frameRateOptions;
      for (const int fps : frameRates) {
        const std::string value = std::to_string(fps);
        frameRateOptions.push_back(
            SelectOption{value, tr("settings.schema.services.spectrum-frame-rate.option", "fps", value)}
        );
      }
      SelectSetting frameRateSelect{std::move(frameRateOptions), std::to_string(cfg.audio.spectrumFrameRate)};
      frameRateSelect.valueType = SelectValueType::Integer;
      entries.push_back(makeEntry(
          SettingsSection::Services, "audio", tr("settings.schema.services.spectrum-frame-rate.label"),
          tr("settings.schema.services.spectrum-frame-rate.description"), {"audio", "spectrum_frame_rate"},
          std::move(frameRateSelect), "visualizer spectrum fps"
      ));
    }
    entries.push_back(makeEntry(
        SettingsSection::Services, "brightness", tr("settings.schema.services.ddcutil.label"),
        env.ddcutilAvailable ? tr("settings.schema.services.ddcutil.description")
                             : tr("settings.schema.services.ddcutil.requires-ddcutil"),
        {"brightness", "enable_ddcutil"},
        ToggleSetting{.checked = cfg.brightness.enableDdcutil, .enabled = env.ddcutilAvailable}, "monitor ddcutil"
    ));
    entries.push_back(makeEntry(
        SettingsSection::Services, "brightness", tr("settings.schema.services.minimum-brightness.label"),
        tr("settings.schema.services.minimum-brightness.description"), {"brightness", "minimum_brightness"},
        sliderFor(cfg.brightness.minimumBrightness, noctalia::config::schema::kUnitRange, false), "floor clamp"
    ));
    entries.push_back(makeEntry(
        SettingsSection::Services, "brightness", tr("settings.schema.services.sync-monitor-brightness.label"),
        tr("settings.schema.services.sync-monitor-brightness.description"), {"brightness", "sync_all_monitors"},
        ToggleSetting{.checked = cfg.brightness.syncBrightnessOfAllMonitors}, "monitor brightness"
    ));
    if (!env.gammaControlAvailable) {
      entries.push_back(makeEntry(
          SettingsSection::Services, "night-light", tr("settings.schema.services.night-light.label"),
          tr("settings.schema.services.night-light.requires-gamma-control"), {"nightlight", "enabled"},
          ToggleSetting{.checked = cfg.nightlight.enabled, .enabled = false}, "nightlight"
      ));
    } else {
      entries.push_back(makeEntry(
          SettingsSection::Services, "night-light", tr("settings.schema.services.night-light.label"),
          tr("settings.schema.services.night-light.description"), {"nightlight", "enabled"},
          ToggleSetting{cfg.nightlight.enabled}, "nightlight"
      ));
      const SettingVisibility nightLightOn = [](const Config& c) { return c.nightlight.enabled; };
      {
        auto e = makeEntry(
            SettingsSection::Services, "night-light", tr("settings.schema.services.force-night-light.label"),
            tr("settings.schema.services.force-night-light.description"), {"nightlight", "force"},
            ToggleSetting{cfg.nightlight.force}, "nightlight"
        );
        e.visibleWhen = nightLightOn;
        entries.push_back(std::move(e));
      }
      // Both sliders span the same range; the day > night invariant is enforced at commit time
      // via SliderSetting::linkedCommit, which pushes the other temperature when needed.
      const auto tempMin = static_cast<double>(NightLightConfig::kTemperatureMin);
      const auto tempMax = static_cast<double>(NightLightConfig::kTemperatureMax);
      const auto tempStep = static_cast<double>(NightLightConfig::kTemperatureGap);

      SliderSetting daySlider{static_cast<double>(cfg.nightlight.dayTemperature), tempMin, tempMax, tempStep, true};
      daySlider.linkedCommit = [curNight = cfg.nightlight.nightTemperature](double v) {
        std::vector<std::pair<std::vector<std::string>, ConfigOverrideValue>> overrides;
        const auto newDay = std::clamp(
            static_cast<std::int32_t>(std::lround(v)), NightLightConfig::kTemperatureMin,
            NightLightConfig::kTemperatureMax
        );
        if (newDay - NightLightConfig::kTemperatureGap < curNight) {
          std::int32_t pushedNight =
              std::max(NightLightConfig::kTemperatureMin, newDay - NightLightConfig::kTemperatureGap);
          if (pushedNight + NightLightConfig::kTemperatureGap > newDay) {
            // Day was below kTemperatureMin + kTemperatureGap; bump day up too. The slider value
            // refresh comes through the rebuilt registry on the next config reload.
            const std::int32_t bumpedDay =
                std::min(NightLightConfig::kTemperatureMax, pushedNight + NightLightConfig::kTemperatureGap);
            overrides.emplace_back(
                std::vector<std::string>{"nightlight", "temperature_day"}, static_cast<std::int64_t>(bumpedDay)
            );
          }
          overrides.emplace_back(
              std::vector<std::string>{"nightlight", "temperature_night"}, static_cast<std::int64_t>(pushedNight)
          );
        }
        return overrides;
      };
      {
        auto e = makeEntry(
            SettingsSection::Services, "night-light", tr("settings.schema.services.day-temperature.label"),
            tr("settings.schema.services.day-temperature.description"), {"nightlight", "temperature_day"},
            std::move(daySlider), "nightlight kelvin"
        );
        e.visibleWhen = nightLightOn;
        entries.push_back(std::move(e));
      }

      SliderSetting nightSlider{static_cast<double>(cfg.nightlight.nightTemperature), tempMin, tempMax, tempStep, true};
      nightSlider.linkedCommit = [curDay = cfg.nightlight.dayTemperature](double v) {
        std::vector<std::pair<std::vector<std::string>, ConfigOverrideValue>> overrides;
        const auto newNight = std::clamp(
            static_cast<std::int32_t>(std::lround(v)), NightLightConfig::kTemperatureMin,
            NightLightConfig::kTemperatureMax
        );
        if (curDay - NightLightConfig::kTemperatureGap < newNight) {
          std::int32_t pushedDay =
              std::min(NightLightConfig::kTemperatureMax, newNight + NightLightConfig::kTemperatureGap);
          if (pushedDay - NightLightConfig::kTemperatureGap < newNight) {
            const std::int32_t bumpedNight =
                std::max(NightLightConfig::kTemperatureMin, pushedDay - NightLightConfig::kTemperatureGap);
            overrides.emplace_back(
                std::vector<std::string>{"nightlight", "temperature_night"}, static_cast<std::int64_t>(bumpedNight)
            );
          }
          overrides.emplace_back(
              std::vector<std::string>{"nightlight", "temperature_day"}, static_cast<std::int64_t>(pushedDay)
          );
        }
        return overrides;
      };
      {
        auto e = makeEntry(
            SettingsSection::Services, "night-light", tr("settings.schema.services.night-temperature.label"),
            tr("settings.schema.services.night-temperature.description"), {"nightlight", "temperature_night"},
            std::move(nightSlider), "nightlight kelvin"
        );
        e.visibleWhen = nightLightOn;
        entries.push_back(std::move(e));
      }
    }

    // Scheduled brightness is independent of night light, it follows the [location] schedule.
    {
      auto e = makeEntry(
          SettingsSection::Services, "night-light", tr("settings.schema.services.scheduled-brightness.label"),
          tr("settings.schema.services.scheduled-brightness.description"),
          {"brightness", "enable_scheduled_brightness"}, ToggleSetting{cfg.brightness.enableScheduledBrightness},
          "scheduled brightness schedule"
      );
      entries.push_back(std::move(e));
    }
    const SettingVisibility scheduledBrightOn = [](const Config& c) { return c.brightness.enableScheduledBrightness; };

    // Scheduled brightness sliders
    {
      auto e = makeEntry(
          SettingsSection::Services, "night-light", tr("settings.schema.services.scheduled-day-brightness.label"),
          tr("settings.schema.services.scheduled-day-brightness.description"),
          {"brightness", "scheduled_day_brightness"},
          sliderFor(cfg.brightness.scheduledDayBrightness, noctalia::config::schema::kUnitRange, false),
          "day brightness scheduled"
      );
      e.visibleWhen = scheduledBrightOn;
      entries.push_back(std::move(e));
    }
    {
      auto e = makeEntry(
          SettingsSection::Services, "night-light", tr("settings.schema.services.scheduled-night-brightness.label"),
          tr("settings.schema.services.scheduled-night-brightness.description"),
          {"brightness", "scheduled_night_brightness"},
          sliderFor(cfg.brightness.scheduledNightBrightness, noctalia::config::schema::kUnitRange, false),
          "night brightness scheduled"
      );
      e.visibleWhen = scheduledBrightOn;
      entries.push_back(std::move(e));
    }

    const SettingVisibility perMonitorScheduledVisible = [](const Config& c) {
      return c.brightness.enableScheduledBrightness && !c.brightness.syncBrightnessOfAllMonitors;
    };
    for (const auto& outputOpt : env.availableOutputs) {
      const std::string& connector = outputOpt.value;
      if (connector.empty()) {
        continue;
      }
      const BrightnessMonitorOverride* ovr = nullptr;
      for (const auto& candidate : cfg.brightness.monitorOverrides) {
        if (candidate.match == connector) {
          ovr = &candidate;
          break;
        }
      }
      const float dayValue = ovr && ovr->scheduledDayBrightness.has_value() ? *ovr->scheduledDayBrightness
                                                                            : cfg.brightness.scheduledDayBrightness;
      const float nightValue = ovr && ovr->scheduledNightBrightness.has_value()
          ? *ovr->scheduledNightBrightness
          : cfg.brightness.scheduledNightBrightness;
      {
        auto e = makeEntry(
            SettingsSection::Services, "monitors", connector,
            tr("settings.schema.services.scheduled-day-brightness.label"),
            {"brightness", "monitor", connector, "scheduled_day_brightness"},
            sliderFor(dayValue, noctalia::config::schema::kUnitRange, false), "day brightness scheduled monitor", true
        );
        e.visibleWhen = perMonitorScheduledVisible;
        entries.push_back(std::move(e));
      }
      {
        auto e = makeEntry(
            SettingsSection::Services, "monitors", connector,
            tr("settings.schema.services.scheduled-night-brightness.label"),
            {"brightness", "monitor", connector, "scheduled_night_brightness"},
            sliderFor(nightValue, noctalia::config::schema::kUnitRange, false), "night brightness scheduled monitor",
            true
        );
        e.visibleWhen = perMonitorScheduledVisible;
        entries.push_back(std::move(e));
      }
    }
    entries.push_back(makeEntry(
        SettingsSection::Services, "bluetooth", tr("settings.schema.services.bluetooth-connect-when-enabled.label"),
        tr("settings.schema.services.bluetooth-connect-when-enabled.description"),
        {"bluetooth", "connect_when_enabled"}, ToggleSetting{cfg.bluetooth.connectWhenEnabled},
        "bluetooth reconnect connect trusted paired devices startup resume"
    ));
    entries.push_back(makeEntry(
        SettingsSection::Services, "bluetooth", tr("settings.schema.services.bluetooth-connection-notifications.label"),
        tr("settings.schema.services.bluetooth-connection-notifications.description"),
        {"bluetooth", "connection_notifications"}, ToggleSetting{cfg.bluetooth.connectionNotifications},
        "bluetooth device connect disconnect notification"
    ));
  }

} // namespace settings::registry
