// The engine as a shared library for match.py, which compiles this file with
// the sources of each version, so it must also work with the older ones.
// match.py defines MATCH_HAS_BOOK for the versions that have an opening book.
#include <string.h>

#include "../engine.c"

static uint32_t node_limit, random_state;

uint8_t time_up(void) { return nodes >= node_limit; }

uint8_t random_byte(void) {
    random_state = random_state * 1103515245 + 12345;
    return (uint8_t)(random_state >> 16);
}

uint8_t match_levels(void) { return LEVELS; }

void match_new_game(uint8_t new_level, uint32_t seed) {
    level = new_level;
    random_state = seed;
    game_init();
}

void match_leave_book(void) {
#ifdef MATCH_HAS_BOOK
    book_pos = NONE;
#endif
}

void match_think(uint32_t limit) {
    nodes = 0;
    node_limit = limit;
    think();
}

// Plays a move and returns 0 if it is not legal. 'promotion' is the piece type
// that a pawn becomes, because try_move() always promotes to a queen.
uint8_t match_play(uint8_t from, uint8_t to, uint8_t promotion) {
    uint8_t is_pawn = (bd[from] & 7) == PAWN;
    mv_from = from;
    mv_to = to;
    if (!try_move())
        return 0;
    if (is_pawn && IS_LAST_RANK(to))
        bd[to] = (bd[to] & (WHITE | BLACK)) | promotion;
    return 1;
}

// Writes the legal moves as pairs of squares and returns how many there are.
uint8_t match_legal_moves(uint8_t* moves) {
    uint8_t n = 0;
    ply = 0;
    for (uint8_t mode = G_CAPS; mode <= G_QUIET; mode++) {
        mv_from = NONE;
        while (gen(mode))
            if (make(0xFF)) {
                unmake();
                moves[2 * n] = mv_from;
                moves[2 * n + 1] = mv_to;
                n++;
            }
    }
    return n;
}

// Score of a short search for the side to move, in units of 5 centipawns.
int match_score(uint8_t depth) {
    nodes = 0;
    node_limit = UINT32_MAX;
    refresh();
    memset(killer_from, NONE, sizeof killer_from);
    alpha = -INF;
    beta = INF;
    search(depth);
    return alpha;
}
