// The state of a game against the PIC. It only follows the serial port, because
// the RAM addresses change when the firmware is rebuilt. chess.js gives the legal
// moves, the notation and the result, with the draws that the firmware does not
// detect.

import { Chess } from "./vendor/chess.js";

export const LEVELS = 6;
const DEFAULT_LEVEL = 6; // of the firmware, after power-up

const levelKeys = (from, to) => "l".repeat((to - from + LEVELS) % LEVELS);

export class Game {
  #post;
  #picLevel = DEFAULT_LEVEL;
  #saved = []; // what undo() restores, apart from the state of the PIC
  #thinkingSince = null;

  chess = new Chess();
  human = "w";
  level = DEFAULT_LEVEL;
  result = null; // { winner: "w", "b" or null, reason }
  error = null;
  lastThink = null; // { cycles, milliseconds }
  epoch = 0; // receive() drops the lines sent before a reset or an undo

  // post() sends a message to the worker.
  constructor(post) {
    this.#post = post;
  }

  get canMove() {
    return !this.result && !this.error && this.chess.turn() === this.human;
  }

  get thinking() {
    return !this.result && !this.error && this.chess.turn() !== this.human;
  }

  get canUndo() {
    return this.#saved.length > 0;
  }

  // Cycles that the PIC has been thinking, given its cycle counter.
  thinkingCycles(now) {
    return this.#thinkingSince ? now - this.#thinkingSince.cycles : 0;
  }

  start(human) {
    this.#restart({ type: "reset" });
    this.chess = new Chess();
    this.human = human;
    this.#saved = [];
    this.#picLevel = DEFAULT_LEVEL;
    this.#sendLevel();
    if (human === "b") this.#send("xp");
  }

  setLevel(level) {
    this.level = level;
    if (!this.result) this.#sendLevel();
  }

  // Returns false if the move is not legal.
  move(from, to) {
    if (!this.canMove || !this.#play(from, to)) return false;
    this.#save(this.chess.history().length - 1);
    this.#send(from + to);
    return true;
  }

  // The PIC takes the side of the player, and moves.
  switchSides() {
    if (!this.canMove) return;
    this.#save(this.chess.history().length);
    this.human = this.human === "w" ? "b" : "w";
    this.#send("xp");
  }

  // Goes back to the last decision of the player, even while the PIC thinks.
  undo() {
    if (!this.canUndo) return;
    const { moves, human, level } = this.#saved.pop();
    this.#restart({ type: "restore", key: this.#saved.length });
    while (this.chess.history().length > moves) this.chess.undo();
    this.human = human;
    this.#picLevel = level;
    this.#sendLevel();
  }

  // Takes a line that the PIC sent.
  receive({ epoch, text, cycles, time }) {
    if (epoch !== this.epoch || this.result || this.error) return;
    const [, name, from, to] = text.match(/^(YOU|PIC) (\w\d)(\w\d)/) ?? [];

    if (name === "YOU") {
      const last = this.chess.history({ verbose: true }).at(-1);
      if (last?.from !== from || last.to !== to) this.#fail(text);
    } else if (name === "PIC") {
      if (this.canMove || !this.#play(from, to)) {
        this.#fail(text);
        return;
      }
      if (this.#thinkingSince)
        this.lastThink = {
          cycles: cycles - this.#thinkingSince.cycles,
          milliseconds: time - this.#thinkingSince.time,
        };
      this.#thinkingSince = null;
    } else if (text === "THINKING") {
      this.#thinkingSince = { cycles, time };
    } else if (/^(ILLEGAL|MATE|STALEMATE)/.test(text)) {
      this.#fail(text);
    }
  }

  #restart(message) {
    this.epoch++;
    this.result = null;
    this.error = null;
    this.lastThink = null;
    this.#thinkingSince = null;
    this.#post({ ...message, epoch: this.epoch });
  }

  #send(text) {
    this.#post({ type: "send", text });
  }

  #sendLevel() {
    const keys = levelKeys(this.#picLevel, this.level);
    this.#picLevel = this.level;
    if (keys) this.#send(keys);
  }

  #save(moves) {
    this.#post({ type: "save", key: this.#saved.length });
    this.#saved.push({ moves, human: this.human, level: this.#picLevel });
  }

  #play(from, to) {
    try {
      // The firmware always promotes to a queen.
      this.chess.move({ from, to, promotion: "q" });
    } catch {
      return false;
    }
    this.result = this.#findResult();
    return true;
  }

  #findResult() {
    const { chess } = this;
    if (chess.isCheckmate())
      return { winner: chess.turn() === "w" ? "b" : "w", reason: "checkmate" };
    if (chess.isStalemate()) return { winner: null, reason: "stalemate" };
    if (chess.isInsufficientMaterial())
      return { winner: null, reason: "insufficient material" };
    if (chess.isThreefoldRepetition())
      return { winner: null, reason: "threefold repetition" };
    if (chess.isDrawByFiftyMoves())
      return { winner: null, reason: "the 50-move rule" };
    return null;
  }

  #fail(text) {
    this.error = `The PIC sent “${text}”, which does not fit this position.`;
  }
}
