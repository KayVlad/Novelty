# Novelty guide

[Back to the README](../README.md) · [Build from source](#build-from-source) · [Recipes](#recipes) · [Troubleshooting](#troubleshooting-windows-games) · [LunaHook](lunahook.md)

## Adding a game

Choose a Games folder on first launch. Novelty treats each direct subfolder as one game and searches inside for executables. It waits for copying to finish before adding a folder. Press **Rescan** to check again.

- **Add game → Select folder** moves an external game folder into the active library. To keep the original, copy the folder into the library yourself.
- **Add game → Run installer** runs a Windows installer in a managed prefix. Use the suggested destination under `C:\NoveltyGames`.
- **Manage → Setup** lets you choose the executable and working directory, apply a patch, relink a moved folder or create a Steam shortcut.

Novelty looks up titles and cover art on VNDB. If a lookup takes more than six seconds, the game appears while the lookup continues. Read the cached synopsis with **View more**. For a wrong match, open **Manage → Overview → Edit metadata**.

## Choosing a runtime

**Proton Manager** downloads GE-Proton releases, verifies their SHA-512 checksums and can check for updates. You can also register an external Proton folder or use a detected Steam Proton build. First Play can install missing tools. Use **Manage → Compatibility** to change the backend or runner for a single game.

## Multiple libraries

Click the library name beside **Novelty** or press **Ctrl+L**. **Add library** opens an existing Games folder or creates a new one. Use **Manage libraries** to rename a shortcut or forget an inactive library. Neither action changes the folder on disk. Disconnected drives remain listed. Reopen the menu after reconnecting one.

**All libraries** searches local titles across connected libraries. Choose **Show in library** or **Play** to switch to the owning library. Novelty remembers the last active folder. Settings, Stats, LAN pairing, discovery and sync operate on the active library. Register separate libraries with separate folders. Moving a library preserves its identity, so two copies of the same library cannot be registered as independent peers.

## Play and recovery

Use **All**, **Installed**, **LAN**, **Needs setup** or **Uninstalled** with the search box. Sort by title, last played, foreground playtime or developer. **Needs setup** lists games that need a decision, such as choosing an executable or reconnecting a folder. **Setup on Play** means Novelty can prepare the runtime when you press Play. Missing metadata, offline peers and save discovery before the first save are normal.

After a game runs for at least ten seconds and exits successfully, Novelty remembers its launch settings in the installation’s `last-working.json`. This includes the executable, working directory, arguments, locale, game environment overrides and, for Windows games, the resolved Proton build and umu launcher. Preparation, installers, tools, debug runs, Steam requests and forced exits do not replace the record.

If a changed setup fails, choose **Retry last working setup** for one launch. **Manage → Compatibility → Pin last working setup** makes that configuration the game’s default. Cleanup keeps the referenced managed Proton build. External tools must still be installed. Retry uses your current prefix and saves, including any changes a newer runtime already made.

The game panel offers targeted fixes when Novelty can identify a problem. For example, a fatal Wine loader error for `quartz.dll` or `qasf.dll` can open **Compatibility** with the matching Winetricks request filled in. Review and save the request, then approve installation on Play. You can inspect the log in **Manage → Diagnostics**.

## Updating Novelty

Starting with v0.2.0, the desktop installer enables automatic updates. Older installations need one more run of the installer once a managed release is available. Source builds and manually extracted archives stay under your control.

When you open the desktop app, Novelty checks GitHub for a stable release at most once a day. It downloads the signed update in the background and tests the new launcher in a temporary library. Choose **What’s new**, **Restart & update**, or **Later**. A pending update waits for the next ordinary startup with no other Novelty sessions running. A failed trial launch restores the previous release.

Use **Settings → Advanced** to turn automatic updates off or check manually. A manual check also prepares an available update. Steam game launches and background monitors skip update checks.

## Moving between devices

Use the same Novelty version on both devices. A version mismatch pauses LAN transfers and sync. **Devices** shows which side needs an update. Existing pairings remain saved and reconnect automatically once the versions match.

1. Open **Settings → Saves & Devices → Devices & pairing** on both machines and choose **Pair device**.
2. On one machine, select the other pairing screen or enter its displayed IP and temporary pairing port. Select **Connect**.
3. Enter the six-digit code and select **Pair**. On the machine displaying the code, select **Confirm pairing** only if you entered it on the intended device.

Keep both libraries open, choose the remote game and select **Install**. If discovery fails after pairing, use **Reconnect** with the address and service port on the other machine’s Devices screen. Novelty verifies the device before saving the address.

Novelty checks the source files first. For Windows games, it copies matching Proton and umu files from the receiving library when their checksums match. Each game keeps its own writable environment, so allow space for the full installation. Saves are checked separately after installation.

If the connection drops or you cancel, select **Install** again from the same device. Novelty checks completed files and resumes a partial file at the last matching MiB boundary. A failed check restarts that file.

Paired devices exchange finished and interrupted play sessions for matching games while both libraries are open. Replay uses the original device’s dates. LAN installs follow their source’s title, VNDB details and preview cover. Editing these locally pauses updates. For an existing linked game, choose **Sync title, VNDB and cover…** to select a source or keep local details.

Before ordinary Play, Novelty checks for a different save snapshot on paired devices. **Play local** skips replacement. **Review saves** fetches the selected device’s progress for verification. The self-hosted server takes over save checks when enabled. Headless launches report differences on stderr and continue locally.

## Keeping progress

To reset one title, choose it in **Stats → Game** and select **Clear playtime for game**. **Stats → All Games → Clear all playtime** clears every year in the active library and requires a second confirmation. Close any affected running games first. Both actions keep game files, saves, other libraries and paired devices intact. Novelty keeps the cleared session IDs locally so LAN sync skips those sessions while continuing to import new ones.

**Delete…** offers to uninstall an installed game. Leave local deletion unchecked to keep the library entry, settings, playtime and verified backups. Confirm every save location under **Manage → Saves** first. Uninstall removes the game folder and prefix, including any unmapped files inside them. Native Linux games can use **Browse → Select Ren’Py folder…** for a title under `~/.renpy`. External files stay in place.

After reinstalling, select **Uninstalled → Relink folder…**, prepare the prefix if necessary and restore a snapshot under **Manage → Saves**. Server save deletion has its own confirmation and requires a previously accepted revision. It removes all revisions of that game key. Paired devices retain their copies. Reconnecting a game can bring its play sessions back from a peer.

## Data Layout

For a source build, `<app>` is the `build/` directory. Desktop installs use `$XDG_DATA_HOME/novelty-launcher/bin`, usually `~/.local/share/novelty-launcher/bin`. Novelty also keeps a hidden `.novelty` directory in each Games folder.

| Path | Purpose |
| --- | --- |
| `<app>/data/settings.json` | App preferences (selected Games folder, library view, Novelty and GE update preferences) |
| `<app>/data/libraries.json` | Library shortcuts, local names and profile IDs |
| `<app>/data/local-settings.json` | External Proton paths registered on this machine |
| `<Games>/.novelty/settings.json` | Library defaults (default recipe, backend, runner, `umu`, `steam`) |
| `<Games>/.novelty/library.sqlite` | Registered games, overrides, and playtime tables |
| `<Games>/.novelty/recipes/{general,games}/` | General and game-specific JSON recipes |
| `<Games>/.novelty/prefixes/<id>/` | Per-game Wine/Proton prefixes |
| `<Games>/.novelty/installations/<id>/` | Per-game logs, receipts, save config, and snapshots |
| `<Games>/.novelty/runners/` & `tools/` | Managed GE-Proton builds and `umu` launcher |

Back up the whole Games folder, including its hidden `.novelty` directory, and `<app>/data/`. Check **Manage → Saves** for external locations such as `~/.renpy` and back those up separately. Keep `build/data/` when cleaning a source build.

## Recipes

Every newly added game starts from the library's default general recipe (`general-vn` or `general-game`, selected on first launch or in **Settings → Library**). To apply a game-specific configuration, import a recipe JSON in **Manage → Setup → Import…** (or manage all recipes in **Settings → Library → Edit recipes…**), preview the changes, and confirm. Local edits in **Manage** are stored as per-game overrides and never mutate recipe files. **Manage → Advanced → Export recipe…** writes a clean standalone recipe JSON ready to share.

**Visual Novel** uses Japanese locale and Tokyo time for Windows games. **Game** uses system defaults. Neither adds codecs, graphics tweaks or fonts. Fresh native games use the desktop locale and time zone unless a recipe specifies its own. Change them independently in **Manage → Compatibility**. The time zone is also available as `TZ` in Advanced.

For a new combined Ren’Py distribution, Novelty can select the native launcher when the root Windows game has a matching executable shell script, Linux runtime and game data. Windows installers and explicit Windows configurations keep the Windows path. To use LunaHook with a native import, choose the Windows executable in **Manage → Setup**, select umu in **Compatibility**, and check locale and time zone before saving. Native and Windows editions can use different save folders.

A recipe can set `"inherits": "general-game"` at the top level. Only settings are inherited. Omit a setting to keep the parent's value. Supply a list or environment object to replace that entire field, including `[]` or `{}` to clear it. A missing parent or a cycle prevents application. Changes affect new imports and the next confirmed recipe application. Previously installed games keep their saved settings.

[Recipe fields and a complete example](../examples/recipes/README.md)

### Minimal example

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

The optional server is experimental. From the project root, build the server and give it a private data directory.

```sh
cmake --build build --parallel 2 --target novelty-save-server
./build/novelty-save-server --data "$HOME/novelty-save-server-data"
```

It binds to `127.0.0.1:42428` by default and generates an owner-only `access.token` in its data directory. Put it behind a TLS reverse proxy for multi-device access, then enter the HTTPS URL and token in **Settings → Saves & Devices**. See [save sync specification](novelty_sync_rfc_v0.4.md) for the sync contract.

## Build from source

Use a writable checkout on x86-64 Linux. Install the following to [compile Novelty yourself](../README.md#compile-it-yourself).

- Git, Bash, CMake 3.24 or newer, Make or Ninja, and a C++20 compiler.
- Qt 6.4.2 or newer with development files for Core, Gui, Widgets, Network, DBus and Sql, plus the Qt SQLite driver.
- OpenSSL development files and the MinGW-w64 cross-compiler `x86_64-w64-mingw32-g++` for the bundled Windows text companion. The Ubuntu package is `g++-mingw-w64-x86-64`. The build requires this compiler even if you leave LunaHook disabled.
- Python 3 for the runtime installers. Python 3.12 or newer is recommended for GE-Proton extraction.

Run these commands from the project root.

```sh
./scripts/build.sh --launcher-only
./run.sh
```

The launcher build includes the text companion and skips test targets and the save server. Keep the checkout together so Novelty can find the installer scripts. To update a clean checkout, close Novelty and run `git pull --ff-only && ./scripts/build.sh --launcher-only`. Your preferences live in [build/data/](#data-layout).

On Steam Deck, use Desktop Mode and a development environment with the dependencies above. The fallback in `scripts/build.sh` is specific to a local Qt 6.9.1 installation, matching headers from `scripts/bootstrap-qt-headers.py` and the Freedesktop SDK 25.08. A stock SteamOS installation needs additional setup.

### Development and testing

Install `dbus-run-session` as well. Running `./scripts/build.sh` without arguments enables testing, builds all targets and runs CTest. The [Linux CI workflow](../.github/workflows/linux-tests.yml) shows the build environment and commands used on Ubuntu.

### Other tools

- `python3 scripts/install-umu.py /path/to/Games` — install pinned `umu` into a library from the terminal.
- `python3 scripts/package-portable.py --output dist/Novelty` — assemble a portable Linux directory after building both the launcher and the save server. Use Python 3.12+ and a new output directory. The packager needs `qmake6` and the matching Qt plugins.
- `./build/novelty --help` — list headless CLI flags (`--root`, `--list`, `--run`, `--prepare`, `--install`, `--prefix-tool`, `--extra-exe`, `--debug-wine`, `--sync-server-game`).
- `python3 tests/kwin_playtime_acceptance.py build/novelty build/novelty_kwin_window_fixture` — opt-in live KDE Plasma 6 / KWin window focus acceptance check.
