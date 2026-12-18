# Where's the damn download button?

type this command on your linux terminal

```sh
curl -fsSL https://github.com/KayVlad/Novelty/releases/latest/download/install.sh | sh
```

On Steam Deck, open **Konsole** in Desktop Mode. On other x86-64 Linux desktops, use your usual terminal.

The [installer](install.sh) downloads and verifies the prebuilt launcher, adds **Novelty** to your applications menu and opens it. If any system libraries are missing, it asks before installing them. Run the same command to update.

[Download the Linux archive](https://github.com/KayVlad/Novelty/releases/latest/download/Novelty-linux-x86_64.tar.gz) · [Compile it yourself](#compile-it-yourself)

## Novelty

A Linux-native visual novel launcher for desktop Linux and Steam Deck, with blackjack and hookers.

*Text hookers.*

I made Novelty because I’d rather spend three hours making bad dialogue choices than three hours figuring out why the opening movie won’t play on Linux.

![Novelty’s library showing eight sample titles and the selected game’s synopsis, tags and Play button](assets/library.png)

## I just want to play

1. Pick a **Games folder**, leave **Visual Novel** selected and click **Get started**.
2. Put each game in its own subfolder, or use **Add game → Run installer** for a Windows installer. Already have a folder full of games? Novelty scans it automatically.
3. Press **Play**. Native Linux games launch directly. For Windows games, Novelty can download umu, GE-Proton and the Steam Linux Runtime on first launch.

**Add game → Select folder** moves the selected folder into your library. If you want to keep the original where it is, copy it into the library yourself.

## And when I want to tinker?

- **Make Japanese games feel at home.** The Visual Novel recipe sets Japanese locale and Tokyo time for Windows games. Change either per game, share a [JSON recipe](examples/recipes/README.md) or retry the last working setup if a change breaks something.
- **Read with a dictionary.** Select a supported Windows game and press **Ctrl+Shift+P**. [LunaHook](docs/lunahook.md) suggests dialogue streams, remembers your preset and sends text to a local page for Yomitan or to the clipboard.
- **Move from desktop to Deck.** Pair devices on your LAN to install games, transfer saves and combine playtime. Novelty checks for different saves before you play. You choose which progress to use.
- **Keep separate libraries.** Press **Ctrl+L** to switch folders or search across connected drives. VNDB supplies covers and synopses. You can correct a bad match.
- **Find out where the weekend went.** Stats shows sessions, monthly charts and a year of activity. On KDE Plasma 6 with KWin, it can tell how long you actually had the game in focus.

Novelty is a work in progress. The [self-hosted save server](docs/guide.md#self-hosted-save-server) is experimental. A [community recipe catalog](docs/guide.md#roadmap) is on the wishlist.

[User guide](docs/guide.md) · [Windows troubleshooting](docs/guide.md#troubleshooting-windows-games) · [Backups and data](docs/guide.md#data-layout) · [Sync specification](docs/novelty_sync_rfc_v0.4.md) · [Reliability notes](docs/reliability-hardening.md)

## Compile it yourself

With the [build dependencies](docs/guide.md#build-from-source) installed, run these commands.

```sh
git clone --depth 1 https://github.com/KayVlad/Novelty.git &&
cd Novelty && ./scripts/build.sh --launcher-only && ./run.sh
```

For a fresh build with dependencies, choose your distro below. Each command builds and starts Novelty in `~/Novelty`. Run `~/Novelty/run.sh` next time.

<details>
<summary><strong>Ubuntu 24.04 / 26.04 and Debian 13</strong></summary>

```sh
sudo apt update &&
sudo apt install git ca-certificates build-essential cmake qt6-base-dev qt6-wayland \
  libqt6sql6-sqlite libxkbcommon-dev libssl-dev g++-mingw-w64-x86-64 python3 &&
git clone --depth 1 https://github.com/KayVlad/Novelty.git "$HOME/Novelty" &&
cd "$HOME/Novelty" && ./scripts/build.sh --launcher-only && ./run.sh
```

</details>

<details>
<summary><strong>Fedora Workstation 44</strong></summary>

```sh
sudo dnf install git gcc-c++ make cmake qt6-qtbase-devel qt6-qtwayland \
  openssl-devel mingw64-gcc-c++ mingw64-winpthreads-static python3 &&
git clone --depth 1 https://github.com/KayVlad/Novelty.git "$HOME/Novelty" &&
cd "$HOME/Novelty" && ./scripts/build.sh --launcher-only && ./run.sh
```

</details>

<details>
<summary><strong>Arch Linux</strong></summary>

This includes a full system upgrade with `pacman -Syu`. On Steam Deck, see the [SteamOS build notes](docs/guide.md#build-from-source) instead.

```sh
sudo pacman -Syu --needed git base-devel cmake qt6-base openssl mingw-w64-gcc python &&
git clone --depth 1 https://github.com/KayVlad/Novelty.git "$HOME/Novelty" &&
cd "$HOME/Novelty" && ./scripts/build.sh --launcher-only && ./run.sh
```

</details>
