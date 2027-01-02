# Noctalia — Liquid Glass Edition

A standalone-grade **Wayland Desktop Shell** built directly on Wayland and OpenGL ES (zero Qt/GTK runtime dependencies), engineered around **unified Apple Liquid Glass optics**, a **Dynamic Island** top bar with **Island-Bloom** spring animations, and a cohesive suite of redesigned floating panels, desktop widgets, and live settings.

---

## Core Architecture & Visual System

### Unified Apple Liquid Glass Optics
- **100% Optical Parity Across All Surfaces**: Every shell surface — the Dynamic Island bar, floating panels, Settings window, popups, Top-Right OSD, Performance Monitor, Session Overlay, and Desktop Widgets — shares the exact same outer fill, specular rim (`inner-rim 0.65`), refraction (`IOR = 1.50`), and adaptive contrast (`adaptive-dim 0.24`, `blur-amount 0.22`).
- **GPU Interior Fast-Path Shader**: Custom OpenGL ES SDF/meniscus rect shader with an interior fast-path optimization that skips full edge-refraction math for deep interior pixels while preserving crisp Snell dispersion, Fresnel/Blinn-Phong highlights, and specular rims along rounded borders.
- **Dynamic Compositor Regions**: Manages exact `ext-background-effect-v1` blur regions per capsule and surface, automatically clearing regions when auto-hidden bars, OSDs, or overlays retract.

### Dynamic Island Bar & Island-Bloom Animations
- **Full-Pill Floating Top Island**: Clean floating capsule bar with hairline cluster dividers separating workspaces, active window/media context, system telemetry, and status controls.
- **Island-Bloom Transitions**: Panels emerge and retract directly from the top island using spring `easeOutBack` animations, giving every surface a continuous physical origin (toggleable live in Settings).

---

## Standalone-Grade Redesigned Panels

- **Control Center (`400px`)**:
  - Fused directly under the central island with a single-column layout (no sidebar).
  - **Connectivity + Focus/Theme**: Wi-Fi, Bluetooth, and theme/focus toggles.
  - **Studio Media Player Tile**: Album art, transport controls, and track metadata.
  - **Brightness + Audio Output/Input**: Sliders paired with smoked-glass device pickers for instant PipeWire sink/source switching.
  - **Quick Actions Row**: Caffeine (idle inhibit), **one-click hardware-accelerated Screen Recorder** (`gpu-screen-recorder` → `wl-screenrec` → `wf-recorder`, saving to `~/Pictures` or a custom directory), Screen Time, and Notifications.
  - **Battery + Power Profiles & Session Footer**: Live battery telemetry, power profile selector, and lock/session actions.
- **App Launcher**:
  - Borderless Spotlight-style search bar with minimal category chips and a full-height application list.
  - **Gliding Liquid Glass Selection Lens**: Smoothly interpolates across items during keyboard and mouse navigation.
- **Clipboard History**:
  - Spotlight two-column layout with inline category filters, rounded image previews, and one-click pin, delete, and copy actions.
- **Apple Weather**:
  - Full-bleed animated GLSL weather shader background reacting to current conditions.
  - Aligned `5px` icy-to-warm thermal range bars with Today indicator dot, 1px hairline row dividers, hourly forecast strip, 2×2 metric tiles with UV severity bar, and localized weekday abbreviations.
- **Apple Calendar**:
  - Editorial Month/Year header, circular day grid, Today highlight pill, event indicator dots, and smooth month slide transitions.
- **Overlays & Desktop Widgets**:
  - **Top-Right OSD** for volume, brightness, and media feedback.
  - **Performance Monitor** (`sysmon`) and **Session Overlay** (lock, suspend, reboot, shutdown).
  - **Desktop Widgets** (Clock, Media Player, Weather, System Monitor, Volume, Login Box, Buttons) rendered directly over live 4K wallpapers.

---

## Full Live Settings & 30-Locale i18n

- **Live Optical & Layout Controls**: Every Liquid Glass optical slider (tint, blur, specular rim, refraction), panel placement/position/gap, Island-Bloom toggle, Screen Recorder output directory, and LockScreen idle timeout rules update live without restarting the shell.
- **30-Locale Internationalization**: Instant runtime language switching across 30 locales (`en`, `en-GB`, `ru`, `uk-UA`, `be`, `be-Latn`, `de`, `fr`, `es`, `it`, `pt-BR`, `pl`, `cs`, `nl`, `sv`, `nn`, `ca`, `gl-ES`, `ro`, `hu`, `tr`, `ar`, `he`, `ku`, `ja`, `ko`, `zh-Hans`, `zh-Hant`, `th`, `vi`).

---

## Build, Install & Run

### 1. Dependencies
Install the required build dependencies for your distribution (Arch, Fedora, openSUSE, Debian/Ubuntu, Void Linux, aerynOS) as listed in [BUILDING.md](BUILDING.md#dependencies).

Optional runtime helpers for the Liquid Glass extras (HDMI mirror, live wallpapers, notifications):
- `wl-mirror`, `mpvpaper`, `ffmpegthumbnailer`, `socat`, `jq`, `libnotify`

### 2. Build & Install
Use the helper installer (supports `--binary` with SHA256 verification, `--from-source`, `--prefix DIR`, and `--uninstall`; installs `noctalia`, helper scripts into `$PREFIX/bin`, and a starter config without overwriting existing settings):
```bash
./contrib/install.sh
```
Or build from source directly with Meson (Release + LTO):
```bash
meson setup build-release --buildtype=release -Dcpp_std=c++23 -Db_lto=true -Dtests=disabled --prefix="$HOME/.local"
meson compile -C build-release
meson install -C build-release
```

### 3. Run
Via `systemd-run` (recommended for live sessions):
```bash
systemd-run --user --unit=noctalia-live --collect "$HOME/.local/bin/noctalia"
```
Or run directly if `~/.local/bin` is on your `PATH`:
```bash
noctalia
```

### 4. Niri Liquid Glass Config & Extras
Copy the rules from [`contrib/niri/liquid-glass-and-mirror.kdl`](contrib/niri/liquid-glass-and-mirror.kdl) into `~/.config/niri/config.kdl` to enable the unified `0.22` blur / `0.65` inner-rim / `0.24` adaptive-dim Niri `background-effect` rules across all Noctalia layers and Settings windows, plus:
- **Vitrum Wallpaper Strip** (`Mod+Ctrl+Left/Right` via `live-wallpaper-changer.sh`)
- **HDMI Extend ↔ Mirror** (`XF86Display` / `Mod+P` via `display-mode-toggle.sh` and `wl-mirror`)

---

## Documentation & Configuration

- Starter configuration: [example.toml](example.toml)
- Build guide: [BUILDING.md](BUILDING.md)
- Architecture & developer notes: [ARCHITECTURE.md](ARCHITECTURE.md), [CONTRIBUTING.md](CONTRIBUTING.md)
- Packaging notes: [PACKAGING.md](PACKAGING.md)

## Attribution & License

Forked from [noctalia-dev/noctalia](https://github.com/noctalia-dev/noctalia) and substantially evolved with unified Apple Liquid Glass optics, Island-Bloom physics, redesigned standalone panels, and Niri `ext-background-effect-v1` integration.

Licensed under the **MIT License** — see [LICENSE](LICENSE) for details.
