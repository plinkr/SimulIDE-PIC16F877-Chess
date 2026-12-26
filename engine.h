#ifndef ENGINE_H
#define ENGINE_H
#include <stdint.h>
#ifndef __XC8
#define __persistent
#endif

// The board has 8 rows of 10 columns, so that a8 = 0 and h1 = 77. Columns 8 and
// 9 are not squares. They hold OFF, or any other value without a color that is
// not 0, so one read detects a move that leaves the board sideways.
#define SQ_END 78
#define SQ(row, col) ((uint8_t)((row) * 10 + (col)))
#define NONE 0xFF

// A piece is type | color. Sliding pieces have bit 2 set, and types are in
// capture order: a higher type is a more valuable victim.
#define PAWN 1
#define KNIGHT 2
#define KING 3
#define BISHOP 4
#define ROOK 5
#define QUEEN 6
#define WHITE 0x08
#define BLACK 0x10
#define COLORS 0x18
#define OFF 0x20

#define MAXPLY 12
#define INF 30000
#define MATE 29000

extern uint8_t bd[SQ_END];
extern uint8_t side; // the side to move, WHITE or BLACK
// The move that the functions below take or return.
extern uint8_t mv_from, mv_to;
// Position in the opening book. With NONE, think() always searches.
extern uint8_t book_pos;

enum { ST_PLAY, ST_CHECK, ST_MATE, ST_DRAW };

void game_init(void);

// Plays mv_from-mv_to and returns 1, or returns 0 if it is not legal. Pawns
// promote to a queen.
uint8_t try_move(void);

// State of the side to move. ST_DRAW is only stalemate. Overwrites mv_from and
// mv_to.
uint8_t game_state(void);

// Chooses a move for the side to move, from the opening book or by searching,
// and leaves it in mv_from and mv_to. There must be a legal move.
void think(void);
// What the next call to think() does. think() sets it to 0, a normal search.
extern uint8_t think_mode;
#define TM_PLAYER 1  // the turn of the player: it can stop before it has a move
#define TM_ENDLESS 2 // for time_up(): do not look at the clock
#define TM_RESUME 4  // go on with the last search, from the same position

#define LEVELS 6
extern __persistent uint8_t level; // 1 to LEVELS; startup does not clear it
extern const uint8_t LEVEL_TICKS[LEVELS]; // thinking time, in units of 0.1 s
#define TOP_TICKS 95                      // of the last level

// The program that uses the engine provides these two. The search calls
// time_up() at every node, once it has a move, and stops when it returns 1.
uint8_t time_up(void);
uint8_t random_byte(void);

#endif
