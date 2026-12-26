# Web version

The game in a web page. The firmware, `main.hex`, runs without changes in an emulator of the PIC16F877
compiled to WebAssembly.

## Build

You need `clang` and `lld`, but not XC8:

```sh
web/build.sh                  # or web/build.sh other.hex
python3 -m http.server -d web/dist
```

Then open <http://localhost:8000>. `web/dist` is a static site, but it has to come from a web server,
because browsers do not load modules from `file://`.

After each push to `main` that changes `web/` or `main.hex`, GitHub Actions builds the site, tests it and
publishes it at <https://plinkr.github.io/PIC16F877-Chess/>. The workflow is
`.github/workflows/web.yml`.

## Test

With Node.js 22 or later:

```sh
node --test web/test.mjs
```

It plays whole games with the emulator and the firmware of `web/dist`, and checks every move with
chess.js. It takes about a minute. After each change of the firmware, build the site and run it again.

## How it works

| File | Contents |
|---|---|
| `pic.c` | Emulator: the core, timer 1, the serial port and the ILI9341 |
| `site/pic.js` | Loads the emulator and talks to it through the serial port |
| `site/worker.js` | Runs the PIC in a Web Worker |
| `site/game.js` | State of the game, undo and draws |
| `site/app.js` | The page |
| `site/i18n.js` | The page in Spanish, and the messages in both languages |

- The page is in Spanish if the browser prefers it to English, and in English otherwise. The English text
  is in `index.html`, so a change there needs the same change in `site/i18n.js`. The display of the PIC is
  always in English, because the text is in the firmware.
- The page follows the game only through the serial port, never by RAM address, because the addresses
  change when the firmware is rebuilt. A new firmware works if its messages do not change.
- The PIC measures its thinking time with its own clock. At full speed it plays the same moves, only
  sooner.
- At the real speed, the PIC also thinks in the turn of the player, as on the chip. At full speed it does
  not: it would use a whole processor core and think for much longer than the chip.
- When the PIC only waits for a move, the emulator stops and does not use the processor.
- chess.js shows the legal moves and detects the draws that the firmware does not. The PIC chooses its
  own moves and checks yours.
- `pic.c` only emulates what the firmware uses. It has to change too if the firmware uses another
  peripheral, changes the settings of timer 1 or the serial port, or reads the buttons when it is not
  the turn of the player.
- The core of `pic.c` is a rewrite of `tests/pic14emu.c`. The emulator of SimulIDE was not an option: it
  depends on Qt, and its license is the AGPL.

The page is tested in Chromium and Firefox, but not in Safari or on a real phone.

## Third-party files

- `site/vendor/chess.js`: [chess.js](https://github.com/jhlywa/chess.js) 1.4.0, BSD 2-Clause. The
  [license](site/vendor/chess.js.LICENSE) is next to it.
- `site/pieces`: [chess pieces](https://commons.wikimedia.org/wiki/Category:SVG_chess_pieces) by
  Colin M.L. Burnett, used under the [BSD license](site/pieces/LICENSE). Only a `viewBox` was added.
