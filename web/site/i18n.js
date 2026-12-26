// The languages of the page. index.html has the English text, and `page` replaces
// it: each key is the data-i18n or data-i18n-label of an element. `messages` has
// the text that app.js writes.

const en = {
  page: null,
  messages: {
    square: (name, piece) => (piece ? `${name}, ${piece}` : name),
    pieces: {
      w: {
        p: "White pawn",
        n: "White knight",
        b: "White bishop",
        r: "White rook",
        q: "White queen",
        k: "White king",
      },
      b: {
        p: "Black pawn",
        n: "Black knight",
        b: "Black bishop",
        r: "Black rook",
        q: "Black queen",
        k: "Black king",
      },
    },
    legalMove: "legal move",
    yourTurn: {
      w: "Your turn, you play White.",
      b: "Your turn, you play Black.",
    },
    check: "Check.",
    picThinking: "The PIC is thinking…",
    youWin: "Checkmate. You win!",
    picWins: "Checkmate. The PIC wins.",
    draws: {
      stalemate: "Draw by stalemate.",
      "insufficient material": "Draw by insufficient material.",
      "threefold repetition": "Draw by threefold repetition.",
      "the 50-move rule": "Draw by the 50-move rule.",
    },
    clock: (time) => `${time} on its clock`,
    thought: (pic, here) =>
      `It thought for ${pic} on its clock, ${here} on yours.`,
    thinksAhead: "Now it prepares its next answer.",
    chipThinking: "thinking",
    chipWaiting: "waiting",
    wrongLine: (line) =>
      `The PIC sent “${line}”, which does not fit this position. Start a new game.`,
    noEmulator: (error) =>
      `The emulator does not work in this browser. ${error}`,
  },
};

const es = {
  page: {
    title: "¿Puedes ganarle a un letrero LED? Ajedrez contra un PIC16F877",
    heading: "¿Puedes ganarle a un letrero LED?",
    // Keep it over 368 characters, or it would fit.
    intro:
      "Tu rival es un PIC16F877, el tipo de chip de 8 bits que mueve el texto de los letreros LED. Tiene 368 bytes de RAM, así que este párrafo no le cabría en la memoria. Aun así, juega al ajedrez. Esta página no imita el chip: ejecuta su firmware, byte por byte, en un emulador dentro de tu navegador. Elige un nivel, mueve una pieza y mira cómo el PIC dibuja su respuesta en la pequeña pantalla que tiene conectada.",
    board: "Tablero de ajedrez",
    game: "Partida",
    loading: "Cargando el PIC…",
    level: "Nivel",
    easy: "1-fácil",
    normal: "2-normal",
    hard: "3-difícil",
    speed: "Velocidad del PIC",
    fast: "Rápida",
    real: "Real, 20 MHz",
    undo: "Deshacer",
    switch: "Cambiar de bando",
    newWhite: "Nueva: blancas",
    newBlack: "Nueva: negras",
    moves: "Jugadas",
    circuit: "El PIC16F877 conectado a su pantalla",
    starting: "arrancando",
    caption:
      "El circuito, en vivo. El firmware dibuja cada píxel de la pantalla, y el tablero recibe las jugadas por el puerto serie, RX y TX.",
    wholeCircuit: "Ver el circuito completo",
    source: "Código fuente y circuito",
    promotion: "Los peones siempre se convierten en dama.",
  },
  messages: {
    square: en.messages.square,
    pieces: {
      w: {
        p: "peón blanco",
        n: "caballo blanco",
        b: "alfil blanco",
        r: "torre blanca",
        q: "dama blanca",
        k: "rey blanco",
      },
      b: {
        p: "peón negro",
        n: "caballo negro",
        b: "alfil negro",
        r: "torre negra",
        q: "dama negra",
        k: "rey negro",
      },
    },
    legalMove: "jugada legal",
    yourTurn: {
      w: "Tu turno, juegas con blancas.",
      b: "Tu turno, juegas con negras.",
    },
    check: "Jaque.",
    picThinking: "El PIC está pensando…",
    youWin: "Jaque mate. ¡Ganaste!",
    picWins: "Jaque mate. Gana el PIC.",
    draws: {
      stalemate: "Tablas por ahogado.",
      "insufficient material": "Tablas por material insuficiente.",
      "threefold repetition": "Tablas por triple repetición.",
      "the 50-move rule": "Tablas por la regla de los 50 movimientos.",
    },
    clock: (time) => `${time} en su reloj`,
    thought: (pic, here) => `Pensó ${pic} en su reloj, ${here} en el tuyo.`,
    thinksAhead: "Ahora prepara su próxima respuesta.",
    chipThinking: "pensando",
    chipWaiting: "esperando",
    wrongLine: (line) =>
      `El PIC envió «${line}», que no encaja en esta posición. Empieza una partida nueva.`,
    noEmulator: (error) =>
      `El emulador no funciona en este navegador. ${error}`,
  },
};

export const LANGUAGES = { en, es };

// The first language of the user that the page has, such as "es-MX", or "en".
export function pickLocale(preferred) {
  return preferred.find((locale) => languageOf(locale) in LANGUAGES) ?? "en";
}

export const languageOf = (locale) => locale.toLowerCase().split("-")[0];

export function translatePage(language) {
  const { page } = LANGUAGES[language];
  if (!page) return;
  document.documentElement.lang = language;
  for (const element of document.querySelectorAll("[data-i18n]"))
    element.textContent = page[element.dataset.i18n];
  for (const element of document.querySelectorAll("[data-i18n-label]"))
    element.setAttribute("aria-label", page[element.dataset.i18nLabel]);
}
