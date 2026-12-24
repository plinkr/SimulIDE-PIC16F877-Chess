// Plays games against main.hex in the emulator, through the serial port. The
// emulator stops if the calls nest more than 8 levels, which build.sh cannot
// check inside gen.S. The C engine follows each game and checks every answer.
//   gcc -O2 -w -o build/play tests/play.c
//   build/play build/main.hex build/main.sym
#include <unistd.h>
#define main emu_main
#define step emu_step
#include "pic14emu.c"
#undef main
#undef step
#undef C
#undef Z
#undef DC
#include "../engine.c"

#define GAMES 40
#define MOVES_PER_GAME 12
#define TIMEOUT 150000000 // cycles, 30 s

#define PIR1 ram[0x0C]
#define TMR1IF 0x01
#define RCIF 0x20
#define TXIF 0x10
#define CHAR_CYCLES 5200 // 10 bits at 9600 baud
#define TMR1L ram[0x0E]
#define TXREG 0x19
#define RCREG 0x1A

static const char* input = "";
static uint64_t timer_offset, overflows;
static char line[80];
static uint64_t shift_end; // when the serial port ends the current character
static int waiting;        // TXREG holds the next one
static int moves, book_moves; // played by the PIC

uint8_t random_byte(void) { return rand(); }
uint8_t time_up(void) { return 0; }

static void fail(const char* why) {
    printf("FAIL: %s: %s\n", why, line);
    exit(1);
}

static void reset(void) {
    memset(ram, 0, sizeof ram);
    ST = 0x18;
    pc = 0;
    sp = 0;
    depth = 0;
    // Without this, the PIC would open every game with the same move.
    timer_offset = rand();
    overflows = (cyc + timer_offset) >> 19;
}

// Runs one instruction and emulates timer 1 and the serial port. Returns the
// character sent, or 0.
static char run(void) {
    uint16_t op = rom[pc & 0x1FFF];
    int f = op & 0x7F, is_file = !(op >> 12) && !(ST & 0x60);
    int sends = is_file && f == TXREG && (op & 0x80);
    int receives = is_file && f == RCREG && (op & 0xF00) >= 0x200;
    uint64_t timer = cyc + timer_offset;

    ram[6] = 0xFF; // no button is pressed
    // Timer 1 has 16 bits and counts every 8 cycles.
    TMR1L = timer >> 3;
    if (timer >> 19 != overflows) {
        overflows = timer >> 19;
        PIR1 |= TMR1IF;
    }
    if (waiting && cyc >= shift_end) {
        waiting = 0;
        shift_end += CHAR_CYCLES;
    }
    PIR1 = (PIR1 & ~(RCIF | TXIF)) | (*input ? RCIF : 0) | (waiting ? 0 : TXIF);
    if (receives && *input)
        ram[RCREG] = *input++;
    emu_step();
    if (!sends)
        return 0;
    if (waiting)
        fail("the PIC overwrites a character before sending it");
    if (cyc >= shift_end)
        shift_end = cyc + CHAR_CYCLES;
    else
        waiting = 1;
    return ram[TXREG];
}

// Sends the text and leaves in 'line' the next line that the PIC prints.
static void ask(const char* text) {
    uint64_t start = cyc;
    size_t n = 0;
    char c = 0;

    input = text;
    line[0] = 0;
    while (c != '\n') {
        c = run();
        if (c >= ' ' && n < sizeof line - 1)
            line[n++] = c;
        line[n] = 0;
        if (cyc - start > TIMEOUT)
            fail("the PIC does not answer");
    }
}

static void expect(const char* text) {
    if (strcmp(line, text))
        fail(text);
}

// Whether the book has mv_from-mv_to in this position.
static int in_book(void) {
    uint8_t entry = book_pos, from = mv_from, to = mv_to, found;
    for (;;) {
        book_move(entry);
        found = mv_from == from && mv_to == to;
        if (found || (BOOK[entry] & BOOK_LAST))
            break;
        entry = book_next(entry);
    }
    mv_from = from;
    mv_to = to;
    return found;
}

// Plays the move that the PIC printed.
static void follow_pic(void) {
    const char* s = line + 4;
    if (strncmp(line, "PIC ", 4) || strlen(line) < 8)
        fail("expected a move");
    mv_from = SQ('8' - s[1], s[0] - 'a');
    mv_to = SQ('8' - s[3], s[2] - 'a');
    if (book_pos != NONE) {
        if (!in_book())
            fail("the move is not in the book");
        book_moves++;
    }
    if (!try_move())
        fail("illegal move");
    moves++;
}

// Chooses a book move, or a random one out of the book.
static void choose(void) {
    uint8_t list[256][2];
    int n = 0;

    if (book_pos != NONE) {
        think();
        return;
    }
    ply = 0;
    for (uint8_t mode = G_CAPS; mode <= G_QUIET; mode++) {
        mv_from = NONE;
        while (gen(mode))
            if (make(F_CHECK)) {
                unmake();
                list[n][0] = mv_from;
                list[n++][1] = mv_to;
            }
    }
    if (!n)
        fail("no legal moves");
    n = rand() % n;
    mv_from = list[n][0];
    mv_to = list[n][1];
}

static void play(int pic_is_white) {
    reset();
    game_init();
    ask("");
    expect("YOUR TURN");
    ask("l");
    expect("LEVEL 1");
    if (pic_is_white) {
        ask("x");
        expect("PRESS START");
        ask("p");
    }
    for (int n = 0;; n++) {
        if (n || pic_is_white) {
            expect("THINKING");
            ask("");
            follow_pic();
            uint8_t state = game_state();
            if (state >= ST_MATE) {
                ask("");
                expect(state == ST_MATE ? "MATE  YOU LOSE" : "STALEMATE");
                return;
            }
        }
        if (n == MOVES_PER_GAME)
            return;

        char text[5];
        choose();
        sprintf(text, "%c%d%c%d", 'a' + mv_from % 10, 8 - mv_from / 10,
                'a' + mv_to % 10, 8 - mv_to / 10);
        try_move();
        ask(text);
        uint8_t state = game_state();
        char echo[16];
        sprintf(echo, "YOU %s%s", text, state == ST_CHECK ? " CHECK" : "");
        expect(echo);
        ask("");
        if (state >= ST_MATE) {
            expect(state == ST_MATE ? "MATE PIC LOSES" : "STALEMATE");
            return;
        }
    }
}

int main(int argc, char** argv) {
    if (argc != 3) {
        printf("usage: play firmware.hex firmware.sym\n");
        return 1;
    }
    char* a[] = {"", argv[1], argv[2]};
    ram[6] = 0x80; // RB7 is set, so emu_main() only loads the firmware
    int out = dup(1);
    if (out < 0 || !freopen("/dev/null", "w", stdout)) {
        perror("play");
        return 1;
    }
    emu_main(3, a);
    fflush(stdout);
    dup2(out, 1);

    srand(1);
    level = LEVELS;
    maxdepth = 0;
    for (int game = 0; game < GAMES; game++)
        play(game & 1);
    printf("OK: %d games, %d moves, %d from the book, maximum stack depth %d\n",
           GAMES, moves, book_moves, maxdepth);
    return 0;
}
