# Recipe reference

`all-fields.json` demonstrates every current recipe field and settings key accepted by `src/recipes.cpp`. It is an illustrative draft, not a compatibility recommendation or an active catalog entry. Replace or remove the sample paths, identifiers and options before use.

After adapting it, import it in **Settings → Library → Edit recipes…** or **Manage → Setup → Import…**, or place it in `Games/.novelty/recipes/games/example-vn-all-fields.json` (filename must match `id`). General recipes live under `general/` and can be selected as the library's default recipe for newly added games. Category accepts `game` or `visual_novel`.

- **Paths:** executable and working-directory paths are relative to the game folder. `working_directory` may be `.`. Use forward slashes, without `..` or absolute paths. With an explicit executable, executable exclusions do not choose a different executable.
- **Runtime:** `runner` accepts a version name or supported selector, such as `ge-proton-latest`, `proton-latest` or `proton-experimental`. `umu_launcher` accepts a managed version selector such as `umu-1.4.4` or `umu-latest`. Empty runner/umu selections inherit global defaults. Backend accepts `umu`, `native` or `steam`; the Steam launch ID is relevant to the Steam backend. Winetricks requires `umu`.
- **Identifiers:** fill `vndb_id` and `release_id` with the actual `v…` and `r…` identifiers, or omit them. `umu_game_id` selects compatibility fixes; `store` selects store-specific fixes when applicable.
- **Saves:** `save_candidates` takes precedence over `saves` when both are present; their lists are not combined. Recipe save paths are suggestions until confirmed in **Manage → Saves** and never overwrite existing confirmed mappings. Scope `game` starts at the game folder, `appdata` at the Wine user's AppData/Roaming, `documents` at that user's Documents, and `prefix` at the prefix root.
- **Arguments/environment:** arguments are literal array entries. DLL overrides belong under `environment.WINEDLLOVERRIDES`. Environment keys are restricted by `src/game_environment.h`; arbitrary host environment variables are rejected.
- **Locale/components:** use a locale code such as `ja_JP.UTF-8`, or `system` to use the system locale. The Winetricks allowlist is `cjkfonts`, `corefonts`, `quartz`, `wmp11`, `qasf`.

Recipes are standalone JSON files (legacy `match`, `inherits`, `setup_profile` and `save_strategy` fields are no longer used). Tier, revision, provenance, prefix paths, confirmed save mappings and server links are managed by Novelty outside recipe files.
