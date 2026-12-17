# Reading dialogue with LunaHook

Use **Settings → Compatibility → Text Hook** to install LunaHook. Ordinary Play works without the optional hook. For a supported Windows game using umu and Proton, right-click the game and choose **Play with hook** or press **Ctrl+Shift+P**.

1. Advance the game to a line of dialogue. Select a stream in the inspector whose preview matches what you see.
2. Advance a few more lines to distinguish dialogue from menus or character names. Novelty remembers your preferred stream name for the game.
3. Choose **Open texthooker** to read the selected text in your browser. The default local page is `http://127.0.0.1:6677/`. Other readers can use `ws://127.0.0.1:6677/`. If the port is busy, change it in Settings and reconnect the reader.

## Output controls

- **Flush** waits for a pause between text updates. Start with 150 ms. Increase it if you see fragments or use 0 ms for immediate output.
- **Dedupe** skips consecutive identical lines. **Clean repeats** can remove doubled characters or repeated phrases. Leave it off when intentional repetition matters.
- **Auto-copy** replaces the system clipboard with each finalized line from the selected stream. Clipboard managers may keep those lines.
- **WebSocket** broadcasts selected lines to connected local readers. Turn it off when you only need the inspector.
- **Pause** temporarily suppresses new output. It does not erase previously copied or received text.

## If no text appears

Check that the game has a Windows executable selected and uses the umu backend. The feature requires a compatible Proton build and the packaged Windows text companion. Native Linux games, Steam shortcuts and unsupported titles may have no hook option. Try ordinary Play to check that the game itself launches. Close active hook sessions before changing the LunaHook installation.
