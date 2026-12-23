# SimulIDE-PIC16F877-ChessEngine

A chess game that runs on a PIC16F877: an 8-bit microcontroller with 368 bytes of RAM, 8192 words of
flash and 5 MIPS. It draws the board on an ILI9341 display and takes moves from buttons or a serial
port. The circuit runs in [SimulIDE](https://github.com/Arcachofo/SimulIDE-dev).

![The circuit during a game](docs/circuit.png)

You can play either side. The PIC answers in up to 10 seconds, depending on the level.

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
| Pick up or drop a piece | `E` | |
| Play a move | | `e2e4` |
| Next level, from 1 to 10 | `L` | `l` |
| Swap sides | `X` | `x` |
| Start: the PIC makes its move | `P` | `p` |
| New game | | `n` |
| Reset | `N` | |

- You can also click the buttons.
- To castle, move the king two squares. Pawns always promote to a queen.
- The serial port runs at 9600 baud, 8N1. The PIC sends its moves and messages there too. It ignores
  what you type while it is thinking.
- `n` starts a new game with the same side and level. The reset button also does that on a real chip,
  but SimulIDE clears the RAM: you get White and level 10, the defaults.
- Level 10 is the strongest.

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

The firmware uses 99.5% of the flash and 98% of the RAM.

## Tests

The engine also compiles on a PC, where the C code replaces the assembly code. Build the firmware
first, then run:

```sh
# Rules, evaluation and search
gcc -O2 -w -o build/perft tests/perft.c && build/perft

# The assembly code against the C code, in random games
gcc -O2 -w -o build/gendiff tests/gendiff.c && build/gendiff build/main.hex build/main.sym
```

`tests/bench.c` checks that the PIC and the PC choose the same moves, and measures the speed. The PIC
side runs in the emulator of `tests/pic14emu.c`. The PC result and the `ram` line must be equal:

```sh
gcc -O2 -w -DSTATS -o build/bench-pc tests/bench.c engine.c && build/bench-pc

"$XC8_DIR/bin/xc8-cc" -mdfp="$XC8_DFP" -mcpu=16F877 -O2 -DSTATS -o build/bench.elf tests/bench.c engine.c gen.S
gcc -O2 -w -o build/pic14emu tests/pic14emu.c
build/pic14emu build/bench.hex build/bench.sym "$(awk '$1 == "_out" { print $2 }' build/bench.sym)" 24
```

## How it works

| File | Contents |
|---|---|
| `main.c` | Display, buttons, serial port and game loop |
| `engine.c` | Rules, evaluation and search |
| `gen.S` | Move generator, attack detection and piece values in assembly |
| `gen_tables.py` | Source of the evaluation tables, `tables.h` and `tables.inc` |
| `gen_pieces.py` | Source of the piece sprites and the text font, `pieces.h` |

The search is an iterative deepening alpha-beta with a null window, late move reductions, null move,
futility pruning, killer moves and a quiescence search. It visits about 1,500 positions per second.

Three limits of the chip shape the code:

- **RAM.** There are no move lists and no transposition table. The generator finds the move that comes
  after the last one tried, and the search keeps 12 bytes per ply.
- **Hardware stack.** Calls can only nest 8 levels, so the search is a loop, not a recursive function.
  `build.sh` fails if the C code goes over that depth.
- **Flash.** The sprites are compressed, and most pieces store only their left half.

To change the tables or the sprites, edit the Python script and run it. `gen_pieces.py` needs NumPy,
SciPy, Pillow and the Chess Merida Unicode and DejaVu Sans Bold fonts; their paths are at the top of
the script.

## Real hardware

The firmware has only run in SimulIDE. The wiring is at the top of `main.c`. The ILI9341 works at 3.3 V,
so a PIC at 5 V needs level shifting.

## License

[MIT](LICENSE.md)
