// Checks in random games that gen.S, run by the emulator, does the same as the
// C code in engine.c.
//   gcc -O2 -w -o build/gendiff tests/gendiff.c
//   build/gendiff build/main.hex build/main.sym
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

uint8_t random_byte(void) { return 0; }
uint8_t time_up(void) { return 0; }

static int find(const char* n) {
    for (int i = 0; i < nsym; i++)
        if (!strcmp(sym[i].n, n))
            return sym[i].a;
    printf("symbol not found: %s\n", n);
    exit(1);
}
static uint64_t asm_cycles, asm_calls;

static void show(void) {
    for (int i = 0; i < SQ_END; i++) {
        uint8_t pc = bd[i];
        putchar(pc == OFF ? ' ' : (pc & BLACK ? ".pnkbrq" : ".PNKBRQ")[pc & 7]);
        if (i % 10 == 9)
            putchar('\n');
    }
    printf("side %02x ec %02x\n", side, ec);
}

static void fail(const char* what) {
    printf("FAIL: %s, move %d-%d\n", what, mv_from, mv_to);
    show();
    exit(1);
}

// The variables that the assembly code reads or writes, at their addresses.
#define BOARD 0x117
#define STACK 0x190 // st_from, st_to, st_captured, st_ec and st_score
#define SIDE 0x1D8
#define MV_FROM 0x1D9
#define MV_TO 0x1DA
#define EC 0x1DB
#define KING_W 0x1DC
#define KING_B 0x1DD
#define ASM_SQ 0x1DE
#define ASM_BY 0x1DF
#define ASM_WORK 0x1E0
#define BORDER_END 0x170
#define ALPHA 0x78
#define SCORE 0x7A
#define PLY 0x7C
#define ENDGAME 0x7D

static void put_state(void) {
    // Around the board, any value without a color and different from 0 is
    // valid.
    for (int i = 0x10C; i <= 0x16F; i++)
        ram[i] = (rand() & 0xE7) | 1;
    ram[BORDER_END] = COLORS;
    memcpy(ram + BOARD, bd, SQ_END);
    memcpy(ram + STACK, st_from, MAXPLY);
    memcpy(ram + STACK + MAXPLY, st_to, MAXPLY);
    memcpy(ram + STACK + 2 * MAXPLY, st_captured, MAXPLY);
    memcpy(ram + STACK + 3 * MAXPLY, st_ec, MAXPLY);
    memcpy(ram + STACK + 4 * MAXPLY, st_score, 2 * MAXPLY);
    ram[SIDE] = side;
    ram[MV_FROM] = mv_from;
    ram[MV_TO] = mv_to;
    ram[EC] = ec;
    ram[KING_W] = king_w;
    ram[KING_B] = king_b;
    memcpy(ram + ALPHA, &alpha, 2);
    memcpy(ram + SCORE, &score, 2);
    ram[PLY] = ply;
    ram[ENDGAME] = endgame;
}

// Compares everything, except the move and the variables that are not used
// after an illegal move.
static void check_state(const char* what) {
    if (memcmp(ram + BOARD, bd, SQ_END))
        fail(what);
    if (ram[SIDE] != side || ram[EC] != ec || ram[KING_W] != king_w ||
        ram[KING_B] != king_b || memcmp(ram + SCORE, &score, 2) ||
        ram[PLY] != ply)
        fail(what);
    if (memcmp(ram + STACK, st_from, MAXPLY) ||
        memcmp(ram + STACK + MAXPLY, st_to, MAXPLY) ||
        memcmp(ram + STACK + 2 * MAXPLY, st_captured, MAXPLY) ||
        memcmp(ram + STACK + 3 * MAXPLY, st_ec, MAXPLY) ||
        memcmp(ram + STACK + 4 * MAXPLY, st_score, 2 * MAXPLY))
        fail(what);
}

// Runs one assembly routine. 0x1FFF is the return address that marks its end.
static uint8_t call(int addr, uint8_t arg) {
    put_state();
    w = arg;
    pc = 0x1FFF;
    sp = 0;
    depth = 0;
    push();
    pc = addr;
    ram[10] = addr >> 8;
    ST = 0x18;
    uint64_t c = cyc;
    while (pc != 0x1FFF) {
        emu_step();
        if (cyc - c > 200000) {
            printf("FAIL: the assembly code does not return\n");
            exit(1);
        }
    }
    asm_cycles += cyc - c;
    asm_calls++;
    return w;
}

// Runs the C version and then the assembly version of make(), checked() and
// unmake() from the same position.
static void check_make(uint8_t flags) {
    static int f_make, f_unmake, f_checked;
    if (!f_make) {
        f_make = find("make");
        f_unmake = find("unmake");
        f_checked = find("checked");
    }
    uint8_t from = mv_from, to = mv_to;
    // A deep stack, with the scores that a search could have.
    ply = rand() % MAXPLY;
    score += rand() % 600 - 300;
    alpha = score + rand() % 300 - 150;
    uint8_t r2 = call(f_make, flags), r1 = make(flags);
    if (r1 != r2)
        fail("make() returns another result");
    check_state("make()");
    if (r1 != 1)
        return;
    if (ply < MAXPLY - 1) {
        ply++;
        if (call(f_checked, 0) != checked())
            fail("checked()");
        ply--;
    }
    call(f_unmake, 0);
    unmake();
    check_state("unmake()");
    if (mv_from != from || mv_to != to || ram[MV_FROM] != from ||
        ram[MV_TO] != to)
        fail("unmake() changes the move");
}

int main(int argc, char** argv) {
    if (argc != 3) {
        printf("usage: gendiff firmware.hex firmware.sym\n");
        return 1;
    }
    char* a[] = {"", argv[1], argv[2]};
    ram[6] = 0x80; // RB7 is set, so emu_main() only loads the firmware
    int out = dup(1);
    if (out < 0 || !freopen("/dev/null", "w", stdout)) {
        perror("gendiff");
        return 1;
    }
    emu_main(3, a);
    fflush(stdout);
    dup2(out, 1);
    int g = find("gen"), at = find("attacked_asm");
    int val = find("value_asm"), hash = find("hash_board");
    long pos = 0, moves = 0;
    srand(1);
    for (int game = 0; game < 400; game++) {
        game_init();
        for (int n = 0; n < 160; n++, pos++) {
            uint8_t list[256][2];
            int cnt = 0;
            uint8_t chk = checked();
            endgame = rand() & 1;
            for (int m = 0; m < 5; m++) {
                static const uint8_t MODES[5] = {
                    G_CAPS, G_QUIET, G_BETTER, G_WORSE, G_GOOD};
                uint8_t mode = MODES[m];
                if (mode == G_GOOD) {
                    mode |= rand() % 7;
                    if ((mode & 7) == KING)
                        mode = G_GOOD;
                }
                int no_more = 0, is_caps = !mode || (mode & G_GOOD);
                mv_from = NONE;
                for (;;) {
                    uint8_t f = mv_from, t = mv_to, r1, r2, f1, t1;
                    r2 = call(g, mode);
                    f1 = ram[MV_FROM];
                    t1 = ram[MV_TO];
                    r1 = gen(mode);
                    if (is_caps && no_more && r1) {
                        printf("FAIL: the last capture was not the last\n");
                        show();
                        return 1;
                    }
                    no_more = !(ram[ASM_WORK + 4] & 0x20);
                    if (!!r1 != !!r2 || (is_caps && r1 != r2) ||
                        f1 != mv_from || t1 != mv_to) {
                        printf("FAIL: mode %d after %d-%d: C %d %d-%d, asm %d "
                               "%d-%d\n",
                               mode, f, t, r1, mv_from, mv_to, r2, f1, t1);
                        show();
                        return 1;
                    }
                    if (!r1)
                        break;
                    if (m < 2) {
                        list[cnt][0] = mv_from;
                        list[cnt++][1] = mv_to;
                    }
                    moves++;
                    // Right after the generator, make() uses the values that it
                    // found.
                    if (mode == G_BETTER || mode == G_WORSE)
                        check_make(chk ? F_CHECK : rand() % 3);
                }
            }
            for (int k = 0; k < cnt; k++) {
                mv_from = list[k][0];
                mv_to = list[k][1];
                check_make(chk || rand() % 4 == 0 ? F_CHECK : rand() % 3);
            }
            hash_board();
            call(hash, 0);
            if (memcmp(ram + ASM_WORK, &board_hash, 2))
                fail("hash_board()");
            // Half generated moves, half random squares.
            for (int k = 0; k < 40; k++) {
                do
                    mv_from = rand() % 78;
                while (!(bd[mv_from] & side));
                mv_to = rand() % 78;
                if (cnt && k < 20) {
                    int i = rand() % cnt;
                    mv_from = list[i][0];
                    mv_to = list[i][1];
                }
                uint8_t r2 = call(g, G_MATCH), r1 = gen(G_MATCH);
                if (!!r1 != !!r2) {
                    printf("FAIL: match %d-%d: C %d, asm %d\n", mv_from, mv_to,
                           r1, r2);
                    show();
                    return 1;
                }
            }
            for (int s = 0; s < 78; s++)
                if (bd[s] != OFF) {
                    uint8_t pc =
                        (rand() & 1 ? WHITE : BLACK) | (rand() % 6 + 1);
                    ram[ASM_SQ] = s;
                    if (call(val, pc) != value(pc, s))
                        fail("value()");
                    for (int by = WHITE; by <= BLACK; by += BLACK - WHITE) {
                        ram[ASM_SQ] = s;
                        ram[ASM_BY] = by;
                        uint8_t r2 = call(at, 0), r1 = attacked(s, by);
                        if (r1 != r2) {
                            printf("FAIL: attacked %d by %d: C %d, asm %d\n", s,
                                   by, r1, r2);
                            show();
                            return 1;
                        }
                    }
                }
            int ok = 0;
            for (int tries = 0; tries < 200 && cnt && !ok; tries++) {
                int i = rand() % cnt;
                mv_from = list[i][0];
                mv_to = list[i][1];
                refresh();
                ok = try_move();
            }
            if (!ok)
                break;
        }
    }
    printf("OK: %ld positions, %ld moves, %.0f cycles per call\n", pos, moves,
           (double)asm_cycles / asm_calls);
    return 0;
}
