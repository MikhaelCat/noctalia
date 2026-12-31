#include "shell/control_center/tabs/calendar_tab.h"

#include "calendar/calendar_service.h"
#include "config/config_service.h"
#include "core/ui_phase.h"
#include "cursor-shape-v1-client-protocol.h"
#include "i18n/i18n.h"
#include "render/animation/animation.h"
#include "render/animation/animation_manager.h"
#include "render/core/renderer.h"
#include "render/scene/input_area.h"
#include "shell/calendar/calendar_view.h"
#include "shell/control_center/tab.h"
#include "shell/panel/panel_button_style.h"
#include "shell/panel/panel_manager.h"
#include "shell/panel/panel_surface_style.h"
#include "system/desktop_entry_launch.h"
#include "time/time_format.h"
#include "ui/builders.h"
#include "ui/controls/button.h"
#include "ui/controls/flex.h"
#include "ui/controls/label.h"
#include "ui/controls/scroll_view.h"

#include <algorithm>
#include <chrono>
#include <climits>
#include <cmath>
#include <cstddef>
#include <cwchar>
#include <cwctype>
#include <memory>
#include <wayland-client-protocol.h>

namespace {

  constexpr float kCalendarCardPadding = 18.0F;
  constexpr float kCalendarGridGap = Style::spaceXs;
  constexpr float kCalendarNavButtonSize = 30.0F;
  constexpr float kCalendarNavGap = 4.0F;
  constexpr float kCalendarWeekdayRowHeight = 20.0F;
  constexpr float kCalendarHeaderHeight = 44.0F;
  constexpr float kCalendarCellSizeMin = 24.0F;
  constexpr float kCalendarCellSizeMax = 50.0F;
  constexpr float kCalendarDayButtonSizeMax = 42.0F;
  constexpr float kCalendarMonthTitleFontSize = 20.0F;
  constexpr float kCalendarYearTitleFontSize = 20.0F;
  constexpr float kCalendarSubtitleFontSize = 11.5F;
  constexpr float kCalendarWeekdayFontSize = 11.0F;
  constexpr float kCalendarDayFontSize = 14.0F;
  constexpr float kCalendarLayoutEpsilon = 0.5F;
  // Week-number column: a fraction of a day column so it stays visually subordinate, floored at the
  // width of the two digits it holds (as a multiple of the caption font size) so it can never clip.
  constexpr float kCalendarWeekColumnRatio = 0.55F;
  constexpr float kCalendarWeekColumnMinFontScale = 1.45F;

  Button::ButtonPalette appleNavButtonPalette() {
    const ColorSpec labelColor = colorSpecFromRole(ColorRole::OnSurfaceVariant);
    const ColorSpec activeLabelColor = colorSpecFromRole(ColorRole::OnSurface);
    return Button::ButtonPalette{
        .borderWidth = 0.0F,
        .normal =
            {
                .bg = ColorSpec{},
                .border = ColorSpec{},
                .label = labelColor,
            },
        .hover =
            {
                .bg = shell::panel_surface::specularRimColor(0.10F),
                .border = ColorSpec{},
                .label = activeLabelColor,
            },
        .pressed =
            {
                .bg = shell::panel_surface::specularRimColor(0.18F),
                .border = ColorSpec{},
                .label = activeLabelColor,
            },
        .disabled = {
            .bg = ColorSpec{},
            .border = ColorSpec{},
            .label = scaleAlpha(labelColor, Style::disabledAlpha),
        },
    };
  }

  std::string toUpperUtf8(std::string text) {
    std::string out;
    out.reserve(text.size());
    std::mbstate_t in{};
    std::mbstate_t outState{};
    std::size_t offset = 0;
    while (offset < text.size()) {
      wchar_t wc = 0;
      const std::size_t len = std::mbrtowc(&wc, text.data() + offset, text.size() - offset, &in);
      if (len == 0) {
        break;
      }
      if (len == static_cast<std::size_t>(-1) || len == static_cast<std::size_t>(-2)) {
        out.push_back(text[offset]);
        ++offset;
        in = {};
        continue;
      }
      char encoded[MB_LEN_MAX];
      const std::size_t encodedLen =
          std::wcrtomb(encoded, static_cast<wchar_t>(std::towupper(static_cast<std::wint_t>(wc))), &outState);
      if (encodedLen == static_cast<std::size_t>(-1)) {
        out.append(text, offset, len);
      } else {
        out.append(encoded, encodedLen);
      }
      offset += len;
    }
    return out;
  }

  std::string todaySubtitleText() {
#ifdef __GLIBC__
    return toUpperUtf8(formatLocalTime("%A, %-d %B"));
#else
    return toUpperUtf8(formatLocalTime("%A, %d %B"));
#endif
  }
} // namespace

CalendarTab::CalendarTab(ConfigService* config, CalendarService* calendar, CompositorPlatform* platform)
    : m_config(config), m_calendar(calendar), m_platform(platform) {}

std::unique_ptr<Flex> CalendarTab::create() {
  const float scale = contentScale();

  if (m_calendar != nullptr && !m_changeCallbackRegistered) {
    m_changeCallbackRegistered = true;
    (void)m_calendar->addChangeCallback([this] {
      m_eventsDirty = true;
      PanelManager::instance().refresh();
    });
  }

  if (m_config != nullptr) {
    m_showEventsCard = m_config->config().controlCenter.calendarTab.showEventsCard;
    m_showWeekNumbers = m_config->config().controlCenter.calendarTab.showWeekNumbers;
    m_showEventsLocation = m_config->config().controlCenter.calendarTab.showEventsLocation;
  } else {
    m_showEventsCard = false;
  }

  auto tab = ui::row({
      .out = &m_rootLayout,
      .align = FlexAlign::Stretch,
      .gap = Style::spaceMd * scale,
  });

  auto calendarArea = ui::inputArea({});
  calendarArea->setFlexGrow(3.0F);
  calendarArea->setOnAxis([this](const InputArea::PointerData& data) {
    if (data.axis != WL_POINTER_AXIS_VERTICAL_SCROLL) {
      return;
    }
    const float steps = data.scrollSteps();
    if (steps == 0.0F) {
      return;
    }
    changeMonthBy(steps > 0.0F ? 1 : -1);
  });
  m_calendarArea = calendarArea.get();

  auto calendarCard = ui::column({
      .out = &m_card,
      .align = FlexAlign::Stretch,
      .gap = Style::spaceSm * scale,
      .configure = [scale](Flex& card) {
        card.setSkipGlass(true);
        card.clearFill();
        card.clearBorder();
        card.setPadding(kCalendarCardPadding * scale);
      },
  });

  auto header = ui::row({
      .out = &m_header,
      .align = FlexAlign::Center,
      .justify = FlexJustify::SpaceBetween,
      .gap = Style::spaceSm * scale,
      .minHeight = kCalendarHeaderHeight * scale,
  });

  auto dateHero = ui::column(
      {
          .out = &m_dateHero,
          .align = FlexAlign::Start,
          .justify = FlexJustify::Center,
          .gap = 2.0F * scale,
          .flexGrow = 1.0F,
      },
      ui::row(
          {
              .align = FlexAlign::Center,
              .gap = 6.0F * scale,
          },
          ui::label({
              .out = &m_monthLabel,
              .fontSize = kCalendarMonthTitleFontSize * scale,
              .fontWeight = FontWeight::Bold,
              .color = colorSpecFromRole(ColorRole::OnSurface),
              .maxLines = 1,
              .ellipsize = TextEllipsize::End,
          }),
          ui::label({
              .out = &m_yearLabel,
              .fontSize = kCalendarYearTitleFontSize * scale,
              .fontWeight = FontWeight::Medium,
              .fontFeatures = "tnum",
              .color = colorSpecFromRole(ColorRole::OnSurfaceVariant),
              .maxLines = 1,
          })
      ),
      ui::label({
          .out = &m_weekdayLabel,
          .text = todaySubtitleText(),
          .fontSize = kCalendarSubtitleFontSize * scale,
          .fontWeight = FontWeight::Bold,
          .color = colorSpecFromRole(ColorRole::Primary),
          .maxLines = 1,
          .ellipsize = TextEllipsize::End,
      })
  );
  dateHero->addChild(
      ui::inputArea({
          .out = &m_dateHeroInput,
          .zIndex = 1,
          .participatesInLayout = false,
          .onClick = [this](const InputArea::PointerData&) {
            const calendar_view::State state = calendar_view::stateForOffset(m_monthOffset);
            const bool focusedOnToday = m_monthOffset == 0
                && m_selectedYear == state.current.year
                && m_selectedMonth == state.current.month
                && m_selectedDay == state.current.day;
            if (focusedOnToday) {
              return;
            }
            focusToday();
            PanelManager::instance().refresh();
          },
      })
  );
  header->addChild(std::move(dateHero));

  const auto configureNavButton = [scale](Button& button) {
    button.setSkipGlass(true);
    button.setGlyphSize(14.0F * scale);
    button.setCustomPalette(appleNavButtonPalette());
  };

  auto navRow = ui::row({
      .out = &m_navRow,
      .align = FlexAlign::Center,
      .justify = FlexJustify::Center,
      .gap = kCalendarNavGap * scale,
      .configure = [](Flex& row) { row.setSkipGlass(true); },
  });

  navRow->addChild(
      ui::button({
          .out = &m_previousButton,
          .glyph = Style::rtl() ? "chevron-right" : "chevron-left",
          .variant = ButtonVariant::Ghost,
          .minWidth = kCalendarNavButtonSize * scale,
          .minHeight = kCalendarNavButtonSize * scale,
          .padding = 0.0F,
          .radius = kCalendarNavButtonSize * 0.5F * scale,
          .width = kCalendarNavButtonSize * scale,
          .height = kCalendarNavButtonSize * scale,
          .onClick = [this] { changeMonthBy(-1); },
          .configure = configureNavButton,
      })
  );

  navRow->addChild(
      ui::button({
          .out = &m_nextButton,
          .glyph = Style::rtl() ? "chevron-left" : "chevron-right",
          .variant = ButtonVariant::Ghost,
          .minWidth = kCalendarNavButtonSize * scale,
          .minHeight = kCalendarNavButtonSize * scale,
          .padding = 0.0F,
          .radius = kCalendarNavButtonSize * 0.5F * scale,
          .width = kCalendarNavButtonSize * scale,
          .height = kCalendarNavButtonSize * scale,
          .onClick = [this] { changeMonthBy(1); },
          .configure = configureNavButton,
      })
  );

  header->addChild(std::move(navRow));
  calendarCard->addChild(std::move(header));

  auto gridViewport = ui::column({
      .out = &m_gridViewport,
      .align = FlexAlign::Stretch,
      .gap = 0.0F,
      .flexGrow = 1.0F,
      .configure = [](Flex& viewport) { viewport.setClipChildren(true); },
  });

  auto grid = ui::column({
      .out = &m_grid,
      .align = FlexAlign::Stretch,
      .gap = kCalendarGridGap * scale,
      .configure = [](Flex& layer) { layer.setParticipatesInLayout(false); },
  });
  gridViewport->addChild(std::move(grid));
  calendarCard->addChild(std::move(gridViewport));
  calendarArea->addChild(std::move(calendarCard));
  tab->addChild(std::move(calendarArea));

  auto eventsCard = ui::column(
      {.out = &m_eventsCard,
       .gap = Style::spaceSm * scale,
       .flexGrow = 2.0F,
       .configure = [scale, opacity = panelCardOpacity()](
                        Flex& card
                    ) { control_center::applySectionCardStyle(card, scale, opacity); }},
      ui::label({
          .out = &m_eventsTitle,
          .text = i18n::tr("control-center.calendar.events"),
          .fontSize = Style::fontSizeTitle * scale,
          .fontWeight = FontWeight::Bold,
          .color = colorSpecFromRole(ColorRole::OnSurface),
          .maxLines = 1,
      }),
      ui::scrollView({
          .out = &m_eventsScroll,
          .contentScale = scale,
          .fillWidth = true,
          .fillHeight = true,
          .flexGrow = 1.0F,
      })
  );
  eventsCard->setVisible(m_showEventsCard);
  eventsCard->setParticipatesInLayout(m_showEventsCard);

  tab->addChild(std::move(eventsCard));

  return tab;
}

std::unique_ptr<Flex> CalendarTab::createHeaderActions() {
  const float scale = contentScale();
  if (m_config != nullptr) {
    m_showEventsCard = m_config->config().controlCenter.calendarTab.showEventsCard;
  }
  return ui::row(
      {
          .align = FlexAlign::Center,
          .gap = Style::spaceSm * scale,
      },
      ui::button({
          .out = &m_toggleEventsCardButton,
          .glyph = m_showEventsCard ? "calendar-event" : "calendar-off",
          .selected = m_showEventsCard,
          .tooltip = i18n::tr("control-center.calendar.toggle-events-card"),
          .onClick = [this] { toggleEventsCard(); },
          .configure = [scale](Button& button) { panel_button_style::configureHeaderIconButton(button, scale); },
      })
  );
}

void CalendarTab::doLayout(Renderer& renderer, float contentWidth, float bodyHeight) {
  if (m_rootLayout == nullptr || m_card == nullptr || m_calendarArea == nullptr) {
    return;
  }

  m_rootLayout->setSize(contentWidth, bodyHeight);
  m_rootLayout->layout(renderer);
  m_card->setSize(m_calendarArea->width(), m_calendarArea->height());
  m_card->layout(renderer);

  const float innerWidth = std::max(0.0F, m_card->width() - (m_card->paddingLeft() + m_card->paddingRight()));
  const float innerHeight = std::max(0.0F, m_card->height() - (m_card->paddingTop() + m_card->paddingBottom()));
  const calendar_view::State state = calendar_view::stateForOffset(m_monthOffset);

  // Default the selection to today until the user picks a day.
  if (m_selectedDay < 0) {
    m_selectedYear = state.current.year;
    m_selectedMonth = state.current.month;
    m_selectedDay = state.current.day;
  }

  const bool sizeChanged = std::abs(innerWidth - m_lastInnerWidth) >= kCalendarLayoutEpsilon
      || std::abs(innerHeight - m_lastInnerHeight) >= kCalendarLayoutEpsilon;
  const bool displayChanged = state.displayYear != m_lastDisplayYear || state.displayMonth != m_lastDisplayMonth;
  const bool todayChanged = state.current.year != m_lastCurrentYear
      || state.current.month != m_lastCurrentMonth
      || state.current.day != m_lastToday;

  if (m_monthSlideAnimId != 0 && !m_startMonthSlideIn) {
    m_rootLayout->layout(renderer);
    if (m_dateHero != nullptr && m_dateHeroInput != nullptr) {
      m_dateHeroInput->setPosition(0.0F, 0.0F);
      m_dateHeroInput->setFrameSize(m_dateHero->width(), m_dateHero->height());
    }
    calendar_view::layoutEventLinkOverlays(m_eventListState);
    return;
  }

  if (!sizeChanged && !displayChanged && !todayChanged && !m_eventsDirty && !m_startMonthSlideIn) {
    return;
  }
  m_eventsDirty = false;

  m_lastInnerWidth = innerWidth;
  m_lastInnerHeight = innerHeight;
  m_lastDisplayYear = state.displayYear;
  m_lastDisplayMonth = state.displayMonth;
  m_lastCurrentYear = state.current.year;
  m_lastCurrentMonth = state.current.month;
  m_lastToday = state.current.day;

  rebuild();
  if (m_grid != nullptr) {
    if (m_monthSlideAnimId == 0 && !m_startMonthSlideIn) {
      m_grid->setPosition(0.0F, 0.0F);
      m_grid->setOpacity(1.0F);
    }
    m_grid->layout(renderer);
  }
  if (m_startMonthSlideIn && m_gridViewport != nullptr) {
    m_startMonthSlideIn = false;
    beginSlideIn();
  }
  m_rootLayout->layout(renderer);
  if (m_dateHero != nullptr && m_dateHeroInput != nullptr) {
    m_dateHeroInput->setPosition(0.0F, 0.0F);
    m_dateHeroInput->setFrameSize(m_dateHero->width(), m_dateHero->height());
  }
  calendar_view::layoutEventLinkOverlays(m_eventListState);
}

void CalendarTab::doUpdate(Renderer& renderer) {
  (void)renderer;
  updateDateHeroState();
}

void CalendarTab::setActive(bool active) {
  if (!active) {
    m_eventFadeTimer.stop();
    return;
  }
  focusToday();
  if (!m_eventFadeTimer.active()) {
    m_eventFadeTimer.startRepeating(std::chrono::minutes{1}, [this] {
      m_eventsDirty = true;
      PanelManager::instance().refresh();
    });
  }
}

void CalendarTab::focusToday() {
  cancelMonthSlide();
  const calendar_view::State state = calendar_view::stateForOffset(0);
  m_monthOffset = 0;
  m_selectedYear = state.current.year;
  m_selectedMonth = state.current.month;
  m_selectedDay = state.current.day;
  m_lastDisplayYear = std::numeric_limits<int>::min();
  m_lastDisplayMonth = -1;
  m_eventsDirty = true;
}

void CalendarTab::onClose() {
  m_eventFadeTimer.stop();
  cancelMonthSlide();
  m_rootLayout = nullptr;
  m_calendarArea = nullptr;
  m_card = nullptr;
  m_header = nullptr;
  m_dateHero = nullptr;
  m_dateHeroInput = nullptr;
  m_monthLabel = nullptr;
  m_yearLabel = nullptr;
  m_weekdayLabel = nullptr;
  m_navRow = nullptr;
  m_previousButton = nullptr;
  m_nextButton = nullptr;
  m_toggleEventsCardButton = nullptr;
  m_gridViewport = nullptr;
  m_grid = nullptr;
  m_eventsCard = nullptr;
  m_eventsTitle = nullptr;
  m_eventsScroll = nullptr;
  m_eventListState.linkOverlays.clear();
  m_selectedYear = std::numeric_limits<int>::min();
  m_selectedMonth = -1;
  m_selectedDay = -1;
  focusToday();
  m_eventsDirty = false;
  m_lastInnerWidth = -1.0F;
  m_lastInnerHeight = -1.0F;
  m_lastCurrentYear = std::numeric_limits<int>::min();
  m_lastCurrentMonth = -1;
  m_lastToday = -1;
}

void CalendarTab::changeMonthBy(int delta) {
  if (delta == 0) {
    return;
  }

  cancelMonthSlide();

  AnimationManager* animations = m_gridViewport != nullptr ? m_gridViewport->animationManager() : nullptr;
  if (animations == nullptr || m_grid == nullptr) {
    m_monthOffset += delta;
    m_lastDisplayYear = std::numeric_limits<int>::min();
    m_lastDisplayMonth = -1;
    PanelManager::instance().refresh();
    return;
  }

  beginSlideOut(delta);
}

void CalendarTab::cancelMonthSlide() {
  if (m_monthSlideAnimId != 0 && m_gridViewport != nullptr) {
    if (AnimationManager* animations = m_gridViewport->animationManager(); animations != nullptr) {
      animations->cancel(m_monthSlideAnimId);
    }
    m_monthSlideAnimId = 0;
  }
  m_pendingMonthDelta = 0;
  m_startMonthSlideIn = false;
  if (m_grid != nullptr) {
    m_grid->setPosition(0.0F, 0.0F);
    m_grid->setOpacity(1.0F);
  }
}

void CalendarTab::applyMonthSlide(float progress, bool slidingIn) {
  if (m_grid == nullptr || m_gridViewport == nullptr) {
    return;
  }

  const float travel = m_gridViewport->width();
  if (travel <= 0.0F) {
    return;
  }

  const auto direction = static_cast<float>(m_monthSlideDirection);
  if (slidingIn) {
    m_grid->setPosition(direction * travel * (1.0F - progress), 0.0F);
    m_grid->setOpacity(0.7F + 0.3F * progress);
  } else {
    m_grid->setPosition(-direction * travel * progress, 0.0F);
    m_grid->setOpacity(1.0F - 0.3F * progress);
  }
}

void CalendarTab::beginSlideOut(int delta) {
  AnimationManager* animations = m_gridViewport != nullptr ? m_gridViewport->animationManager() : nullptr;
  if (animations == nullptr || m_grid == nullptr) {
    m_monthOffset += delta;
    m_lastDisplayYear = std::numeric_limits<int>::min();
    m_lastDisplayMonth = -1;
    PanelManager::instance().refresh();
    return;
  }

  m_monthSlideDirection = delta > 0 ? 1 : -1;
  m_pendingMonthDelta = delta;

  PanelManager::instance().requestFrameTick();
  m_monthSlideAnimId = animations->animate(
      0.0F, 1.0F, static_cast<float>(Style::animFast), Easing::EaseOutCubic,
      [this](float progress) {
        applyMonthSlide(progress, false);
        PanelManager::instance().requestRedraw();
      },
      [this] {
        m_monthSlideAnimId = 0;
        m_monthOffset += m_pendingMonthDelta;
        m_pendingMonthDelta = 0;
        m_lastDisplayYear = std::numeric_limits<int>::min();
        m_lastDisplayMonth = -1;
        m_startMonthSlideIn = true;
        PanelManager::instance().refresh();
      },
      m_gridViewport
  );
}

void CalendarTab::beginSlideIn() {
  AnimationManager* animations = m_gridViewport != nullptr ? m_gridViewport->animationManager() : nullptr;
  if (animations == nullptr || m_grid == nullptr) {
    return;
  }

  applyMonthSlide(0.0F, true);
  PanelManager::instance().requestFrameTick();
  m_monthSlideAnimId = animations->animate(
      0.0F, 1.0F, static_cast<float>(Style::animFast), Easing::EaseOutCubic,
      [this](float progress) {
        applyMonthSlide(progress, true);
        PanelManager::instance().requestRedraw();
      },
      [this] {
        m_monthSlideAnimId = 0;
        if (m_grid != nullptr) {
          m_grid->setPosition(0.0F, 0.0F);
          m_grid->setOpacity(1.0F);
        }
      },
      m_gridViewport
  );
}

void CalendarTab::updateDateHeroState() {
  const calendar_view::State state = calendar_view::stateForOffset(m_monthOffset);
  const bool onCurrentMonth = m_monthOffset == 0;
  const bool focusedOnToday = onCurrentMonth
      && m_selectedYear == state.current.year
      && m_selectedMonth == state.current.month
      && m_selectedDay == state.current.day;

  if (m_weekdayLabel != nullptr) {
    m_weekdayLabel->setText(todaySubtitleText());
  }
  if (m_dateHeroInput != nullptr) {
    if (focusedOnToday) {
      m_dateHeroInput->clearTooltip();
      m_dateHeroInput->setCursorShape(WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_DEFAULT);
    } else {
      m_dateHeroInput->setTooltip(i18n::tr("control-center.calendar.today"));
      m_dateHeroInput->setCursorShape(WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_POINTER);
    }
  }
}

void CalendarTab::rebuild() {
  uiAssertNotRendering("CalendarTab::rebuild");
  if (m_grid == nullptr || m_monthLabel == nullptr || m_card == nullptr) {
    return;
  }

  const float scale = contentScale();
  const float innerWidth = std::max(0.0F, m_card->width() - (m_card->paddingLeft() + m_card->paddingRight()));
  const float innerHeight = std::max(0.0F, m_card->height() - (m_card->paddingTop() + m_card->paddingBottom()));
  const float navRowWidth = (kCalendarNavButtonSize * 2.0F + kCalendarNavGap) * scale;
  const float dateHeroWidth = std::max(0.0F, innerWidth - navRowWidth - Style::spaceSm * scale);
  const float headerHeight = m_header != nullptr && m_header->height() > 0.0F
      ? std::max(m_header->height(), kCalendarHeaderHeight * scale)
      : kCalendarHeaderHeight * scale;
  const float cardGap = m_card->gap();
  const float hairlineThickness = std::max(1.0F, 1.0F * scale);
  const float hairlineOverhead = hairlineThickness + kCalendarGridGap * scale;
  const float gridHeightAvailable = std::max(0.0F, innerHeight - headerHeight - cardGap);
  const float weekdayHeight = kCalendarWeekdayRowHeight * scale;
  const float dayCellHeight = std::clamp(
      (gridHeightAvailable - weekdayHeight - hairlineOverhead - kCalendarGridGap * scale * 6.0F) / 6.0F,
      kCalendarCellSizeMin * scale, kCalendarCellSizeMax * scale
  );

  // The week-number column takes its share of the row before the day columns split the rest. It is
  // inset from the divider by one grid gap, which reads as balanced against the card padding on its
  // other side without spending a full card padding's worth of width on a two-digit number.
  const float weekLaneInset = m_showWeekNumbers ? kCalendarGridGap * scale : 0.0F;
  const float weekDividerWidth = m_showWeekNumbers ? std::round(1.0F * scale) : 0.0F;
  const float weekLaneOverhead = m_showWeekNumbers ? weekLaneInset + weekDividerWidth + kCalendarGridGap * scale : 0.0F;
  // Solve for a day column that leaves the week column its fraction, then floor the week column at the
  // width of its text and give the day grid whatever is actually left.
  const float provisionalDayColumn = std::max(
      0.0F,
      (innerWidth - kCalendarGridGap * scale * 6.0F - weekLaneOverhead)
          / (m_showWeekNumbers ? 7.0F + kCalendarWeekColumnRatio : 7.0F)
  );
  const float weekColumnWidth = m_showWeekNumbers
      ? std::max(
            std::round(provisionalDayColumn * kCalendarWeekColumnRatio),
            std::round(Style::fontSizeCaption * scale * kCalendarWeekColumnMinFontScale)
        )
      : 0.0F;
  const float dayGridWidth = std::max(0.0F, innerWidth - weekColumnWidth - weekLaneOverhead);
  const float dayColumnWidth = std::max(0.0F, (dayGridWidth - kCalendarGridGap * scale * 6.0F) / 7.0F);
  // Reserve a fixed strip under each day number for event indicator dots so all cells stay aligned.
  const float dotDiameter = std::round(4.0F * scale);
  const float dotGap = std::round(2.0F * scale);
  const float dotStripHeight = dotDiameter;
  const float buttonBudget = std::max(0.0F, dayCellHeight - dotStripHeight - dotGap);
  const float dayButtonSize = std::floor(std::min({buttonBudget, dayColumnWidth, kCalendarDayButtonSizeMax * scale}));

  if (m_header != nullptr) {
    m_header->setSize(innerWidth, headerHeight);
  }
  if (m_dateHero != nullptr) {
    m_dateHero->setSize(dateHeroWidth, headerHeight);
  }
  if (m_weekdayLabel != nullptr) {
    m_weekdayLabel->setMaxWidth(dateHeroWidth);
  }
  m_monthLabel->setMaxWidth(std::max(60.0F, dateHeroWidth - 60.0F * scale));
  updateDateHeroState();

  calendar_view::rebuildMonth({
      .grid = *m_grid,
      .monthLabel = *m_monthLabel,
      .yearLabel = m_yearLabel,
      .snapshot = m_calendar != nullptr ? &m_calendar->snapshot() : nullptr,
      .selected = {.year = m_selectedYear, .month = m_selectedMonth, .day = m_selectedDay},
      .monthOffset = m_monthOffset,
      .showWeekNumbers = m_showWeekNumbers,
      .scale = scale,
      .layout =
          {
              .width = innerWidth,
              .weekdayHeight = weekdayHeight,
              .dayCellHeight = dayCellHeight,
              .dayButtonSize = dayButtonSize,
              .gap = kCalendarGridGap * scale,
              .dotDiameter = dotDiameter,
              .dotGap = dotGap,
              .weekColumnWidth = weekColumnWidth,
              .weekLaneInset = weekLaneInset,
              .weekDividerWidth = weekDividerWidth,
              .weekDaysGap = m_showWeekNumbers ? kCalendarGridGap * scale : 0.0F,
              .weekdayFontSize = kCalendarWeekdayFontSize * scale,
              .dayFontSize = kCalendarDayFontSize * scale,
              .showWeekdayHairline = true,
          },
      .onDateSelected =
          [this](calendar_view::Date date, int monthShift) {
            m_selectedYear = date.year;
            m_selectedMonth = date.month;
            m_selectedDay = date.day;
            m_eventsDirty = true;
            if (monthShift != 0) {
              changeMonthBy(monthShift);
            } else {
              PanelManager::instance().refresh();
            }
          },
      .onDateRightClicked =
          [](calendar_view::Date) {
            if (desktop_entry_launch::launchDefaultForMimeType("text/calendar")) {
              PanelManager::instance().closePanel();
            }
          },
  });

  if (m_gridViewport != nullptr) {
    m_gridViewport->setSize(innerWidth, m_grid->height());
  }
  rebuildEventList(scale);
}

void CalendarTab::rebuildEventList(float scale) {
  if (m_eventsScroll == nullptr || m_config == nullptr) {
    return;
  }
  const auto& calendarConfig = m_config->config().calendar;
  const auto& tabConfig = m_config->config().controlCenter.calendarTab;
  calendar_view::rebuildEventList({
      .scroll = *m_eventsScroll,
      .title = m_eventsTitle,
      .snapshot = m_calendar != nullptr ? &m_calendar->snapshot() : nullptr,
      .selected = {.year = m_selectedYear, .month = m_selectedMonth, .day = m_selectedDay},
      .scale = scale,
      .showEventsLocation = m_showEventsLocation,
      .dateFormat = calendarConfig.eventDateFormat,
      .timeFormat = calendarConfig.eventTimeFormat,
      .state = &m_eventListState,
      .platform = m_platform,
      .hidePastEvents = tabConfig.hidePastEvents,
      .pastEventsThresholdMinutes = tabConfig.pastEventsThresholdMinutes,
      .onToggleHiddenPast =
          [this] {
            m_eventsDirty = true;
            PanelManager::instance().refresh();
          },
      .requestRedraw = [] { PanelManager::instance().requestRedraw(); },
  });
}

void CalendarTab::toggleEventsCard() {
  m_showEventsCard = !m_showEventsCard;
  if (m_config != nullptr) {
    m_config->setOverride({"control_center", "calendar", "show_events_card"}, m_showEventsCard);
  }
  if (m_toggleEventsCardButton != nullptr) {
    m_toggleEventsCardButton->setGlyph(m_showEventsCard ? "calendar-event" : "calendar-off");
    m_toggleEventsCardButton->setSelected(m_showEventsCard);
  }
  if (m_eventsCard != nullptr) {
    m_eventsCard->setVisible(m_showEventsCard);
    m_eventsCard->setParticipatesInLayout(m_showEventsCard);
  }
}
