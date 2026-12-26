// The PIC16F877 with the chess firmware: loads pic.wasm and talks to it through
// the serial port. It has no dependencies on the browser, so test.mjs uses it.

export const LCD_WIDTH = 240;
export const LCD_HEIGHT = 320;
export const CLOCK = 5_000_000; // instruction cycles per second

const TIMER_WRAP = 1 << 19; // cycles

// What run() of pic.c returns.
const RUNNING = 0;
const PLAYER_TURN = 1;
const WAITING = 2;

function loadHex(text, rom) {
  let base = 0;
  for (const line of text.split(/\r?\n/)) {
    if (!line.startsWith(":")) continue;
    const bytes = line
      .slice(1)
      .match(/../g)
      .map((byte) => parseInt(byte, 16));
    if (bytes.reduce((sum, byte) => sum + byte, 0) & 0xff)
      throw new Error("The firmware file is damaged.");
    const [length, high, low, type, ...data] = bytes;
    if (type === 4) base = (data[0] << 8) | data[1];
    if (type !== 0 || base) continue;
    for (let i = 0; i < length; i += 2) {
      const word = ((high << 8) + low + i) >> 1;
      // The configuration word is above the flash.
      if (word < rom.length) rom[word] = data[i] | (data[i + 1] << 8);
    }
  }
}

export class Pic {
  #wasm;
  #random;
  #line = "";
  #queue = [];
  #saved = new Map();
  #activity = RUNNING;
  #playerTurn = false;
  #restored = false; // since the last look at the display

  // Whether the PIC runs in the turn of the player, when the firmware can think
  // ahead. Faster than the chip, it would think for longer than it should.
  thinksAhead = false;

  static async load(wasm, hex, random = Math.random) {
    const { instance } = await WebAssembly.instantiate(wasm);
    return new Pic(instance.exports, hex, random);
  }

  constructor(wasm, hex, random) {
    this.#wasm = wasm;
    this.#random = random;
    loadHex(hex, new Uint16Array(wasm.memory.buffer, wasm.rom_buffer(), 8192));
    this.reset();
  }

  get cycles() {
    return this.#wasm.cycles();
  }

  // Whether run() has nothing to do.
  get idle() {
    if (this.#queue.length) return false;
    return (
      this.#activity === WAITING ||
      (this.#activity === PLAYER_TURN && !this.thinksAhead)
    );
  }

  get thinkingAhead() {
    return this.#playerTurn && !this.idle;
  }

  // True once after each change of the display.
  get displayChanged() {
    const changed = this.#wasm.take_lcd_changed() !== 0 || this.#restored;
    this.#restored = false;
    return changed;
  }

  reset() {
    this.#wasm.reset(this.#random() * TIMER_WRAP);
    this.#wasm.take_tx();
    this.#saved.clear();
    this.#clear(RUNNING);
  }

  // The firmware ignores the serial port while it thinks, so texts wait here
  // until it can read them.
  send(text) {
    this.#queue.push({ text });
  }

  // Saves the whole state of the PIC once it has read the texts sent before.
  save(key) {
    this.#queue.push({ key });
  }

  // Goes back to save(key) and forgets all that came after it.
  restore(key) {
    // The PIC may not have reached that save yet.
    const pending = this.#queue.findIndex((item) => item.key === key);
    if (pending >= 0) {
      this.#queue.length = pending;
      return;
    }
    this.#state().set(this.#saved.get(key));
    this.#wasm.take_tx();
    this.#clear(PLAYER_TURN);
    this.#restored = true;
  }

  // Runs for up to that many cycles and returns the lines that the PIC sent.
  run(cycles) {
    const lines = [];
    const end = this.cycles + cycles;
    while (!this.idle && this.cycles < end) {
      if (this.#activity !== RUNNING && this.#queue.length) this.#next();
      else this.#activity = this.#wasm.run(end - this.cycles);
      if (this.#activity !== RUNNING) this.#playerTurn = true;
      this.#read(lines);
    }
    return lines;
  }

  // The display, as the RGBA pixels of a canvas.
  display() {
    const source = new Uint16Array(
      this.#wasm.memory.buffer,
      this.#wasm.lcd_buffer(),
      LCD_WIDTH * LCD_HEIGHT,
    );
    const pixels = new Uint8ClampedArray(source.length * 4);
    source.forEach((color, i) => {
      pixels[i * 4] = ((color >> 11) * 255) / 31;
      pixels[i * 4 + 1] = (((color >> 5) & 63) * 255) / 63;
      pixels[i * 4 + 2] = ((color & 31) * 255) / 31;
      pixels[i * 4 + 3] = 255;
    });
    return pixels;
  }

  #clear(activity) {
    this.#line = "";
    this.#queue.length = 0;
    this.#activity = activity;
    this.#playerTurn = activity !== RUNNING;
  }

  #state() {
    const { memory, state_buffer, state_size } = this.#wasm;
    return new Uint8Array(memory.buffer, state_buffer(), state_size());
  }

  #next() {
    const { key, text } = this.#queue.shift();
    if (text === undefined) {
      this.#saved.set(key, this.#state().slice());
      return;
    }
    // The PIC stops while it only waits, and the firmware chooses the openings
    // with this timer.
    this.#wasm.advance_timer(TIMER_WRAP * (1 + this.#random()));
    for (const char of text) this.#wasm.receive(char.charCodeAt(0));
    this.#activity = RUNNING;
    this.#playerTurn = false;
  }

  #read(lines) {
    const count = this.#wasm.take_tx();
    const bytes = new Uint8Array(
      this.#wasm.memory.buffer,
      this.#wasm.tx_buffer(),
      count,
    );
    for (const byte of bytes) {
      if (byte === 10) {
        lines.push({ text: this.#line, cycles: this.cycles });
        this.#line = "";
      } else if (byte >= 32) this.#line += String.fromCharCode(byte);
    }
  }
}
