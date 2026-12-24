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

// Runs one assembly routine. 0x1FFF is the return address that marks its end.
static uint8_t call(int addr, uint8_t arg) {
    memcpy(ram + 0x190, bd, 80);
    ram[0x1E0] = side;
    ram[0x1E1] = mv_from;
    ram[0x1E2] = mv_to;
    ram[0x1E3] = ec;
    ram[0x1E4] = king_w;
    ram[0x1E5] = king_b;
    ram[0x7D] = endgame;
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
    if (memcmp(ram + 0x190, bd, 80)) {
        printf("FAIL: the assembly code changed the board\n");
        exit(1);
    }
    return w;
}

static void show(void) {
    for (int i = 0; i < BOARD_CELLS; i++) {
        uint8_t pc = bd[i];
        putchar(pc == OFF ? ' ' : (pc & BLACK ? ".pnkbrq" : ".PNKBRQ")[pc & 7]);
        if (i % 10 == 9)
            putchar('\n');
    }
    printf("side %02x ec %02x\n", side, ec);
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
    long pos = 0, moves = 0;
    srand(1);
    for (int game = 0; game < 400; game++) {
        game_init();
        for (int n = 0; n < 160; n++, pos++) {
            uint8_t list[256][2];
            int cnt = 0;
            for (int m = 0; m < 4; m++) {
                static const uint8_t MODES[4] = {
                    G_CAPS, G_QUIET, G_BETTER, G_WORSE};
                uint8_t mode = MODES[m];
                if (m == 0)
                    endgame = rand() & 1;
                int no_more = 0;
                mv_from = NONE;
                for (;;) {
                    uint8_t f = mv_from, t = mv_to, r1, r2, f1, t1;
                    r2 = call(g, mode);
                    f1 = ram[0x1E1];
                    t1 = ram[0x1E2];
                    r1 = gen(mode);
                    if (mode == G_CAPS && no_more && r1) {
                        printf("FAIL: the last capture was not the last\n");
                        show();
                        return 1;
                    }
                    no_more = !(ram[0x1EC] & 0x20);
                    if (!!r1 != !!r2 || (mode == 0 && r1 != r2) ||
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
                }
            }
            // Half generated moves, half random squares.
            for (int k = 0; k < 40; k++) {
                do
                    mv_from = rand() % 78;
                while (!(bd[mv_from] & side) || bd[mv_from] == OFF);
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
                if (bd[s] != OFF)
                    for (int by = WHITE; by <= BLACK; by += BLACK - WHITE) {
                        ram[0x1E6] = s;
                        ram[0x1E7] = by;
                        uint8_t r2 = call(at, 0), r1 = attacked(s, by);
                        if (r1 != r2) {
                            printf("FAIL: attacked %d by %d: C %d, asm %d\n", s,
                                   by, r1, r2);
                            show();
                            return 1;
                        }
                    }
            int ok = 0;
            for (int tries = 0; tries < 200 && cnt && !ok; tries++) {
                int i = rand() % cnt;
                mv_from = list[i][0];
                mv_to = list[i][1];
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
