#include "shell/desktop/widgets/desktop_media_player_widget.h"

#include "core/ui_phase.h"
#include "dbus/mpris/mpris_art.h"
#include "dbus/mpris/mpris_service.h"
#include "i18n/i18n.h"
#include "net/http_client.h"
#include "pipewire/pipewire_spectrum.h"
#include "render/core/renderer.h"
#include "render/scene/node.h"
#include "shell/panel/panel_surface_style.h"
#include "shell/visuals/audio_visualizer.h"
#include "ui/builders.h"
#include "ui/controls/box.h"
#include "ui/controls/button.h"
#include "ui/controls/image.h"
#include "ui/palette.h"
#include "ui/style.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <format>
#include <string_view>

using namespace mpris;

namespace {

  constexpr float kArtSize = 112.0F;
  constexpr float kArtRadius = 12.0F;
  constexpr float kControlSize = 34.0F;
  constexpr float kPlayPauseSize = 40.0F;
  constexpr float kSpacing = 10.0F;
  constexpr float kBadgePadH = 7.0F;
  constexpr float kBadgePadV = 2.0F;
  constexpr float kBadgeGap = 4.0F;
  constexpr float kBadgeTextAlpha = 0.78F;
  constexpr float kArtistAlpha = 0.70F;
  constexpr float kProgressHeight = 4.5F;
  constexpr float kProgressGap = 7.0F;
  constexpr float kBoxedHorizontalBreakpoint = 1.15F;
  constexpr int kMaxBackgroundBlurRadius = 96;
  constexpr int kMinBackgroundArtDecodeSize = 384;
  constexpr int kMaxArtworkDecodeSize = 1536;
  constexpr int kMaxBackgroundArtDecodeSize = 768;
  constexpr int kVisualizerBands = 16;
  constexpr float kVisualizerHeight = 24.0F;
  constexpr float kVisualizerAlpha = 0.5F;

  int quantizeDecodeSize(float size, int minimum, int maximum) {
    constexpr int kStep = 64;
    const int rounded = static_cast<int>(std::ceil(std::max(1.0F, size) / static_cast<float>(kStep))) * kStep;
    return std::clamp(rounded, minimum, maximum);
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

  std::string badgeMarkup(std::string_view text) {
    return std::format("<span letter_spacing=\"1200\">{}</span>", escapePangoMarkup(toUpperAscii(text)));
  }

} // namespace

namespace {

  constexpr float kShadowAlpha = 0.30F;
  constexpr float kShadowOffset = 1.0F;

  Button::ButtonPalette glassPillControlPalette(const ColorSpec& labelColor) {
    return Button::ButtonPalette{
        .borderWidth = 1.0F,
        .normal =
            {
                .bg = shell::panel_surface::specularRimColor(0.08F),
                .border = shell::panel_surface::specularRimColor(0.16F),
                .label = labelColor,
            },
        .hover =
            {
                .bg = shell::panel_surface::specularRimColor(0.18F),
                .border = shell::panel_surface::specularRimColor(0.34F),
                .label = labelColor,
            },
        .pressed =
            {
                .bg = shell::panel_surface::specularRimColor(0.24F),
                .border = shell::panel_surface::specularRimColor(0.40F),
                .label = labelColor,
            },
        .disabled =
            {
                .bg = shell::panel_surface::specularRimColor(0.04F),
                .border = shell::panel_surface::specularRimColor(0.08F),
                .label = scaleAlpha(labelColor, Style::disabledAlpha),
            },
    };
  }

  Button::ButtonPalette glassPlayPausePalette(const ColorSpec& labelColor) {
    return Button::ButtonPalette{
        .borderWidth = 1.0F,
        .normal =
            {
                .bg = shell::panel_surface::specularRimColor(0.16F),
                .border = shell::panel_surface::specularRimColor(0.26F),
                .label = labelColor,
            },
        .hover =
            {
                .bg = shell::panel_surface::specularRimColor(0.28F),
                .border = shell::panel_surface::specularRimColor(0.46F),
                .label = labelColor,
            },
        .pressed =
            {
                .bg = shell::panel_surface::specularRimColor(0.34F),
                .border = shell::panel_surface::specularRimColor(0.52F),
                .label = labelColor,
            },
        .disabled =
            {
                .bg = shell::panel_surface::specularRimColor(0.06F),
                .border = shell::panel_surface::specularRimColor(0.10F),
                .label = scaleAlpha(labelColor, Style::disabledAlpha),
            },
    };
  }

} // namespace

DesktopMediaPlayerWidget::DesktopMediaPlayerWidget(
    MprisService* mpris, HttpClient* httpClient, PipeWireSpectrum* spectrum, Options options
)
    : m_mpris(mpris), m_httpClient(httpClient), m_spectrum(spectrum), m_vertical(options.vertical),
      m_color(options.color), m_shadow(options.shadow), m_hideWhenNoMedia(options.hideWhenNoMedia),
      m_albumArtBackground(options.albumArtBackground),
      m_albumArtBlur(std::clamp(options.albumArtBlur, 0, kMaxBackgroundBlurRadius)),
      m_audioVisualizerEnabled(options.audioVisualizer) {}

DesktopMediaPlayerWidget::~DesktopMediaPlayerWidget() {
  if (m_spectrum != nullptr && m_spectrumListenerId != 0) {
    m_spectrum->removeChangeListener(m_spectrumListenerId);
  }
  m_aliveGuard.reset();
}

void DesktopMediaPlayerWidget::create() {
  auto rootNode = ui::node({});
  rootNode->setZIndex(2);

  auto artwork = ui::image({
      .out = &m_artwork,
      .fit = ImageFit::Cover,
      .radius = kArtRadius * contentScale(),
      .configure = [](Image& image) { image.setBorder(shell::panel_surface::specularRimColor(0.22F), 1.0F); },
  });
  rootNode->addChild(std::move(artwork));

  auto sourceBadgeBg = ui::box({
      .out = &m_sourceBadgeBg,
      .fill = shell::panel_surface::specularRimColor(0.08F),
      .border = shell::panel_surface::specularRimColor(0.16F),
      .borderWidth = 1.0F,
      .visible = false,
      .configure = [](Box& box) { box.setSkipGlass(true); },
  });
  rootNode->addChild(std::move(sourceBadgeBg));

  auto sourceBadgeLabel = ui::label({
      .out = &m_sourceBadgeLabel,
      .fontWeight = FontWeight::SemiBold,
      .color = scaleAlpha(m_color, kBadgeTextAlpha),
      .maxLines = 1,
      .visible = false,
  });
  m_sourceBadgeLabel->setUseMarkup(true);
  rootNode->addChild(std::move(sourceBadgeLabel));

  auto title = ui::label({
      .out = &m_title,
      .fontWeight = FontWeight::SemiBold,
      .color = m_color,
      .maxLines = 1,
  });
  rootNode->addChild(std::move(title));

  auto artist = ui::label({
      .out = &m_artist,
      .fontWeight = FontWeight::Normal,
      .color = scaleAlpha(m_color, kArtistAlpha),
      .maxLines = 1,
  });
  rootNode->addChild(std::move(artist));

  auto progressTrack = ui::box({
      .out = &m_progressTrack,
      .fill = shell::panel_surface::specularRimColor(0.11F),
      .border = shell::panel_surface::specularRimColor(0.16F),
      .borderWidth = 1.0F,
      .visible = false,
      .configure = [](Box& box) { box.setSkipGlass(true); },
  });
  rootNode->addChild(std::move(progressTrack));

  auto progressFill = ui::box({
      .out = &m_progressFill,
      .fill = scaleAlpha(m_color, 0.90F),
      .visible = false,
      .configure = [](Box& box) { box.setSkipGlass(true); },
  });
  rootNode->addChild(std::move(progressFill));

  auto controls = ui::row(
      {
          .out = &m_controls,
          .align = FlexAlign::Center,
          .justify = FlexJustify::Center,
      },
      ui::button({
          .out = &m_prev,
          .glyph = "media-prev",
          .variant = ButtonVariant::Ghost,
          .onClick =
              [this] {
                if (m_mpris != nullptr) {
                  m_mpris->previousActive();
                  requestRedraw();
                }
              },
      }),
      ui::button({
          .out = &m_playPause,
          .glyph = "media-play",
          .variant = ButtonVariant::Ghost,
          .onClick =
              [this] {
                if (m_mpris != nullptr) {
                  m_mpris->playPauseActive();
                  requestRedraw();
                }
              },
      }),
      ui::button({
          .out = &m_next,
          .glyph = "media-next",
          .variant = ButtonVariant::Ghost,
          .onClick = [this] {
            if (m_mpris != nullptr) {
              m_mpris->nextActive();
              requestRedraw();
            }
          },
      })
  );

  rootNode->addChild(std::move(controls));
  setRoot(std::move(rootNode));

  auto backgroundArtwork = ui::image({
      .out = &m_backgroundArtwork,
      .fit = ImageFit::Cover,
      .visible = false,
      .participatesInLayout = false,
      .configure = [this](Image& image) {
        image.setHitTestVisible(false);
        image.setZIndex(0);
        // layoutDecorations shows the blurred backdrop once it has a texture.
        image.setAsyncReadyCallback([this] { requestLayout(); });
      },
  });
  presentationRoot()->addChild(std::move(backgroundArtwork));

  auto visualizer = std::make_unique<AudioVisualizer>();
  visualizer->setOrientation(AudioSpectrumOrientation::Horizontal);
  visualizer->setCentered(false);
  visualizer->setMirrored(false);
  visualizer->setVisible(false);
  visualizer->setParticipatesInLayout(false);
  visualizer->setHitTestVisible(false);
  visualizer->setZIndex(1);
  m_audioVisualizer = visualizer.get();
  presentationRoot()->addChild(std::move(visualizer));

  updateVisualizerColor();
  updateSpectrumSubscription();
  applyShadow();
}

void DesktopMediaPlayerWidget::layout(Renderer& renderer) {
  if (boxInnerWidth() <= 0.0F || boxInnerHeight() <= 0.0F) {
    DesktopWidget::layout(renderer);
    refreshArtworkTextures(renderer);
    layoutDecorations();
    return;
  }

  UiPhaseScope layoutPhase(UiPhase::Layout);
  m_inLayout = true;
  struct InLayoutReset {
    bool& flag;
    ~InLayoutReset() { flag = false; }
  } inLayoutReset{m_inLayout};

  onFontFamilyChanged(m_fontFamily, renderer);
  m_contentScale = m_baseScale;
  doLayout(renderer);
  applyBackground();
  refreshArtworkTextures(renderer);
  layoutDecorations();
}

bool DesktopMediaPlayerWidget::applySetting(
    const std::string& key, const WidgetSettingValue& value,
    const std::unordered_map<std::string, WidgetSettingValue>& allSettings, Renderer& renderer
) {
  if (key == "color") {
    if (const auto* v = std::get_if<std::string>(&value)) {
      m_color = colorSpecFromConfigString(*v, key);
      if (m_sourceBadgeLabel != nullptr) {
        m_sourceBadgeLabel->setColor(scaleAlpha(m_color, kBadgeTextAlpha));
      }
      if (m_title != nullptr) {
        m_title->setColor(m_color);
      }
      if (m_artist != nullptr) {
        m_artist->setColor(scaleAlpha(m_color, kArtistAlpha));
      }
      if (m_progressFill != nullptr) {
        m_progressFill->setFill(scaleAlpha(m_color, 0.90F));
      }
      const auto controlPalette = glassPillControlPalette(m_color);
      if (m_prev != nullptr) {
        m_prev->setCustomPalette(controlPalette);
      }
      if (m_playPause != nullptr) {
        m_playPause->setCustomPalette(glassPlayPausePalette(m_color));
      }
      if (m_next != nullptr) {
        m_next->setCustomPalette(controlPalette);
      }
      updateVisualizerColor();
      return true;
    }
    return false;
  }
  if (key == "shadow") {
    if (const auto* v = std::get_if<bool>(&value)) {
      m_shadow = *v;
      applyShadow();
      return true;
    }
    return false;
  }
  if (key == "hide_when_no_media") {
    if (const auto* v = std::get_if<bool>(&value)) {
      m_hideWhenNoMedia = *v;
      if (applyVisibility()) {
        requestLayout();
      }
      return true;
    }
    return false;
  }
  if (key == "album_art_background") {
    if (const auto* v = std::get_if<bool>(&value)) {
      m_albumArtBackground = *v;
      if (!m_albumArtBackground && m_backgroundArtwork != nullptr) {
        m_backgroundArtwork->clear(renderer);
        m_backgroundArtwork->setVisible(false);
      }
      requestLayout();
      return true;
    }
    return false;
  }
  if (key == "album_art_blur") {
    if (const auto* v = std::get_if<std::int64_t>(&value)) {
      m_albumArtBlur = std::clamp(static_cast<int>(*v), 0, kMaxBackgroundBlurRadius);
      requestLayout();
      return true;
    }
    return false;
  }
  if (key == "audio_visualizer") {
    if (const auto* v = std::get_if<bool>(&value)) {
      m_audioVisualizerEnabled = *v;
      updateSpectrumSubscription();
      if (m_audioVisualizer != nullptr) {
        m_audioVisualizer->setVisible(m_audioVisualizerEnabled && m_spectrum != nullptr);
      }
      if (m_audioVisualizerEnabled) {
        requestFrameTick();
      }
      requestLayout();
      return true;
    }
    return false;
  }
  return DesktopWidget::applySetting(key, value, allSettings, renderer);
}

void DesktopMediaPlayerWidget::onFontFamilyChanged(const std::string& family, Renderer& /*renderer*/) {
  if (m_sourceBadgeLabel != nullptr) {
    m_sourceBadgeLabel->setFontFamily(family);
  }
  if (m_title != nullptr) {
    m_title->setFontFamily(family);
  }
  if (m_artist != nullptr) {
    m_artist->setFontFamily(family);
  }
}

void DesktopMediaPlayerWidget::setEditorPreview(bool enabled) noexcept {
  if (m_editorPreview == enabled) {
    return;
  }
  m_editorPreview = enabled;
  if (root() == nullptr) {
    return;
  }
  if (applyVisibility()) {
    requestLayout();
  } else if (enabled && m_visible) {
    requestRedraw();
  }
}

void DesktopMediaPlayerWidget::doLayout(Renderer& renderer) {
  if (root() == nullptr || m_artwork == nullptr || m_title == nullptr || m_artist == nullptr || m_controls == nullptr) {
    return;
  }

  applyVisibility();
  sync(renderer);

  const float scale = contentScale();
  const float innerWidth = boxInnerWidth();
  const float innerHeight = boxInnerHeight();
  if (innerWidth > 0.0F && innerHeight > 0.0F) {
    layoutBoxed(renderer, innerWidth, innerHeight);
  } else if (m_vertical) {
    layoutVertical(renderer, scale);
  } else {
    layoutHorizontal(renderer, scale);
  }
  applyShadow();
}

void DesktopMediaPlayerWidget::layoutDecorations() {
  Node* card = presentationRoot();
  if (card == nullptr || root() == nullptr) {
    return;
  }

  const float cardWidth = card->width();
  const float cardHeight = card->height();
  if (m_backgroundArtwork != nullptr) {
    const Color surface = withAlpha(colorForRole(ColorRole::Surface), 0.62F);
    m_backgroundArtwork->setPosition(0.0F, 0.0F);
    m_backgroundArtwork->setSize(cardWidth, cardHeight);
    if (backgroundRadius() > 0.0F) {
      m_backgroundArtwork->setRadius(backgroundRadius());
    } else {
      m_backgroundArtwork->setStyleRadius(Style::radiusMd, contentScale());
    }
    m_backgroundArtwork->setScrim(
        ImageScrim{
            .direction = GradientDirection::Horizontal,
            .stops = {{{0.0F, surface}, {0.33F, surface}, {0.67F, surface}, {1.0F, surface}}},
            .enabled = true,
        }
    );
    m_backgroundArtwork->setVisible(m_albumArtBackground && m_backgroundArtwork->hasImage());
  }

  if (m_audioVisualizer == nullptr) {
    return;
  }
  m_audioVisualizer->setPosition(root()->x() + m_visualizerX, root()->y() + m_visualizerY);
  m_audioVisualizer->setSize(std::max(1.0F, m_visualizerWidth), std::max(1.0F, m_visualizerHeight));
  m_audioVisualizer->setVisible(
      m_audioVisualizerEnabled && m_spectrum != nullptr && m_visualizerWidth > 1.0F && m_visualizerHeight > 1.0F
  );
}

void DesktopMediaPlayerWidget::refreshArtworkTextures(Renderer& renderer) {
  if (m_artPath.empty() || m_artwork == nullptr) {
    return;
  }

  const int foregroundTarget =
      quantizeDecodeSize(std::max(m_artwork->width(), m_artwork->height()), 64, kMaxArtworkDecodeSize);
  m_artwork->setSourceFile(
      renderer, m_artPath, {.targetSize = foregroundTarget, .mipmap = true, .centerSquareCrop = true}
  );

  Node* card = presentationRoot();
  if (!m_albumArtBackground || m_backgroundArtwork == nullptr || card == nullptr) {
    return;
  }

  const float cardWidth = card->width();
  const float cardHeight = card->height();
  const int backgroundTarget =
      quantizeDecodeSize(std::max(cardWidth, cardHeight), kMinBackgroundArtDecodeSize, kMaxBackgroundArtDecodeSize);
  m_backgroundArtwork->setSourceFile(
      renderer, m_artPath,
      {.targetSize = backgroundTarget, .mipmap = true, .blurRadius = static_cast<float>(m_albumArtBlur)}
  );
}

void DesktopMediaPlayerWidget::updateProgressFillGeometry() {
  if (m_progressTrack == nullptr || m_progressFill == nullptr) {
    return;
  }
  const bool visible = m_hasProgress && m_progressTrack->width() > 0.0F;
  m_progressTrack->setVisible(visible);
  if (!visible) {
    m_progressFill->setVisible(false);
    return;
  }

  const float trackH = m_progressTrack->height();
  const float fillW = std::round(m_progressTrack->width() * std::clamp(m_progress, 0.0F, 1.0F));
  m_progressFill->setVisible(fillW >= 1.0F);
  m_progressFill->setPosition(m_progressTrack->x(), m_progressTrack->y());
  m_progressFill->setSize(std::max(trackH * 0.5F, fillW), trackH);
  m_progressFill->setRadius(trackH * 0.5F);
}

void DesktopMediaPlayerWidget::layoutVertical(Renderer& renderer, float scale) {
  const float artW = kArtSize * scale;
  const float spacing = kSpacing * scale;
  const float fontSize = Style::fontSizeBody * scale;

  const float artRadius = backgroundRadius() > 0.0F
      ? std::clamp(backgroundRadius() - std::round(m_bgPadding * m_baseScale * 0.5F), 8.0F * scale, artW * 0.22F)
      : std::round(kArtRadius * scale);
  m_artwork->setSize(artW, artW);
  m_artwork->setRadius(std::round(artRadius));
  m_artwork->setBorder(shell::panel_surface::specularRimColor(0.22F), 1.0F);
  m_artwork->setPosition(0.0F, 0.0F);

  float cursorY = artW + spacing;
  const bool showBadge = m_sourceBadgeBg != nullptr && m_sourceBadgeLabel != nullptr && !m_lastSourceName.empty();
  if (showBadge) {
    const float padH = std::round(kBadgePadH * scale);
    const float padV = std::round(kBadgePadV * scale);
    m_sourceBadgeLabel->setFontSize(Style::fontSizeCaption * 0.78F * scale);
    m_sourceBadgeLabel->setMaxWidth(std::max(1.0F, artW - 2.0F * padH));
    m_sourceBadgeLabel->measure(renderer);
    const float badgeW = std::min(artW, std::round(m_sourceBadgeLabel->width() + 2.0F * padH));
    const float badgeH = std::round(m_sourceBadgeLabel->height() + 2.0F * padV);
    m_sourceBadgeBg->setVisible(true);
    m_sourceBadgeLabel->setVisible(true);
    m_sourceBadgeBg->setPosition(0.0F, cursorY);
    m_sourceBadgeBg->setSize(badgeW, badgeH);
    m_sourceBadgeBg->setRadius(badgeH * 0.5F);
    m_sourceBadgeBg->setBorder(shell::panel_surface::specularRimColor(0.16F), 1.0F);
    m_sourceBadgeLabel->setPosition(
        std::round(padH), std::round(cursorY + (badgeH - m_sourceBadgeLabel->height()) * 0.5F)
    );
    cursorY += badgeH + kBadgeGap * scale;
  } else {
    if (m_sourceBadgeBg != nullptr) {
      m_sourceBadgeBg->setVisible(false);
    }
    if (m_sourceBadgeLabel != nullptr) {
      m_sourceBadgeLabel->setVisible(false);
    }
  }

  m_title->setFontSize(fontSize * 1.05F);
  m_title->setMaxWidth(artW);
  m_title->measure(renderer);
  m_title->setPosition(0.0F, cursorY);
  cursorY += m_title->height();

  m_artist->setFontSize(Style::fontSizeCaption * scale);
  m_artist->setMaxWidth(artW);
  m_artist->measure(renderer);
  if (m_artist->visible()) {
    cursorY += spacing * 0.4F;
    m_artist->setPosition(0.0F, cursorY);
    cursorY += m_artist->height();
  }

  if (m_progressTrack != nullptr && m_progressFill != nullptr) {
    if (m_hasProgress) {
      cursorY += kProgressGap * scale;
      const float trackH = std::max(3.0F, std::round(kProgressHeight * scale));
      m_progressTrack->setPosition(0.0F, std::round(cursorY));
      m_progressTrack->setSize(artW, trackH);
      m_progressTrack->setRadius(trackH * 0.5F);
      m_progressTrack->setBorder(shell::panel_surface::specularRimColor(0.16F), 1.0F);
      cursorY += trackH;
    }
    updateProgressFillGeometry();
  }

  layoutButtons(renderer, scale, true);

  const float controlsY = cursorY + spacing;
  m_visualizerX = 0.0F;
  m_visualizerY = controlsY;
  m_visualizerWidth = artW;
  m_visualizerHeight = m_audioVisualizerEnabled && m_spectrum != nullptr ? kVisualizerHeight * scale : 0.0F;
  const float visualizerSpacing = m_visualizerHeight > 0.0F ? spacing : 0.0F;
  const float placedControlsY = controlsY + m_visualizerHeight + visualizerSpacing;
  const float controlsX = std::round((artW - m_controls->width()) * 0.5F);
  m_controls->setPosition(controlsX, placedControlsY);

  root()->setSize(artW, placedControlsY + m_controls->height());
}

void DesktopMediaPlayerWidget::layoutHorizontal(Renderer& renderer, float scale) {
  const float artH = kArtSize * scale;
  const float spacing = kSpacing * scale;
  const float fontSize = Style::fontSizeBody * scale;
  const float textWidth = artH * 1.55F;

  const float artRadius = backgroundRadius() > 0.0F
      ? std::clamp(backgroundRadius() - std::round(m_bgPadding * m_baseScale * 0.5F), 8.0F * scale, artH * 0.22F)
      : std::round(kArtRadius * scale);
  m_artwork->setSize(artH, artH);
  m_artwork->setRadius(std::round(artRadius));
  m_artwork->setBorder(shell::panel_surface::specularRimColor(0.22F), 1.0F);
  m_artwork->setPosition(0.0F, 0.0F);

  const float textX = artH + spacing;
  const float totalWidth = textX + textWidth;

  const bool showBadge = m_sourceBadgeBg != nullptr && m_sourceBadgeLabel != nullptr && !m_lastSourceName.empty();
  float badgeW = 0.0F;
  float badgeH = 0.0F;
  const float padH = std::round(kBadgePadH * scale);
  const float padV = std::round(kBadgePadV * scale);
  if (showBadge) {
    m_sourceBadgeLabel->setFontSize(Style::fontSizeCaption * 0.78F * scale);
    m_sourceBadgeLabel->setMaxWidth(std::max(1.0F, textWidth - 2.0F * padH));
    m_sourceBadgeLabel->measure(renderer);
    badgeW = std::min(textWidth, std::round(m_sourceBadgeLabel->width() + 2.0F * padH));
    badgeH = std::round(m_sourceBadgeLabel->height() + 2.0F * padV);
  }

  m_title->setFontSize(fontSize * 1.05F);
  m_title->setMaxWidth(textWidth);
  m_title->measure(renderer);

  m_artist->setFontSize(Style::fontSizeCaption * scale);
  m_artist->setMaxWidth(textWidth);
  m_artist->measure(renderer);

  layoutButtons(renderer, scale, false);

  const float trackH = m_hasProgress ? std::max(3.0F, std::round(kProgressHeight * scale)) : 0.0F;
  const float progressBlockH = m_hasProgress ? (trackH + kProgressGap * scale) : 0.0F;

  const float badgeBlockH = showBadge ? (badgeH + kBadgeGap * scale) : 0.0F;
  const float titleH = m_title->height();
  const float artistGap = m_artist->visible() ? spacing * 0.35F : 0.0F;
  const float artistH = m_artist->visible() ? m_artist->height() : 0.0F;
  const float controlsH = m_controls->height();
  const float textAreaH = std::max(0.0F, artH - controlsH - progressBlockH - spacing * 0.6F);
  const float textBlockH = badgeBlockH + titleH + artistGap + artistH;
  float textY = std::round(std::max(0.0F, (textAreaH - textBlockH) * 0.5F));

  if (showBadge) {
    m_sourceBadgeBg->setVisible(true);
    m_sourceBadgeLabel->setVisible(true);
    m_sourceBadgeBg->setPosition(textX, textY);
    m_sourceBadgeBg->setSize(badgeW, badgeH);
    m_sourceBadgeBg->setRadius(badgeH * 0.5F);
    m_sourceBadgeBg->setBorder(shell::panel_surface::specularRimColor(0.16F), 1.0F);
    m_sourceBadgeLabel->setPosition(
        std::round(textX + padH), std::round(textY + (badgeH - m_sourceBadgeLabel->height()) * 0.5F)
    );
    textY += badgeBlockH;
  } else {
    if (m_sourceBadgeBg != nullptr) {
      m_sourceBadgeBg->setVisible(false);
    }
    if (m_sourceBadgeLabel != nullptr) {
      m_sourceBadgeLabel->setVisible(false);
    }
  }

  m_title->setPosition(textX, textY);
  m_artist->setPosition(textX, textY + titleH + artistGap);

  const float controlsY = artH - controlsH;
  const float controlsX = totalWidth - m_controls->width();
  m_controls->setPosition(controlsX, controlsY);

  if (m_progressTrack != nullptr && m_progressFill != nullptr) {
    if (m_hasProgress) {
      const float trackY = std::round(controlsY - kProgressGap * scale - trackH);
      m_progressTrack->setPosition(textX, trackY);
      m_progressTrack->setSize(textWidth, trackH);
      m_progressTrack->setRadius(trackH * 0.5F);
      m_progressTrack->setBorder(shell::panel_surface::specularRimColor(0.16F), 1.0F);
    }
    updateProgressFillGeometry();
  }

  m_visualizerX = textX;
  m_visualizerHeight = std::min(kVisualizerHeight * scale, controlsH);
  m_visualizerY = controlsY + (controlsH - m_visualizerHeight) * 0.5F;
  m_visualizerWidth = std::max(0.0F, controlsX - spacing - m_visualizerX);

  root()->setSize(totalWidth, artH);
}

void DesktopMediaPlayerWidget::layoutBoxed(Renderer& renderer, float width, float height) {
  const bool vertical = width / std::max(1.0F, height) < kBoxedHorizontalBreakpoint;

  m_contentScale = m_baseScale;
  if (vertical) {
    layoutVertical(renderer, m_baseScale);
  } else {
    layoutHorizontal(renderer, m_baseScale);
  }

  const float naturalWidth = std::max(1.0F, root()->width());
  const float naturalHeight = std::max(1.0F, root()->height());
  const float fittedScale =
      std::clamp(m_baseScale * std::min(width / naturalWidth, height / naturalHeight), 0.05F, 20.0F);
  m_contentScale = fittedScale;
  if (vertical) {
    layoutVertical(renderer, fittedScale);
  } else {
    layoutHorizontal(renderer, fittedScale);
  }

  const float offsetX = std::round((width - root()->width()) * 0.5F);
  const float offsetY = std::round((height - root()->height()) * 0.5F);
  const auto offsetNode = [offsetX, offsetY](Node* node) {
    if (node != nullptr) {
      node->setPosition(node->x() + offsetX, node->y() + offsetY);
    }
  };
  offsetNode(m_artwork);
  offsetNode(m_sourceBadgeBg);
  offsetNode(m_sourceBadgeLabel);
  offsetNode(m_title);
  offsetNode(m_artist);
  offsetNode(m_progressTrack);
  offsetNode(m_progressFill);
  offsetNode(m_controls);
  m_visualizerX += offsetX;
  m_visualizerY += offsetY;
  root()->setSize(width, height);
}

void DesktopMediaPlayerWidget::layoutButtons(Renderer& renderer, float scale, bool vertical) {
  const float controlBtnSize = kControlSize * scale;
  const float playPauseBtnSize = kPlayPauseSize * scale;
  const float glyphSize = Style::fontSizeBody * scale;
  const float playPauseGlyphSize = Style::fontSizeBody * 1.15F * scale;
  const auto controlPalette = glassPillControlPalette(m_color);
  const auto playPausePalette = glassPlayPausePalette(m_color);

  m_controls->setGap(Style::spaceSm * scale);
  m_controls->setJustify(vertical ? FlexJustify::Center : FlexJustify::End);

  m_prev->setCustomPalette(controlPalette);
  m_prev->setMinWidth(controlBtnSize);
  m_prev->setMinHeight(controlBtnSize);
  m_prev->setGlyphSize(glyphSize);
  m_prev->setPadding(Style::spaceXs * scale, Style::spaceXs * scale);
  m_prev->setRadius(controlBtnSize * 0.5F);

  m_playPause->setCustomPalette(playPausePalette);
  m_playPause->setMinWidth(playPauseBtnSize);
  m_playPause->setMinHeight(playPauseBtnSize);
  m_playPause->setGlyphSize(playPauseGlyphSize);
  m_playPause->setPadding(Style::spaceSm * scale, Style::spaceSm * scale);
  m_playPause->setRadius(playPauseBtnSize * 0.5F);

  m_next->setCustomPalette(controlPalette);
  m_next->setMinWidth(controlBtnSize);
  m_next->setMinHeight(controlBtnSize);
  m_next->setGlyphSize(glyphSize);
  m_next->setPadding(Style::spaceXs * scale, Style::spaceXs * scale);
  m_next->setRadius(controlBtnSize * 0.5F);

  m_controls->layout(renderer);
  m_prev->updateInputArea();
  m_playPause->updateInputArea();
  m_next->updateInputArea();
}

void DesktopMediaPlayerWidget::doUpdate(Renderer& renderer) {
  if (applyVisibility()) {
    requestLayout();
  }
  sync(renderer);
}

bool DesktopMediaPlayerWidget::needsFrameTick() const {
  return m_audioVisualizerEnabled
      && m_audioVisualizer != nullptr
      && m_spectrum != nullptr
      && (m_pendingSpectrumUpdate || !m_audioVisualizer->converged() || !m_spectrum->idle());
}

void DesktopMediaPlayerWidget::onFrameTick(float deltaMs, Renderer& /*renderer*/) {
  if (!m_audioVisualizerEnabled || m_audioVisualizer == nullptr) {
    return;
  }
  syncSpectrum();
  if (m_audioVisualizer->advance(deltaMs, m_spectrum != nullptr && !m_spectrum->idle())) {
    requestRedraw();
  }
}

void DesktopMediaPlayerWidget::syncSpectrum() {
  if (m_audioVisualizer == nullptr || m_spectrum == nullptr || m_spectrumListenerId == 0) {
    return;
  }
  const bool shouldPull = m_pendingSpectrumUpdate || !m_spectrum->idle();
  if (!shouldPull) {
    return;
  }
  m_audioVisualizer->setValues(m_spectrum->values(m_spectrumListenerId));
  m_pendingSpectrumUpdate = false;
}

void DesktopMediaPlayerWidget::updateSpectrumSubscription() {
  if (m_spectrum == nullptr) {
    return;
  }
  if (!m_audioVisualizerEnabled) {
    if (m_spectrumListenerId != 0) {
      m_spectrum->removeChangeListener(m_spectrumListenerId);
      m_spectrumListenerId = 0;
    }
    m_pendingSpectrumUpdate = false;
    if (m_audioVisualizer != nullptr) {
      m_audioVisualizer->setValues({});
    }
    return;
  }
  if (m_spectrumListenerId == 0) {
    m_spectrumListenerId = m_spectrum->addChangeListener(kVisualizerBands, [this] {
      m_pendingSpectrumUpdate = true;
      requestFrameTick();
    });
    m_pendingSpectrumUpdate = true;
  }
}

void DesktopMediaPlayerWidget::updateVisualizerColor() {
  if (m_audioVisualizer == nullptr) {
    return;
  }
  const ColorSpec visualizerColor = scaleAlpha(m_color, kVisualizerAlpha);
  m_audioVisualizer->setGradient(visualizerColor, visualizerColor);
}

void DesktopMediaPlayerWidget::sync(Renderer& renderer) {
  if (m_title == nullptr || m_artist == nullptr || m_playPause == nullptr) {
    return;
  }

  const auto active = m_mpris != nullptr ? m_mpris->activePlayer() : std::nullopt;

  std::string sourceName;
  std::string title;
  std::string artist;
  std::string artUrl;
  std::string playbackStatus;
  bool canGoPrevious = false;
  bool canGoNext = false;
  bool hasProgress = false;
  float progress = 0.0F;

  if (active.has_value()) {
    sourceName = !active->identity.empty() ? active->identity : active->desktopEntry;
    title = active->title;
    artist = joinArtists(active->artists);
    artUrl = effectiveArtUrl(*active);
    playbackStatus = active->playbackStatus;
    canGoPrevious = active->canGoPrevious;
    canGoNext = active->canGoNext;
    if (active->lengthUs > 0) {
      hasProgress = true;
      progress = static_cast<float>(
          std::clamp(static_cast<double>(active->positionUs) / static_cast<double>(active->lengthUs), 0.0, 1.0)
      );
    }
  }

  const bool sourceChanged = sourceName != m_lastSourceName;
  const bool titleChanged = title != m_lastTitle;
  const bool artistChanged = artist != m_lastArtist;
  const bool artChanged = artUrl != m_lastArtUrl;
  const bool statusChanged = playbackStatus != m_lastPlaybackStatus;
  const bool canGoPreviousChanged = canGoPrevious != m_lastCanGoPrevious;
  const bool canGoNextChanged = canGoNext != m_lastCanGoNext;
  const bool hasProgressChanged = hasProgress != m_hasProgress;
  const bool progressChanged = hasProgress && std::abs(progress - m_progress) > 0.002F;
  // A remote art URL without a local path yet keeps syncing until its download lands in the artwork cache.
  const bool artworkPending = m_artPath.empty() && !artUrl.empty();
  if (!sourceChanged
      && !titleChanged
      && !artistChanged
      && !artChanged
      && !statusChanged
      && !canGoPreviousChanged
      && !canGoNextChanged
      && !hasProgressChanged
      && !progressChanged
      && !artworkPending) {
    return;
  }

  m_lastSourceName = sourceName;
  m_lastTitle = title;
  m_lastArtist = artist;
  m_lastArtUrl = artUrl;
  m_lastPlaybackStatus = playbackStatus;
  m_lastCanGoPrevious = canGoPrevious;
  m_lastCanGoNext = canGoNext;
  m_hasProgress = hasProgress;
  m_progress = progress;

  bool artPathChanged = false;
  if (artChanged) {
    const std::string artPath = resolveArtworkSource(
        m_httpClient, m_pendingArtDownloads, m_lastArtUrl, [this] { requestUpdate(); }, m_aliveGuard
    );
    artPathChanged = artPath != m_artPath;
    m_artPath = artPath;
  } else if (m_artPath.empty() && !m_lastArtUrl.empty()) {
    const std::string artPath = cachedArtworkPath(m_lastArtUrl);
    if (!artPath.empty()) {
      m_artPath = artPath;
      artPathChanged = true;
    }
  }

  if (m_sourceBadgeLabel != nullptr && sourceChanged) {
    if (!m_lastSourceName.empty()) {
      m_sourceBadgeLabel->setText(badgeMarkup(m_lastSourceName));
    } else {
      m_sourceBadgeLabel->setText("");
    }
  }

  m_title->setText(m_lastTitle.empty() ? i18n::tr("desktop-widgets.media.nothing-playing") : m_lastTitle);
  m_artist->setText(m_lastArtist);
  m_artist->setVisible(!m_lastArtist.empty());

  m_playPause->setGlyph(m_lastPlaybackStatus == "Playing" ? "media-pause" : "media-play");
  if (m_prev != nullptr) {
    m_prev->setVisible(canGoPrevious);
  }
  if (m_next != nullptr) {
    m_next->setVisible(canGoNext);
  }

  if (artChanged && m_artPath.empty()) {
    if (m_artwork != nullptr) {
      m_artwork->clear(renderer);
    }
    if (m_backgroundArtwork != nullptr) {
      m_backgroundArtwork->clear(renderer);
    }
  }

  if (progressChanged && !hasProgressChanged && !isLayingOut()) {
    updateProgressFillGeometry();
  }

  if (sourceChanged
      || titleChanged
      || artistChanged
      || canGoPreviousChanged
      || canGoNextChanged
      || hasProgressChanged
      || artPathChanged) {
    requestLayout();
  } else {
    requestRedraw();
  }
}

void DesktopMediaPlayerWidget::applyShadow() {
  if (m_title == nullptr || m_artist == nullptr) {
    return;
  }
  if (m_shadow) {
    const float offset = kShadowOffset * contentScale();
    const ColorSpec shadow = colorSpecFromRole(ColorRole::Shadow, kShadowAlpha);
    m_title->setShadow(shadow, offset, offset);
    m_artist->setShadow(shadow, offset, offset);
    if (m_sourceBadgeLabel != nullptr) {
      m_sourceBadgeLabel->setShadow(shadow, offset, offset);
    }
  } else {
    m_title->clearShadow();
    m_artist->clearShadow();
    if (m_sourceBadgeLabel != nullptr) {
      m_sourceBadgeLabel->clearShadow();
    }
  }
}

bool DesktopMediaPlayerWidget::hasActiveMedia() const {
  if (m_mpris == nullptr) {
    return false;
  }
  const auto active = m_mpris->activePlayer();
  return active.has_value() && active->playbackStatus == "Playing";
}

bool DesktopMediaPlayerWidget::shouldBeVisible() const {
  return m_editorPreview || !m_hideWhenNoMedia || hasActiveMedia();
}

bool DesktopMediaPlayerWidget::applyVisibility() {
  if (presentationRoot() == nullptr) {
    return false;
  }
  const bool nextVisible = shouldBeVisible();
  if (!m_visibilityInitialized) {
    m_visibilityInitialized = true;
    m_visible = nextVisible;
    presentationRoot()->setOpacity(m_visible ? 1.0F : 0.0F);
    setVisibilityCollapsed(!m_visible);
    return !m_visible;
  }

  if (m_visible == nextVisible) {
    return false;
  }

  m_visible = nextVisible;
  presentationRoot()->setOpacity(m_visible ? 1.0F : 0.0F);
  setVisibilityCollapsed(!m_visible);
  return true;
}

void DesktopMediaPlayerWidget::setVisibilityCollapsed(bool collapsed) {
  if (Node* node = presentationRoot(); node != nullptr) {
    node->setVisible(!collapsed);
  }
}
