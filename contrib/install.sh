#!/usr/bin/env bash
# Noctalia (Liquid Glass Edition) installer.
# Supports prebuilt release tarballs (with SHA256 verification), building from source,
# custom --prefix, and --uninstall (preserving user settings.toml).
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"
PREFIX="${PREFIX:-$HOME/.local}"
GITHUB_REPO="${NOCTALIA_REPO:-MikhaelCat/noctalia}"
RELEASE_TAG=""
MODE="auto" # auto | binary | source | uninstall

usage() {
    cat <<EOF
Usage: $(basename "$0") [OPTIONS]

Options:
  --from-source       Build and install from the local source checkout (Meson release + LTO)
  --binary            Download a prebuilt release tarball and verify SHA256SUMS
  --uninstall         Remove installed binary, helper, assets, desktop entries, icon, and scripts
                      (preserves user config/state such as settings.toml)
  --prefix DIR        Install prefix (default: \$HOME/.local)
  --repo OWNER/REPO   GitHub repository for --binary releases (default: $GITHUB_REPO)
  --tag TAG           Specific release tag for --binary (default: latest release)
  -h, --help          Show this help message

Default mode (auto): tries a verified release tarball if available, otherwise builds from source
when run from a source checkout.
EOF
}

while [[ $# -gt 0 ]]; do
    case "$1" in
        --from-source)
            MODE="source"
            shift
            ;;
        --binary)
            MODE="binary"
            shift
            ;;
        --uninstall)
            MODE="uninstall"
            shift
            ;;
        --prefix)
            [[ $# -ge 2 ]] || { echo "Error: --prefix requires a directory argument." >&2; exit 1; }
            PREFIX="$2"
            shift 2
            ;;
        --prefix=*)
            PREFIX="${1#*=}"
            shift
            ;;
        --repo)
            [[ $# -ge 2 ]] || { echo "Error: --repo requires OWNER/REPO." >&2; exit 1; }
            GITHUB_REPO="$2"
            shift 2
            ;;
        --tag)
            [[ $# -ge 2 ]] || { echo "Error: --tag requires a tag name." >&2; exit 1; }
            RELEASE_TAG="$2"
            shift 2
            ;;
        -h|--help)
            usage
            exit 0
            ;;
        *)
            echo "Error: unknown option '$1'." >&2
            usage >&2
            exit 1
            ;;
    esac
done

BIN_DIR="$PREFIX/bin"
STATE_CFG_DIR="${XDG_STATE_HOME:-$HOME/.local/state}/noctalia"

detect_distro() {
    if [[ -r /etc/os-release ]]; then
        # shellcheck disable=SC1091
        . /etc/os-release
        printf '%s\n' "${ID:-unknown}"
    else
        printf 'unknown\n'
    fi
}

print_dep_hint() {
    local distro
    distro="$(detect_distro)"
    echo "Detected distro: $distro" >&2
    case "$distro" in
        nixos)
            cat >&2 <<EOF
On NixOS, install declaratively or via nix profile instead of building directly:
  nix profile install github:${GITHUB_REPO}/liquid-glass
EOF
            ;;
        arch|cachyos|endeavouros|manjaro|garuda)
            echo "Install build dependencies (see BUILDING.md for the full list):" >&2
            echo "  sudo pacman -S --needed meson ninja pkgconf gcc wayland wayland-protocols libglvnd freetype2 fontconfig cairo pango harfbuzz libxkbcommon glib2 libsecret libsodium sdbus-cpp libpipewire wireplumber polkit pam curl libwebp libjxl libsndfile librsvg libqalculate libxml2 md4c tomlplusplus libical nlohmann-json stb jemalloc" >&2
            ;;
        fedora|nobara|bazzite)
            echo "Install build dependencies (see BUILDING.md for the full list):" >&2
            echo "  sudo dnf install meson ninja-build gcc-c++ wayland-devel wayland-protocols-devel libEGL-devel mesa-libGLES-devel freetype-devel fontconfig-devel cairo-devel pango-devel harfbuzz-devel libxkbcommon-devel glib2-devel libsecret-devel libsodium-devel sdbus-cpp-devel pipewire-devel wireplumber-devel pam-devel polkit-devel libcurl-devel libwebp-devel libjxl-devel libsndfile-devel librsvg2-devel libqalculate-devel libxml2-devel md4c-devel tomlplusplus-devel libical-devel json-devel stb_image_resize2-devel stb_image_write-devel jemalloc-devel" >&2
            ;;
        debian|ubuntu|pop|linuxmint|elementary)
            echo "Install build dependencies (see BUILDING.md; Debian 12 needs g++-13):" >&2
            echo "  sudo apt install meson ninja-build g++ libwayland-dev wayland-protocols libegl-dev libgles-dev libfreetype-dev libfontconfig-dev libcairo2-dev libpango1.0-dev libharfbuzz-dev libxkbcommon-dev libglib2.0-dev libsecret-1-dev libsodium-dev libsdbus-c++-dev libpipewire-0.3-dev libwireplumber-0.5-dev libpam0g-dev libpolkit-agent-1-dev libpolkit-gobject-1-dev libcurl4-openssl-dev libwebp-dev libjxl-dev libsndfile1-dev librsvg2-dev libqalculate-dev libxml2-dev libmd4c-dev libtomlplusplus-dev libical-dev nlohmann-json3-dev libstb-dev libjemalloc-dev" >&2
            ;;
        opensuse*|tumbleweed|slowroll)
            echo "Install build dependencies (see BUILDING.md for the full list):" >&2
            echo "  sudo zypper install meson ninja gcc-c++ wayland-devel wayland-protocols-devel Mesa-libEGL-devel Mesa-libGLESv2-devel freetype2-devel fontconfig-devel cairo-devel pango-devel harfbuzz-devel libxkbcommon-devel glib2-devel libsecret-devel libsodium-devel sdbus-cpp-devel pipewire-devel wireplumber-devel pam-devel polkit-devel libcurl-devel libwebp-devel libjxl-devel libsndfile-devel librsvg-devel libqalculate-devel libxml2-devel md4c-devel tomlplusplus-devel libical-devel nlohmann_json-devel stb-devel jemalloc-devel" >&2
            ;;
        void)
            echo "Install build dependencies (see BUILDING.md for the full list)." >&2
            ;;
        *)
            echo "See BUILDING.md for required build dependencies." >&2
            ;;
    esac
}

warn_optional_tools() {
    local opt_tool
    for opt_tool in wl-mirror jq socat mpvpaper ffmpegthumbnailer notify-send; do
        if ! command -v "$opt_tool" >/dev/null 2>&1; then
            echo "Note: optional helper '$opt_tool' not found (used for HDMI mirror, live wallpapers, or notifications)."
        fi
    done
}

install_starter_config() {
    local example_src=""
    if [[ -f "$REPO_DIR/contrib/noctalia/settings.example.toml" ]]; then
        example_src="$REPO_DIR/contrib/noctalia/settings.example.toml"
    elif [[ -f "$PREFIX/share/noctalia/settings.example.toml" ]]; then
        example_src="$PREFIX/share/noctalia/settings.example.toml"
    fi

    mkdir -p "$STATE_CFG_DIR"
    if [[ ! -f "$STATE_CFG_DIR/settings.toml" && -n "$example_src" ]]; then
        cp "$example_src" "$STATE_CFG_DIR/settings.toml"
        echo "Created starter config: $STATE_CFG_DIR/settings.toml"
    elif [[ -f "$STATE_CFG_DIR/settings.toml" ]]; then
        echo "Preserved existing config: $STATE_CFG_DIR/settings.toml"
    fi
}

print_summary() {
    cat <<EOF

Done!
- Noctalia binary:       $BIN_DIR/noctalia
- Display mode script:   $BIN_DIR/display-mode-toggle.sh
- Live wallpaper script: $BIN_DIR/live-wallpaper-changer.sh
- Settings file:         $STATE_CFG_DIR/settings.toml
EOF
    if [[ -f "$REPO_DIR/contrib/niri/liquid-glass-and-mirror.kdl" ]]; then
        echo "- For Niri, copy rules and keybinds from:"
        echo "    $REPO_DIR/contrib/niri/liquid-glass-and-mirror.kdl"
        echo "  into ~/.config/niri/config.kdl"
    fi
    if [[ ":$PATH:" != *":$BIN_DIR:"* ]]; then
        echo "Note: '$BIN_DIR' is not in your PATH. Add it to your shell profile."
    fi
}

do_uninstall() {
    echo "==> Uninstalling Noctalia from $PREFIX..."
    if [[ -f "$REPO_DIR/build-release/build.ninja" ]] && command -v ninja >/dev/null 2>&1; then
        ninja -C "$REPO_DIR/build-release" uninstall || true
    fi

    rm -f \
        "$PREFIX/bin/noctalia" \
        "$PREFIX/bin/display-mode-toggle.sh" \
        "$PREFIX/bin/live-wallpaper-changer.sh" \
        "$PREFIX/libexec/noctalia/noctalia-pam-helper" \
        "$PREFIX/share/applications/dev.noctalia.Noctalia.desktop" \
        "$PREFIX/share/applications/dev.noctalia.Noctalia.Annotator.desktop" \
        "$PREFIX/share/icons/hicolor/scalable/apps/noctalia.svg"
    rm -rf "$PREFIX/share/noctalia"
    rmdir "$PREFIX/libexec/noctalia" 2>/dev/null || true

    echo "Uninstall complete. Preserved user settings at: $STATE_CFG_DIR/settings.toml"
}

# Returns 0 on success, 10 if no release asset is available (safe to fall back in auto mode),
# and 1 on hard errors (e.g. SHA256 mismatch — must never fall back silently).
do_binary_install() {
    local arch api_url json tag tarball_url sums_url tmpdir tarball_name expected_sum actual_sum
    arch="$(uname -m)"
    case "$arch" in
        x86_64|aarch64) ;;
        *)
            echo "No prebuilt binary convention for architecture '$arch'." >&2
            return 10
            ;;
    esac

    for tool in curl sha256sum tar; do
        if ! command -v "$tool" >/dev/null 2>&1; then
            echo "Error: '$tool' is required for --binary installation." >&2
            return 10
        fi
    done

    if [[ -n "$RELEASE_TAG" ]]; then
        api_url="https://api.github.com/repos/${GITHUB_REPO}/releases/tags/${RELEASE_TAG}"
    else
        api_url="https://api.github.com/repos/${GITHUB_REPO}/releases/latest"
    fi

    echo "==> [1/3] Checking GitHub Releases for $GITHUB_REPO ($arch-linux)..."
    if ! json="$(curl -fsSL -H 'Accept: application/vnd.github+json' "$api_url" 2>/dev/null)"; then
        echo "No matching GitHub release found at $api_url." >&2
        return 10
    fi

    if command -v jq >/dev/null 2>&1; then
        tag="$(printf '%s' "$json" | jq -r '.tag_name // empty')"
        tarball_url="$(printf '%s' "$json" | jq -r --arg suffix "-${arch}-linux.tar.gz" '.assets[]?.browser_download_url | select(endswith($suffix))' | head -n1)"
        sums_url="$(printf '%s' "$json" | jq -r '.assets[]?.browser_download_url | select(endswith("/SHA256SUMS"))' | head -n1)"
    elif command -v python3 >/dev/null 2>&1; then
        read -r tag tarball_url sums_url < <(ARCH="$arch" python3 -c '
import json, os, sys
data = json.load(sys.stdin)
arch = os.environ["ARCH"]
suffix = f"-{arch}-linux.tar.gz"
assets = [a.get("browser_download_url", "") for a in data.get("assets", [])]
tb = next((u for u in assets if u.endswith(suffix)), "")
sm = next((u for u in assets if u.endswith("/SHA256SUMS")), "")
print(data.get("tag_name", ""), tb, sm)
' <<<"$json")
    else
        echo "Error: need 'jq' or 'python3' to parse GitHub release metadata." >&2
        return 10
    fi

    if [[ -z "$tarball_url" || -z "$sums_url" ]]; then
        echo "Release '${tag:-unknown}' does not contain a ${arch}-linux tarball and SHA256SUMS." >&2
        return 10
    fi

    tmpdir="$(mktemp -d)"
    _noctalia_tmpdir="$tmpdir"
    trap 'rm -rf "${_noctalia_tmpdir:-}"' RETURN EXIT

    tarball_name="$(basename "$tarball_url")"
    echo "==> [2/3] Downloading $tarball_name and SHA256SUMS..."
    curl -fL --progress-bar -o "$tmpdir/$tarball_name" "$tarball_url"
    curl -fsSL -o "$tmpdir/SHA256SUMS" "$sums_url"

    expected_sum="$(awk -v f="$tarball_name" '$2 == f || $2 == ("*" f) { print $1; exit }' "$tmpdir/SHA256SUMS")"
    if [[ -z "$expected_sum" ]]; then
        echo "Error: checksum entry for '$tarball_name' missing from SHA256SUMS. Aborting." >&2
        return 1
    fi
    actual_sum="$(sha256sum "$tmpdir/$tarball_name" | awk '{ print $1 }')"
    if [[ "$actual_sum" != "$expected_sum" ]]; then
        echo "Error: SHA256 mismatch for $tarball_name!" >&2
        echo "  expected: $expected_sum" >&2
        echo "  actual:   $actual_sum" >&2
        return 1
    fi
    echo "Verified SHA256 checksum for $tarball_name."

    echo "==> [3/3] Extracting into $PREFIX..."
    mkdir -p "$PREFIX" "$HOME/Pictures/wallpapers"
    tar -xzf "$tmpdir/$tarball_name" -C "$PREFIX" --strip-components=1

    # Ensure helper scripts exist when installing from a local checkout too.
    if [[ -d "$REPO_DIR/contrib/scripts" ]]; then
        mkdir -p "$BIN_DIR"
        [[ -f "$BIN_DIR/display-mode-toggle.sh" ]] || install -Dm755 "$REPO_DIR/contrib/scripts/display-mode-toggle.sh" "$BIN_DIR/display-mode-toggle.sh"
        [[ -f "$BIN_DIR/live-wallpaper-changer.sh" ]] || install -Dm755 "$REPO_DIR/contrib/scripts/live-wallpaper-changer.sh" "$BIN_DIR/live-wallpaper-changer.sh"
    fi

    install_starter_config
    warn_optional_tools
    print_summary
}

do_source_install() {
    if [[ ! -f "$REPO_DIR/meson.build" ]]; then
        echo "Error: meson.build not found in $REPO_DIR." >&2
        exit 1
    fi

    if [[ "$(detect_distro)" == "nixos" ]]; then
        print_dep_hint
        exit 1
    fi

    echo "==> [1/4] Checking build tools..."
    local missing=()
    local tool
    for tool in meson ninja pkg-config; do
        if ! command -v "$tool" >/dev/null 2>&1; then
            missing+=("$tool")
        fi
    done
    if (( ${#missing[@]} > 0 )); then
        echo "Error: missing required build tool(s): ${missing[*]}" >&2
        print_dep_hint
        exit 1
    fi

    warn_optional_tools

    echo "==> [2/4] Building Noctalia (Release + LTO)..."
    cd "$REPO_DIR"
    local meson_args=(
        --buildtype=release
        -Dcpp_std=c++23
        -Db_lto=true
        -Dtests=disabled
        "--prefix=$PREFIX"
    )
    if [[ -f build-release/build.ninja ]]; then
        meson setup build-release "${meson_args[@]}" --reconfigure
    else
        meson setup build-release "${meson_args[@]}"
    fi
    meson compile -C build-release noctalia noctalia-pam-helper
    meson install --no-rebuild -C build-release

    echo "==> [3/4] Installing helper scripts to $BIN_DIR..."
    mkdir -p "$BIN_DIR" "$HOME/Pictures/wallpapers"
    install -Dm755 "$REPO_DIR/contrib/scripts/display-mode-toggle.sh" "$BIN_DIR/display-mode-toggle.sh"
    install -Dm755 "$REPO_DIR/contrib/scripts/live-wallpaper-changer.sh" "$BIN_DIR/live-wallpaper-changer.sh"

    echo "==> [4/4] Checking starter config..."
    install_starter_config
    print_summary
}

case "$MODE" in
    uninstall)
        do_uninstall
        ;;
    binary)
        do_binary_install
        ;;
    source)
        do_source_install
        ;;
    auto)
        rc=0
        do_binary_install || rc=$?
        if [[ $rc -eq 0 ]]; then
            exit 0
        elif [[ $rc -eq 10 && -f "$REPO_DIR/meson.build" ]]; then
            echo "Falling back to building from source..."
            do_source_install
        else
            exit "$rc"
        fi
        ;;
esac
