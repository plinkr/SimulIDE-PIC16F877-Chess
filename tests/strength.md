# Measuring the strength

`tests/match.py` plays thousands of games on a PC to answer two questions: whether a change makes the
engine stronger, and how strong it is. It needs Python 3.12, gcc and Linux, and no Python packages.

## Is my change better?

Set `XC8_DIR` as for `build.sh`, change the engine and run:

```sh
export XC8_DIR=/path/to/xc8
tests/match.py compare
```

It compares the working tree with `HEAD`. To compare any two versions, give two git revisions, the old
one first: `tests/match.py compare v1 my-branch`.

It stops by itself with one of these results:

| Result | Meaning |
|---|---|
| `BETTER` | The change gains Elo. Keep it |
| `NOT BETTER` | The gain is not worth it, or there is a loss. Discard it |
| `NOT CONCLUSIVE` | The games ran out first. Raise `--games` |

A test takes from 1000 to a few thousand games, 5 to 20 minutes on a laptop with 4 cores. Do not stop it
early because the score looks good: two ideas that had scored 55% in 400 games turned out to be worth
nothing.

Useful options:

- `--elo0 -5 --elo1 5` for a change that saves flash or simplifies the code: `BETTER` then means that it
  does not lose strength.
- `--elo1 30` to discard bad ideas quickly.
- `--nodes 5000` gives both versions the same nodes instead of the same time. It does not need XC8, but
  it ignores the cost of the change.
- `--book` starts the games with the opening books, to compare two books.

### Before you accept a change

`compare` prints the flash and the RAM of both versions, or `DOES NOT FIT`. It also stops if the PIC and
the PC choose different moves in `tests/bench.c`. It does not replace the other tests in the
[README](../README.md#tests).

`tests/match.py speed` measures only the memory and the speed, without games.

## How strong is it?

This also needs [Stockfish](https://stockfishchess.org/download/), which can limit itself to a rating:

```sh
tests/match.py elo --stockfish /path/to/stockfish --against 1700 1900 2100 2300 --games 500
tests/match.py elo --stockfish /path/to/stockfish --level 1 2 --against 1320 1500 --games 200
```

The table in the README comes from these two commands, with rounded numbers; the results are in
`tests/strength.log`. Two notes in it mark when the levels changed: from 10 to 6, and from 6 to 3. The
results of levels 1, 2 and 3 are the ones of the old levels 2, 4 and 6, which play the same.
Stockfish adds randomness to its moves, so the numbers change a little each time.

`UCI_Elo` is anchored to the CCRL Blitz list. A limited Stockfish plays well and sometimes blunders,
unlike a real player of that rating, so each opponent gives a different estimate. The result is the
rating that fits all of them best.

## How it works

**Equal time, not equal nodes.** The PC is far faster than the PIC, but both choose the same move for the
same number of nodes. The script builds the firmware of each version, runs `tests/bench.c` in the
emulator, and gets the cycles per node. Each version then plays with the nodes that the PIC would search
in its thinking time. A clever but slow idea pays for its time.

**Pairs of games.** Each opening is 8 random moves that leave a balanced position. It is played twice,
with the colors swapped, so a good opening does not favor either version. Without this, two versions of a
deterministic engine would play the same game again and again.

**Sequential test.** After each pair, the script compares two hypotheses: the change gains `elo0` or it
gains `elo1`. It stops when one is 19 times more likely than the other, so it is wrong about 5% of the
time. This is the test that Stockfish uses in its development.

`compare` gives the same result when you repeat it with the same `--seed`. Every result is added to
`tests/strength.log`.
