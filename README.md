# Where's the damn download button?

type this command on your linux terminal

```sh
curl -fsSL https://github.com/KayVlad/Novelty/releases/latest/download/install.sh | sh
```

On Steam Deck, open **Konsole** in Desktop Mode. On other x86-64 Linux desktops, use your usual terminal.

The [installer](install.sh) downloads and verifies the prebuilt launcher, adds **Novelty** to your applications menu and opens it. If any system libraries are missing, it asks before installing them. Run the same command to update.

[Download the Linux archive](https://github.com/KayVlad/Novelty/releases/latest/download/Novelty-linux-x86_64.tar.gz) · [Compile it yourself](#compile-it-yourself)

## Novelty

Novelty is an opinionated Linux-native visual novel launcher.
The goal is to make a lightweight program that takes care of the setup for 80% of VNs.

### Features

- **Fast.** Written mostly in C++, it’s potato-friendly.
- **Opinionated.** Just add your game folder or run the installer, then press Play.
- Sync games and save files across devices on your [local network](docs/guide.md#moving-between-devices).
- Fairly accurate playtime tracking and a Stats page.
- [Multiple libraries](docs/guide.md#multiple-libraries).
- [LunaHook integration](docs/lunahook.md).
- A [recipe system](examples/recipes/README.md) that lets you specify VN-specific settings through JSON files.
- Automatic VNDB metadata fetching.

![Novelty’s library showing eight sample titles and the selected game’s synopsis, tags and Play button](assets/library.png)

## I just want to play

1. Pick a **Games folder**, leave **Visual Novel** selected and click **Get started**.
2. Put each game in its own subfolder, or use **Add game → Run installer** for a Windows installer. Already have a folder full of games? Novelty scans it automatically.
3. Press **Play**. Native Linux games launch directly. For Windows games, Novelty can download umu, GE-Proton and the Steam Linux Runtime on first launch.

**Add game → Select folder** moves the selected folder into your library. If you want to keep the original where it is, copy it into the library yourself.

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
