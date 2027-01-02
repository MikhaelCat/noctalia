#!/usr/bin/env bash
# Переключение режимов внешнего HDMI/DP монитора в Niri по Fn+F11 (XF86Display / Mod+P):
# 1-е нажатие: Продолжение экрана (Extend — справа от встроенного экрана, нативное разрешение)
# 2-е нажатие: Зеркальный режим (Mirror — подгон под формат экрана ноутбука и полный охват без обрезки)

set -euo pipefail

RUNTIME_DIR="${XDG_RUNTIME_DIR:-/tmp/noctalia-$(id -u)}"
mkdir -m 0700 -p "$RUNTIME_DIR"
STATE_FILE="$RUNTIME_DIR/niri-display-mode.state"
MIRROR_TITLE="niri-hdmi-mirror"

stop_mirror() {
    pkill -f "wl-mirror.*${MIRROR_TITLE}" 2>/dev/null || pkill -x wl-mirror 2>/dev/null || true
}

OUTPUTS_JSON="$(niri msg -j outputs)"

# Автоопределение встроенного экрана ноутбука (eDP-*, LVDS-*, DSI-*), по умолчанию eDP-1
INTERNAL="$(printf '%s' "$OUTPUTS_JSON" | jq -r '
  [keys[] | select(test("^(eDP|LVDS|DSI)-"))] | .[0] // empty
')"
if [ -z "$INTERNAL" ]; then
    INTERNAL="$(printf '%s' "$OUTPUTS_JSON" | jq -r 'keys[0] // "eDP-1"')"
fi

# Ищем подключённый внешний монитор (приоритет HDMI-*, иначе любой внешний != INTERNAL)
EXTERNAL="$(printf '%s' "$OUTPUTS_JSON" | jq -r --arg int "$INTERNAL" '
  [keys[] | select(. != $int)]
  | (map(select(startswith("HDMI"))) + .)
  | unique
  | .[0] // empty
')"

if [ -z "$EXTERNAL" ]; then
    stop_mirror
    rm -f "$STATE_FILE"
    niri msg output "$INTERNAL" on >/dev/null 2>&1 || true
    notify-send -u low "Дисплеи" "Внешний монитор (HDMI) не подключён"
    exit 0
fi

EXT_ON="$(printf '%s' "$OUTPUTS_JSON" | jq -r --arg k "$EXTERNAL" '.[$k].current_mode != null')"
SAVED_STATE="$(cat "$STATE_FILE" 2>/dev/null || true)"
MIRROR_RUNNING=false
if pgrep -f "wl-mirror.*${MIRROR_TITLE}" >/dev/null 2>&1 || pgrep -x wl-mirror >/dev/null 2>&1; then
    MIRROR_RUNNING=true
fi

read_internal_geometry() {
    local json
    json="$(niri msg -j outputs)"
    INT_X="$(printf '%s' "$json" | jq -r --arg k "$INTERNAL" '.[$k].logical.x // 0')"
    INT_Y="$(printf '%s' "$json" | jq -r --arg k "$INTERNAL" '.[$k].logical.y // 0')"
    INT_W="$(printf '%s' "$json" | jq -r --arg k "$INTERNAL" '.[$k].logical.width // 1920')"
    INT_H="$(printf '%s' "$json" | jq -r --arg k "$INTERNAL" '.[$k].logical.height // 1080')"
}

activate_extend() {
    stop_mirror
    niri msg output "$INTERNAL" on
    niri msg output "$EXTERNAL" on
    niri msg output "$EXTERNAL" mode auto >/dev/null 2>&1 || true
    niri msg output "$EXTERNAL" scale 1 >/dev/null 2>&1 || true
    read_internal_geometry
    niri msg output "$EXTERNAL" position set "$((INT_X + INT_W))" "$INT_Y"
    printf '%s:extend\n' "$EXTERNAL" > "$STATE_FILE"
    notify-send -u low "Дисплеи" "Продолжение экрана ($INTERNAL → $EXTERNAL)"
}

activate_mirror() {
    stop_mirror
    niri msg output "$INTERNAL" on
    niri msg output "$EXTERNAL" on

    # Ищем в EDID внешнего монитора максимальный режим с соотношением сторон как у текущего экрана ноутбука
    local fresh_json matched_mode
    fresh_json="$(niri msg -j outputs)"
    matched_mode="$(printf '%s' "$fresh_json" | jq -r --arg int "$INTERNAL" --arg ext "$EXTERNAL" '
      (.[$int].modes[.[$int].current_mode // 0]) as $im
      | (($im.width / $im.height)) as $target_ar
      | [ .[$ext].modes[]
          | select((( (.width / .height) - $target_ar ) | fabs) < 0.035)
        ]
      | sort_by(.width * .height, .refresh_rate)
      | last
      | if . == null then ""
        else "\(.width)x\(.height)@\( (.refresh_rate / 1000 | floor) ).\( (1000 + (.refresh_rate % 1000)) | tostring | .[1:] )"
        end
    ')"

    if [ -n "$matched_mode" ]; then
        niri msg output "$EXTERNAL" mode "$matched_mode" >/dev/null 2>&1 || niri msg output "$EXTERNAL" mode auto >/dev/null 2>&1 || true
    else
        niri msg output "$EXTERNAL" mode auto >/dev/null 2>&1 || true
    fi
    niri msg output "$EXTERNAL" scale 1 >/dev/null 2>&1 || true

    read_internal_geometry
    niri msg output "$EXTERNAL" position set "$((INT_X + INT_W))" "$((INT_Y + INT_H))"

    setsid wl-mirror \
        --fullscreen-output "$EXTERNAL" \
        --title "$MIRROR_TITLE" \
        --no-region \
        --scaling fit \
        --scaling linear \
        --show-cursor \
        "$INTERNAL" >/dev/null 2>&1 < /dev/null &

    sleep 0.15
    niri msg action focus-monitor "$INTERNAL" >/dev/null 2>&1 || true

    printf '%s:mirror\n' "$EXTERNAL" > "$STATE_FILE"
    if [ -n "$matched_mode" ]; then
        notify-send -u low "Дисплеи" "Зеркальный режим ($EXTERNAL под формат $matched_mode)"
    else
        notify-send -u low "Дисплеи" "Зеркальный режим ($INTERNAL → $EXTERNAL, полный охват)"
    fi
}

if [ "$MIRROR_RUNNING" = true ]; then
    activate_extend
elif [ "$SAVED_STATE" = "${EXTERNAL}:extend" ] && [ "$EXT_ON" = "true" ]; then
    activate_mirror
else
    activate_extend
fi
