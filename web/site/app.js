// The page: the board, the controls and the display of the PIC.

import { Game } from "./game.js";
import { LANGUAGES, languageOf, pickLocale, translatePage } from "./i18n.js";
import { CLOCK, LCD_HEIGHT, LCD_WIDTH } from "./pic.js";

const LOCALE = pickLocale(navigator.languages);
const TEXT = LANGUAGES[languageOf(LOCALE)].messages;
translatePage(languageOf(LOCALE));

const DRAG_START = 5; // pixels
const WIRE_LIGHT = 150; // ms
const ARROWS = { ArrowUp: -8, ArrowDown: 8, ArrowLeft: -1, ArrowRight: 1 };

const element = (id) => document.getElementById(id);
const board = element("board");
const lcd = element("lcd").getContext("2d");

const worker = new Worker(new URL("worker.js", import.meta.url), {
  type: "module",
});
const game = new Game((message) => {
  if (message.type === "send") lightWire("rx");
  worker.postMessage(message);
});

let selected = null;
let focused = 52; // position on the board, from the top left corner
let drag = null;
let ignoreClick = false;
let failure = null;
let thinkingAhead = false;
const wireTimers = {};
let renderedMoveCount = 0;

const squares = Array.from({ length: 64 }, (_, position) => {
  const square = document.createElement("button");
  square.type = "button";
  square.addEventListener("click", () => {
    if (!ignoreClick) choose(squareName(position));
  });
  square.addEventListener("focus", () => setFocused(position));
  square.addEventListener("pointerdown", (event) =>
    startDrag(event, square, position),
  );
  square.addEventListener("dragstart", (event) => event.preventDefault());
  return square;
});
board.append(...squares);

function squareName(position) {
  const index = game.human === "w" ? position : 63 - position;
  return "abcdefgh"[index % 8] + (8 - (index >> 3));
}

const squareElement = (name) =>
  squares.find((_, position) => squareName(position) === name);

function setFocused(position) {
  squares[focused].tabIndex = -1;
  focused = position;
  squares[focused].tabIndex = 0;
}

const isOwn = (name) =>
  game.canMove && game.chess.get(name)?.color === game.human;

function choose(name) {
  if (selected && selected !== name && play(selected, name, true)) return;
  selected = isOwn(name) && selected !== name ? name : null;
  render();
}

function play(from, to, animated) {
  if (!game.move(from, to)) return false;
  selected = null;
  render();
  if (animated) animateLastMove();
  return true;
}

function animateLastMove() {
  const move = game.chess.history({ verbose: true }).at(-1);
  if (!move || matchMedia("(prefers-reduced-motion: reduce)").matches) return;
  const target = squareElement(move.to);
  const from = squareElement(move.from).getBoundingClientRect();
  const to = target.getBoundingClientRect();
  target.style.zIndex = 2;
  target
    .querySelector("img")
    .animate(
      [
        { transform: `translate(${from.x - to.x}px, ${from.y - to.y}px)` },
        { transform: "none" },
      ],
      { duration: 160, easing: "ease-out" },
    )
    .finished.catch(() => {})
    .finally(() => {
      target.style.zIndex = "";
    });
}

function startDrag(event, square, position) {
  ignoreClick = false;
  const name = squareName(position);
  if (event.button !== 0 || drag || !isOwn(name)) return;
  drag = {
    name,
    square,
    pointer: event.pointerId,
    x: event.clientX,
    y: event.clientY,
    moved: false,
  };
  square.setPointerCapture(event.pointerId);
}

function endDrag() {
  drag.square.classList.remove("dragging");
  const image = drag.square.querySelector("img");
  if (image) image.style.transform = "";
  drag = null;
}

board.addEventListener("pointermove", (event) => {
  if (event.pointerId !== drag?.pointer) return;
  const x = event.clientX - drag.x;
  const y = event.clientY - drag.y;
  if (!drag.moved) {
    if (Math.hypot(x, y) < DRAG_START) return;
    drag.moved = true;
    selected = drag.name;
    render();
    drag.square.classList.add("dragging");
  }
  drag.square.querySelector("img").style.transform =
    `translate(${x}px, ${y}px)`;
});

board.addEventListener("pointerup", (event) => {
  if (event.pointerId !== drag?.pointer) return;
  const { name, moved } = drag;
  endDrag();
  if (!moved) return; // the click event handles it
  ignoreClick = true;
  const under = document
    .elementFromPoint(event.clientX, event.clientY)
    ?.closest(".square");
  const position = squares.indexOf(under);
  if (position >= 0) play(name, squareName(position), false);
});

board.addEventListener("pointercancel", (event) => {
  if (event.pointerId === drag?.pointer) endDrag();
});

board.addEventListener("keydown", (event) => {
  ignoreClick = false;
  if (event.key === "Escape") {
    selected = null;
    render();
    return;
  }
  const step = ARROWS[event.key];
  if (!step) return;
  event.preventDefault();
  const next = focused + step;
  const sameRow = next >> 3 === focused >> 3;
  if (next >= 0 && next < 64 && (Math.abs(step) === 8 || sameRow))
    squares[next].focus();
});

function restart(action) {
  if (drag) endDrag();
  selected = null;
  action();
  render();
}

element("undo").addEventListener("click", () => restart(() => game.undo()));
element("switch").addEventListener("click", () =>
  restart(() => game.switchSides()),
);
element("new-white").addEventListener("click", () =>
  restart(() => game.start("w")),
);
element("new-black").addEventListener("click", () =>
  restart(() => game.start("b")),
);
element("level").addEventListener("change", ({ target }) =>
  game.setLevel(Number(target.value)),
);
element("speed").addEventListener("change", sendSpeed);

function sendSpeed() {
  worker.postMessage({
    type: "speed",
    realTime: element("speed").value === "real",
  });
}

function render() {
  const { chess } = game;
  const last = chess.history({ verbose: true }).at(-1);
  const targets = selected
    ? chess.moves({ square: selected, verbose: true }).map((move) => move.to)
    : [];

  squares.forEach((square, position) => {
    const name = squareName(position);
    const piece = chess.get(name);
    const row = position >> 3;
    const column = position % 8;
    const target = targets.includes(name);
    const check =
      piece?.type === "k" && piece.color === chess.turn() && chess.inCheck();

    square.className = "square";
    square.classList.toggle("dark", (row + column) % 2 === 1);
    square.classList.toggle("last", name === last?.from || name === last?.to);
    square.classList.toggle("check", check);
    square.classList.toggle("selected", name === selected);
    square.classList.toggle("target", target);
    square.classList.toggle("occupied", Boolean(piece));
    square.classList.toggle("movable", isOwn(name));
    square.classList.toggle(
      "dragging",
      Boolean(drag?.moved && drag.square === square),
    );
    square.tabIndex = position === focused ? 0 : -1;

    if (column === 0) square.dataset.rank = name[1];
    square.replaceChildren();
    if (row === 7) {
      const file = document.createElement("span");
      file.className = "file";
      file.textContent = name[0];
      square.append(file);
    }
    if (piece) {
      const image = document.createElement("img");
      image.src = `pieces/${piece.color}${piece.type}.svg`;
      image.alt = "";
      square.append(image);
    }
    let label = TEXT.square(
      name,
      piece && TEXT.pieces[piece.color][piece.type],
    );
    if (target) label += `, ${TEXT.legalMove}`;
    square.setAttribute("aria-label", label);
    square.setAttribute("aria-pressed", String(name === selected));
  });

  renderMoves(chess.history());
  element("undo").disabled = !game.canUndo;
  element("switch").disabled = !game.canMove;
  renderStatus();
}

function renderMoves(moves) {
  const list = element("moves");
  if (
    moves.length === renderedMoveCount &&
    moves.at(-1) === list.lastChild?.textContent
  )
    return;
  renderedMoveCount = moves.length;
  list.replaceChildren(
    ...moves.map((move) => {
      const item = document.createElement("li");
      item.textContent = move;
      return item;
    }),
  );
  list.scrollTop = list.scrollHeight;
}

function statusText() {
  const { result, human, chess } = game;
  if (failure) return failure;
  if (game.error) return TEXT.wrongLine(game.error);
  if (result?.winner)
    return result.winner === human ? TEXT.youWin : TEXT.picWins;
  if (result) return TEXT.draws[result.reason];
  if (game.thinking) return TEXT.picThinking;
  const turn = TEXT.yourTurn[human];
  return chess.inCheck() ? `${TEXT.check} ${turn}` : turn;
}

function renderStatus() {
  const status = element("status");
  const text = statusText();
  // Screen readers announce every change.
  if (status.textContent !== text) status.textContent = text;
  status.classList.toggle("error", Boolean(failure || game.error));
}

function seconds(value) {
  const digits = value < 1 ? 2 : 1;
  const number = value.toLocaleString(LOCALE, {
    minimumFractionDigits: digits,
    maximumFractionDigits: digits,
  });
  return `${number} s`;
}

function renderTiming(cycles) {
  let text = "";
  if (game.thinking) {
    const time = game.thinkingCycles(cycles) / CLOCK;
    if (time) text = TEXT.clock(seconds(time));
  } else if (game.lastThink) {
    const pic = game.lastThink.cycles / CLOCK;
    const here = game.lastThink.milliseconds / 1000;
    text = TEXT.thought(seconds(pic), seconds(here));
    if (thinkingAhead) text += ` ${TEXT.thinksAhead}`;
  }
  if (element("timing").textContent !== text)
    element("timing").textContent = text;
}

function renderChip() {
  const thinking = game.thinking || thinkingAhead;
  const state = element("chip-state");
  const text = thinking ? TEXT.chipThinking : TEXT.chipWaiting;
  if (state.textContent !== text) state.textContent = text;
  state.classList.toggle("thinking", thinking);
}

function lightWire(name) {
  const { classList } = element(`wire-${name}`);
  classList.add("active");
  clearTimeout(wireTimers[name]);
  wireTimers[name] = setTimeout(() => classList.remove("active"), WIRE_LIGHT);
}

function fail(text) {
  failure = TEXT.noEmulator(text);
  renderStatus();
}

worker.onerror = (event) => fail(event.message ?? "");

worker.onmessage = ({ data }) => {
  if (data.type === "error") {
    fail(data.text);
  } else if (data.type === "frame") {
    if (data.pixels) {
      lcd.putImageData(new ImageData(data.pixels, LCD_WIDTH, LCD_HEIGHT), 0, 0);
      lightWire("lcd");
    }
    if (data.epoch !== game.epoch) return;
    thinkingAhead = data.thinkingAhead;
    renderTiming(data.cycles);
    renderChip();
  } else {
    lightWire("tx");
    const before = game.chess.history().length;
    game.receive(data);
    if (game.chess.history().length === before) {
      renderStatus();
      return;
    }
    render();
    animateLastMove();
  }
};

// The browser can keep the values of the controls after a reload.
sendSpeed();
game.level = Number(element("level").value);
game.start("w");
render();
