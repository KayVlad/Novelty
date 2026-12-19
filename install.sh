#!/bin/sh
# Install the release for the current desktop user. Never replace bin/data.
set -eu

version=0.2.0
sha256=96b353c2a76b633fd4712290a43aed69b10afd0fbadda3331e4ca3d464b4826f
url="https://github.com/KayVlad/Novelty/releases/download/v$version/Novelty-linux-x86_64.tar.gz"

check_runtime() {
    if [ -f "$tmp/Novelty/share/novelty/update.py" ]; then
        command -v openssl >/dev/null || { echo "Missing OpenSSL command-line tools." >&2; return 1; }
    fi
    command -v python3 >/dev/null &&
    HOME="$tmp" XDG_CONFIG_HOME="$tmp/config" NOVELTY_TEST_APP_DATA_DIR="$tmp/data" \
        "$tmp/Novelty/bin/novelty" --root "$tmp/library" --list >/dev/null
}

install_runtime() {
    case "$( . /etc/os-release && echo "$ID" )" in
        ubuntu|debian|linuxmint)
            set -- apt install libqt6widgets6 libqt6network6 libqt6dbus6 libqt6sql6-sqlite qt6-qpa-plugins qt6-wayland python3 openssl ;;
        fedora) set -- dnf install qt6-qtbase-gui qt6-qtwayland python3 openssl-libs openssl ;;
        arch) set -- pacman -S --needed qt6-base openssl-3 openssl python ;;
        *) echo "Novelty needs Qt 6.4.2+ with SQLite, OpenSSL 3 and Python 3." >&2; exit 1 ;;
    esac
    echo "Missing desktop libraries. Install them with: sudo $*"
    printf 'Run this command now? [y/N] '
    read -r answer </dev/tty || exit 1
    case "$answer" in
        y|Y|yes|YES) sudo "$@" </dev/tty ;;
        *) exit 1 ;;
    esac
}

main() {
    [ "$(uname -sm)" = "Linux x86_64" ] || { echo "This build requires x86-64 Linux." >&2; exit 1; }
    [ "$(id -u)" != 0 ] || { echo "Run the installer as your desktop user, without sudo." >&2; exit 1; }
    data=${XDG_DATA_HOME:-"$HOME/.local/share"}
    app="$data/novelty-launcher"
    menu="$data/applications"
    mkdir -p "$app" "$menu"
    tmp=$(mktemp -d "$app/.install.XXXXXXXX")
    trap 'rm -rf -- "$tmp"' EXIT
    echo "Downloading Novelty $version…"
    curl -fLsS --proto '=https' "$url" -o "$tmp/release.tar.gz"
    (cd "$tmp" && printf '%s  release.tar.gz\n' "$sha256" | sha256sum -c -)
    tar -xzf "$tmp/release.tar.gz" -C "$tmp"
    mkdir "$tmp/library"
    if ! check_runtime 2>"$tmp/check.log"; then
        cat "$tmp/check.log" >&2
        install_runtime
        check_runtime
    fi

    if [ -f "$tmp/Novelty/share/novelty/update.py" ]; then
        python3 -I "$tmp/Novelty/share/novelty/update.py" install "$app" "v$version"
        icon="$app/current/share/novelty/novelty.png"
    else
        # The original 0.1.0 package predates managed releases.
        [ ! -e "$app/.novelty-managed" ] || { echo "Use a current installer to update Novelty." >&2; exit 1; }
        mkdir -p "$app/bin" "$app/share"
        cp -R "$tmp/Novelty/share/novelty" "$app/share/"
        mv -f "$tmp/Novelty/bin/novelty-text-companion.exe" "$app/bin/"
        mv -f "$tmp/Novelty/bin/novelty" "$app/bin/"
        icon="$app/share/novelty/novelty.png"
    fi
    exec_path=$(printf '%s' "$app/bin/novelty" | sed 's/[%]/%%/g; s/["$`\\]/\\\\&/g')
    cat > "$tmp/Novelty.desktop" <<DESKTOP
[Desktop Entry]
Type=Application
Name=Novelty
Exec="$exec_path"
Icon=$icon
StartupWMClass=Novelty
Terminal=false
Categories=Game;
DESKTOP
    mv -f "$tmp/Novelty.desktop" "$menu/io.github.KayVlad.Novelty.desktop"
    echo "Installed in $app. Open Novelty from your applications menu next time."
    if [ -n "${DISPLAY:-}${WAYLAND_DISPLAY:-}" ]; then
        nohup "$app/bin/novelty" </dev/null >"$app/launch.log" 2>&1 &
    fi
}

main
