// Tests the rules (perft), the opening book, the incremental evaluation and the
// search on a PC.
//   gcc -O2 -o build/perft tests/perft.c && build/perft
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "../engine.c"

static uint32_t node_limit = 0xFFFFFFFF;
uint8_t random_byte(void) { return 0; }
uint8_t time_up(void) { return nodes > node_limit; }

static void load_fen(const char* f) {
    const char* names = " PNKBRQ";
    uint8_t sq = 0, i;
    for (i = 0; i != SQ_END; i++)
        bd[i] = (i % 10 >= 8) ? OFF : 0;
    for (; *f != ' '; f++) {
        if (*f == '/')
            sq += 2;
        else if (*f <= '8')
            sq += *f - '0';
        else
            bd[sq++] = (strchr(names, *f & 0xDF) - names) |
                       ((*f & 0x20) ? BLACK : WHITE);
    }
    side = *++f == 'w' ? WHITE : BLACK;
    ec = 0;
    for (f += 2; *f != ' '; f++) {
        if (*f == 'K')
            ec |= CR_WK;
        if (*f == 'Q')
            ec |= CR_WQ;
        if (*f == 'k')
            ec |= CR_BK;
        if (*f == 'q')
            ec |= CR_BQ;
    }
    if (*++f != '-')
        ec |= (*f - 'a' + 1) << 4;
    refresh();
    book_pos = NONE;
}

static void fail(const char* m) {
    printf("FAIL: %s\n", m);
    exit(1);
}

static uint64_t perft(int depth) {
    uint64_t n = 0;
    int16_t s = score;
    uint8_t copy[SQ_END], e = ec, mode, f, t, chk = checked();
    memcpy(copy, bd, sizeof bd);
    for (mode = G_CAPS; mode <= G_QUIET; mode++) {
        mv_from = NONE;
        while (gen(mode)) {
            f = mv_from;
            t = mv_to;
            if (!gen(G_MATCH) || mv_from != f || mv_to != t)
                fail("G_MATCH rejects a generated move");
            if (!make(chk ? F_CHECK : DEPTH_MASK))
                continue;
            ply++;
            int16_t full = 0;
            for (uint8_t q = 0; q < SQ_END; q++)
                if (bd[q] & 7)
                    full += (bd[q] & side) ? value(bd[q], q) : -value(bd[q], q);
            if (full != score)
                fail("the incremental score is wrong");
            n += depth == 1 ? 1 : perft(depth - 1);
            ply--;
            unmake();
            if (memcmp(copy, bd, sizeof bd) || ec != e || score != s)
                fail("unmake() does not restore the position");
        }
    }
    return n;
}

// Plays every line of the opening book. Returns the number of moves.
static int check_book(uint8_t entry) {
    int n = 0;
    for (;;) {
        uint8_t copy[SQ_END], old_side = side, old_ec = ec;
        memcpy(copy, bd, sizeof bd);
        book_pos = entry;
        book_move(entry);
        if (!try_move())
            fail("the book has an illegal move");
        n++;
        if (BOOK[entry] & BOOK_LEAF) {
            if (book_pos != NONE)
                fail("a book line does not end");
        } else {
            if (book_pos != entry + 1)
                fail("the book loses its place");
            n += check_book(entry + 1);
        }
        memcpy(bd, copy, sizeof bd);
        side = old_side;
        ec = old_ec;
        refresh();
        if (BOOK[entry] & BOOK_LAST)
            return n;
        entry = book_next(entry);
    }
}

int main(void) {
    // The engine only promotes to a queen. These positions have no promotions
    // up to that depth, except the fifth one: its published count is 44, and 3
    // of them are underpromotions.
    static const struct {
        const char* fen;
        int d;
        uint64_t n;
    } T[] = {
        {"rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1", 5,
         4865609},
        {"r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1",
         3, 97862},
        {"8/2p5/3p4/KP5r/1R3p1k/8/4P1P1/8 w - - 0 1", 5, 674624},
        {"r4rk1/1pp1qppp/p1np1n2/2b1p1B1/2B1P1b1/P1NP1N2/1PP1QPPP/R4RK1 w - - "
         "0 10",
         4, 3894594},
        {"rnbq1k1r/pp1Pbppp/2p5/8/2B5/8/PPP1NnPP/RNBQK2R w KQ - 1 8", 1, 41},
        {"r3k2r/8/8/8/8/8/8/R3K2R b KQkq - 0 1", 4, 314346},
        {"8/8/8/2k5/2pP4/8/B7/4K3 b - d3 0 3", 1, 8},
    };
    int bad = 0;
    game_init();
    int book = check_book(0);
    printf("%s opening book: %d moves\n", book == sizeof BOOK ? "OK  " : "FAIL",
           book);
    bad += book != sizeof BOOK;
    level = LEVELS;
    for (unsigned i = 0; i < sizeof T / sizeof *T; i++) {
        load_fen(T[i].fen);
        uint64_t n = perft(T[i].d);
        printf("%s perft(%d) = %lu (expected %lu)\n",
               n == T[i].n ? "OK  " : "FAIL", T[i].d, n, T[i].n);
        bad += n != T[i].n;
    }
    static const struct {
        const char *fen, *mv;
    } M[] = {
        {"6k1/5ppp/8/8/8/8/5PPP/R5K1 w - - 0 1", "a1a8"}, // mate in 1
        {"r1bqkb1r/pppp1ppp/2n2n2/4p2Q/2B1P3/8/PPPP1PPP/RNB1K1NR w KQkq - 4 4",
         "h5f7"},
        {"kbK5/pp6/1P6/8/8/8/8/R7 w - - 0 1", "a1a6"}, // mate in 2
        {"4k3/8/8/3q4/8/2N5/8/4K3 w - - 0 1", "c3d5"}, // wins the queen
        {"8/P6k/8/8/8/8/8/K7 w - - 0 1", "a7a8"},      // promotion
    };
    for (unsigned i = 0; i < sizeof M / sizeof *M; i++) {
        char s[5];
        load_fen(M[i].fen);
        nodes = 0;
        node_limit = 20000;
        think();
        sprintf(s, "%c%d%c%d", 'a' + mv_from % 10, 8 - mv_from / 10,
                'a' + mv_to % 10, 8 - mv_to / 10);
        printf("%s %s (expected %s), depth %d, %u nodes\n",
               strcmp(s, M[i].mv) ? "FAIL" : "OK  ", s, M[i].mv, last_depth,
               nodes);
        bad += !!strcmp(s, M[i].mv);
    }
    load_fen("r1qbk2r/npp2p1p/4p1p1/3p4/2Pn4/bP1P4/P2nQPPP/R1B1RBNR b - - 0 1");
    nodes = 0;
    node_limit = 0;
    think();
    printf("%s a move without time to think\n", try_move() ? "OK  " : "FAIL");
    bad += mv_from == NONE;
    return bad;
}
