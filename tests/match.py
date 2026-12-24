#!/usr/bin/env python3
"""Measure the strength of the engine with games on a PC. See strength.md.

The PC and the PIC choose the same move for the same number of nodes, so each
version plays with the nodes that the PIC searches in its thinking time. That
number comes from the cycles that the version takes in the emulator.
"""

import argparse
import ctypes
import dataclasses
import datetime
import math
import multiprocessing
import os
import random
import re
import shutil
import subprocess
import sys
import tempfile
from collections import Counter
from collections.abc import Iterator, Sequence
from pathlib import Path
from typing import Protocol, cast, override

ROOT = Path(__file__).resolve().parent.parent
WORK = ROOT / "build" / "match"
LOG = ROOT / "tests" / "strength.log"

WORKTREE = "worktree"
SOURCES = {".c", ".h", ".S", ".inc", ".sh"}

# Timer1 overflows every 65536 * 8 cycles, which is one unit of LEVEL_TICKS.
CYCLES_PER_TICK = 65536 * 8
BENCH_NODES = 4000
BENCH_POSITIONS = 8

# The same values as in engine.h.
BOARD_CELLS = 78
PAWN, KNIGHT, BISHOP, ROOK, QUEEN = 1, 2, 4, 5, 6
WHITE = 0x08
OFF = 0x18
PROMOTIONS = {"n": KNIGHT, "b": BISHOP, "r": ROOK, "q": QUEEN}
ST_MATE, ST_DRAW = 2, 3
NONE = 0xFF

OPENING_PLIES = 8
OPENING_DEPTH = 3
OPENING_MAX_SCORE = 15  # 75 centipawns
MAX_PLIES = 400

# Stockfish picks its limited move at a depth of 1 to 8 for these ratings, so
# more nodes do not make it stronger.
UCI_NODES = 15000

type Move = tuple[int, int, int]


def run(*command: str | Path, cwd: Path = ROOT) -> str:
    result = subprocess.run(
        command, cwd=cwd, capture_output=True, text=True, check=False
    )
    if result.returncode:
        raise RuntimeError(
            f"{command[0]}: {result.stdout[-800:]}{result.stderr[-800:]}"
        )
    return result.stdout


@dataclasses.dataclass
class Version:
    name: str
    path: Path
    flash: int | None = None
    ram: int | None = None
    cycles_per_node: float = 0

    @property
    def library(self) -> Path:
        return self.path / "engine.so"

    def nodes(self, ticks: int) -> int:
        return round(ticks * CYCLES_PER_TICK / self.cycles_per_node)

    def summary(self) -> str:
        memory = (
            f"{self.flash} words, {self.ram} bytes" if self.flash else "DOES NOT FIT"
        )
        return f"{self.name}: {memory}, {self.cycles_per_node:.0f} cycles/node"


def export(version: str) -> tuple[str, Path]:
    """Copy the sources of a git revision, or of the working tree, to WORK."""
    if version == WORKTREE:
        name = WORKTREE
    else:
        name = run("git", "rev-parse", "--short", f"{version}^{{commit}}").strip()
    path = WORK / name
    shutil.rmtree(path, ignore_errors=True)
    path.mkdir(parents=True)
    if version == WORKTREE:
        files = run("git", "ls-files", "-co", "--exclude-standard").splitlines()
        for file in files:
            if Path(file).suffix in SOURCES and (ROOT / file).exists():
                (path / file).parent.mkdir(parents=True, exist_ok=True)
                _ = shutil.copy2(ROOT / file, path / file)
    else:
        archive = path / "source.tar"
        _ = run("git", "archive", "-o", archive, name)
        _ = run("tar", "xf", archive, cwd=path)
        archive.unlink()
    return name, path


def device_pack(xc8: Path) -> Path:
    if "XC8_DFP" in os.environ:
        return Path(os.environ["XC8_DFP"])
    for packs in (xc8 / "packs", Path.home() / ".mchp_packs"):
        found = sorted(packs.glob("Microchip/PIC16Fxxx_DFP/*/xc8"))
        if found:
            return found[-1]
    sys.exit("The PIC16Fxxx_DFP device pack was not found. Set XC8_DFP.")


def measure(version: Version) -> None:
    """Fill in the memory and the speed of a version on the PIC."""
    if "XC8_DIR" not in os.environ:
        sys.exit("Set XC8_DIR to the XC8 directory, or give the nodes with --nodes.")
    xc8 = Path(os.environ["XC8_DIR"]).resolve()
    path = version.path
    build = path / "build"
    build.mkdir(exist_ok=True)

    try:
        output = run("./build.sh", xc8, cwd=path)
    except RuntimeError as error:
        # The bench has no display code, so its speed can still be measured.
        print(f"{version.name}: build.sh failed\n{error}", file=sys.stderr)
    else:
        flash = re.search(r"Program space +used +\w+ \( *(\d+)\)", output)
        ram = re.search(r"Data space +used +\w+ \( *(\d+)\)", output)
        if flash and ram:
            version.flash, version.ram = int(flash[1]), int(ram[1])

    defines = ("-DSTATS", f"-DLIMIT={BENCH_NODES}")
    sources = ("tests/bench.c", "engine.c")
    _ = run("gcc", "-O2", "-w", *defines, "-o", build / "bench-pc", *sources, cwd=path)
    pc = run(build / "bench-pc").strip()
    _ = run(
        xc8 / "bin" / "xc8-cc",
        f"-mdfp={device_pack(xc8)}",
        "-mcpu=16F877",
        "-O2",
        *defines,
        "-o",
        "build/bench.elf",
        *sources,
        "gen.S",
        cwd=path,
    )
    _ = run("gcc", "-O2", "-w", "-o", build / "pic14emu", "tests/pic14emu.c", cwd=path)
    symbols = (build / "bench.sym").read_text()
    out = re.search(r"^_out (\w+) ", symbols, re.MULTILINE)
    if not out:
        raise RuntimeError("bench.sym has no symbol for 'out'")
    pic = run(
        build / "pic14emu",
        build / "bench.hex",
        build / "bench.sym",
        out[1],
        str(len(pc) // 2),
    )
    if f"ram {pc}\n" not in pic:
        sys.exit(f"{version.name}: the PIC and the PC choose different moves")
    version.cycles_per_node = int(pic.split()[0]) / (BENCH_NODES * BENCH_POSITIONS)


def prepare(revision: str, with_speed: bool) -> Version:
    version = Version(*export(revision))
    # Older versions do not have this file, or have another one.
    _ = shutil.copy2(ROOT / "tests" / "match_engine.c", version.path / "tests")
    flags = ["-O3", "-march=native", "-w", "-shared", "-fPIC", "-Wl,-Bsymbolic"]
    if "book_pos" in (version.path / "engine.c").read_text():
        flags.append("-DMATCH_HAS_BOOK")
    _ = run(
        "gcc", *flags, "-o", version.library, "tests/match_engine.c", cwd=version.path
    )
    if with_speed:
        measure(version)
    return version


def square_name(square: int) -> str:
    return f"{'abcdefgh'[square % 10]}{8 - square // 10}"


def move_name(move: Move) -> str:
    promotion = next((k for k, v in PROMOTIONS.items() if v == move[2]), "")
    return square_name(move[0]) + square_name(move[1]) + promotion


def parse_move(text: str) -> Move:
    squares = [(8 - int(text[i + 1])) * 10 + ord(text[i]) - ord("a") for i in (0, 2)]
    return squares[0], squares[1], PROMOTIONS[text[4]] if len(text) > 4 else 0


class Player(Protocol):
    def new_game(self, seed: int) -> None: ...
    def choose(self, history: list[Move]) -> Move: ...
    def play(self, move: Move) -> None: ...


class Engine:
    """One version of the engine in this process."""

    def __init__(
        self, library: Path, level: int = 0, nodes: int = 0, book: bool = True
    ):
        # The state of the engine is global and a path is only loaded once, so
        # each engine needs its own copy of the library.
        with tempfile.TemporaryDirectory() as directory:
            copy = shutil.copy2(library, Path(directory) / "engine.so")
            self.lib: ctypes.CDLL = ctypes.CDLL(copy)
        self.levels: int = cast("int", self.lib.match_levels())
        self.level: int = level or self.levels
        self.nodes: int = nodes
        self.book: bool = book
        self.cells: ctypes.Array[ctypes.c_uint8] = (
            ctypes.c_uint8 * BOARD_CELLS
        ).in_dll(self.lib, "bd")
        self.side: ctypes.c_uint8 = ctypes.c_uint8.in_dll(self.lib, "side")
        self.rights: ctypes.c_uint8 = ctypes.c_uint8.in_dll(self.lib, "ec")
        self.mv_from: ctypes.c_uint8 = ctypes.c_uint8.in_dll(self.lib, "mv_from")
        self.mv_to: ctypes.c_uint8 = ctypes.c_uint8.in_dll(self.lib, "mv_to")

    def ticks(self) -> int:
        table = (ctypes.c_uint8 * self.levels).in_dll(self.lib, "LEVEL_TICKS")
        return bytes(table)[self.level - 1]

    def board(self) -> bytes:
        return bytes(self.cells)

    def new_game(self, seed: int) -> None:
        self.lib.match_new_game(self.level, ctypes.c_uint32(seed))
        if not self.book:
            self.lib.match_leave_book()

    def promotion(self, start: int, end: int) -> int:
        is_pawn = self.board()[start] & 7 == PAWN
        return QUEEN if is_pawn and (end < 8 or end >= 70) else 0

    def choose(self, history: list[Move]) -> Move:
        del history
        self.lib.match_think(self.nodes)
        start, end = self.mv_from.value, self.mv_to.value
        return start, end, self.promotion(start, end)

    def play(self, move: Move) -> None:
        if not self.lib.match_play(*move):
            raise RuntimeError(f"illegal move {move_name(move)}")

    def legal_moves(self) -> list[Move]:
        moves = (ctypes.c_uint8 * 512)()
        count = cast("int", self.lib.match_legal_moves(moves))
        squares = bytes(moves)[: 2 * count]
        return [
            (start, end, self.promotion(start, end))
            for start, end in zip(squares[::2], squares[1::2], strict=True)
        ]

    def state(self) -> int:
        return cast("int", self.lib.game_state())

    def score(self, depth: int) -> int:
        return cast("int", self.lib.match_score(depth))


class UciPlayer:
    """Stockfish, or another engine that has UCI_LimitStrength."""

    def __init__(self, program: str, elo: int):
        self.process: subprocess.Popen[str] = subprocess.Popen(
            [program],
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=subprocess.DEVNULL,
            text=True,
            bufsize=1,
        )
        self.send("uci")
        options = self.wait_for("uciok")
        if not any("name UCI_Elo " in line for line in options):
            raise RuntimeError(f"{program} has no UCI_Elo option")
        self.send("setoption name Hash value 4")
        self.send("setoption name UCI_LimitStrength value true")
        self.send(f"setoption name UCI_Elo value {elo}")

    def send(self, line: str) -> None:
        assert self.process.stdin
        _ = self.process.stdin.write(line + "\n")

    def wait_for(self, start: str) -> list[str]:
        assert self.process.stdout
        lines: list[str] = []
        while line := cast("str", self.process.stdout.readline()):
            lines.append(line)
            if line.startswith(start):
                return lines
        raise RuntimeError("the UCI engine closed")

    def new_game(self, seed: int) -> None:
        del seed
        self.send("ucinewgame")
        self.send("isready")
        _ = self.wait_for("readyok")

    def choose(self, history: list[Move]) -> Move:
        moves = " ".join(map(move_name, history))
        self.send(f"position startpos moves {moves}")
        self.send(f"go nodes {UCI_NODES}")
        return parse_move(self.wait_for("bestmove")[-1].split()[1])

    def play(self, move: Move) -> None:
        del move  # choose() sends the whole game


def random_opening(referee: Engine, rng: random.Random) -> list[Move]:
    """Return a balanced position a few random moves away from the start."""
    while True:
        referee.new_game(0)
        moves: list[Move] = []
        while len(moves) < OPENING_PLIES and (legal := referee.legal_moves()):
            moves.append(rng.choice(legal))
            referee.play(moves[-1])
        if (
            referee.legal_moves()
            and abs(referee.score(OPENING_DEPTH)) <= OPENING_MAX_SCORE
        ):
            return moves


def cannot_win(board: bytes) -> bool:
    kinds = [piece & 7 for piece in board if piece != OFF]
    minors = kinds.count(KNIGHT) + kinds.count(BISHOP)
    return minors <= 1 and not any(kind in (PAWN, ROOK, QUEEN) for kind in kinds)


def play_game(
    referee: Engine, white: Player, black: Player, opening: list[Move], seed: int
) -> float:
    """Return the points of White."""
    history: list[Move] = []
    seen: Counter[tuple[bytes, int, int]] = Counter()
    quiet_plies = 0
    for player in (referee, white, black):
        player.new_game(seed)
    for move in opening:
        for player in (referee, white, black):
            player.play(move)
        history.append(move)

    while len(history) < MAX_PLIES:
        white_moves = referee.side.value == WHITE
        state = referee.state()
        if state == ST_MATE:
            return 0.0 if white_moves else 1.0
        board = referee.board()
        position = board, referee.side.value, referee.rights.value
        seen[position] += 1
        if (
            state == ST_DRAW
            or seen[position] == 3
            or quiet_plies >= 100
            or cannot_win(board)
        ):
            return 0.5

        move = (white if white_moves else black).choose(history)
        is_quiet = not board[move[1]] and board[move[0]] & 7 != PAWN
        quiet_plies = quiet_plies + 1 if is_quiet else 0
        for player in (referee, white, black):
            player.play(move)
        history.append(move)
    return 0.5


class Worker:
    """What each process keeps between games."""

    def __init__(
        self, referee: Path, first: Engine, second: Player, book: bool, seed: int
    ):
        self.referee: Engine = Engine(referee)
        self.first: Engine = first
        self.second: Player = second
        self.book: bool = book
        self.seed: int = seed

    def pair(self, number: int) -> tuple[float, float]:
        """Play the same opening with both colors. Return the points of 'first'."""
        rng = random.Random(f"{self.seed} {number}")
        opening = [] if self.book else random_opening(self.referee, rng)
        seeds = rng.getrandbits(32), rng.getrandbits(32)
        as_white = play_game(self.referee, self.first, self.second, opening, seeds[0])
        as_black = play_game(self.referee, self.second, self.first, opening, seeds[1])
        return as_white, 1 - as_black


@dataclasses.dataclass
class Setup:
    """How to build a Worker, because the players cannot cross processes."""

    referee: Path
    first: Path
    first_nodes: int
    second: Path | None
    second_nodes: int
    level: int
    uci: str
    elo: int
    book: bool
    seed: int

    def worker(self) -> Worker:
        first = Engine(self.first, self.level, self.first_nodes, self.book)
        second: Player
        if self.second:
            second = Engine(self.second, self.level, self.second_nodes, self.book)
        else:
            second = UciPlayer(self.uci, self.elo)
        return Worker(self.referee, first, second, self.book, self.seed)


worker: Worker | None = None


def start_worker(setup: Setup) -> None:
    global worker
    worker = setup.worker()


def play_pair(number: int) -> tuple[float, float]:
    assert worker
    return worker.pair(number)


def play_pairs(setup: Setup, pairs: int, jobs: int) -> Iterator[tuple[float, float]]:
    # Fail here if the players cannot start: the pool would retry forever.
    _ = setup.worker()
    with multiprocessing.Pool(jobs, start_worker, (setup,)) as pool:
        # In order, so that the sequential test always stops at the same game.
        yield from pool.imap(play_pair, range(pairs))


def elo_of(score: float) -> float:
    score = min(max(score, 1e-3), 1 - 1e-3)
    return 400 * math.log10(score / (1 - score))


def score_of(elo: float) -> float:
    return 1 / (1 + 10 ** (-elo / 400))


class Tally:
    """Results by pairs: both games share the opening, so they are not independent."""

    def __init__(self) -> None:
        self.games: Counter[float] = Counter()
        self.pairs: list[float] = []

    def add(self, pair: tuple[float, float]) -> None:
        self.games.update(pair)
        self.pairs.append(sum(pair) / 2)

    @property
    def score(self) -> float:
        return sum(self.pairs) / len(self.pairs)

    @property
    def variance(self) -> float:
        return sum((pair - self.score) ** 2 for pair in self.pairs) / len(self.pairs)

    def interval(self) -> tuple[float, float]:
        """95% confidence interval of the score."""
        error = 1.96 * math.sqrt(self.variance / len(self.pairs))
        return self.score - error, self.score + error

    def llr(self, elo0: float, elo1: float) -> float:
        """Log-likelihood ratio of the hypotheses, for the sequential test."""
        # If the first pairs are all equal, a variance of 0 would end the test.
        variance = max(self.variance, 0.01)
        s0, s1 = score_of(elo0), score_of(elo1)
        return (s1 - s0) * (2 * self.score - s0 - s1) * len(self.pairs) / (2 * variance)

    @override
    def __str__(self) -> str:
        low, high = self.interval()
        results = f"+{self.games[1]} ={self.games[0.5]} -{self.games[0]}"
        difference = (
            f"{elo_of(self.score):+.0f} [{elo_of(low):+.0f}, {elo_of(high):+.0f}]"
        )
        percent = 100 * self.score
        games = f"{2 * len(self.pairs)} games {results}, {percent:.1f}%"
        return f"{games}, Elo difference {difference}"


def fit_elo(results: list[tuple[int, Tally]]) -> float:
    """Rating with the maximum likelihood against all the opponents."""

    def likelihood(elo: float) -> float:
        total = 0.0
        for opponent, tally in results:
            expected = score_of(elo - opponent)
            points = sum(tally.pairs)
            total += points * math.log(expected)
            total += (len(tally.pairs) - points) * math.log(1 - expected)
        return total

    return max(range(3500), key=likelihood)


def log(line: str) -> None:
    print(line, flush=True)
    today = datetime.date.today().isoformat()
    with LOG.open("a") as file:
        _ = file.write(f"{today}  {line}\n")


class Options(argparse.Namespace):
    command: str = ""
    base: str = ""
    new: str = ""
    version: str = ""
    level: Sequence[int] = ()
    nodes: int = 0
    games: int = 0
    jobs: int = 0
    seed: int = 0
    book: bool = False
    elo0: float = 0
    elo1: float = 0
    stockfish: str = ""
    against: Sequence[int] = ()


def compare(options: Options) -> None:
    by_time = not options.nodes
    base = prepare(options.base, by_time)
    new = prepare(options.new, by_time)
    level = options.level[0]
    ticks = Engine(base.library, level).ticks()
    nodes = [
        version.nodes(ticks) if by_time else options.nodes for version in (new, base)
    ]
    if by_time:
        for version in (base, new):
            print(version.summary())
        print(f"nodes per move: {new.name} {nodes[0]}, {base.name} {nodes[1]}")

    setup = Setup(
        referee=base.library,
        first=new.library,
        first_nodes=nodes[0],
        second=base.library,
        second_nodes=nodes[1],
        level=level,
        uci="",
        elo=0,
        book=options.book,
        seed=options.seed,
    )
    # Both kinds of error have a probability of 5%.
    limit = math.log(0.95 / 0.05)
    tally = Tally()
    verdict = "NOT CONCLUSIVE"
    for pair in play_pairs(setup, options.games // 2, options.jobs):
        tally.add(pair)
        llr = tally.llr(options.elo0, options.elo1)
        if len(tally.pairs) % 100 == 0:
            print(f"{tally}, LLR {llr:+.2f}", flush=True)
        if abs(llr) >= limit:
            verdict = "BETTER" if llr > 0 else "NOT BETTER"
            break
    budget = "equal time" if by_time else f"{options.nodes} nodes"
    kind = ", with the book" if options.book else ""
    strength = f"level {level}" if level else "strongest level"
    match = f"{new.name} vs {base.name}, {strength}, {budget}{kind}"
    bounds = f"{options.elo0:g} vs {options.elo1:g} Elo"
    log(f"{match}: {tally}. {verdict} ({bounds})")


def rate(options: Options) -> None:
    version = prepare(options.version, not options.nodes)
    print(version.summary())
    for level in options.level:
        engine = Engine(version.library, level)
        level, ticks = engine.level, engine.ticks()
        nodes = options.nodes or version.nodes(ticks)
        results: list[tuple[int, Tally]] = []
        for elo in options.against:
            setup = Setup(
                referee=version.library,
                first=version.library,
                first_nodes=nodes,
                second=None,
                second_nodes=0,
                level=level,
                uci=options.stockfish,
                elo=elo,
                book=True,
                seed=options.seed,
            )
            tally = Tally()
            for pair in play_pairs(setup, options.games // 2, options.jobs):
                tally.add(pair)
            results.append((elo, tally))
            match = f"{version.name}, level {level}, {nodes} nodes vs UCI_Elo {elo}"
            log(f"{match}: {tally}")
        log(f"{version.name}, level {level}: about {fit_elo(results)} Elo")


def speed(options: Options) -> None:
    version = prepare(options.version, True)
    ticks = Engine(version.library).ticks()
    nodes = version.nodes(ticks)
    print(f"{version.summary()}, {nodes} nodes per move at the strongest level")


def parse_options() -> Options:
    parser = argparse.ArgumentParser(
        description=__doc__.split("\n")[0] if __doc__ else ""
    )
    commands = parser.add_subparsers(dest="command", required=True)

    def add(
        name: str, text: str, games: int, level: list[int]
    ) -> argparse.ArgumentParser:
        command = commands.add_parser(name, help=text, description=text)
        _ = command.add_argument(
            "--games",
            type=int,
            default=games,
            help="games against each opponent; 'compare' can stop earlier",
        )
        _ = command.add_argument(
            "--nodes", type=int, default=0, help="fixed nodes; needs no XC8"
        )
        _ = command.add_argument(
            "--jobs",
            type=int,
            default=os.cpu_count() or 1,
            help="games played at the same time; by default, one per core",
        )
        _ = command.add_argument(
            "--seed", type=int, default=1, help="seed of the random openings and moves"
        )
        _ = command.add_argument(
            "--level",
            type=int,
            nargs="+",
            default=level,
            help="levels to play at; 'compare' only uses the first one; by default, the "
            "strongest of each version",
        )
        return command

    command = add(
        "compare", "Play a version against another until one is better", 20000, [0]
    )
    _ = command.add_argument("base", nargs="?", default="HEAD", help="git revision")
    _ = command.add_argument(
        "new", nargs="?", default=WORKTREE, help=f"git revision or '{WORKTREE}'"
    )
    _ = command.add_argument(
        "--elo0", type=float, default=0, help="gain that is not worth it"
    )
    _ = command.add_argument("--elo1", type=float, default=10, help="gain to detect")
    _ = command.add_argument(
        "--book", action="store_true", help="start with the opening books"
    )

    command = add("elo", "Estimate the Elo with games against Stockfish", 200, [0])
    _ = command.add_argument("version", nargs="?", default=WORKTREE)
    _ = command.add_argument(
        "--stockfish", default="stockfish", help="path of the program"
    )
    _ = command.add_argument(
        "--against",
        type=int,
        nargs="+",
        default=[1500, 1700, 1900, 2100],
        help="UCI_Elo of each opponent",
    )

    command = commands.add_parser(
        "speed", help="Measure the memory and the speed on the PIC"
    )
    _ = command.add_argument("version", nargs="?", default=WORKTREE)

    return parser.parse_args(namespace=Options())


def main() -> None:
    options = parse_options()
    {"compare": compare, "elo": rate, "speed": speed}[options.command](options)


if __name__ == "__main__":
    main()
