# SimulIDE-PIC16F877-Chess

A chess game that runs on a PIC16F877: an 8-bit microcontroller with 368 bytes of RAM, 8192 words of
flash and 5 MIPS. It draws the board on an ILI9341 display and takes moves from buttons or a serial
port. The circuit runs in [SimulIDE](https://github.com/Arcachofo/SimulIDE-dev).

![The circuit during a game](docs/circuit.png)

You can play either side. The PIC answers in up to 10 seconds, depending on the level.

You can [play it in your browser](https://plinkr.github.io/SimulIDE-PIC16F877-Chess/). The
[web version](web/README.md) runs the same firmware in an emulator.

## Quick start

1. Install SimulIDE 2.1.0-RC1 or later. The circuit is tested with the
   [SimulIDE-mcp](https://github.com/plinkr/SimulIDE-mcp/releases) build `mcp2`.
2. Open `Chess_PIC16F877.sim2`. It loads `main.hex`, which is included, so you do not need a compiler.
3. Start the simulation and play.

If the board is mirrored, your SimulIDE is older than the fix for the ILI9341. Update it, or set
`LCD_ORIENTATION` to `0x08` in `main.c` and rebuild.

## Controls

| Action | Button key | Serial port |
|---|---|---|
| Move the cursor | `W` `A` `S` `D` | |
| Move the cursor diagonally | `Q` `E` `Z` `C` | |
| Pick up or drop a piece | `F` | |
| Play a move | | `e2e4` |
| Next level, from 1 to 6 | `L` | `l` |
| Swap sides | `X` | `x` |
| Start: the PIC makes its move | `P` | `p` |
| New game | | `n` |
| Reset | `N` | |

- You can also click the buttons.
- Two directions pressed together, such as `W` and `A`, also move the cursor diagonally.
- To castle, move the king two squares. Pawns always promote to a queen.
- The serial port runs at 9600 baud, 8N1. It ignores what you type while the display shows
  `THINKING`.
- The serial port also shows the messages of the display and every move, yours as `YOU e2e4` and the
  PIC's as `PIC e7e5`, so the log has the whole game. After you swap sides, the names swap too.
- `n` starts a new game with the same side and level. The reset button also does that on a real chip,
  but SimulIDE clears the RAM: you get White and level 6, the defaults.
- Level 6 is the strongest, about 2000 Elo. See [Strength](#strength).
- At level 6, after the opening book, the PIC also thinks in your turn: it guesses your move and prepares
  the answer until you press a button or type. If the guess is right, it answers sooner, sometimes at
  once.
- The PIC plays the first moves from a small opening book, chosen at random, so games start in
  different ways. After the book, the low levels nearly always give the same answer to the same
  position.

### Playing Black

1. Swap sides. The board turns around and the display shows `PRESS START`.
2. Press start. The PIC plays the first move, and from then on it answers on its own.

You can also swap in the middle of a game, when it is your turn. The PIC waits for start, so you can
still change the level or swap back.

The game detects checkmate and stalemate. It does not detect draws by repetition, by the 50-move rule
or by insufficient material.

## Build

You need:

- [MPLAB XC8](https://www.microchip.com/en-us/tools-resources/develop/mplab-xc-compilers/xc8). The project is built with version 4.00, without a license.
- The `PIC16Fxxx_DFP` device pack, from the [Microchip pack repository](https://packs.download.microchip.com/).
  An `.atpack` file is a ZIP file. Extract it to
  `~/.mchp_packs/Microchip/PIC16Fxxx_DFP/<version>/`, or to the same path under `packs/` in the
  compiler directory.

Pass the compiler directory, the one that contains `bin/xc8-cc`:

```sh
./build.sh /path/to/xc8
```

You can set `XC8_DIR` instead, or have `xc8-cc` in `PATH`. `XC8_DFP` overrides the location of the
device pack. The result is `main.hex`.

The firmware uses 99.3% of the flash and 99% of the RAM.

## Tests

The engine also compiles on a PC, where the C code replaces the assembly code. Build the firmware
first, then run:

```sh
# Rules, opening book, evaluation and search
gcc -O2 -w -o build/perft tests/perft.c && build/perft

# The assembly code against the C code, in random games
gcc -O2 -w -o build/gendiff tests/gendiff.c && build/gendiff build/main.hex build/main.sym

# Whole games against the firmware in the emulator, to check the call depth, the opening book
# and the search in the turn of the player
gcc -O2 -w -o build/play tests/play.c && build/play build/main.hex build/main.sym
```

`tests/bench.c` checks that the PIC and the PC choose the same moves, and measures the speed. The PIC
side runs in the emulator of `tests/pic14emu.c`. The PC result and the `ram` line must be equal:

```sh
gcc -O2 -w -DSTATS -o build/bench-pc tests/bench.c engine.c && build/bench-pc

"$XC8_DIR/bin/xc8-cc" -mdfp="$XC8_DFP" -mcpu=16F877 -O2 -DSTATS -o build/bench.elf tests/bench.c engine.c gen.S
gcc -O2 -w -o build/pic14emu tests/pic14emu.c
build/pic14emu build/bench.hex build/bench.sym "$(awk '$1 == "_out" { print $2 }' build/bench.sym)" 24
```

To measure whether a change makes the engine stronger, see [Measuring the strength](tests/strength.md).

## How it works

| File | Contents |
|---|---|
| `main.c` | Display, buttons, serial port and game loop |
| `engine.c` | Rules, evaluation and search |
| `gen.S` | Move generator, attack detection, piece values and moves on the board in assembly |
| `gen_tables.py` | Source of the evaluation tables, `tables.h` and `tables.inc` |
| `gen_pieces.py` | Source of the piece sprites and the text font, `pieces.h` |
| `openings.txt`, `gen_book.c` | Opening lines, and the program that turns them into `book.h` |
| `web/` | [Web version](web/README.md): an emulator of the PIC and the page |

The search is an iterative deepening alpha-beta with aspiration and null windows, late move reductions,
null move, futility pruning, killer moves and a quiescence search. It visits about 2,900 positions per
second.

Three limits of the chip shape the code:

- **RAM.** There are no move lists and no transposition table. The generator finds the move that comes
  after the last one tried, and the search keeps 12 bytes per ply.
- **Hardware stack.** Calls can only nest 8 levels, so the search is a loop, not a recursive function.
  `build.sh` fails if the C code goes over that depth, but it does not see the calls inside `gen.S`.
  `tests/play.c` does.
- **Flash.** The sprites are compressed, and most pieces store only their left half.

To change the tables or the sprites, edit the Python script and run it. `gen_pieces.py` needs NumPy,
SciPy, Pillow and the Chess Merida Unicode and DejaVu Sans Bold fonts; their paths are at the top of
the script.

To change the openings, edit `openings.txt` and run this. The book holds up to 255 moves:

```sh
gcc -O2 -o build/gen_book gen_book.c && build/gen_book < openings.txt > build/book.h && mv build/book.h book.h
```

## Strength

| Level | Approximate Elo |
|---|---|
| 1 | 1150 |
| 2 | 1350 |
| 3 | 1500 |
| 4 | 1650 |
| 5 | 1700 |
| 6 | 2000 |

These figures are on the CCRL Blitz scale, which rates engines, and are not comparable with FIDE or
Lichess ratings. They come from games on a PC, with the number of positions that the PIC searches in the
time of each level, against Stockfish 19 limited with `UCI_Elo`. Level 6 scored 68% against 1700,
56% against 1900, 40% against 2100 and 33% against 2300, in 500 games each. Expect an error of about
150 points, and more in the low levels.
[Measuring the strength](tests/strength.md) explains how to repeat it.

## Real hardware

The firmware has only run in SimulIDE and in emulators. The wiring is at the top of `main.c`. The
ILI9341 works at 3.3 V, so a PIC at 5 V needs level shifting.

## License

[MIT](LICENSE.md), except the [third-party files](web/README.md#third-party-files) of the web version.
