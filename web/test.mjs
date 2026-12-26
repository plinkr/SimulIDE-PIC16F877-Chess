// Plays whole games against the firmware of web/dist, without a browser.
//   web/build.sh && node --test web/test.mjs
import assert from "node:assert/strict";
import { readFile } from "node:fs/promises";
import { test } from "node:test";

import { Game } from "./site/game.js";
import { LANGUAGES, pickLocale } from "./site/i18n.js";
import { CLOCK, LCD_WIDTH, Pic } from "./site/pic.js";

const file = (name) => new URL(`dist/${name}`, import.meta.url);
const wasm = await readFile(file("pic.wasm"));
const hex = await readFile(file("main.hex"), "utf8");

function generator(seed) {
  return () => {
    seed = (Math.imul(seed, 1664525) + 1013904223) >>> 0;
    return seed / 2 ** 32;
  };
}

// What worker.js does, but without waiting.
async function setup(seed = 1) {
  const random = generator(seed);
  const pic = await Pic.load(wasm, hex, random);
  const lines = [];
  const game = new Game((message) => {
    if (message.type === "send") pic.send(message.text);
    else if (message.type === "reset") pic.reset();
    else pic[message.type](message.key);
  });
  const run = (cycles = 60 * CLOCK) => {
    const end = pic.cycles + cycles;
    while (!pic.idle && pic.cycles < end)
      for (const line of pic.run(100_000)) {
        lines.push(line.text);
        game.receive({ epoch: game.epoch, time: 0, ...line });
      }
    assert.equal(game.error, null);
  };
  const finish = () => {
    run();
    assert.ok(pic.idle, "the PIC does not answer");
  };
  return { pic, game, lines, random, run, finish };
}

const isSpecial = (move) =>
  move.isPromotion() ||
  move.isEnPassant() ||
  move.isKingsideCastle() ||
  move.isQueensideCastle();

// Prefers the moves that the firmware could get wrong, and the pawn moves that
// lead to them.
function randomMove({ game, random }) {
  const all = game.chess.moves({ verbose: true });
  const special = all.filter(isSpecial);
  const pawns = all.filter((move) => move.piece === "p" && random() < 0.5);
  const moves = [special, pawns, all].find((list) => list.length);
  const { from, to } = moves[Math.floor(random() * moves.length)];
  assert.ok(game.move(from, to));
}

test("whole games at level 1", async (t) => {
  const seen = { castling: 0, "en passant": 0, promotion: 0 };
  const results = {};
  let moves = 0;
  for (let seed = 1; seed <= 16; seed++) {
    const all = await setup(seed);
    const { game, lines, finish } = all;
    game.level = 1;
    game.start(seed % 2 ? "w" : "b");
    finish();
    while (!game.result) {
      assert.ok(game.canMove);
      randomMove(all);
      finish();
    }
    const { winner, reason } = game.result;
    if (reason === "checkmate")
      assert.equal(
        lines.at(-1),
        winner === game.human ? "MATE PIC LOSES" : "MATE  YOU LOSE",
      );
    if (reason === "stalemate") assert.equal(lines.at(-1), "STALEMATE");
    results[reason] = (results[reason] ?? 0) + 1;
    for (const move of game.chess.history({ verbose: true })) {
      moves++;
      seen.castling += move.isKingsideCastle() || move.isQueensideCastle();
      seen["en passant"] += move.isEnPassant();
      seen.promotion += move.isPromotion();
    }

    game.undo();
    assert.equal(game.result, null);
    randomMove(all);
    finish();
  }
  t.diagnostic(JSON.stringify({ moves, seen, results }));
  assert.ok(results.checkmate, "no checkmate in the games");
  for (const [name, count] of Object.entries(seen))
    assert.ok(count, `no ${name} in the games`);
});

test("the level sets the thinking time", async () => {
  const { game, lines, finish } = await setup();
  const times = [];
  for (const level of [1, 3]) {
    game.setLevel(level);
    game.start("w");
    game.move("a2", "a3"); // out of the opening book
    finish();
    times.push(game.lastThink.cycles / CLOCK);
  }
  assert.ok(lines.includes("LEVEL 1"));
  assert.ok(times[0] < 1.5 && times[1] > 5, `${times} seconds`);
});

test("undo goes back to the same position of the PIC", async () => {
  const { pic, game, finish } = await setup();
  game.level = 1;
  game.start("w");
  game.move("e2", "e4");
  finish();
  const fen = game.chess.fen();
  const display = pic.display();

  game.move("g1", "f3");
  finish();
  assert.ok(pic.displayChanged);
  game.undo();
  finish();
  assert.ok(pic.displayChanged, "the page does not draw the old position");
  assert.equal(game.lastThink, null);
  assert.equal(game.chess.fen(), fen);
  assert.deepEqual(pic.display(), display);
  game.move("d2", "d4");
  finish();
  assert.ok(game.canMove);
  assert.equal(game.chess.history().length, 4);
});

test("undo while the PIC thinks, keeping the new level", async () => {
  const { game, lines, run, finish } = await setup();
  game.start("w");
  game.move("a2", "a3");
  run(4 * CLOCK);
  assert.ok(game.thinking);
  game.setLevel(2);
  game.undo();
  assert.equal(game.chess.history().length, 0);
  finish();
  assert.equal(lines.at(-1), "LEVEL 2");
  game.move("b2", "b3");
  finish();
  assert.ok(game.canMove);
});

test("undo a move that the PIC has not read yet", async () => {
  const { game, finish } = await setup();
  game.level = 1;
  game.start("w");
  game.move("e2", "e4");
  game.undo();
  game.move("d2", "d4");
  finish();
  assert.ok(game.canMove);
  assert.equal(game.chess.history()[0], "d4");
});

test("switch sides, and undo it", async () => {
  const { game, finish } = await setup();
  game.level = 1;
  game.start("w");
  game.move("e2", "e4");
  finish();
  game.switchSides();
  assert.ok(game.thinking);
  finish();
  assert.equal(game.human, "b");
  assert.ok(game.canMove);
  assert.equal(game.chess.history().length, 3);
  game.undo();
  assert.equal(game.human, "w");
  assert.ok(game.canMove);
  game.move("d2", "d4");
  finish();
  assert.ok(game.canMove);
});

test("a new game while the PIC thinks", async () => {
  const { game, run, finish } = await setup();
  game.start("w");
  game.move("a2", "a3");
  run(4 * CLOCK);
  assert.ok(game.thinking);
  game.setLevel(1);
  game.start("b");
  finish();
  assert.equal(game.chess.history().length, 1);
  assert.ok(game.canMove);
});

test("the PIC thinks ahead at the real speed", async () => {
  const { pic, game, run, finish } = await setup();
  game.start("w");
  game.move("a2", "a3"); // out of the opening book
  finish();
  assert.ok(!pic.thinkingAhead);

  pic.thinksAhead = true;
  run(15 * CLOCK);
  assert.ok(game.canMove && pic.thinkingAhead);

  // It answers at once to the move that it expects.
  pic.thinksAhead = false;
  const times = game.chess.moves({ verbose: true }).map(({ from, to }) => {
    game.move(from, to);
    finish();
    const { cycles } = game.lastThink;
    game.undo();
    return cycles / CLOCK;
  });
  assert.equal(times.filter((time) => time < 2).length, 1, times.join());
});

test("the PIC only waits when it has nothing to think about", async () => {
  const { pic, game, finish } = await setup();
  pic.thinksAhead = true;
  game.start("w"); // in the opening book
  finish();
  game.setLevel(1);
  game.move("a2", "a3");
  finish();
  assert.ok(game.canMove && !pic.thinkingAhead);
});

test("the openings change", async () => {
  const first = new Set();
  for (let seed = 1; seed <= 12; seed++) {
    const { game, finish } = await setup(seed);
    game.level = 1;
    game.start("b");
    finish();
    first.add(game.chess.history()[0]);
  }
  assert.ok(first.size > 1, [...first].join());
});

test("the display shows the board", async () => {
  const { pic, game, finish } = await setup();
  game.start("w");
  finish();
  const pixels = pic.display();
  const at = (x, y) => [...pixels.slice((y * LCD_WIDTH + x) * 4).slice(0, 3)];
  // Two empty squares, a4 and b4, and the frame.
  assert.deepEqual(at(25, 161), [247, 219, 181]);
  assert.deepEqual(at(52, 161), [181, 138, 99]);
  assert.deepEqual(at(5, 5), [41, 40, 41]);
});

test("the page is translated", async () => {
  assert.equal(pickLocale(["es-MX", "en"]), "es-MX");
  assert.equal(pickLocale(["fr", "es"]), "es");
  assert.equal(pickLocale(["en-US", "es"]), "en-US");
  assert.equal(pickLocale(["fr"]), "en");

  const html = await readFile(file("index.html"), "utf8");
  const used = [...html.matchAll(/data-i18n(?:-label)?="(\w+)"/g)];
  const keys = (object) => Object.keys(object).sort();
  const { en, es } = LANGUAGES;
  assert.deepEqual(used.map(([, key]) => key).sort(), keys(es.page));
  assert.deepEqual(keys(es.messages), keys(en.messages));
  assert.deepEqual(keys(es.messages.draws), keys(en.messages.draws));
  assert.ok(
    es.page.intro.length > 368,
    "the introduction would fit in the RAM",
  );
});
