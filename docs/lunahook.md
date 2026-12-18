# Reading dialogue with LunaHook

Right-click a supported Windows game and choose **Play with hook**, or select it and press **Ctrl+Shift+P**. Novelty offers to install the verified tools on first use and attaches to the executable it launches through umu and Proton. You can also install them from **Settings → Compatibility → Text Hook**. Ordinary Play works without LunaHook.

## Select a stream

1. Advance a few lines of dialogue in the game. Compare the live previews in **Text streams** with the text on screen. **★ Recommended** marks a likely match after several distinct sentences. You can choose any stream. Tied candidates stay unmarked.
2. Click a stream to view its recent text and send subsequent lines to your chosen outputs. Type a few words from the game into the search field to filter the list by recent dialogue, hook name, code or context. Rows with the same name show their context in hexadecimal. Hover over the row to see the full identifier and hook code. **Copy hook code** copies the selected code when available.
3. Choose **Open texthooker** for the local browser page with selectable text for tools such as Yomitan. The default address is `http://127.0.0.1:6677/`. External readers can connect to `ws://127.0.0.1:6677/` for plain text, or use **Auto-copy** for clipboard-based translation tools. Clipboard managers may retain those lines. **Send latest** resends the current processed text if your reader connected after the line appeared.
4. Optionally click **Save preset**. This remembers the active streams in order, their hook codes and available contexts, line separator, delay, code page and filters for this installation. Trying another stream leaves the preset intact. If an older preset matches several streams, select the correct one and save the preset again. **Forget preset** returns to the defaults on the next launch.

Close or hide the selector to keep reading in another app. Use **Ctrl+Shift+P** in Novelty or **Show active LunaHook** to bring it back. **Stop hook** ends capture for this launch and leaves the game running. Quitting the game releases the reader port.

## Combine a speaker and dialogue

Select the speaker stream first, enable **Combine**, then check the dialogue row. Numbers show the order in which the streams will be sent. Uncheck and recheck a row to put it last. Choose a line break, a space or no separator. While Combine is enabled, clicking the text of a row previews it without changing the checked outputs.

Novelty groups lines that arrive within a short interval of each other (up to 100 ms). A missing name leaves the dialogue on its own. If the game already includes names in its dialogue stream, leave Combine off.

## Check the text

Use **Raw** to inspect the latest unprocessed event. **Text processing…** shows a test sample and a live preview. You can edit the sample without sending it to the clipboard or connected readers. The individual controls handle progressive redraws, repeated characters, repeated phrases, recognized Japanese ruby markup and line breaks. Find and replace accepts plain text or a regular expression. Use `\1` through `\9` to insert captured groups. Leave the replacement empty to remove a match.

For KiriKiri games, try the stream containing complete sentences first. If you see a growing series of fragments interleaved with doubled characters, enable **Clean repeats**. When the game repeats a phrase intentionally, leave progressive redraws enabled and turn off repeated phrases in **Text processing…**.

## Adjust extraction

- **Flush** controls how long LunaHook waits for a pause in the text. Increase it for fragments or reduce it for slow output. Instant requests the minimum native delay of 1 ms. With older helpers Novelty combines chunks locally instead.
- **Dedupe** skips consecutive identical lines. **Clean repeats** can recover the final sentence when a game redraws progressively longer versions of the same line in one event. It also removes doubled characters and repeated phrases. Turn it off if intentional repetition disappears.
- **Pause** ignores new text until you resume. You can also select text in **Recent text** while new lines arrive.
- **Hook settings** lets you paste a trusted H-code for your game build and choose **Insert hook**. To reuse the code automatically, select its stream after it produces text and click **Save preset** with the matching code still in the field. Novelty records that choice on this device. A copied preset alone can only prefill the field. **Forget preset** also clears automatic insertion. **Add PC hooks** tries generic Windows text functions if normal detection misses the dialogue. It may add many noisy streams.
- **Code page** affects multibyte hooks without an explicit encoding. Start with 932 for Japanese. Changing it has no effect on Unicode hooks.

Delay, encoding and filter changes last for this session unless you save a preset. Clipboard, WebSocket, font and always-on-top preferences apply across games. Change the reader port in Settings if another program is using it.

## If no text appears

Check that the selected executable is the game itself. A separate launcher that starts a different executable may prevent detection. Native Linux games, Steam shortcuts and unsupported titles may have no hook option. Use a compatible Proton build and the packaged Windows text companion. Try ordinary Play to check that the game itself launches. Finish active hook sessions before changing the LunaHook installation.
