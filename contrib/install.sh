#!/usr/bin/env bash
# Автоматическая сборка и установка Noctalia Liquid Glass + Vitrum Wallpaper Strip + HDMI Mirror
set -euo pipefail

REPO_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
PREFIX="${PREFIX:-$HOME/.local}"
BIN_DIR="$HOME/.local/bin"
STATE_CFG_DIR="${XDG_STATE_HOME:-$HOME/.local/state}/noctalia"

echo "==> [1/4] Проверка инструментов сборки..."
for tool in meson ninja pkg-config; do
    if ! command -v "$tool" >/dev/null 2>&1; then
        echo "Ошибка: не найден '$tool'. Установи зависимости сборки (см. BUILDING.md)." >&2
        exit 1
    fi
done

for opt_tool in wl-mirror jq socat mpvpaper ffmpegthumbnailer notify-send; do
    if ! command -v "$opt_tool" >/dev/null 2>&1; then
        echo "Примечание: '$opt_tool' не установлен (рекомендуется для HDMI-зеркала и живых обоев)."
    fi
done

echo "==> [2/4] Сборка Noctalia (Release)..."
cd "$REPO_DIR"
if [ ! -d build-release ]; then
    meson setup build-release --buildtype=release --prefix="$PREFIX"
else
    meson configure build-release --buildtype=release --prefix="$PREFIX"
fi
meson compile -C build-release
meson install -C build-release

echo "==> [3/4] Установка скриптов HDMI-зеркала (Fn+F11) и живых обоев в $BIN_DIR..."
mkdir -p "$BIN_DIR" "$HOME/Pictures/wallpapers"
install -Dm755 "$REPO_DIR/contrib/scripts/display-mode-toggle.sh" "$BIN_DIR/display-mode-toggle.sh"
install -Dm755 "$REPO_DIR/contrib/scripts/live-wallpaper-changer.sh" "$BIN_DIR/live-wallpaper-changer.sh"

echo "==> [4/4] Проверка базового конфига Liquid Glass..."
mkdir -p "$STATE_CFG_DIR"
if [ ! -f "$STATE_CFG_DIR/settings.toml" ]; then
    cp "$REPO_DIR/contrib/noctalia/settings.example.toml" "$STATE_CFG_DIR/settings.toml"
    echo "Создан конфиг Liquid Glass: $STATE_CFG_DIR/settings.toml"
else
    echo "Существующий $STATE_CFG_DIR/settings.toml сохранён без перезаписи."
fi

cat <<EOF

Готово!
- Бинарник Noctalia установлен в: $PREFIX/bin/noctalia
- Скрипт переключения HDMI (Продолжение <-> Зеркало по Fn+F11 / Mod+P): $BIN_DIR/display-mode-toggle.sh
- Скрипт живых обоев с лентой Vitrum: $BIN_DIR/live-wallpaper-changer.sh
- Для Niri добавь правила Liquid Glass и хоткеи из:
    $REPO_DIR/contrib/niri/liquid-glass-and-mirror.kdl
  в свой ~/.config/niri/config.kdl
EOF
