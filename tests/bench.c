// Searches the positions of a short game with a node limit. The PC prints the
// results; the PIC leaves them in 'out' and raises RB7. Both must be equal.
// Needs -DSTATS.
#include "../engine.h"
#ifdef __XC8
#include <xc.h>
#pragma config FOSC = HS, WDTE = OFF, PWRTE = ON, BOREN = OFF, LVP = OFF,      \
               CPD = OFF, WRT = OFF, CP = OFF
#endif
extern uint32_t nodes;
extern uint8_t last_depth;
#ifndef LIMIT
#define LIMIT 1500
#endif
uint8_t random_byte(void) { return 0; }
uint8_t time_up(void) { return nodes >= LIMIT; }

#define THINK 0xFE
#define END 0xFF
// Pairs of from and to squares.
static const uint8_t GAME[] = {
    THINK, 64,    44, THINK, 14,    34, 76,    55, THINK, 1,     22, 75,
    42,    THINK, 6,  25,    55,    36, THINK, 13, 33,    44,    33, THINK,
    25,    33,    36, 15,    THINK, 4,  15,    73, 55,    THINK, END};

#define N 8
volatile uint8_t out[N * 3];

// On the PIC this is main() itself: think() needs the same free levels of the
// hardware stack as in the game.
#ifdef __XC8
#define run main
#else
#define run bench
#endif
void run(void) {
    uint8_t i = 0, n = 0;
#ifdef __XC8
    TRISB = 0;
    PORTB = 0;
#endif
    level = LEVELS;
    game_init();
    book_pos = NONE;
    while (GAME[i] != END) {
        if (GAME[i] == THINK) {
            i++;
            nodes = 0;
            think();
            out[n++] = mv_from;
            out[n++] = mv_to;
            out[n++] = last_depth;
            continue;
        }
        mv_from = GAME[i++];
        mv_to = GAME[i++];
        try_move();
    }
#ifdef __XC8
    PORTB = 0x80;
    while (1) {
    }
#endif
}

#ifndef __XC8
#include <stdio.h>
int main(void) {
    bench();
    for (int i = 0; i < N * 3; i++)
        printf("%02x", out[i]);
    printf("\n");
    return 0;
}
#endif
