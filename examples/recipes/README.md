# Recipe reference

Start with the [minimal recipe](../../docs/guide.md#minimal-example) or adapt the [full example](all-fields.json). The example is an illustrative template. Replace or remove the sample paths, identifiers and options before use.

Import the file in **Settings → Library → Edit recipes…** or **Manage → Setup → Import…**. You can also put it in `Games/.novelty/recipes/games/example-vn-all-fields.json`. The filename must match the recipe’s `id`. General recipes live under `general/` and can be selected as the library default for new games.

## Defaults and inheritance

Choose `game` or `visual_novel` for `category`. A recipe can stand alone or set a top-level parent such as `"inherits": "general-vn"`. Only `settings` are inherited. Omit a key to keep the parent’s value. A list or environment object replaces the entire inherited field, so use `[]` or `{}` to clear it. A missing parent or a cycle prevents application.

## Settings

- **Paths** are relative to the game folder. Use forward slashes and avoid `..` and absolute paths. Use `.` for the working directory if the game starts in its root folder. An explicit executable takes priority over `ignore_executables`.
- **Runtime** options include a version name or a selector such as `ge-proton-latest`, `proton-latest` or `proton-experimental` for `runner`. Set `umu_launcher` to a selector such as `umu-1.4.4` or `umu-latest`. Empty selections use the library defaults. The backend can be `umu`, `native` or `steam`. The Steam launch ID applies to the Steam backend.
- **Compatibility** uses `umu_game_id` for game fixes and `store` for store-specific fixes. Winetricks requires `umu` and explicit approval. Supported verbs are `fakejapanese`, `cjkfonts`, `corefonts`, `quartz`, `wmp11` and `qasf`.
- **Locale** accepts a code such as `ja_JP.UTF-8` or `system` for the desktop locale. Set the time zone independently with `environment.TZ`.
- **Arguments** are literal array entries. DLL overrides belong under `environment.WINEDLLOVERRIDES`. See the [allowed environment keys](../../src/game_environment.h).
- **Save paths** in `save_candidates` take priority over `saves`. A recipe never overwrites confirmed mappings. Check the locations under **Manage → Saves**.

| Save scope | Starting folder |
| --- | --- |
| `game` | Game folder |
| `appdata` | Wine user’s AppData/Roaming |
| `documents` | Wine user’s Documents |
| `prefix` | Wine prefix root |

## Metadata

Use the top-level `metadata` object for `vndb_id` and `release_id`. Enter the actual `v…` and `r…` identifiers or omit them. Novelty tracks revisions, prefix paths, confirmed save mappings and server links separately.
