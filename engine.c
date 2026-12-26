// Chess engine for 368 bytes of RAM and a hardware stack of 8 levels.
//
// There is no room for move lists or recursion. The generator finds the move
// that follows the last one tried, and search() is a loop over a stack of small
// arrays indexed by ply.

#include "engine.h"
#include "tables.h"

// gen.S uses these variables at these addresses. The board is in bank 2, with a
// border that stops the sliding pieces; the rest is in bank 3 and common RAM.
#ifdef __XC8
#define AT(address) __at(address)
#else
#define AT(address)
#endif
uint8_t bd[SQ_END] AT(0x117);
uint8_t side AT(0x1D8);
uint8_t mv_from AT(0x1D9);
uint8_t mv_to AT(0x1DA);
// Bits 0-3: castling rights; bits 4-7: en passant file + 1.
uint8_t ec AT(0x1DB);
uint8_t king_w AT(0x1DC);
uint8_t king_b AT(0x1DD);
// For the side to move, in units of 5 centipawns.
static int16_t score AT(0x7A);
static int16_t alpha AT(0x78);
static uint8_t ply AT(0x7C);
uint8_t endgame AT(0x7D);

#define CR_WK 1
#define CR_WQ 2
#define CR_BK 4
#define CR_BQ 8

uint8_t st_from[MAXPLY] AT(0x190);
uint8_t st_to[MAXPLY] AT(0x19C);
uint8_t st_captured[MAXPLY] AT(0x1A8);
uint8_t st_ec[MAXPLY] AT(0x1B4);
static int16_t st_score[MAXPLY] AT(0x1C0);
// The deepest ply does not push these.
static uint8_t st_node[MAXPLY - 1] AT(0xD0);
// Entry ply + 1 is the alpha of ply. Entry 0 gives the beta of the root.
static int16_t st_alpha[MAXPLY] AT(0xA0);
// The PIC keeps this one in the border of the board, below the last row. The
// values have no color bits and are never 0, as gen.S needs.
static uint8_t st_move_count[MAXPLY - 1] AT(0x117 + SQ_END);

// Killer moves. At the root, the best move of the previous iteration.
static uint8_t killer_from[MAXPLY] AT(0xB8);
static uint8_t killer_to[MAXPLY] AT(0xC4);

// st_captured holds the captured piece in bits 0-4 and these flags. A piece
// with both colors means castling, en passant or a null move.
#define SPECIAL COLORS
#define F_PROMOTION 0x20
#define F_NULL_WINDOW 0x40
#define F_REDUCED 0x80

// 'node' holds the remaining depth in bits 0-3, the phase of the move loop in
// bits 4-6 and F_CHECK.
#define DEPTH_MASK 0x0F
#define PH_FIRST 0x00
#define PH_CAPS 0x10
// The last capture was already returned.
#define PH_NO_CAPS 0x20
#define PH_KILLER 0x30
// Quiet moves to a square that is worth more for the piece.
#define PH_QUIET 0x40
// The other quiet moves.
#define PH_LATE 0x50
#define PH_NULL 0x60
#define PH_MASK 0x70
#define F_CHECK 0x80

#define U(x) ((uint8_t)(x))
#ifndef __XC8
static const uint8_t DIRS[16] = {
    U(-21), U(-19), U(-12), U(-8), 8, 12, 19, 21, // knight
    U(-11), U(-9),  9,      11,                   // bishop
    U(-10), U(-1),  1,      10                    // rook
};
static const uint8_t DIR_FIRST[7] = {0, 0, 0, 8, 8, 12, 8};
static const uint8_t DIR_LAST[7] = {0, 0, 8, 16, 12, 16, 16};
#endif

// Modes of gen(). Their bits mean 0 = quiet, 1 = match, 2 = better, 3 = worse;
// gen.S relies on them.
//   G_CAPS    next capture or promotion, from the most valuable victim down
//   G_QUIET   next quiet move
//   G_MATCH   whether mv_from-mv_to exists, ignoring checks
//   G_BETTER  next quiet move that raises the value of the piece's square
//   G_WORSE   next quiet move that does not raise it
//   G_GOOD    like G_CAPS, without the captures that lose material. The type of
//             a victim can be added: it and the less valuable ones are skipped
#define G_CAPS 0
#define G_QUIET 1
#define G_MATCH 2
#define G_BETTER 5
#define G_WORSE 9
#define G_GOOD 0x10

#define IS_LAST_RANK(sq) ((sq) < 8 || (sq) >= 70)

#ifdef __XC8
// These functions took most of the time when compiled from C, so the PIC uses
// the versions in gen.S. The C versions below run the engine on a PC;
// tests/gendiff.c checks that both do the same.
uint8_t asm_sq AT(0x1DE);
uint8_t asm_by AT(0x1DF);
uint8_t asm_work[13] AT(0x1E0);
extern uint8_t gen(uint8_t mode);
extern uint8_t make(uint8_t flags);
extern void unmake(void);
extern uint8_t checked(void);
extern void hash_board(void);
extern void init_border(void);
// The cells above the board that are not registers, and the one that ends the
// scan of the board: see init_border() in gen.S.
uint8_t border_top[7] AT(0x110);
uint8_t border_end AT(0x70);
#define board_hash (*(uint16_t*)asm_work)
extern uint8_t value_asm(uint8_t pc);
// The flag of the same name in gen.S.
#define MORE_CAPTURES (asm_work[4] & 0x20)
static uint8_t value(uint8_t pc, uint8_t sq) {
    asm_sq = sq;
    return value_asm(pc);
}
#else
static uint8_t value(uint8_t pc, uint8_t sq) {
    // The analyzer does not know that a king only castles from its own square.
    uint8_t i = TABLE_INDEX[sq]; // NOLINT(clang-analyzer-security.ArrayBound)
    if (pc & BLACK)
        i ^= 28;
    i += (uint8_t)(((pc & 7) - 1) << 5);
    return endgame ? VALUE_EG[i] : VALUE_MG[i];
}

static uint8_t attacked(uint8_t sq, uint8_t by) {
    uint8_t d, to, step, q, want;

    want = by | PAWN;
    to = (by == WHITE) ? sq + 9 : sq - 11;
    if (to < SQ_END && bd[to] == want)
        return 1;
    to += 2;
    if (to < SQ_END && bd[to] == want)
        return 1;

    want = by | KNIGHT;
    for (d = 0; d != 8; d++) {
        to = sq + DIRS[d];
        if (to < SQ_END && bd[to] == want)
            return 1;
    }
    want = by | BISHOP;
    for (; d != 16; d++) {
        if (d == 12)
            want = by | ROOK;
        step = DIRS[d];
        to = sq + step;
        if (to >= SQ_END)
            continue;
        q = bd[to];
        if (q == (by | KING))
            return 1;
        while (!q) {
            to += step;
            if (to >= SQ_END)
                break;
            q = bd[to];
        }
        if (q == want || q == (by | QUEEN))
            return 1;
    }
    return 0;
}

static uint8_t g_mode, g_last_from, g_last_to, g_last_key, g_min_key,
    g_best_key, g_passed, g_from, g_captures;

#define MORE_CAPTURES (g_captures > 1)

// Whether a piece takes a cheaper, defended one. Types are in order of value,
// but a bishop for a knight is an even trade.
static uint8_t loses(uint8_t to, uint8_t key) {
    uint8_t t = bd[g_from] & 7;
    return t > key && t != KING && !(t == BISHOP && key == KNIGHT) &&
           attacked(to, side ^ COLORS);
}

// Captures are ordered by victim ('key') and then by the order of the scan.
// Keeps the first one that comes after the last capture returned.
static void offer(uint8_t to, uint8_t key) {
    if (key > g_last_key)
        return;
    if (key == g_last_key && !g_passed) {
        if (g_from == g_last_from && to == g_last_to)
            g_passed = 1;
        return;
    }
    if (key <= g_min_key)
        return;
    if (key > g_best_key) {
        if ((g_mode & G_GOOD) && loses(to, key))
            return;
        g_best_key = key;
        mv_from = g_from;
        mv_to = to;
    }
    g_captures++;
}

static uint8_t wanted(uint8_t to) {
    uint8_t pc = bd[g_from];
    if (g_mode == G_BETTER)
        return value(pc, to) > value(pc, g_from);
    if (g_mode == G_WORSE)
        return value(pc, to) <= value(pc, g_from);
    return 1;
}

// Finds the move that follows mv_from-mv_to, or the first one if mv_from is
// NONE. Returns 0 if there are no more. Moves may leave the king in check:
// make() rejects those.
static uint8_t gen(uint8_t mode) {
    uint8_t sq, to, t, q, d, last, step;
    uint8_t mine = side, opp = side ^ COLORS;

    g_min_key = 0;
    if (mode & G_GOOD) {
        g_min_key = mode & 7;
        mode = G_CAPS;
        g_mode = G_GOOD;
    } else
        g_mode = mode;
    g_last_from = mv_from;
    g_last_to = mv_to;
    g_best_key = g_min_key;
    g_last_key = 7;
    g_passed = 0;
    g_captures = 0;
    sq = 0;
    if (mv_from == NONE) {
        g_passed = 1;
    } else if (mode == G_CAPS) {
        q = bd[mv_to];
        if ((bd[mv_from] & 7) == PAWN && IS_LAST_RANK(mv_to))
            g_last_key = QUEEN;
        else if (q)
            g_last_key = q & 7;
        else
            g_last_key = PAWN; // en passant
    } else {
        sq = mv_from;
    }

    for (; sq < SQ_END; sq++) {
        q = bd[sq];
        if (!(q & mine))
            continue;
        t = q & 7;
        g_from = sq;

        if (t == PAWN) {
            uint8_t k, start;
            if (mine == WHITE) {
                step = U(-10);
                start = 60;
            } else {
                step = 10;
                start = 10;
            }
            to = sq + step;
            k = IS_LAST_RANK(to);
            // A pawn is never on the last rank, so 'to' is on the board.
            // NOLINTNEXTLINE(clang-analyzer-security.ArrayBound)
            if (!bd[to]) {
                if (k) {
                    if (mode == G_CAPS)
                        offer(to, QUEEN);
                    else if (mode == G_MATCH && to == g_last_to)
                        return 1;
                } else if (mode != G_CAPS) {
                    q = to;
                    for (;;) {
                        if (g_passed) {
                            if (wanted(q)) {
                                mv_from = sq;
                                mv_to = q;
                                return 1;
                            }
                        } else if (q == g_last_to) {
                            if (mode == G_MATCH)
                                return 1;
                            g_passed = 1;
                        }
                        if (q != to || (uint8_t)(sq - start) >= 8)
                            break;
                        q += step;
                        if (bd[q])
                            break;
                    }
                }
            }
            if (mode & 1)
                goto next_piece;
            to--;
            for (d = 0; d != 2; d++, to += 2) {
                if (to >= SQ_END)
                    continue;
                q = bd[to];
                if (q && !(q & opp))
                    continue;
                if (!q) { // en passant
                    q = ec >> 4;
                    if (!q)
                        continue;
                    q += (mine == WHITE) ? 19 : 49;
                    if (q != to)
                        continue;
                    q = PAWN;
                }
                if (mode == G_MATCH) {
                    if (to == g_last_to)
                        return 1;
                } else
                    offer(to, k ? QUEEN : (q & 7));
            }
            goto next_piece;
        }

        d = DIR_FIRST[t];
        last = DIR_LAST[t];
        do {
            step = DIRS[d];
            to = sq;
            do {
                to += step;
                if (to >= SQ_END)
                    break;
                q = bd[to];
                if (q && !(q & opp))
                    break;
                if (mode == G_CAPS) {
                    if (q)
                        offer(to, q & 7);
                } else if (!q || mode == G_MATCH) {
                    if (g_passed) {
                        if (wanted(to)) {
                            mv_from = sq;
                            mv_to = to;
                            return 1;
                        }
                    } else if (to == g_last_to) {
                        if (mode == G_MATCH)
                            return 1;
                        g_passed = 1;
                    }
                }
            } while (!q && (t & 4));
        } while (++d != last);

        // make() checks that the destination is not attacked.
        if (t == KING && mode != G_CAPS) {
            uint8_t r = (mine == WHITE) ? ec : ec >> 2;
            if ((r & 1) && !bd[sq + 1] && !bd[sq + 2] && !attacked(sq, opp) &&
                !attacked(sq + 1, opp)) {
                to = sq + 2;
                if (g_passed) {
                    if (wanted(to)) {
                        mv_from = sq;
                        mv_to = to;
                        return 1;
                    }
                } else if (to == g_last_to) {
                    if (mode == G_MATCH)
                        return 1;
                    g_passed = 1;
                }
            }
            if ((r & 2) && !bd[sq - 1] && !bd[sq - 2] && !bd[sq - 3] &&
                !attacked(sq, opp) && !attacked(sq - 1, opp)) {
                to = sq - 2;
                if (g_passed) {
                    if (wanted(to)) {
                        mv_from = sq;
                        mv_to = to;
                        return 1;
                    }
                } else if (to == g_last_to) {
                    if (mode == G_MATCH)
                        return 1;
                    g_passed = 1;
                }
            }
        }
    next_piece:
        if (mode == G_MATCH)
            return 0;
    }
    if (g_best_key == g_min_key)
        return 0;
    return g_best_key;
}

static void lose_castling(uint8_t sq) {
    switch (sq) {
    case 77:
        ec &= U(~CR_WK);
        break;
    case 70:
        ec &= U(~CR_WQ);
        break;
    case 7:
        ec &= U(~CR_BK);
        break;
    case 0:
        ec &= U(~CR_BQ);
        break;
    }
}

static void move_piece(uint8_t from, uint8_t to) {
    // The analyzer does not know that a king only castles from its own square.
    uint8_t pc = bd[from]; // NOLINT(clang-analyzer-security.ArrayBound)
    bd[from] = 0;
    bd[to] = pc;
    score -= value(pc, from);
    score += value(pc, to);
}

static void unmake(void);

// Whether the side to move is in check. After a move, the PIC only looks at the
// lines that it opened, so a null move must be marked as SPECIAL.
static uint8_t checked(void) {
    return attacked((side == WHITE) ? king_w : king_b, side ^ COLORS);
}

// Whether the node after mv_from-mv_to is a leaf whose score does not raise
// alpha. Rare moves can answer no.
static uint8_t useless(uint8_t flags) {
    uint8_t pc = bd[mv_from], cap = bd[mv_to];
    int16_t v = score - value(pc, mv_from) + value(pc, mv_to);

    if (cap)
        v += value(cap, mv_to);
    if ((flags & (F_CHECK | DEPTH_MASK)) > 1 || v > alpha || ply == 0 ||
        ply == MAXPLY - 1 || (pc & 7) == KING)
        return 0;
    return (pc & 7) != PAWN ||
           (!IS_LAST_RANK(mv_to) && (cap || !((mv_from ^ mv_to) & 1)));
}

// Plays mv_from-mv_to and passes the turn. 'flags' is the value of 'node', or 1
// if the next node is a leaf; only F_CHECK and the depth matter. Returns 1, or
// one of these if it does not play the move:
//   0  the move leaves the king in check
//   2  the next node is a leaf that does not raise alpha, so there is no need
static uint8_t make(uint8_t flags) {
    // The move comes from the generator, so both squares are on the board.
    // NOLINTNEXTLINE(clang-analyzer-security.ArrayBound)
    uint8_t pc = bd[mv_from], cap = bd[mv_to], k, full_test = 0;

    if (useless(flags)) {
        bd[mv_from] = 0;
        bd[mv_to] = pc;
        k = checked() ? 0 : 2;
        bd[mv_from] = pc;
        bd[mv_to] = cap;
        return k;
    }
    st_from[ply] = mv_from;
    st_to[ply] = mv_to;
    st_ec[ply] = ec;
    st_score[ply] = score;

    if (cap)
        score += value(cap, mv_to);
    st_captured[ply] = cap;
    ec &= 0x0F;
    if (ec) {
        lose_castling(mv_from);
        lose_castling(mv_to);
    }
    move_piece(mv_from, mv_to);

    if ((pc & 7) == PAWN) {
        k = mv_to - mv_from;
        if (k == 20 || k == U(-20)) {
            k = mv_from - ((side == WHITE) ? 60 : 10);
            ec |= (uint8_t)((k + 1) << 4);
        } else if (IS_LAST_RANK(mv_to)) {
            st_captured[ply] |= F_PROMOTION;
            score -= value(pc, mv_to);
            pc += QUEEN - PAWN;
            bd[mv_to] = pc;
            score += value(pc, mv_to);
        } else if (!cap && k != 10 && k != U(-10)) { // en passant
            k = (side == WHITE) ? mv_to + 10 : mv_to - 10;
            score += value(bd[k], k);
            bd[k] = 0;
            st_captured[ply] = SPECIAL;
            full_test = 1;
        }
    } else if ((pc & 7) == KING) {
        if (side == WHITE) {
            king_w = mv_to;
            ec &= U(~(CR_WK | CR_WQ));
        } else {
            king_b = mv_to;
            ec &= U(~(CR_BK | CR_BQ));
        }
        k = mv_to - mv_from;
        if (k == 2 || k == U(-2)) {
            st_captured[ply] = SPECIAL;
            if (k == 2)
                move_piece(mv_to + 1, mv_to - 1);
            else
                move_piece(mv_to - 2, mv_to + 1);
        }
        full_test = 1;
    }

    k = (side == WHITE) ? king_w : king_b;
    side ^= COLORS;
    score = -score;

    // Without a previous check, only a piece that leaves a line to its king can
    // expose it.
    if (!(flags & F_CHECK) && !full_test) {
        pc = (mv_from > k) ? mv_from - k : k - mv_from;
        if (!ALIGNED[pc])
            return 1;
    }
    if (attacked(k, side)) {
        unmake();
        return 0;
    }
    return 1;
}

static void unmake(void) {
    uint8_t pc, k, cf;

    mv_from = st_from[ply];
    mv_to = st_to[ply];
    cf = st_captured[ply];
    ec = st_ec[ply];
    score = st_score[ply];
    side ^= COLORS;

    pc = bd[mv_to];
    if (cf & F_PROMOTION)
        pc -= QUEEN - PAWN;
    bd[mv_from] = pc;
    cf &= 0x1F;
    bd[mv_to] = (cf == SPECIAL) ? 0 : cf;

    k = mv_to - mv_from;
    if ((pc & 7) == PAWN) {
        // En passant ends on rank 3 or 6, so the captured pawn is on the board.
        if (cf == SPECIAL) {
            if (side == WHITE)
                // NOLINTNEXTLINE(clang-analyzer-security.ArrayBound)
                bd[mv_to + 10] = BLACK | PAWN;
            else
                bd[mv_to - 10] = WHITE | PAWN;
        }
    } else if ((pc & 7) == KING) {
        if (side == WHITE)
            king_w = mv_from;
        else
            king_b = mv_from;
        if (k == 2) {
            bd[mv_to + 1] = bd[mv_to - 1];
            bd[mv_to - 1] = 0;
        } else if (k == U(-2)) {
            bd[mv_to - 2] = bd[mv_to + 1];
            bd[mv_to + 1] = 0;
        }
    }
}

static uint16_t board_hash;

// Leaves in board_hash a hash of the position.
static void hash_board(void) {
    uint16_t h = side;
    uint8_t sq, pc;
    for (sq = 0; sq != SQ_END; sq++) {
        pc = bd[sq];
        if (h & 0x8000) {
            h <<= 1;
            h ^= 0x1021;
        } else
            h <<= 1;
        h ^= pc;
    }
    board_hash = h;
}
#endif

// Fingerprints of the last positions of the game. Without them the engine
// repeats moves in won positions. The search only looks at them after a root
// move, because hash_board() is slow.
#define HISTORY 8
static uint16_t hist[HISTORY] AT(0xDC);
static uint8_t hist_pos;

static uint8_t repeated(void) {
    uint8_t i;
    hash_board();
    for (i = 0; i != HISTORY; i++)
        if (hist[i] == board_hash)
            return 1;
    return 0;
}

static int16_t beta;
static uint8_t node, move_count;
static uint8_t best_from, best_to;
#if !defined(__XC8) || defined(STATS)
uint32_t nodes;
uint8_t last_depth;
#define COUNT_NODE() nodes++
#else
#define COUNT_NODE()
#endif

// The first move of a node adds 1. More than 3 moves are not told apart.
#define NO_MOVES 0x20

// Margins in units of 5 centipawns.
#define REVERSE_FUTILITY_1 24
#define REVERSE_FUTILITY_2 48
#define FUTILITY_1 30
#define FUTILITY_2 60
#define DELTA 30
#define WINDOW 6

// The most valuable type of victim that cannot raise the score of a quiescence
// node to alpha, or 0. There, alpha is never below the score.
static uint8_t hopeless_victim(void) {
    uint16_t gap = (uint16_t)(alpha - score);
    if (gap < DELTA + 20)
        return 0;
    if (gap < DELTA + 64)
        return PAWN;
    if (gap < DELTA + 66)
        return KNIGHT;
    if (gap < DELTA + 100)
        return BISHOP;
    if (gap < DELTA + 190)
        return ROOK;
    return QUEEN;
}

static void undo_null(void) {
    ec = st_ec[ply];
    score = st_score[ply];
    side ^= COLORS;
}

// One iteration of the alpha-beta search, from alpha to beta. Leaves the score
// in alpha. Returns 1 if the time ran out; the best move found so far is still
// valid, because every iteration starts with the best move of the previous one.
static uint8_t search(uint8_t depth) {
    int16_t v;
    uint8_t depth_left, ph;

    ply = 0;
    node = depth;
    st_alpha[0] = -beta;
    COUNT_NODE();
    // A tactical position can take all the time of a low level in the first
    // move, and think() must return one.
    if (time_up() && best_from != NONE)
        return 1;

enter: // a node with some depth left
    move_count = NO_MOVES;
    mv_from = NONE;
    ph = checked();
    if (ply == 0) {
        node |= PH_FIRST;
    } else {
        if (ph) {
            if (ply < MAXPLY - 4)
                node++;
        } else {
            if (node <= 2) {
                if (score -
                        (node == 1 ? REVERSE_FUTILITY_1 : REVERSE_FUTILITY_2) >=
                    beta) {
                    v = beta;
                    goto leave;
                }
            } else if (!endgame && score >= beta &&
                       (st_node[ply - 1] & PH_MASK) != PH_NULL) {
                st_captured[ply] = SPECIAL; // null move
                st_ec[ply] = ec;
                st_score[ply] = score;
                ec &= 0x0F;
                side ^= COLORS;
                score = -score;
                depth_left = node - 3;
                node |= PH_NULL;
                goto descend;
            }
        }
        node |= PH_CAPS;
    }
    if (ph)
        node |= F_CHECK;

next:
    depth_left = node & DEPTH_MASK;
    if (!depth_left) {
        if (node & PH_NO_CAPS) {
            v = alpha;
            goto leave;
        }
    quiescence:
        if (!gen(G_GOOD | hopeless_victim())) {
            v = alpha;
            goto leave;
        }
        if (!MORE_CAPTURES)
            node += PH_NO_CAPS - PH_CAPS;
        // make() is much faster if it knows that there is no check.
        if (move_count == NO_MOVES && checked())
            node |= F_CHECK;
        ph = make(node);
        if (!ph)
            goto next;
        move_count = NO_MOVES + 1;
        if (ph == 1)
            goto descend;
        goto count_leaf;
    }
    if (node & PH_QUIET) // or PH_LATE
        goto quiet_again;
    ph = node & PH_MASK;
    if (ph == PH_FIRST) {
        node |= PH_CAPS;
        mv_from = killer_from[0];
        mv_to = killer_to[0];
        if (mv_from == NONE)
            goto next;
        if (gen(G_MATCH))
            goto play;
        mv_from = NONE;
        goto next;
    }
    if (ph == PH_CAPS) {
        if (ply == 0 && move_count == NO_MOVES + 1 &&
            mv_from == killer_from[0] && mv_to == killer_to[0])
            mv_from = NONE;
    caps_again:
        if (gen(G_CAPS)) {
            // Saves a scan of the board that would find nothing.
            if (!MORE_CAPTURES)
                node += PH_NO_CAPS - PH_CAPS;
            if (ply || mv_from != killer_from[0] || mv_to != killer_to[0])
                goto play;
            if (!(node & PH_NO_CAPS))
                goto caps_again;
        }
        ph = PH_NO_CAPS;
    }
    if (ph == PH_NO_CAPS) {
        node = (node & U(~PH_MASK)) | PH_KILLER;
        if (ply) {
            if (depth_left <= 2 && !(node & F_CHECK) &&
                score + (depth_left == 1 ? FUTILITY_1 : FUTILITY_2) <= alpha) {
                if (move_count == NO_MOVES)
                    move_count++; // skipped moves are not a stalemate
                goto done;
            }
            mv_from = killer_from[ply];
            if (mv_from != NONE) {
                mv_to = killer_to[ply];
                if ((bd[mv_from] & side) && !bd[mv_to] && gen(G_MATCH))
                    goto play;
            }
        }
    }
    node = (node & U(~PH_MASK)) | PH_QUIET;
    mv_from = NONE;
quiet_again:
    ph = G_BETTER;
    if (node & (PH_LATE & ~PH_QUIET))
        ph = G_WORSE;
    if (!gen(ph)) {
        if (ph == G_WORSE)
            goto done;
        // Skipping these at depth 1 wins more games than searching them. At
        // depth 2 too, if the position is not already better than alpha.
        if ((depth_left == 1 || (depth_left == 2 && score <= alpha)) &&
            move_count != NO_MOVES && ply && !(node & F_CHECK))
            goto done;
        node |= PH_LATE;
        mv_from = NONE;
        goto quiet_again;
    }
    if (mv_from == killer_from[ply] && mv_to == killer_to[ply])
        goto quiet_again;

play:
    ph = node;
    // The next node will be a leaf: see F_REDUCED.
    if (depth_left == 2 && (node & PH_QUIET) && move_count >= NO_MOVES + 2 &&
        !(node & F_CHECK))
        ph = 1;
    ph = make(ph);
    if (!ph)
        goto look_at_time; // there can be many illegal moves in a row
    if (move_count != NO_MOVES + 3)
        move_count++;
    if (ph != 1) {
    count_leaf:
        COUNT_NODE();
    look_at_time:
        if (time_up() && best_from != NONE)
            goto pop_all;
        goto next;
    }
    depth_left--;
    if (depth_left && move_count != NO_MOVES + 1) {
        st_captured[ply] |= F_NULL_WINDOW;
        if (move_count == NO_MOVES + 3 && (node & PH_QUIET) &&
            !(node & F_CHECK)) {
            st_captured[ply] |= F_REDUCED;
            depth_left--;
        }
        v = ~alpha; // -(alpha + 1)
        goto push;
    }

descend:
    v = beta;
    v = -v;
push: // searches the position on the board from v to -alpha
    if (ply == MAXPLY - 1) {
        v = -score;
        goto back;
    }
    COUNT_NODE();
    if (time_up() && best_from != NONE) {
        // Goes back to the root position.
        for (;;) {
            if ((node & PH_MASK) == PH_NULL)
                undo_null();
            else
                unmake();
        pop_all:
            if (ply == 0)
                return 1;
            ply--;
            node = st_node[ply];
        }
    }
    if (ply == 0 && repeated()) {
        v = 0;
        goto back;
    }
    if (!depth_left) {
        // Most nodes end here: the static score is enough. It is far from the
        // limits of an int16_t, so the sum does not overflow.
        if (score + alpha >= 0)
            goto fail_low;
        if (ply == MAXPLY - 2) {
            v = -score;
            goto back;
        }
    }
    st_node[ply] = node;
    st_move_count[ply] = move_count;
    ply++;
    st_alpha[ply] = alpha;
    beta = alpha;
    beta = -beta; // in two steps, XC8 does not use a temporary
    alpha = v;
    node = depth_left;
    if (depth_left)
        goto enter;
    if (score > alpha)
        alpha = score;
    node = PH_CAPS;
    move_count = NO_MOVES;
    mv_from = NONE;
    goto quiescence;

done:
    if (move_count != NO_MOVES)
        v = alpha;
    else
        v = (node & F_CHECK) ? -MATE + ply : 0;

leave: // v is the score for the side to move at this node
    if (ply == 0)
        return 0;
    alpha = st_alpha[ply];
    ply--;
    v = -v;
    beta = st_alpha[ply];
    beta = -beta;
    node = st_node[ply];
    move_count = st_move_count[ply];

back: // v is the score of the last move
    if (v <= alpha) {
    fail_low:
        if ((node & PH_MASK) == PH_NULL) {
            undo_null();
            goto after_null;
        }
        unmake();
        goto next;
    }
    if ((node & PH_MASK) == PH_NULL) {
        undo_null();
        if (v >= beta) {
            v = beta;
            goto leave;
        }
    after_null:
        node = (node & U(~PH_MASK)) | PH_CAPS;
        mv_from = NONE;
        goto next;
    }
    ph = st_captured[ply];
    if ((ph & F_NULL_WINDOW) && ((ph & F_REDUCED) || v < beta)) {
        st_captured[ply] = ph & U(~(F_NULL_WINDOW | F_REDUCED));
        depth_left = (node & DEPTH_MASK) - 1;
        goto descend;
    }
    unmake();
    alpha = v;
    if (ply == 0) {
        best_from = mv_from;
        best_to = mv_to;
    }
    if (alpha >= beta) {
        if ((node & PH_MASK) >= PH_KILLER) {
            killer_from[ply] = mv_from;
            killer_to[ply] = mv_to;
        }
        v = beta;
        goto leave;
    }
    goto next;
}

static void set_king(uint8_t sq, uint8_t pc) {
    if (pc == (WHITE | KING))
        king_w = sq;
    if (pc == (BLACK | KING))
        king_b = sq;
}

// The values depend on 'endgame', which is only updated here, so the score must
// be recomputed.
static void refresh(void) {
    uint8_t sq, pc, t, heavy = 0;

    for (sq = 0; sq != SQ_END; sq++) {
        pc = bd[sq];
        set_king(sq, pc);
        t = pc & 7;
        if (t == QUEEN)
            heavy += 4;
        else if (t == ROOK)
            heavy += 2;
        else if (t == KNIGHT || t == BISHOP)
            heavy++;
    }
    endgame = (heavy <= 8);
    score = 0;
    for (sq = 0; sq != SQ_END; sq++) {
        pc = bd[sq];
        if (!(pc & 7))
            continue;
        if (pc & side)
            score += value(pc, sq);
        else
            score -= value(pc, sq);
    }
    ply = 0;
}

static const uint8_t BACK_RANK[8] = {
    ROOK, KNIGHT, BISHOP, QUEEN, KING, BISHOP, KNIGHT, ROOK};

void game_init(void) {
    uint8_t i;
    for (i = 0; i != SQ_END; i++)
        bd[i] = 0;
    for (i = 8; i < SQ_END; i += 10) {
        bd[i] = OFF;
        bd[i + 1] = OFF;
    }
#ifdef __XC8
    init_border();
#endif
    for (i = 0; i != 8; i++) {
        bd[i] = BLACK | BACK_RANK[i];
        bd[SQ(1, 0) + i] = BLACK | PAWN;
        bd[SQ(6, 0) + i] = WHITE | PAWN;
        bd[SQ(7, 0) + i] = WHITE | BACK_RANK[i];
    }
    side = WHITE;
    book_pos = 0;
    ec = CR_WK | CR_WQ | CR_BK | CR_BQ;
    for (i = 0; i != HISTORY; i++)
        hist[i] = 0;
    refresh();
}

// The opening book is a tree in preorder, with one byte per move: the replies
// to a move come right after it, and then the alternatives to that move. A move
// is stored as its number in the order of the generator, captures first, so
// book.h must be rebuilt if that order changes.
#define BOOK_MOVE 0x3F
#define BOOK_LEAF 0x40 // the line ends here
#define BOOK_LAST 0x80 // no more alternatives to this move
#ifdef NO_BOOK
static const uint8_t BOOK[NONE];
#else
#include "book.h"
#endif
uint8_t book_pos;

// Leaves in mv_from and mv_to the move of a book entry.
static void book_move(uint8_t entry) {
    uint8_t mode, n = BOOK[entry] & BOOK_MOVE;
    for (mode = G_CAPS; mode <= G_QUIET; mode++) {
        mv_from = NONE;
        while (gen(mode))
            if (!n--)
                return;
    }
}

// Returns the next alternative to a book entry that is not BOOK_LAST. It skips
// the replies in between; 'lists' counts the lists of moves still open.
static uint8_t book_next(uint8_t entry) {
    uint8_t b = BOOK[entry], lists = 0;
    for (;;) {
        if (!(b & BOOK_LEAF))
            lists++;
        entry++;
        if (!lists)
            return entry;
        b = BOOK[entry];
        if (b & BOOK_LAST)
            lists--;
    }
}

// Returns the book position after mv_from-mv_to, or NONE if the book ends
// there.
static uint8_t book_follow(void) {
    uint8_t entry = book_pos, from = mv_from, to = mv_to, next = NONE;

    while (entry != NONE) {
        book_move(entry);
        if (mv_from == from && mv_to == to) {
            if (!(BOOK[entry] & BOOK_LEAF))
                next = entry + 1;
            break;
        }
        if (BOOK[entry] & BOOK_LAST)
            break;
        entry = book_next(entry);
    }
    mv_from = from;
    mv_to = to;
    return next;
}

uint8_t try_move(void) {
    uint8_t next;

    if (!(bd[mv_from] & side) || !gen(G_MATCH))
        return 0;
    next = book_follow();
    ply = 0;
    if (!make(F_CHECK))
        return 0;
    book_pos = next;
    hash_board();
    hist[hist_pos] = board_hash;
    hist_pos = (hist_pos + 1) & (HISTORY - 1);
    return 1;
}

uint8_t game_state(void) {
    uint8_t mode, chk;

    ply = 0;
    chk = checked();
    for (mode = G_CAPS; mode <= G_QUIET; mode++) {
        mv_from = NONE;
        while (gen(mode)) {
            if (make(F_CHECK)) {
                unmake();
                return chk ? ST_CHECK : ST_PLAY;
            }
        }
    }
    return chk ? ST_MATE : ST_DRAW;
}

// Easy, normal and hard. Depth 1 does not see a stalemate, and gives one away
// in many won games.
const uint8_t LEVEL_TICKS[LEVELS] = {10, 29, TOP_TICKS};
static const uint8_t LEVEL_DEPTH[LEVELS] = {2, 4, 15};
__persistent uint8_t level;

uint8_t think_mode;
static uint8_t think_depth; // the depth that comes next

void think(void) {
    uint8_t d, i, max = LEVEL_DEPTH[level - 1];
    int16_t low;

    if (book_pos != NONE) {
        // openings.txt explains this choice to its editors: keep it in sync.
        i = book_pos;
        for (d = random_byte() & 3; d; d--)
            i = (BOOK[i] & BOOK_LAST) ? book_pos : book_next(i);
        book_move(i);
        return;
    }
    refresh();
    // At depth 1 there is nothing to go on with.
    if (!(think_mode & TM_RESUME) || think_depth == 1) {
        for (i = 0; i != MAXPLY; i++)
            killer_from[i] = NONE;
        // With any other value, search() can stop at once. There is never a
        // piece on cell 8, so the caller knows that it is not a move.
        best_from = (think_mode & TM_PLAYER) ? 8 : NONE;
        think_depth = 1;
    }
    low = -INF;
    beta = INF;
    while (think_depth <= max) {
        alpha = low;
        if (search(think_depth))
            break;
        killer_from[0] = best_from;
        killer_to[0] = best_to;
        if (alpha <= low || alpha >= beta) {
            // The score is out of the window: again, with the whole range.
            low = -INF;
            beta = INF;
            continue;
        }
#if !defined(__XC8) || defined(STATS)
        last_depth = think_depth;
#endif
        think_depth++;
        // The score changes little from one depth to the next, and the search
        // is faster if it only looks for scores near the last one.
        if (think_depth >= 4) {
            low = alpha - WINDOW;
            beta = alpha + WINDOW;
        }
    }
    mv_from = best_from;
    mv_to = best_to;
    think_mode = 0;
}
