#include "shell/desktop/widgets/desktop_volume_widget.h"

#include "config/config_service.h"
#include "config/config_types.h"
#include "core/ui_phase.h"
#include "i18n/i18n.h"
#include "pipewire/audio_glyphs.h"
#include "pipewire/pipewire_service.h"
#include "render/core/renderer.h"
#include "render/scene/input_area.h"
#include "render/scene/node.h"
#include "shell/panel/panel_surface_style.h"
#include "ui/builders.h"
#include "ui/controls/box.h"
#include "ui/style.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <linux/input-event-codes.h>
#include <memory>
#include <utility>

namespace {

  constexpr float kBaseWidth = 240.0F;
  constexpr float kBaseHeight = 104.0F;
  constexpr float kHeaderGap = 10.0F;
  constexpr float kShadowAlpha = 0.45F;
  constexpr float kShadowOffset = 1.0F;
  constexpr float kTrackAlphaScale = 0.24F;
  constexpr float kPillPadH = 9.0F;
  constexpr float kPillPadV = 3.0F;
  constexpr float kMinSliderHeight = 32.0F;
  constexpr float kMaxSliderHeight = 46.0F;

  float percentFontSize(float layoutScale) { return Style::fontSizeTitle * 1.05F * layoutScale; }
  float statusFontSize(float layoutScale) { return Style::fontSizeCaption * layoutScale; }
  float deviceFontSize(float layoutScale) { return Style::fontSizeCaption * 0.92F * layoutScale; }

} // namespace

DesktopVolumeWidget::DesktopVolumeWidget(PipeWireService* audio, Options options)
    : m_audio(audio), m_config(options.config), m_glyphOverride(std::move(options.glyph)),
      m_fillColor(options.fillColor), m_trackColor(options.trackColor), m_input(options.input),
      m_showDevice(options.showDevice), m_shadow(options.shadow),
      m_scrollStep(std::clamp(static_cast<float>(options.scrollStepPercent) / 100.0F, 0.01F, 0.25F)) {}

void DesktopVolumeWidget::create() {
  auto area = ui::inputArea({});
  // Whole card: scroll only. Mute is on the glyph hit target below.
  area->setAcceptedButtons(0);
  area->setOnAxis([this](const InputArea::PointerData& data) {
    const auto* node = currentNode();
    if (node == nullptr) {
      return;
    }
    const float steps = data.scrollSteps();
    if (steps == 0.0F) {
      return;
    }
    const float newValue = std::clamp(node->volume - steps * m_scrollStep, 0.0F, maxVolume());
    if (m_input) {
      m_audio->setSourceVolume(node->id, newValue);
    } else {
      m_audio->setSinkVolume(node->id, newValue);
    }
  });

  area->addChild(
      ui::label({
          .out = &m_percentLabel,
          .fontSize = percentFontSize(contentScale()),
          .fontWeight = FontWeight::Bold,
          .fontFeatures = "tnum",
          .color = m_fillColor,
          .textAlign = TextAlign::Start,
      })
  );
  area->addChild(
      ui::label({
          .out = &m_statusLabel,
          .fontSize = statusFontSize(contentScale()),
          .fontWeight = FontWeight::Medium,
          .color = colorSpecFromRole(ColorRole::OnSurfaceVariant),
          .textAlign = TextAlign::Start,
      })
  );

  // Subtle glass device-name pill badge in header
  auto devicePill = ui::box({
      .out = &m_devicePill,
      .fill = shell::panel_surface::specularRimColor(0.08F),
      .border = shell::panel_surface::specularRimColor(0.16F),
      .borderWidth = 1.0F,
      .visible = m_showDevice,
      .configure = [](Box& box) { box.setSkipGlass(true); },
  });
  devicePill->addChild(
      ui::label({
          .out = &m_deviceLabel,
          .fontSize = deviceFontSize(contentScale()),
          .fontWeight = FontWeight::Medium,
          .color = colorSpecFromRole(ColorRole::OnSurface),
          .maxLines = 1,
          .textAlign = TextAlign::Start,
          .ellipsize = TextEllipsize::End,
          .visible = m_showDevice,
      })
  );
  area->addChild(std::move(devicePill));

  // Thick macOS/iOS 26 Liquid Glass pill slider
  auto sliderHit = ui::inputArea({});
  sliderHit->setAcceptedButtons(InputArea::buttonMask({BTN_LEFT}));
  sliderHit->setOnPress([this](const InputArea::PointerData& data) {
    if (data.button != BTN_LEFT) {
      return;
    }
    m_dragging = data.pressed;
    if (data.pressed) {
      setVolumeFromLocalX(data.localX);
    }
  });
  sliderHit->setOnMotion([this](const InputArea::PointerData& data) {
    if (m_dragging) {
      setVolumeFromLocalX(data.localX);
    }
  });
  sliderHit->setOnCancel([this] { m_dragging = false; });

  auto sliderTrack = ui::box({
      .out = &m_sliderTrack,
      .border = shell::panel_surface::specularRimColor(0.18F),
      .borderWidth = 1.0F,
      .configure = [](Box& box) { box.setSkipGlass(true); },
  });
  sliderHit->addChild(std::move(sliderTrack));

  auto sliderFill = ui::box({
      .out = &m_sliderFill,
      .border = shell::panel_surface::specularRimColor(0.26F),
      .borderWidth = 1.0F,
      .configure = [](Box& box) { box.setSkipGlass(true); },
  });
  sliderHit->addChild(std::move(sliderFill));

  // Speaker/mic icon inside the filled track (click toggles mute)
  auto glyphHit = ui::inputArea({});
  glyphHit->setAcceptedButtons(InputArea::buttonMask({BTN_LEFT}));
  glyphHit->setOnClick([this](const InputArea::PointerData& data) {
    if (data.button != BTN_LEFT) {
      return;
    }
    const auto* node = currentNode();
    if (node == nullptr) {
      return;
    }
    if (m_input) {
      m_audio->setSourceMuted(node->id, !node->muted);
    } else {
      m_audio->setSinkMuted(node->id, !node->muted);
    }
  });
  glyphHit->addChild(
      ui::glyph({
          .out = &m_sliderGlyph,
          .glyph = "volume-high",
          .color = colorSpecFromRole(ColorRole::OnPrimary),
      })
  );
  m_glyphHit = static_cast<InputArea*>(sliderHit->addChild(std::move(glyphHit)));
  m_sliderHit = static_cast<InputArea*>(area->addChild(std::move(sliderHit)));

  m_area = area.get();
  setRoot(std::move(area));
  applyColors();
  applyShadow();
}

void DesktopVolumeWidget::layout(Renderer& renderer) {
  // Boxed tiles fill the box directly. Aspect-fit letterboxing leaves a sharp inner content
  // rect inside the rounded background and looks broken when the user resizes freely.
  if (boxInnerWidth() <= 0.0F || boxInnerHeight() <= 0.0F) {
    DesktopWidget::layout(renderer);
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
}

bool DesktopVolumeWidget::applySetting(
    const std::string& key, const WidgetSettingValue& value,
    const std::unordered_map<std::string, WidgetSettingValue>& /*allSettings*/, Renderer& renderer
) {
  if (key == "glyph") {
    if (const auto* v = std::get_if<std::string>(&value)) {
      m_glyphOverride = *v;
      syncState(renderer, true);
      return true;
    }
    return false;
  }
  if (key == "fill_color") {
    if (const auto* v = std::get_if<std::string>(&value)) {
      m_fillColor = colorSpecFromConfigString(*v, key);
      applyColors();
      applyShadow();
      requestRedraw();
      return true;
    }
    return false;
  }
  if (key == "track_color") {
    if (const auto* v = std::get_if<std::string>(&value)) {
      m_trackColor = colorSpecFromConfigString(*v, key);
      applyColors();
      requestRedraw();
      return true;
    }
    return false;
  }
  if (key == "device") {
    if (const auto* v = std::get_if<std::string>(&value)) {
      const bool input = *v == "input";
      if (input != m_input) {
        m_input = input;
        syncState(renderer, true);
      }
      return true;
    }
    return false;
  }
  if (key == "show_device") {
    if (const auto* v = std::get_if<bool>(&value)) {
      m_showDevice = *v;
      if (m_devicePill != nullptr) {
        m_devicePill->setVisible(m_showDevice);
      }
      if (m_deviceLabel != nullptr) {
        m_deviceLabel->setVisible(m_showDevice);
      }
      requestLayout();
      return true;
    }
    return false;
  }
  if (key == "shadow") {
    if (const auto* v = std::get_if<bool>(&value)) {
      m_shadow = *v;
      applyShadow();
      requestRedraw();
      return true;
    }
    return false;
  }
  return DesktopWidget::applySetting(key, value, {}, renderer);
}

void DesktopVolumeWidget::onFontFamilyChanged(const std::string& family, Renderer& /*renderer*/) {
  if (m_percentLabel != nullptr) {
    m_percentLabel->setFontFamily(family);
  }
  if (m_statusLabel != nullptr) {
    m_statusLabel->setFontFamily(family);
  }
  if (m_deviceLabel != nullptr) {
    m_deviceLabel->setFontFamily(family);
  }
}

void DesktopVolumeWidget::doUpdate(Renderer& renderer) { syncState(renderer, false); }

void DesktopVolumeWidget::doLayout(Renderer& renderer) {
  if (root() == nullptr
      || m_percentLabel == nullptr
      || m_statusLabel == nullptr
      || m_devicePill == nullptr
      || m_deviceLabel == nullptr
      || m_sliderHit == nullptr
      || m_sliderTrack == nullptr
      || m_sliderFill == nullptr
      || m_glyphHit == nullptr
      || m_sliderGlyph == nullptr) {
    return;
  }

  syncState(renderer, false);

  const float innerW = boxInnerWidth();
  const float innerH = boxInnerHeight();
  const bool boxed = innerW > 0.0F && innerH > 0.0F;
  const float width = boxed ? innerW : kBaseWidth * contentScale();
  const float height = boxed ? innerH : kBaseHeight * contentScale();
  // Keep content clear of the outer rounded clip (padding alone is not enough near corners).
  const float edgeInset = boxed ? std::round(std::max({6.0F, height * 0.07F, backgroundRadius() * 0.30F})) : 0.0F;
  const float layoutW = std::max(1.0F, width - 2.0F * edgeInset);
  const float layoutH = std::max(1.0F, height - 2.0F * edgeInset);
  const float layoutScale = std::max(0.05F, layoutH / kBaseHeight);
  const float headerGap = std::round(kHeaderGap * layoutScale);
  const float pillPadH = std::round(kPillPadH * layoutScale);
  const float pillPadV = std::round(kPillPadV * layoutScale);
  const float borderW = std::max(1.0F, std::round(layoutScale));

  // Measure left header: bold tabular percentage + subtle status label
  m_percentLabel->setFontSize(percentFontSize(layoutScale));
  m_percentLabel->setMaxWidth(layoutW);
  m_percentLabel->measure(renderer);

  m_statusLabel->setFontSize(statusFontSize(layoutScale));
  m_statusLabel->setMaxWidth(layoutW);
  m_statusLabel->measure(renderer);

  const float leftGap = std::round(Style::spaceXs * layoutScale);
  const float leftHeaderW = m_percentLabel->width() + leftGap + m_statusLabel->width();
  float headerH = std::max(m_percentLabel->height(), m_statusLabel->height());

  // Measure subtle glass device-name pill badge on right of header
  const bool showDevice = m_showDevice && !m_lastDeviceText.empty();
  const float availPillW = std::max(0.0F, layoutW - leftHeaderW - headerGap);
  const bool fitsDevicePill = showDevice && availPillW > 2.0F * pillPadH + 20.0F * layoutScale;
  m_devicePill->setVisible(fitsDevicePill);
  m_deviceLabel->setVisible(fitsDevicePill);

  float pillW = 0.0F;
  float pillH = 0.0F;
  if (fitsDevicePill) {
    m_deviceLabel->setFontSize(deviceFontSize(layoutScale));
    m_deviceLabel->setMaxWidth(std::max(1.0F, availPillW - 2.0F * pillPadH));
    m_deviceLabel->setMaxLines(1);
    m_deviceLabel->measure(renderer);
    pillW = std::min(availPillW, m_deviceLabel->width() + 2.0F * pillPadH);
    pillH = m_deviceLabel->height() + 2.0F * pillPadV;
    headerH = std::max(headerH, pillH);
  }

  // Thick macOS/iOS 26 Liquid Glass pill slider geometry
  const float sliderH = std::clamp(
      std::round(layoutH * 0.44F), std::round(kMinSliderHeight * layoutScale), std::round(kMaxSliderHeight * layoutScale)
  );
  const float sliderW = layoutW;
  const float sliderRadius = sliderH * 0.5F;
  m_sliderWidth = sliderW;
  m_sliderHeight = sliderH;

  const float contentH = headerH + headerGap + sliderH;
  const float topY = edgeInset + std::max(0.0F, std::round((layoutH - contentH) * 0.5F));

  // Place header row
  m_percentLabel->setPosition(edgeInset, topY + std::round((headerH - m_percentLabel->height()) * 0.5F));
  m_statusLabel->setPosition(
      edgeInset + m_percentLabel->width() + leftGap,
      topY + std::round((headerH - m_statusLabel->height()) * 0.5F)
  );

  if (fitsDevicePill) {
    const float pillX = edgeInset + layoutW - pillW;
    const float pillY = topY + std::round((headerH - pillH) * 0.5F);
    m_devicePill->setPosition(pillX, pillY);
    m_devicePill->setSize(pillW, pillH);
    m_devicePill->setRadius(pillH * 0.5F);
    m_devicePill->setBorder(shell::panel_surface::specularRimColor(0.16F), borderW);
    m_deviceLabel->setPosition(pillPadH, std::round((pillH - m_deviceLabel->height()) * 0.5F));
  }

  // Place thick pill slider
  const float sliderY = topY + headerH + headerGap;
  m_sliderHit->setPosition(edgeInset, sliderY);
  m_sliderHit->setFrameSize(sliderW, sliderH);

  m_sliderTrack->setPosition(0.0F, 0.0F);
  m_sliderTrack->setSize(sliderW, sliderH);
  m_sliderTrack->setRadius(sliderRadius);
  m_sliderTrack->setBorder(shell::panel_surface::specularRimColor(0.18F), borderW);

  m_sliderFill->setPosition(0.0F, 0.0F);
  m_sliderFill->setBorder(shell::panel_surface::specularRimColor(0.26F), borderW);

  // Speaker/mic icon centered inside the left cap of the pill track
  const float glyphSize = std::round(sliderH * 0.48F);
  m_sliderGlyph->setGlyphSize(glyphSize);
  m_sliderGlyph->setSize(glyphSize, glyphSize);
  m_sliderGlyph->measure(renderer);

  m_glyphHit->setPosition(0.0F, 0.0F);
  m_glyphHit->setFrameSize(sliderH, sliderH);
  m_sliderGlyph->setPosition(
      std::round((sliderH - glyphSize) * 0.5F),
      std::round((sliderH - glyphSize) * 0.5F)
  );

  updateFillClip();

  root()->setSize(width, height);
  if (m_area != nullptr) {
    m_area->setFrameSize(width, height);
  }

  applyColors();
  applyShadow();
}

void DesktopVolumeWidget::syncState(Renderer& renderer, bool forceLayout) {
  float volume = 0.0F;
  bool muted = false;
  std::string deviceName;

  if (const auto* node = currentNode(); node != nullptr) {
    volume = node->volume;
    muted = node->muted;
    deviceName = audioDeviceLabel(*node);
  }

  const float displayVolume = muted ? 0.0F : std::clamp(volume, 0.0F, 1.0F);
  const int percent = static_cast<int>(std::round(std::max(0.0F, volume) * 100.0F));
  const std::string percentText = std::format("{}%", percent);
  const std::string statusText = muted
      ? i18n::tr("desktop-widgets.volume.muted")
      : i18n::tr(m_input ? "desktop-widgets.volume.mic" : "desktop-widgets.volume.volume");
  const std::string glyphName = resolveGlyphName(volume, muted);

  bool changed = forceLayout;
  if (percentText != m_lastPercentText) {
    m_lastPercentText = percentText;
    if (m_percentLabel != nullptr) {
      m_percentLabel->setText(m_lastPercentText);
    }
    changed = true;
  }
  if (statusText != m_lastStatusText) {
    m_lastStatusText = statusText;
    if (m_statusLabel != nullptr) {
      m_statusLabel->setText(m_lastStatusText);
    }
    changed = true;
  }
  if (deviceName != m_lastDeviceText) {
    m_lastDeviceText = std::move(deviceName);
    if (m_deviceLabel != nullptr) {
      m_deviceLabel->setText(m_lastDeviceText);
    }
    changed = true;
  }
  if (glyphName != m_lastGlyphName) {
    m_lastGlyphName = glyphName;
    if (m_sliderGlyph != nullptr) {
      m_sliderGlyph->setGlyph(m_lastGlyphName);
    }
    changed = true;
  }

  const bool mutedChanged = muted != m_lastMuted;
  m_lastMuted = muted;
  if (std::abs(displayVolume - m_fillProgress) > 0.0005F || mutedChanged) {
    m_fillProgress = displayVolume;
    updateFillClip();
    applyColors();
    requestRedraw();
  }

  if (changed && !forceLayout && !isLayingOut()) {
    requestLayout();
  }

  (void)renderer;
}

void DesktopVolumeWidget::setVolumeFromLocalX(float localX) {
  const auto* node = currentNode();
  if (node == nullptr || m_sliderWidth <= 0.0F) {
    return;
  }
  const float ratio = std::clamp(localX / m_sliderWidth, 0.0F, 1.0F);
  const float newValue = ratio * maxVolume();
  if (m_input) {
    if (node->muted && newValue > 0.0F) {
      m_audio->setSourceMuted(node->id, false);
    }
    m_audio->setSourceVolume(node->id, newValue);
  } else {
    if (node->muted && newValue > 0.0F) {
      m_audio->setSinkMuted(node->id, false);
    }
    m_audio->setSinkVolume(node->id, newValue);
  }
}

void DesktopVolumeWidget::updateFillClip() {
  if (m_sliderFill == nullptr || m_sliderWidth <= 0.0F || m_sliderHeight <= 0.0F) {
    return;
  }
  const float progress = std::clamp(m_fillProgress, 0.0F, 1.0F);
  if (progress <= 0.001F || m_lastMuted) {
    m_sliderFill->setVisible(false);
    return;
  }
  m_sliderFill->setVisible(true);
  // Keep at least a circular left cap so the speaker/mic icon sits inside the filled pill.
  const float fillW = std::clamp(
      m_sliderHeight + (m_sliderWidth - m_sliderHeight) * progress,
      m_sliderHeight,
      m_sliderWidth
  );
  m_sliderFill->setSize(fillW, m_sliderHeight);
  m_sliderFill->setRadius(m_sliderHeight * 0.5F);
}

void DesktopVolumeWidget::applyColors() {
  if (m_percentLabel != nullptr) {
    m_percentLabel->setColor(m_lastMuted ? colorSpecFromRole(ColorRole::OnSurfaceVariant) : m_fillColor);
  }
  if (m_statusLabel != nullptr) {
    m_statusLabel->setColor(colorSpecFromRole(ColorRole::OnSurfaceVariant));
  }
  if (m_deviceLabel != nullptr) {
    m_deviceLabel->setColor(colorSpecFromRole(ColorRole::OnSurface));
  }
  if (m_devicePill != nullptr) {
    m_devicePill->setFill(shell::panel_surface::specularRimColor(0.08F));
  }
  if (m_sliderTrack != nullptr) {
    ColorSpec track = m_trackColor;
    track.alpha *= kTrackAlphaScale;
    m_sliderTrack->setFill(track);
  }
  if (m_sliderFill != nullptr) {
    m_sliderFill->setFill(scaleAlpha(m_fillColor, 0.90F));
  }
  if (m_sliderGlyph != nullptr) {
    const bool overFill = !m_lastMuted && m_fillProgress > 0.001F;
    m_sliderGlyph->setColor(
        overFill ? colorSpecFromRole(ColorRole::OnPrimary) : colorSpecFromRole(ColorRole::OnSurfaceVariant)
    );
  }
}

void DesktopVolumeWidget::applyShadow() {
  const ColorSpec shadowColor = colorSpecFromRole(ColorRole::Shadow, kShadowAlpha);
  const auto applyLabel = [&](Label* label) {
    if (label == nullptr) {
      return;
    }
    if (m_shadow) {
      label->setShadow(shadowColor, kShadowOffset, kShadowOffset);
    } else {
      label->clearShadow();
    }
  };
  applyLabel(m_percentLabel);
  applyLabel(m_statusLabel);
  applyLabel(m_deviceLabel);

  if (m_sliderGlyph != nullptr) {
    m_sliderGlyph->clearShadow();
  }
}

std::string DesktopVolumeWidget::resolveGlyphName(float volume, bool muted) const {
  if (!m_glyphOverride.empty()) {
    return m_glyphOverride;
  }
  return audioVolumeGlyph(volume, muted, m_input);
}

const AudioNode* DesktopVolumeWidget::currentNode() const noexcept {
  if (m_audio == nullptr) {
    return nullptr;
  }
  return m_input ? m_audio->defaultSource() : m_audio->defaultSink();
}

float DesktopVolumeWidget::maxVolume() const {
  if (m_config != nullptr) {
    return maxAudioVolume(m_config->config().audio);
  }
  return 1.0F;
}
