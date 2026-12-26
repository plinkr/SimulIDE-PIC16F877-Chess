// Chess against a PIC16F877 at 20 MHz.
//
// Wiring:
//   ILI9341: RD4 CS, RD5 RST, RD6 DC, RC3 CK, RC5 DI
//   Buttons to ground, with the internal pull-ups: RB0 up, RB1 down, RB2 left,
//   RB3 right, RB4 OK, RB5 level, RB6 swap sides, RB7 start. A diagonal
//   button connects the pins of its two directions to ground.
//
//   Serial port, 9600 8N1: RC7 RX, RC6 TX

#include <xc.h>
#include <stdint.h>
#include "engine.h"
#include "pieces.h"

#define _XTAL_FREQ 20000000UL
#pragma config FOSC = HS
#pragma config WDTE = OFF
#pragma config PWRTE = ON
#pragma config BOREN = OFF
#pragma config LVP = OFF
#pragma config CPD = OFF
#pragma config WRT = OFF
#pragma config CP = OFF

#define LCD_CS PORTDbits.RD4
#define LCD_RST PORTDbits.RD5
#define LCD_DC PORTDbits.RD6
#define LCD_CK PORTCbits.RC3
#define LCD_DI PORTCbits.RC5

// SimulIDE builds without upstream commit 8d3e498 mirror the ILI9341 and need
// 0x08.
#define LCD_ORIENTATION 0x48

#define ILI_SLEEP_OUT 0x11
#define ILI_DISPLAY_ON 0x29
#define ILI_COLUMN_RANGE 0x2A
#define ILI_PAGE_RANGE 0x2B
#define ILI_MEMORY_WRITE 0x2C
#define ILI_MADCTL 0x36
#define ILI_PIXEL_FORMAT 0x3A
#define ILI_RGB565 0x55

#define LCD_W 240
#define LCD_H 320
#define BOARD_X 12
#define BOARD_Y 40
#define BOARD_PX (8 * SQ_SIZE)

// RGB565
#define C_LIGHT_SQUARE 0xF6D6
#define C_DARK_SQUARE 0xB44C
#define C_BACKGROUND 0x2945
#define C_TEXT 0xE71C
#define C_WHITE 0xFFFF
#define C_BLACK 0x0000
#define C_GRAY 0x6B4D
#define C_SELECTED 0x8E6B
#define C_LAST_MOVE 0xE68A
#define C_CURSOR 0x041F

static uint8_t pal_hi[4] __at(0xEC), pal_lo[4];

// SPI mode 0 in software. The MSSP peripheral uses the same pins and is faster
// on a real chip, but SimulIDE 2.1.0-RC1 clocks it 16 times too slowly and
// inverts CKE.
#define SEND_BIT(n)                                                            \
    LCD_DI = 0;                                                                \
    if (b & (1 << (n)))                                                        \
        LCD_DI = 1;                                                            \
    LCD_CK = 1;                                                                \
    LCD_CK = 0

static void spi_write(uint8_t b) {
    SEND_BIT(7);
    SEND_BIT(6);
    SEND_BIT(5);
    SEND_BIT(4);
    SEND_BIT(3);
    SEND_BIT(2);
    SEND_BIT(1);
    SEND_BIT(0);
}

static void lcd_cmd(uint8_t c) {
    LCD_DC = 0;
    spi_write(c);
    LCD_DC = 1;
}

static void lcd_range(uint8_t cmd, uint16_t from, uint16_t to) {
    lcd_cmd(cmd);
    spi_write((uint8_t)(from >> 8));
    spi_write((uint8_t)from);
    spi_write((uint8_t)(to >> 8));
    spi_write((uint8_t)to);
}

// The pixels sent after this call fill the window row by row.
static void lcd_window(uint8_t x, uint16_t y, uint8_t w, uint8_t h) {
    lcd_range(ILI_COLUMN_RANGE, x, (uint16_t)x + w - 1);
    lcd_range(ILI_PAGE_RANGE, y, y + h - 1);
    lcd_cmd(ILI_MEMORY_WRITE);
}

static void lcd_init(void) {
    PORTC = 0x00;
    PORTD = 0x10; // CS high, RST low
    TRISD = 0x8F; // RD4, RD5 and RD6 are outputs
    // RC3 and RC5 are outputs; the USART needs RC6 and RC7 as inputs.
    TRISC = 0xD7;
    __delay_ms(10);
    LCD_RST = 1;
    __delay_ms(120);

    LCD_CS = 0;
    lcd_cmd(ILI_SLEEP_OUT);
    __delay_ms(120);
    lcd_cmd(ILI_PIXEL_FORMAT);
    spi_write(ILI_RGB565);
    lcd_cmd(ILI_MADCTL);
    spi_write(LCD_ORIENTATION);
    lcd_cmd(ILI_DISPLAY_ON);
}

static void fill_rect(
    uint8_t x, uint16_t y, uint8_t w, uint8_t h, uint16_t color) {
    uint8_t hi = (uint8_t)(color >> 8), lo = (uint8_t)color;
    lcd_window(x, y, w, h);
    while (h--) {
        uint8_t n = w;
        while (n--) {
            spi_write(hi);
            spi_write(lo);
        }
    }
}

static void set_pal(uint8_t i, uint16_t color) {
    pal_hi[i] = (uint8_t)(color >> 8);
    pal_lo[i] = (uint8_t)color;
}

static uint8_t cursor, selected, last_from, last_to;
static __persistent uint8_t human; // the player's color

// The same square seen from the other side of the board.
#define ROTATED(sq) (77 - (sq))

static const uint8_t SPRITE_OF[7] = {[PAWN] = 0, [KNIGHT] = 1, [BISHOP] = 2,
                                     [ROOK] = 3, [QUEEN] = 4,  [KING] = 5};
#define BLACK_SPRITES 6

// Decoder of the 4-bit runs written by gen_pieces.py.
static const uint8_t* run_src;
static uint8_t run_byte, run_left, run_color, run_half;

static uint8_t next_pixel(void) {
    if (!run_left) {
        uint8_t n;
        if (run_half ^= 1) {
            run_byte = *run_src++;
            n = run_byte >> 4;
        } else
            n = run_byte & 0x0F;
        run_left = RUNS[n & 3];
        run_color = n >> 2;
    }
    run_left--;
    return run_color;
}

static void pixel(uint8_t c) {
    spi_write(pal_hi[c]);
    spi_write(pal_lo[c]);
}

static void draw_sprite(uint8_t n) {
    uint8_t row, i, c, half[SQ_SIZE / 2];
    // The other pieces are symmetric, so only their left half is stored.
    uint8_t knight = (n == 1 || n == BLACK_SPRITES + 1);

    run_src = &SPRITES[SPRITE_START[n]];
    run_left = run_half = 0;
    for (row = 0; row != SQ_SIZE; row++) {
        if (row < SPRITE_FIRST_ROW || row > SPRITE_LAST_ROW) {
            for (i = SQ_SIZE; i; i--)
                pixel(0);
        } else if (knight) {
            for (i = 0; i != SQ_SIZE; i++) {
                c = 0;
                if ((uint8_t)(i - KNIGHT_COL) < KNIGHT_W)
                    c = next_pixel();
                pixel(c);
            }
        } else {
            for (i = 0; i != SQ_SIZE / 2; i++) {
                c = next_pixel();
                half[i] = c;
                pixel(c);
            }
            while (i)
                pixel(half[--i]);
        }
    }
}

static void draw_square(uint8_t sq) {
    uint8_t x = BOARD_X, pc = bd[sq], n = sq, dark = 0;
    uint16_t y = BOARD_Y, back;

    if (human == BLACK)
        n = ROTATED(sq);
    while (n >= 10) {
        n -= 10;
        y += SQ_SIZE;
        dark ^= 1;
    }
    dark ^= n;
    while (n) {
        n--;
        x += SQ_SIZE;
    }

    back = (dark & 1) ? C_DARK_SQUARE : C_LIGHT_SQUARE;
    if (sq == last_from || sq == last_to)
        back = C_LAST_MOVE;
    if (sq == selected)
        back = C_SELECTED;

    if (!pc) {
        fill_rect(x, y, SQ_SIZE, SQ_SIZE, back);
    } else {
        n = SPRITE_OF[pc & 7];
        if (pc & BLACK)
            n += BLACK_SPRITES;
        set_pal(0, back);
        lcd_window(x, y, SQ_SIZE, SQ_SIZE);
        draw_sprite(n);
    }
    if (sq == cursor) {
        fill_rect(x, y, SQ_SIZE, 2, C_CURSOR);
        fill_rect(x, y + SQ_SIZE - 2, SQ_SIZE, 2, C_CURSOR);
        fill_rect(x, y, 2, SQ_SIZE, C_CURSOR);
        fill_rect(x + SQ_SIZE - 2, y, 2, SQ_SIZE, C_CURSOR);
    }
}

// Characters that are not in LETTERS are drawn blank.
static void draw_char(char ch, uint8_t x, uint16_t y, uint8_t zoom) {
    static const char letters[] = LETTERS;
    uint8_t r, k, z, zy, bits, glyph, blank, hi, lo, addr = 0;

    if (ch == '0')
        ch = 'O';
    for (k = 0; letters[k] && letters[k] != ch; k++)
        addr += 7;
    blank = !letters[k];
    lcd_window(x, y, 8 * zoom, 8 * zoom);
    for (r = 0; r != 8; r++) {
        glyph = 0;
        if (!blank && r != 7)
            glyph = GLYPHS[addr];
        addr++;
        for (zy = zoom; zy; zy--) {
            bits = glyph;
            for (k = 8; k; k--) {
                hi = C_BACKGROUND >> 8;
                lo = C_BACKGROUND & 0xFF;
                if (bits & 0x80) {
                    hi = C_TEXT >> 8;
                    lo = C_TEXT & 0xFF;
                }
                for (z = zoom; z; z--) {
                    spi_write(hi);
                    spi_write(lo);
                }
                bits <<= 1;
            }
        }
    }
}

static void draw_board(void) {
    uint8_t i, sq, x = BOARD_X + 10;
    uint16_t y = BOARD_Y + 10;

    for (i = 0; i != 8; i++) {
        uint8_t rank = '8' - i, file = 'a' + i;
        if (human == BLACK) {
            rank = '1' + i;
            file = 'h' - i;
        }
        draw_char(rank, 2, y, 1);
        draw_char(file, x, BOARD_Y + BOARD_PX + 4, 1);
        y += SQ_SIZE;
        x += SQ_SIZE;
    }
    for (sq = 0; sq != SQ_END; sq++)
        if (bd[sq] != OFF)
            draw_square(sq);
}

#define MESSAGE_CHARS 14
static uint8_t text_x;

// Messages also go out through the serial port. Drawing a character takes
// longer than sending it, so TXREG is always free here.
static void put(char c) {
    TXREG = c;
    draw_char(c, text_x, 12, 2);
    text_x += 16;
}

static void text(const char* s) {
    while (*s)
        put(*s++);
}

static void put_square(uint8_t sq) {
    uint8_t row = '8';
    while (sq >= 10) {
        sq -= 10;
        row--;
    }
    put('a' + sq);
    put(row);
}

static void text_start(void) { text_x = 8; }

static void text_end(void) {
    TXREG = '\r';
    while (text_x < 8 + 16 * MESSAGE_CHARS) {
        draw_char(' ', text_x, 12, 2);
        text_x += 16;
    }
    // If nothing was drawn, the '\r' is still being sent, but TXREG is free.
    TXREG = '\n';
    // The next message can start right now, and it would overwrite the '\n'.
    while (!PIR1bits.TXIF)
        ;
}

static void message(const char* s) {
    text_start();
    text(s);
    text_end();
}

// Buttons as they are read from PORTB, except K_MOVE.
#define K_UP 0x01
#define K_DOWN 0x02
#define K_LEFT 0x04
#define K_RIGHT 0x08
#define K_OK 0x10
#define K_LEVEL 0x20
#define K_SWAP 0x40
#define K_START 0x80
#define K_MOVE 0xFF // a move from the serial port, in rx_from and rx_to

#define DEBOUNCE_MS 15

static uint8_t rx_from, rx_to;

static void serial_reset(void) {
    // Characters that arrive while the engine thinks overrun the receiver,
    // which then stays blocked until CREN is toggled.
    RCSTA = 0x80;
    RCSTA = 0x90;
    rx_from = rx_to = NONE;
}

static uint8_t old_keys;

static uint8_t wait_key(void) {
    uint8_t k, pressed;
    for (;;) {
        k = (uint8_t)~PORTB;
        if (k != old_keys) {
            __delay_ms(DEBOUNCE_MS);
            // Only new presses count, so two directions pressed one after the
            // other add up to a single diagonal step.
            pressed = k & (uint8_t)~old_keys;
            old_keys = k;
            // All the buttons at once would read as K_MOVE.
            if (pressed && pressed != K_MOVE)
                return pressed;
        }
        // Characters that arrive too fast block the receiver.
        if (RCSTAbits.OERR)
            serial_reset();
        if (!PIR1bits.RCIF)
            continue;
        k = RCREG | 0x20; // lower case; digits do not change
        if (k == 'l')
            return K_LEVEL;
        if (k == 'x')
            return K_SWAP;
        if (k == 'p')
            return K_START;
        if (k == 'n')
            asm("ljmp 0");
        k -= 'a';
        if (k < 8) {
            rx_to = k;
            continue;
        }
        k = (uint8_t)('8' - 'a' - k); // rank 8 is row 0
        if (k < 8 && rx_to < 8) {
            while (k) {
                rx_to += 10;
                k--;
            }
            if (rx_from != NONE)
                return K_MOVE;
            rx_from = rx_to;
            rx_to = NONE;
        }
    }
}

static uint8_t ticks;

// While the player thinks, the engine searches the answer to the move that it
// expects, until a button or a character arrives.
static uint8_t expected_from, expected_to;
extern uint8_t st_from[], st_to[], st_captured[], st_ec[];
extern uint8_t make(uint8_t flags);
extern void unmake(void);
extern uint8_t book_pos;

uint8_t random_byte(void) { return TMR1L; }

uint8_t time_up(void) {
    if (PIR1bits.TMR1IF) { // every 104.9 ms
        PIR1bits.TMR1IF = 0;
        if (ticks)
            ticks--;
    }
    if ((think_mode & TM_PLAYER) && (PORTB != 0xFF || PIR1bits.RCIF))
        return 1;
    if (think_mode & TM_ENDLESS)
        return 0;
    return ticks == 0;
}

static void show_move(uint8_t from, uint8_t to) {
    uint8_t a = last_from, b = last_to, sq;

    last_from = from;
    last_to = to;
    if (a != NONE) {
        draw_square(a);
        draw_square(b);
    }
    // The whole origin rank, to cover castling and en passant.
    for (sq = 0; sq <= from; sq += 10)
        a = sq;
    for (sq = a; sq != (uint8_t)(a + 8); sq++)
        draw_square(sq);
    draw_square(to);
}

// Returns K_MOVE after a legal move, 0 after an illegal one, or K_LEVEL, K_SWAP
// or K_START. main() prints the messages: from here the calls would not fit in
// the 8-level hardware stack.
static uint8_t human_move(void) {
    uint8_t k, sq, old, step;

    for (;;) {
        k = wait_key();
        old = cursor;
        if (k == K_LEVEL || k == K_SWAP || k == K_START)
            return k;
        sq = selected;
        if (k == K_OK) {
            if (sq == NONE || (bd[old] & human)) {
                if (!(bd[old] & human))
                    continue;
                selected = (sq == old) ? NONE : old;
                if (sq != NONE)
                    draw_square(sq);
                draw_square(old);
                continue;
            }
            rx_from = sq;
            rx_to = old;
            k = K_MOVE;
        }
        if (k == K_MOVE) {
            selected = NONE;
            if (sq != NONE)
                draw_square(sq);
            mv_from = rx_from;
            mv_to = rx_to;
            if (!(bd[mv_from] & human) || !try_move())
                return 0;
            show_move(rx_from, rx_to);
            return k;
        }
        step = 0;
        if (k & K_UP)
            step -= 10;
        if (k & K_DOWN)
            step += 10;
        if (k & K_LEFT)
            step--;
        if (k & K_RIGHT)
            step++;
        if (human == BLACK)
            step = -step;
        sq = old + step;
        if (sq >= SQ_END || bd[sq] == OFF)
            continue;
        cursor = sq;
        draw_square(old);
        draw_square(sq);
    }
}

void main(void) {
    uint8_t i, sq, st, paused;

    OPTION_REGbits.nRBPU = 0;
    T1CON = 0x31; // 5 MHz / 8
    SPBRG = 129;  // 9600 baud
    TXSTA = 0x24;
    RCSTA = 0x90;
    // A new game keeps these two because startup does not clear them, so after
    // power-up they hold garbage. SimulIDE also clears them when MCLR goes low;
    // a real chip does not.
    if ((uint8_t)(level - 1) >= LEVELS)
        level = LEVELS;
    if (human != BLACK)
        human = WHITE;
    set_pal(1, C_GRAY);
    set_pal(2, C_WHITE);
    set_pal(3, C_BLACK);
    selected = last_from = last_to = NONE;
    cursor = SQ(6, 4);
    game_init();
    paused = (human == BLACK);

    lcd_init();
    // Only the frame: the squares cover the rest.
    fill_rect(0, 0, LCD_W, BOARD_Y, C_BACKGROUND);
    fill_rect(
        0, BOARD_Y + BOARD_PX, LCD_W, LCD_H - BOARD_Y - BOARD_PX, C_BACKGROUND);
    fill_rect(0, BOARD_Y, BOARD_X, BOARD_PX, C_BACKGROUND);
    fill_rect(BOARD_X + BOARD_PX, BOARD_Y, LCD_W - BOARD_X - BOARD_PX, BOARD_PX,
              C_BACKGROUND);
    draw_board();

    i = 0;
    for (;;) {
        st = game_state();
        // Every move goes out, even one that ends the game, so the serial log
        // has the whole game.
        if (i == K_MOVE) {
            text_start();
            if (side == human)
                text("PIC ");
            else
                text("YOU ");
            put_square(last_from);
            put_square(last_to);
            if (st == ST_CHECK)
                text(" CHECK");
            text_end();
        }
        if (st == ST_MATE) {
            if (side == human)
                message("MATE  YOU LOSE");
            else
                message("MATE PIC LOSES");
        }
        if (st == ST_DRAW)
            message("STALEMATE");
        if (st >= ST_MATE)
            break;

        if (side == human || paused) {
            if (paused)
                message("PRESS START");
            else if (i != K_MOVE)
                message("YOUR TURN");
            expected_from = NONE;
            serial_reset();
            while (PORTB != 0xFF) // the last button of the player
                ;
            old_keys = 0;
            if (level == LEVELS && !paused && book_pos == NONE) {
                think_mode = TM_PLAYER;
                ticks = 10;
                think();
                if (ticks == 0 && (bd[mv_from] & human)) {
                    expected_from = mv_from;
                    expected_to = mv_to;
                    make(0x80);
                    // The search uses the stack from its first entry.
                    rx_from = st_captured[0];
                    rx_to = st_ec[0];
                    think_mode = TM_PLAYER | TM_ENDLESS;
                    ticks = TOP_TICKS;
                    think();
                    st_from[0] = expected_from;
                    st_to[0] = expected_to;
                    st_captured[0] = rx_from;
                    st_ec[0] = rx_to;
                    unmake();
                    rx_from = rx_to = NONE;
                }
            }
            for (;;) {
                i = human_move();
                if (i == K_MOVE)
                    break;
                if (i == K_START) {
                    paused = 0;
                    break;
                }
                if (i == K_SWAP) {
                    // The engine waits for K_START, so the player can swap back
                    // or change the level.
                    human ^= COLORS;
                    paused = (side != human);
                    selected = NONE;
                    cursor = ROTATED(cursor);
                    draw_board();
                    break;
                }
                if (i == K_LEVEL) {
                    if (++level > LEVELS)
                        level = 1;
                    expected_from = NONE; // it was for the other level
                    text_start();
                    text("LEVEL ");
                    put(level + '0');
                    text_end();
                } else {
                    message("ILLEGAL");
                }
                serial_reset();
            }
        } else {
            message("THINKING");
            if (last_from == expected_from && last_to == expected_to)
                think_mode = TM_RESUME; // with the time that is left
            else
                ticks = LEVEL_TICKS[level - 1];
            think();
            i = mv_from;
            sq = mv_to;
            try_move();
            show_move(i, sq);
            i = K_MOVE;
        }
    }
    serial_reset();
    for (;;)
        wait_key(); // it restarts the program when it gets an 'n'
}
