// Runs the PIC away from the page, so the board never freezes.

import { CLOCK, Pic } from "./pic.js";

const FRAME = 16; // ms
const CHUNK = 100_000; // cycles

let pic;
let epoch = 0;
let realTime = false;
let running = false;
let lastFrameStart = 0;

async function load(file) {
  const response = await fetch(new URL(file, import.meta.url));
  if (!response.ok) throw new Error(`${file}: HTTP ${response.status}`);
  return response;
}

const ready = Promise.all([
  load("pic.wasm").then((response) => response.arrayBuffer()),
  load("main.hex").then((response) => response.text()),
]).then(async ([wasm, hex]) => {
  pic = await Pic.load(wasm, hex);
});

function run(cycles) {
  for (const line of pic.run(cycles))
    postMessage({ type: "line", epoch, time: performance.now(), ...line });
}

function frame() {
  const start = performance.now();
  if (realTime) {
    // After a pause of the browser, do not try to catch up.
    run(Math.round((Math.min(start - lastFrameStart, 100) * CLOCK) / 1000));
  } else {
    while (!pic.idle && performance.now() - start < FRAME) run(CHUNK);
  }
  lastFrameStart = start;

  const pixels = pic.displayChanged ? pic.display() : null;
  postMessage(
    {
      type: "frame",
      epoch,
      cycles: pic.cycles,
      thinkingAhead: pic.thinkingAhead,
      pixels,
    },
    pixels ? [pixels.buffer] : [],
  );
  running = !pic.idle;
  if (running) setTimeout(frame, realTime ? FRAME : 0);
}

const actions = {
  reset: () => pic.reset(),
  restore: ({ key }) => pic.restore(key),
  save: ({ key }) => pic.save(key),
  send: ({ text }) => pic.send(text),
  speed: (message) => {
    realTime = message.realTime;
    pic.thinksAhead = realTime;
  },
};

onmessage = async ({ data }) => {
  try {
    await ready;
  } catch (error) {
    postMessage({ type: "error", text: error.message });
    return;
  }
  epoch = data.epoch ?? epoch;
  actions[data.type](data);
  if (!running) {
    running = true;
    lastFrameStart = performance.now();
    setTimeout(frame);
  }
};
