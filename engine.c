// Chess engine for 368 bytes of RAM and a hardware stack of 8 levels.
//
// There is no room for move lists or recursion. The generator finds the move
// that follows the last one tried, and search() is a loop over a stack of small
// arrays indexed by ply.

#include "engine.h"
#include "tables.h"

// gen.S uses these variables at these addresses: bank 3, and common RAM for
// 'endgame'.
#ifdef __XC8
#define AT(address) __at(address)
#else
#define AT(address)
#endif
uint8_t bd[BOARD_CELLS] AT(0x190);
uint8_t side AT(0x1E0);
uint8_t mv_from AT(0x1E1);
uint8_t mv_to AT(0x1E2);
// Bits 0-3: castling rights; bits 4-7: en passant file + 1.
uint8_t ec AT(0x1E3);
uint8_t king_w AT(0x1E4);
uint8_t king_b AT(0x1E5);
uint8_t endgame AT(0x7D);
static int16_t score; // for the side to move, in units of 5 centipawns

#define CR_WK 1
#define CR_WQ 2
#define CR_BK 4
#define CR_BQ 8

static uint8_t st_from[MAXPLY], st_to[MAXPLY], st_captured[MAXPLY],
    st_ec[MAXPLY];
static uint8_t st_node[MAXPLY], st_move_count[MAXPLY];
static int16_t st_score[MAXPLY], st_alpha[MAXPLY];

// Killer moves. At the root, the best move of the previous iteration.
static uint8_t killer_from[MAXPLY], killer_to[MAXPLY];

// st_captured holds the captured piece in bits 0-4 and these flags.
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

static uint8_t ply;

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
static const uint8_t PIECE_VALUE[7] = {0, 20, 64, 0, 66, 100, 190};

// Modes of gen(). Their bits mean 0 = quiet, 1 = match, 2 = better, 3 = worse;
// gen.S relies on them.
//   G_CAPS    next capture or promotion, from the most valuable victim down
//   G_QUIET   next quiet move
//   G_MATCH   whether mv_from-mv_to exists, ignoring checks
//   G_BETTER  next quiet move that raises the value of the piece's square
//   G_WORSE   next quiet move that does not raise it
#define G_CAPS 0
#define G_QUIET 1
#define G_MATCH 2
#define G_BETTER 5
#define G_WORSE 9

#define IS_LAST_RANK(sq) ((sq) < 8 || (sq) >= 70)

#ifdef __XC8
// The generator, attacked() and value() took most of the time when compiled
// from C, so the PIC uses the versions in gen.S. The C versions below run the
// engine on a PC; tests/gendiff.c checks that both do the same.
uint8_t asm_sq AT(0x1E6);
uint8_t asm_by AT(0x1E7);
uint8_t asm_work[8] AT(0x1E8);
extern uint8_t gen(uint8_t mode);
extern uint8_t attacked_asm(void);
extern uint8_t value_asm(uint8_t pc);
// The flag of the same name in gen.S.
#define MORE_CAPTURES (asm_work[4] & 0x20)
static uint8_t value(uint8_t pc, uint8_t sq) {
    asm_sq = sq;
    return value_asm(pc);
}
static uint8_t attacked(uint8_t sq, uint8_t by) {
    asm_sq = sq;
    asm_by = by;
    return attacked_asm();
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

static uint8_t g_mode, g_last_from, g_last_to, g_last_key, g_best_key, g_passed,
    g_from, g_captures;

#define MORE_CAPTURES (g_captures > 1)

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
    g_captures++;
    if (key > g_best_key) {
        g_best_key = key;
        mv_from = g_from;
        mv_to = to;
    }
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
    uint8_t mine = side;

    g_mode = mode;
    g_last_from = mv_from;
    g_last_to = mv_to;
    g_best_key = 0;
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
        if (!t)
            continue; // OFF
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
                if (q & mine)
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
                if (q & mine)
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
            uint8_t opp = mine ^ OFF;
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
    return g_best_key;
}
#endif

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
    uint8_t pc = bd[from];
    bd[from] = 0;
    bd[to] = pc;
    score -= value(pc, from);
    score += value(pc, to);
}

static void unmake(void);

// Plays mv_from-mv_to and passes the turn. If it leaves the king in check,
// undoes it and returns 0.
static uint8_t make(uint8_t in_check) {
    // The move comes from the generator, so both squares are on the board.
    // NOLINTNEXTLINE(clang-analyzer-security.ArrayBound)
    uint8_t pc = bd[mv_from], cap = bd[mv_to], k, full_test = 0;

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
        if (k == 2)
            move_piece(mv_to + 1, mv_to - 1);
        else if (k == U(-2))
            move_piece(mv_to - 2, mv_to + 1);
        full_test = 1;
    }

    k = (side == WHITE) ? king_w : king_b;
    side ^= OFF;
    score = -score;

    // Without a previous check, only a piece that leaves a line to its king can
    // expose it.
    if (!in_check && !full_test) {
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
    side ^= OFF;

    pc = bd[mv_to];
    if (cf & F_PROMOTION)
        pc -= QUEEN - PAWN;
    bd[mv_from] = pc;
    cf &= 0x1F;
    bd[mv_to] = cf;

    k = mv_to - mv_from;
    if ((pc & 7) == PAWN) {
        // En passant ends on rank 3 or 6, so the captured pawn is on the board.
        if (!cf && k != 10 && k != 20 && k != U(-10) && k != U(-20)) {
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

// Fingerprints of the last positions of the game. Without them the engine
// repeats moves in won positions. The search only looks at them after a root
// move, because fingerprint() is slow.
#define HISTORY 8
static uint16_t hist[HISTORY];
static uint8_t hist_pos;

static uint16_t fingerprint(void) {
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
    return h;
}

static uint8_t repeated(void) {
    uint16_t h = fingerprint();
    uint8_t i;
    for (i = 0; i != HISTORY; i++)
        if (hist[i] == h)
            return 1;
    return 0;
}

static int16_t alpha, beta;
static uint8_t node, move_count;
static uint8_t best_from, best_to, noise, jitter;
#if !defined(__XC8) || defined(STATS)
uint32_t nodes;
uint8_t last_depth;
#endif

static uint8_t in_check_now(void) {
    return attacked((side == WHITE) ? king_w : king_b, side ^ OFF);
}

// Margins in units of 5 centipawns.
#define REVERSE_FUTILITY_1 24
#define REVERSE_FUTILITY_2 48
#define FUTILITY 30
#define DELTA 30
#define EVEN_TRADE 4 // a bishop for a knight is not a losing capture

// One iteration of the alpha-beta search. Returns 1 if the time ran out; the
// best move found so far is still valid, because every iteration starts with
// the best move of the previous one.
static uint8_t search(uint8_t depth) {
    int16_t v;
    uint8_t depth_left, ph, stop = 0;

    ply = 0;
    node = depth;
    alpha = -INF;
    beta = INF;

enter:
#if !defined(__XC8) || defined(STATS)
    nodes++;
#endif
    // A tactical position can take all the time of a low level in the first
    // move, and think() must return one.
    if (!stop && best_from != NONE && time_up())
        stop = 1;
    if (stop) {
        v = 0;
        goto leave;
    }
    if (ply == 1 && repeated()) {
        v = 0;
        goto leave;
    }

    move_count = 0;
    mv_from = NONE;
    if (node == 0) { // quiescence
        if (score >= beta || ply == MAXPLY - 1) {
            v = score;
            goto leave;
        }
        if (score > alpha)
            alpha = score;
        node = PH_CAPS;
    } else {
        ph = in_check_now();
        if (ply == 0) {
            node |= PH_FIRST;
        } else {
            if (ph) {
                if (ply < MAXPLY - 4)
                    node++;
            } else {
                if (node <= 2 &&
                    score - (int16_t)(node == 1 ? REVERSE_FUTILITY_1
                                                : REVERSE_FUTILITY_2) >=
                        beta) {
                    v = beta;
                    goto leave;
                }
                if (node >= 3 && !endgame && score >= beta &&
                    (st_node[ply - 1] & PH_MASK) != PH_NULL) {
                    st_ec[ply] = ec; // null move
                    st_score[ply] = score;
                    ec &= 0x0F;
                    side ^= OFF;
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
    }

next:
    ph = node & PH_MASK;
    depth_left = node & DEPTH_MASK;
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
        if (move_count == 1 && ply == 0 && mv_from == killer_from[0] &&
            mv_to == killer_to[0])
            mv_from = NONE;
    caps_again:
        if (gen(G_CAPS)) {
            // Saves a scan of the board that would find nothing.
            if (!MORE_CAPTURES)
                node += PH_NO_CAPS - PH_CAPS;
            if (ply == 0) {
                if (mv_from == killer_from[0] && mv_to == killer_to[0])
                    goto skip_capture;
            } else if (depth_left == 0) {
                ph = bd[mv_to] & 7;
                if (!ph)
                    ph = PAWN;
                if ((bd[mv_from] & 7) == PAWN && IS_LAST_RANK(mv_to))
                    ph = QUEEN;
                // The victims that remain are worth the same or less, so none
                // can reach alpha.
                if (score + PIECE_VALUE[ph] + DELTA <= alpha)
                    goto done;
                // Skip a piece that takes a cheaper, defended one.
                if (PIECE_VALUE[bd[mv_from] & 7] >
                        PIECE_VALUE[ph] + EVEN_TRADE &&
                    attacked(mv_to, side ^ OFF))
                    goto skip_capture;
            }
            goto play;
        skip_capture:
            if ((node & PH_MASK) == PH_CAPS)
                goto caps_again;
        }
        ph = PH_NO_CAPS;
    }
    if (ph == PH_NO_CAPS) {
        if (depth_left == 0)
            goto done;
        node = (node & U(~PH_MASK)) | PH_KILLER;
        if (depth_left == 1 && !(node & F_CHECK) && ply &&
            score + FUTILITY <= alpha) {
            if (!move_count)
                move_count = 1; // skipped moves are not a stalemate
            goto done;
        }
        if (ply && killer_from[ply] != NONE) {
            mv_from = killer_from[ply];
            mv_to = killer_to[ply];
            if ((bd[mv_from] & side) && !bd[mv_to] && gen(G_MATCH))
                goto play;
        }
        goto next;
    }
    if (ph == PH_KILLER) {
        node = (node & U(~PH_MASK)) | PH_QUIET;
        mv_from = NONE;
    }
quiet_again:
    if (!gen((node & PH_MASK) == PH_QUIET ? G_BETTER : G_WORSE)) {
        if ((node & PH_MASK) == PH_LATE)
            goto done;
        // Skipping these at depth 1 wins more games than searching them.
        if (depth_left == 1 && move_count && ply && !(node & F_CHECK))
            goto done;
        node = (node & U(~PH_MASK)) | PH_LATE;
        mv_from = NONE;
        goto quiet_again;
    }
    if (mv_from == killer_from[ply] && mv_to == killer_to[ply])
        goto quiet_again;

play:
    if (!make(depth_left == 0 || (node & F_CHECK)))
        goto next;
    move_count++;
    ph = node & PH_MASK;
    if (depth_left)
        depth_left--;
    // Weak levels see each root move as up to 'noise' better. Lowering alpha
    // before the search is needed because a move that fails low returns a
    // bound, not its score.
    if (ply == 0) {
        jitter = random_byte() & noise;
        alpha -= jitter;
    }
    if (move_count != 1 && (node & DEPTH_MASK) > 1) {
        st_captured[ply] |= F_NULL_WINDOW;
        if (ph >= PH_QUIET && move_count >= 3 && !(node & F_CHECK)) {
            st_captured[ply] |= F_REDUCED;
            depth_left--;
        }
        v = -(alpha + 1);
    } else {
        v = -beta;
    }
    goto push;

descend:
    v = -beta;
push:
    st_alpha[ply] = alpha;
    st_node[ply] = node;
    st_move_count[ply] = move_count;
    beta = -alpha;
    alpha = v;
    node = depth_left;
    ply++;
    if (ply < MAXPLY)
        goto enter;
    v = score;
    goto leave;

done:
    if (!move_count && (node & DEPTH_MASK))
        v = (node & F_CHECK) ? -MATE + ply : 0;
    else
        v = alpha;

leave: // v is the score for the side to move at this node
    if (ply == 0)
        return stop;
    ply--;
    v = -v;
    alpha = st_alpha[ply];
    node = st_node[ply];
    move_count = st_move_count[ply];
    beta = ply ? -st_alpha[ply - 1] : INF;

    if ((node & PH_MASK) == PH_NULL) {
        ec = st_ec[ply];
        score = st_score[ply];
        side ^= OFF;
        if (stop)
            goto leave;
        if (v >= beta) {
            v = beta;
            goto leave;
        }
        node = (node & U(~PH_MASK)) | PH_CAPS;
        mv_from = NONE;
        goto next;
    }
    ph = st_captured[ply];
    if (!stop && (ph & F_NULL_WINDOW) && v > alpha &&
        ((ph & F_REDUCED) || v < beta)) {
        st_captured[ply] = ph & U(~(F_NULL_WINDOW | F_REDUCED));
        depth_left = (node & DEPTH_MASK) - 1;
        goto descend;
    }
    unmake();
    if (stop)
        goto leave;
    if (v > alpha) {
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
    }
    if (ply == 0)
        alpha += jitter;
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
    for (i = 0; i != BOARD_CELLS; i++)
        bd[i] = 0;
    for (i = 8; i < BOARD_CELLS; i += 10) {
        bd[i] = OFF;
        bd[i + 1] = OFF;
    }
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
    if (!make(1))
        return 0;
    book_pos = next;
    hist[hist_pos] = fingerprint();
    hist_pos = (hist_pos + 1) & (HISTORY - 1);
    return 1;
}

uint8_t game_state(void) {
    uint8_t mode, chk = in_check_now();

    ply = 0;
    for (mode = G_CAPS; mode <= G_QUIET; mode++) {
        mv_from = NONE;
        while (gen(mode)) {
            if (make(1)) {
                unmake();
                return chk ? ST_CHECK : ST_PLAY;
            }
        }
    }
    return chk ? ST_MATE : ST_DRAW;
}

const uint8_t LEVEL_TICKS[LEVELS] = {5, 5, 5, 10, 10, 14, 19, 29, 48, 95};
static const uint8_t LEVEL_DEPTH[LEVELS] = {1, 1, 1, 2, 2, 3, 3, 4, 5, 15};
// Masks for random_byte(): powers of two minus 1, to spread the noise evenly.
static const uint8_t LEVEL_NOISE[LEVELS] = {
    127, 63, 15, 31, 15, 31, 7, 15, 7, 0};
__persistent uint8_t level;

void think(void) {
    uint8_t d, i, max = LEVEL_DEPTH[level - 1];

    if (book_pos != NONE) {
        // openings.txt explains this choice to its editors: keep it in sync.
        i = book_pos;
        for (d = random_byte() & 3; d; d--)
            i = (BOOK[i] & BOOK_LAST) ? book_pos : book_next(i);
        book_move(i);
        return;
    }
    noise = LEVEL_NOISE[level - 1];
    refresh();
    for (i = 0; i != MAXPLY; i++)
        killer_from[i] = NONE;
    best_from = NONE;
    for (d = 1; d <= max; d++) {
        if (search(d))
            break;
#if !defined(__XC8) || defined(STATS)
        last_depth = d;
#endif
        killer_from[0] = best_from;
        killer_to[0] = best_to;
    }
    mv_from = best_from;
    mv_to = best_to;
}
