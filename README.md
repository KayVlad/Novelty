# Novelty

A Linux and Steam Deck game launcher and library built visual-novel-first, with support for Windows (umu / Proton) and native Linux games.

Novelty aims to be as simple as you want and as complex as you need: opinionated defaults so most visual novels and DRM-free games just run, paired with shareable JSON recipes, VNDB metadata, detailed playtime tracking, and local-network or self-hosted save transfer without requiring Steam or external launcher wrappers.

## What's Included

- **Library & import:** Automatic discovery for direct child folders under your Games directory (including nested executables), plus **Add game → Select folder** (moves external folders into Games with cross-filesystem verification) and **Add game → Run installer** (runs Windows installers into `C:\NoveltyGames\<folder>` inside a managed prefix).
- **Managed runtimes:** Built-in **Proton Manager** for installing and managing official GE-Proton releases (with SHA-512 verification, background downloads, and optional automatic update checks), external Proton folder registration, automatic Steam Proton detection, and pinned `umu` installation. First Play can provision missing runtimes directly in the app.
- **Shareable recipes:** Standalone JSON recipes with opinionated built-in defaults (**Visual Novel** with `ja_JP.UTF-8` and `TZ=Asia/Tokyo`, and **Game** with system locale). Import, edit, preview-and-apply, and export per-game recipes without hunting through forum posts. See [examples/recipes/README.md](examples/recipes/README.md) for the schema.
- **VNDB metadata** and cover art load together when you add a game folder. If the lookup takes longer than six seconds, Novelty shows the game and finishes the lookup in the background. Choose **View more** in the sidebar or **Manage → Overview** to read the full cached synopsis offline. Use **Edit metadata** in Overview to correct a match.
- **Manage** includes **Overview** (VNDB metadata, cover art and a link to Stats), **Setup** (recipe, executable, working directory, Steam shortcut, apply patch, relink folder), **Saves**, **Compatibility** (backend, Proton, locale, allowlisted Winetricks verbs, prefix setup), **Advanced** (arguments, environment, Wine tools, recipe export), and **Diagnostics** (live logs & bundle export).
- **Text hooking (LunaHook):** Right-click a Windows game (or press `Ctrl+Shift+P`) and choose **Play with hook** to extract live dialogue via managed LunaHook (`Settings → Compatibility → Text Hook`). Includes searchable stream previews and recommendations, ordered speaker and dialogue output, per-game presets, custom H-codes, code page and delay controls, text processing with a live preview, auto-copy to clipboard, a local RFC 6455 WebSocket server (`ws://127.0.0.1:6677`), and a one-click built-in Yomitan-ready browser texthooker page (`http://127.0.0.1:6677/`). See [docs/lunahook.md](docs/lunahook.md).
- **Playtime tracking:** Detached process-lifetime tracking (**Opened time**) plus active, non-minimized window tracking (**Playtime**) on KDE Plasma 6 / KWin, stored locally in SQLite with 30-day bar/cumulative charts and a 365-day activity heatmap.
- **Saves, LAN & self-hosted server:** Verified local save snapshots with guarded restore, six-digit-code LAN device pairing, staged P2P game installation (reproducing prefix, recipe, and runner) and save transfer with Undo, plus an optional self-hosted save sync server (`novelty-save-server`).

## Multiple libraries

Click the library name beside **Novelty** or press **Ctrl+L**. **Add library** opens an existing Games folder or creates a new one. Use **Manage libraries** to rename a shortcut or forget an inactive library. Neither action changes the folder on disk. Disconnected drives remain listed. Reopen the menu after reconnecting one.

**All libraries** searches local titles across connected libraries. Choose **Show in library** or **Play** to switch to the owning library. Novelty remembers the last active folder. Settings, Stats, LAN pairing, discovery and sync operate on the active library. Register separate libraries with separate folders. Moving a library preserves its identity, so two copies of the same library cannot be registered as independent peers.

## Play and recovery

Use **All**, **Installed**, **LAN**, **Needs setup** or **Uninstalled** with the search box. Sort by title, last played, foreground playtime or developer. **Needs setup** lists games that need a decision, such as choosing an executable or reconnecting a folder. **Setup on Play** means Novelty can prepare the runtime when you press Play. Missing metadata, offline peers and save discovery before the first save are normal.

After a game runs for at least ten seconds and exits successfully, Novelty remembers its launch settings in the installation’s `last-working.json`. This includes the executable, working directory, arguments, locale, game environment overrides and, for Windows games, the resolved Proton build and umu launcher. Preparation, installers, tools, debug runs, Steam requests and forced exits do not replace the record.

If a changed setup fails, choose **Retry last working setup** for one launch. **Manage → Compatibility → Pin last working setup** makes that configuration the game’s default. Cleanup keeps the referenced managed Proton build. External tools must still be installed. Retry uses your current prefix and saves, including any changes a newer runtime already made.

The game panel offers targeted fixes when Novelty can identify a problem. For example, a fatal Wine loader error for `quartz.dll` or `qasf.dll` can open **Compatibility** with the matching Winetricks request filled in. Review and save the request, then approve installation on Play. You can inspect the log in **Manage → Diagnostics**.

## Moving between devices

Paired devices exchange finished and interrupted play sessions for matching games while both libraries are open. Replay uses the original device’s dates. LAN installs follow their source’s title, VNDB details and preview cover. Editing these locally pauses updates. For an existing linked game, choose **Sync title, VNDB and cover…** to select a source or keep local details.

Before ordinary Play, Novelty checks for a different save snapshot on paired devices. **Play local** skips replacement. **Review saves** fetches the selected device’s progress for verification. The self-hosted server takes over save checks when enabled. Headless launches report differences on stderr and continue locally.

## Keeping progress

To reset one title, choose it in **Stats → Game** and select **Clear playtime for game**. **Stats → All Games → Clear all playtime** clears every year in the active library and requires a second confirmation. Close any affected running games first. Both actions keep game files, saves, other libraries and paired devices intact. Novelty keeps the cleared session IDs locally so LAN sync skips those sessions while continuing to import new ones.

**Delete…** offers to uninstall an installed game. Leave local deletion unchecked to keep the library entry, settings, playtime and verified backups. Confirm every save location under **Manage → Saves** first. Uninstall removes the game folder and prefix, including any unmapped files inside them. Native Linux games can use **Browse → Select Ren’Py folder…** for a title under `~/.renpy`. External files stay in place.

After reinstalling, select **Uninstalled → Relink folder…**, prepare the prefix if necessary and restore a snapshot under **Manage → Saves**. Server save deletion has its own confirmation and requires a previously accepted revision. It removes all revisions of that game key. Paired devices retain their copies. Reconnecting a game can bring its play sessions back from a peer.

## Data Layout

Novelty keeps its own state inside the application directory and your chosen Games folder:

| Path | Purpose |
| --- | --- |
| `<app>/data/settings.json` | App preferences (selected Games folder, library view, auto GE update check) |
| `<app>/data/libraries.json` | Library shortcuts, local names and profile IDs |
| `<app>/data/local-settings.json` | External Proton paths registered on this machine |
| `<Games>/.novelty/settings.json` | Library defaults (default recipe, backend, runner, `umu`, `steam`) |
| `<Games>/.novelty/library.sqlite` | Registered games, overrides, and playtime tables |
| `<Games>/.novelty/recipes/{general,games}/` | General and game-specific JSON recipes |
| `<Games>/.novelty/prefixes/<id>/` | Per-game Wine/Proton prefixes |
| `<Games>/.novelty/installations/<id>/` | Per-game logs, receipts, save config, and snapshots |
| `<Games>/.novelty/runners/` & `tools/` | Managed GE-Proton builds and `umu` launcher |

Library-owned paths are stored relative to `<Games>`, so moving or backing up the Games folder (along with `<app>/data/`) preserves game IDs, settings, and saves.

## Recipes

Every newly added game starts from the library's default general recipe (`general-vn` or `general-game`, selected on first launch or in **Settings → Library**). To apply a game-specific configuration, import a recipe JSON in **Manage → Setup → Import…** (or manage all recipes in **Settings → Library → Edit recipes…**), preview the changes, and confirm. Local edits in **Manage** are stored as per-game overrides and never mutate recipe files; **Manage → Advanced → Export recipe…** writes a clean standalone recipe JSON ready to share.

**Visual Novel** uses Japanese locale and Tokyo time for Windows games. **Game** uses system defaults. Neither adds codecs, graphics tweaks or fonts. Fresh native games use the desktop locale and time zone unless a recipe specifies its own. Change them independently in **Manage → Compatibility**. The time zone is also available as `TZ` in Advanced.

For a new combined Ren’Py distribution, Novelty can select the native launcher when the root Windows game has a matching executable shell script, Linux runtime and game data. Windows installers and explicit Windows configurations keep the Windows path. To use LunaHook with a native import, choose the Windows executable in **Manage → Setup**, select umu in **Compatibility**, and check locale and time zone before saving. Native and Windows editions can use different save folders.

A recipe can set `"inherits": "general-game"` at the top level. Only settings are inherited. Omit a setting to keep the parent's value. Supply a list or environment object to replace that entire field, including `[]` or `{}` to clear it. A missing parent or a cycle prevents application. Changes affect new imports and the next confirmed recipe application. Previously installed games keep their saved settings.

Minimal example

```json
{
  "schema": 1,
  "id": "story",
  "name": "Story",
  "category": "visual_novel",
  "settings": {
    "executable": "Folder/Story.exe",
    "locale": "ja_JP.UTF-8",
    "environment": { "TZ": "Asia/Tokyo" },
    "save_candidates": [{ "scope": "game", "path": "Folder/game/saves" }]
  }
}
```

- `settings.winetricks` is restricted to a reviewed allowlist (`fakejapanese`, `cjkfonts`, `corefonts`, `quartz`, `wmp11`, `qasf`) and requires explicit approval before modifying a prefix.
- `settings.environment` is restricted to reviewed game/runtime variables (`DXVK_*`, `VKD3D_*`, `LC_*`, `TZ`, `LANG`, `NOVELTY_APP_*`, and reviewed Wine/Proton options).

### Troubleshooting Windows games

Open **Manage → Diagnostics → Technical details** to inspect the resolved runner, umu path, Steam Linux Runtime version, Windows ANSI code page and MS Gothic font link. **Check again** rereads the saved setup. The launch log records what a launch actually used.

- For garbled Japanese text, check the locale and code page 932. Filenames already damaged during extraction need a correctly decoded copy of the archive.
- For missing glyphs, check the font link first. **Compatibility → Request Japanese fonts** stages `fakejapanese` for review. Substituted fonts can change line wrapping. Saving the request still requires approval on Play or Setup Prefix.
- For a rendering issue, try `PROTON_USE_WINED3D=1` under **Advanced → Environment**. Remove the line to undo the change. Test movie playback and skipping separately before adding any codecs.
- **Refresh Steam Linux Runtime** appears for an installed, versioned library runtime under Technical details. Close all games before starting. Novelty uses umu to prepare a temporary copy and swaps it in after verification. This affects games sharing that runtime. Legacy and peer-specific copies stay separate. Ordinary Play keeps runtime updates disabled.

## Roadmap

A centralized community recipe catalog is planned once the launcher and its contributor community are established. Match builds using executable fingerprints and engine signatures alongside VNDB IDs. Distinguish editions, patches, fan builds and recreations. Show the proposed changes for approval and preserve local overrides. Local recipe files remain usable offline.

## Self-Hosted Save Server

Build `novelty-save-server` and run it with a private data directory:

```sh
./build/novelty-save-server --data /path/to/save-server-data
```

It binds to `127.0.0.1:42428` by default and generates an owner-only `access.token` in its data directory. Put it behind a TLS reverse proxy for multi-device access, then enter the HTTPS URL and token in **Settings → Saves & Devices**. See [docs/novelty_sync_rfc_v0.4.md](docs/novelty_sync_rfc_v0.4.md) for the sync contract.

## Building & Testing

For a clean Linux build, install CMake 3.24+, Ninja, a C++20 compiler, Qt 6.5+ (Core, Gui, Widgets, Sql, Network, DBus), OpenSSL, Python 3.12 and `dbus-run-session`. The Windows text companion also needs `x86_64-w64-mingw32-g++` (Ubuntu package `g++-mingw-w64-x86-64`).

```sh
bash scripts/build.sh
./run.sh
```

`scripts/build.sh` builds all targets into `build/` and runs the full CTest regression suite. On SteamOS, it automatically uses the local Flatpak Freedesktop SDK and `.tools/qt-include` headers against system Qt 6 libraries.

Useful scripts and headless flags:

- `python3 scripts/install-umu.py /path/to/Games` — install pinned `umu` into a library from the terminal.
- `python3 scripts/package-portable.py --output dist/Novelty` — assemble a portable Linux directory after building. Use Python 3.12+ and a new output directory. The packager needs `qmake6` and the matching Qt plugins.
- `./build/novelty --help` — list headless CLI flags (`--root`, `--list`, `--run`, `--prepare`, `--install`, `--prefix-tool`, `--extra-exe`, `--debug-wine`, `--sync-server-game`).
- `python3 tests/kwin_playtime_acceptance.py build/novelty build/novelty_kwin_window_fixture` — opt-in live KDE Plasma 6 / KWin window focus acceptance check.

## Further Documentation

- [examples/recipes/README.md](examples/recipes/README.md) — Recipe schema and full example.
- [docs/novelty_sync_rfc_v0.4.md](docs/novelty_sync_rfc_v0.4.md) — Save snapshot, LAN, and save-server sync specification.
- [docs/reliability-hardening.md](docs/reliability-hardening.md) — Durability, crash-recovery, and failure-injection details.
