#!/usr/bin/env bash
# Демон живых видео/фото обоев (mpvpaper) с мгновенной лентой переключения Vitrum/Liquid Glass в Noctalia.

WALLPAPER_DIR="${WALLPAPER_DIR:-$HOME/Pictures/wallpapers}"
MONITOR="ALL"
INTERVAL=0
AUTO_ROTATE=false
RUNTIME_DIR="${XDG_RUNTIME_DIR:-/tmp/noctalia-$(id -u)}"
mkdir -m 0700 -p "$RUNTIME_DIR"
SOCKET="$RUNTIME_DIR/mpv-wallpaper-socket"
PIDFILE="$RUNTIME_DIR/live-wallpaper-changer.pid"
FIFO="$RUNTIME_DIR/live-wallpaper-changer.fifo"
STATE_DIR="${XDG_STATE_HOME:-$HOME/.local/state}/live-wallpaper-changer"
STATE_FILE="$STATE_DIR/current"
PLAYLIST_FILE="$STATE_DIR/playlist"

resolve_wayland_display() {
    if [ -n "${WAYLAND_DISPLAY:-}" ]; then
        printf '%s\n' "$WAYLAND_DISPLAY"
        return 0
    fi
    local sock
    for sock in "$RUNTIME_DIR"/wayland-*; do
        if [ -S "$sock" ]; then
            basename "$sock"
            return 0
        fi
    done
    printf 'wayland-0\n'
}

resolve_noctalia_bin() {
    if command -v noctalia >/dev/null 2>&1; then
        command -v noctalia
    elif [ -x "$HOME/.local/bin/noctalia" ]; then
        printf '%s/.local/bin/noctalia\n' "$HOME"
    else
        printf '%s/noctalia/build/noctalia\n' "$HOME"
    fi
}

NOCTALIA_BIN="$(resolve_noctalia_bin)"
ACTIVE_WAYLAND_DISPLAY="$(resolve_wayland_display)"

# Управление уже запущенным демоном: live-wallpaper-changer.sh next | prev | set <path>
case "${1:-}" in
    next|prev)
        if [ -p "$FIFO" ]; then
            printf '%s\n' "$1" > "$FIFO" 2>/dev/null && exit 0
        fi
        if [ -f "$PIDFILE" ] && kill -0 "$(cat "$PIDFILE")" 2>/dev/null; then
            [ "$1" = "next" ] && kill -USR1 "$(cat "$PIDFILE")" || kill -USR2 "$(cat "$PIDFILE")"
            exit 0
        fi
        WAYLAND_DISPLAY="$ACTIVE_WAYLAND_DISPLAY" "$NOCTALIA_BIN" msg wallpaper-strip "$1" >/dev/null 2>&1 &
        exit 0
        ;;
    set)
        target="${2:-}"
        if [ -n "$target" ] && [ -f "$target" ] && [ -p "$FIFO" ]; then
            timeout 1 bash -c 'printf "set:%s\n" "$1" > "$2"' _ "$target" "$FIFO" 2>/dev/null && exit 0
        fi
        exit 1
        ;;
esac

mkdir -p "$STATE_DIR" "$WALLPAPER_DIR"

rm -f "$FIFO"
mkfifo "$FIFO"
exec 3<>"$FIFO"

echo $$ > "$PIDFILE"
trap 'exec 3>&-; rm -f "$PIDFILE" "$FIFO"' EXIT

PLAYLIST=()
INDEX=0
IS_PAUSED=false
SIGNAL_ACTION=""

build_playlist() {
    local videos=()
    local images=()
    mapfile -t videos < <(
        find "$WALLPAPER_DIR" -type f \
            \( -iname "*.mp4" -o -iname "*.mkv" -o -iname "*.webm" -o -iname "*.mov" \) \
            ! -name ".*" ! -name "*.partial.*" ! -name "*.tmp.*" | shuf
    )
    mapfile -t images < <(
        find "$WALLPAPER_DIR" -type f \
            \( -iname "*.gif" -o -iname "*.jpg" -o -iname "*.jpeg" -o -iname "*.png" -o -iname "*.webp" \) \
            ! -name ".*" ! -name "*.partial.*" ! -name "*.tmp.*" | shuf
    )
    PLAYLIST=("${videos[@]}" "${images[@]}")
    INDEX=0
    save_playlist
}

save_playlist() {
    [ "${#PLAYLIST[@]}" -gt 0 ] || return 0
    printf '%s\n' "${PLAYLIST[@]}" > "${PLAYLIST_FILE}.tmp" && mv -f "${PLAYLIST_FILE}.tmp" "$PLAYLIST_FILE"
}

notify_wallpaper_strip() {
    local video="$1"
    [ -n "$video" ] || return 0
    local sock="$RUNTIME_DIR/noctalia-${ACTIVE_WAYLAND_DISPLAY}.sock"
    if [ -S "$sock" ]; then
        printf 'wallpaper-strip %s\n' "$video" | socat -t 0.01 - "UNIX-CONNECT:$sock" >/dev/null 2>&1 &
        return 0
    fi
    XDG_RUNTIME_DIR="$RUNTIME_DIR" \
    WAYLAND_DISPLAY="$ACTIVE_WAYLAND_DISPLAY" \
    "$NOCTALIA_BIN" msg wallpaper-strip "$video" >/dev/null 2>&1 &
}

restore_last_wallpaper() {
    [ -f "$STATE_FILE" ] || return 1
    local saved
    saved="$(cat "$STATE_FILE" 2>/dev/null)"
    [ -n "$saved" ] && [ -f "$saved" ] || return 1

    for i in "${!PLAYLIST[@]}"; do
        if [ "${PLAYLIST[$i]}" = "$saved" ]; then
            INDEX="$i"
            return 0
        fi
    done
    return 1
}

save_current_wallpaper() {
    local video="$1"
    [ -n "$video" ] && printf '%s\n' "$video" > "$STATE_FILE"
}

launch_mpvpaper() {
    local video="$1"
    [ -z "$video" ] && return 1

    pkill -9 -x mpvpaper 2>/dev/null
    rm -f "$SOCKET" "${SOCKET}."*
    sleep 0.1

    local outputs
    outputs=$(mpvpaper -d 2>/dev/null | awk '/^\[\*\] Output:/ {print $3}')
    [ -z "$outputs" ] && outputs="$MONITOR"

    local out
    for out in $outputs; do
        nice -n 10 ionice -c 2 -n 7 mpvpaper -p -a FULL "$out" "$video" -o "--profile=fast --cscale=bilinear --tscale=linear --deband=no --interpolation=no --framedrop=vo --loop-file=inf --no-audio --hwdec=vaapi --input-ipc-server=${SOCKET}.${out} --panscan=1.0 --vd-lavc-skiploopfilter=all --no-input-default-bindings --demuxer-max-bytes=4MiB --demuxer-max-back-bytes=1MiB --vd-lavc-threads=2" >/dev/null 2>&1 &
    done
    IS_PAUSED=false
    save_current_wallpaper "$video"
    return 0
}

switch_to_current() {
    if [ "${#PLAYLIST[@]}" -eq 0 ]; then
        build_playlist
    fi
    [ "${#PLAYLIST[@]}" -eq 0 ] && return 1

    local video="${PLAYLIST[$INDEX]}"
    if pgrep -x mpvpaper > /dev/null && compgen -G "${SOCKET}.*" > /dev/null; then
        local esc="${video//\\/\\\\}"
        esc="${esc//\"/\\\"}"
        local switched=false sock
        for sock in "${SOCKET}".*; do
            [ -S "$sock" ] || continue
            if printf '{"command":["loadfile","%s","replace"]}\n{"command":["set_property","pause",false]}\n' "$esc" | socat -t 0.02 - "UNIX-CONNECT:$sock" >/dev/null 2>&1; then
                switched=true
            fi
        done
        if [ "$switched" = true ]; then
            IS_PAUSED=false
            save_current_wallpaper "$video"
            return 0
        fi
        if pgrep -x mpvpaper > /dev/null; then
            return 0
        fi
    fi

    launch_mpvpaper "$video"
}

step_next() {
    local notify="${1:-true}"
    if [ "${#PLAYLIST[@]}" -eq 0 ]; then
        build_playlist
    else
        INDEX=$((INDEX + 1))
        if [ "$INDEX" -ge "${#PLAYLIST[@]}" ]; then
            build_playlist
        fi
    fi
    save_current_wallpaper "${PLAYLIST[$INDEX]}"
    [ "$notify" = "true" ] && notify_wallpaper_strip "${PLAYLIST[$INDEX]}"
    switch_to_current
}

step_prev() {
    local notify="${1:-true}"
    if [ "${#PLAYLIST[@]}" -eq 0 ]; then
        build_playlist
    else
        INDEX=$((INDEX - 1))
        if [ "$INDEX" -lt 0 ]; then
            INDEX=$((${#PLAYLIST[@]} - 1))
        fi
    fi
    save_current_wallpaper "${PLAYLIST[$INDEX]}"
    [ "$notify" = "true" ] && notify_wallpaper_strip "${PLAYLIST[$INDEX]}"
    switch_to_current
}

step_set() {
    local target="$1"
    [ -f "$target" ] || return 1
    if [ "${#PLAYLIST[@]}" -eq 0 ]; then
        build_playlist
    fi
    for i in "${!PLAYLIST[@]}"; do
        if [ "${PLAYLIST[$i]}" = "$target" ]; then
            INDEX="$i"
            save_current_wallpaper "$target"
            switch_to_current
            return 0
        fi
    done
    PLAYLIST+=("$target")
    INDEX=$((${#PLAYLIST[@]} - 1))
    save_playlist
    save_current_wallpaper "$target"
    switch_to_current
}

trap 'SIGNAL_ACTION="next"' USR1
trap 'SIGNAL_ACTION="prev"' USR2

now_ms() {
    local t="${EPOCHREALTIME:-0.000000}"
    local sec="${t%.*}"
    local frac="${t#*.}000"
    printf '%s\n' $(( sec * 1000 + 10#${frac:0:3} ))
}

build_playlist
restore_last_wallpaper || true
switch_to_current
LAST_CHANGE=$(date +%s)
LAST_MPV_MS=$(now_ms)
PENDING_MPV_SWITCH=false

while true; do
    wait_timeout=5
    if [ "$PENDING_MPV_SWITCH" = true ]; then
        wait_timeout=0.045
    fi

    cmd=""
    if read -t "$wait_timeout" -r cmd <&3; then
        delta=0
        set_target=""
        while true; do
            case "$cmd" in
                next) delta=$((delta + 1)) ;;
                prev) delta=$((delta - 1)) ;;
                set:*) set_target="${cmd#set:}"; delta=0 ;;
            esac
            read -t 0.004 -r cmd <&3 || break
        done

        if [ -n "$set_target" ]; then
            PENDING_MPV_SWITCH=false
            step_set "$set_target"
            LAST_MPV_MS=$(now_ms)
            LAST_CHANGE=$(date +%s)
        elif [ "$delta" -ne 0 ]; then
            if [ "${#PLAYLIST[@]}" -eq 0 ]; then
                build_playlist
            fi
            n="${#PLAYLIST[@]}"
            if [ "$n" -gt 0 ]; then
                INDEX=$(( (INDEX + delta % n + n) % n ))
                save_current_wallpaper "${PLAYLIST[$INDEX]}"
                notify_wallpaper_strip "${PLAYLIST[$INDEX]}"
                cur_ms=$(now_ms)
                if [ $((cur_ms - LAST_MPV_MS)) -ge 75 ]; then
                    switch_to_current
                    LAST_MPV_MS=$(now_ms)
                    PENDING_MPV_SWITCH=false
                else
                    PENDING_MPV_SWITCH=true
                fi
            fi
            LAST_CHANGE=$(date +%s)
        fi
        continue
    fi

    if [ "$PENDING_MPV_SWITCH" = true ]; then
        PENDING_MPV_SWITCH=false
        switch_to_current
        LAST_MPV_MS=$(now_ms)
        LAST_CHANGE=$(date +%s)
        continue
    fi

    if [ -n "$SIGNAL_ACTION" ]; then
        act="$SIGNAL_ACTION"
        SIGNAL_ACTION=""
        [ "$act" = "next" ] && step_next || step_prev
        LAST_MPV_MS=$(now_ms)
        LAST_CHANGE=$(date +%s)
        continue
    fi

    out_count=$(mpvpaper -d 2>/dev/null | grep -c '^\[\*\] Output:' || true)
    proc_count=$(pgrep -xc mpvpaper 2>/dev/null || true)
    out_count="${out_count:-0}"
    proc_count="${proc_count:-0}"
    if [ "${#PLAYLIST[@]}" -gt 0 ] && { [ "$proc_count" -eq 0 ] || { [ "$out_count" -gt 0 ] && [ "$proc_count" -ne "$out_count" ]; }; }; then
        launch_mpvpaper "${PLAYLIST[$INDEX]}"
        LAST_CHANGE=$(date +%s)
        sleep 2
        continue
    fi

    if [ "$AUTO_ROTATE" = true ] && [ "$INTERVAL" -gt 0 ]; then
        CURRENT_TIME=$(date +%s)
        ELAPSED=$((CURRENT_TIME - LAST_CHANGE))
        if [ "$ELAPSED" -ge "$INTERVAL" ]; then
            step_next false
            LAST_CHANGE=$(date +%s)
        fi
    fi
done
