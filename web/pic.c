// Emulator of the PIC16F877 for the web version: the core, the peripherals that
// the firmware uses and the ILI9341 display. The core is a rewrite of
// tests/pic14emu.c, and both must behave the same.
//
// Timer 1 and the serial port are fixed at the settings of main.c: 5 MHz / 8
// and 9600 baud. Unlike on the chip, received characters are never lost.
#include <stdint.h>

#define EXPORT(name) __attribute__((export_name(#name))) name

#define PCL 0x02
#define STATUS 0x03
#define FSR 0x04
#define PORTB 0x06
#define PORTC 0x07
#define PORTD 0x08
#define PCLATH 0x0A
#define PIR1 0x0C
#define TMR1L 0x0E
#define TMR1H 0x0F
#define TXREG 0x19
#define RCREG 0x1A
#define TRISB 0x86

#define TMR1IF 0x01
#define TXIF 0x10
#define RCIF 0x20
#define CHAR_CYCLES 5200    // 10 bits at 9600 baud
#define TIMER_WRAP_SHIFT 19 // 16 bits that count every 8 cycles
// Between two reads of the buttons, wait_key() takes 15 cycles and the search
// more than 150.
#define WAIT_LOOP_CYCLES 50

enum { RUNNING, PLAYER_TURN, WAITING };

#define C 1
#define DC 2
#define Z 4

#define LCD_W 240
#define LCD_H 320
#define LCD_CK 0x08 // PORTC
#define LCD_DI 0x20
#define LCD_CS 0x10 // PORTD
#define LCD_DC 0x40
#define ILI_COLUMN_RANGE 0x2A
#define ILI_PAGE_RANGE 0x2B
#define ILI_MEMORY_WRITE 0x2C

static uint16_t rom[8192];

// The whole state of the PIC is here, so a copy of it is a saved game.
static struct {
    uint64_t cycles, timer_offset, timer_wraps, shift_end, buttons_read;
    uint16_t pc, stack[8];
    uint8_t sp, w, ram[512];
    uint8_t tx_waiting; // TXREG holds a character behind the one being sent
    uint8_t rx[64], rx_head, rx_tail;
    uint8_t lcd_shift, lcd_bits, lcd_cmd, lcd_args, lcd_high;
    uint16_t lcd_range[4]; // first and last column, first and last row
    uint16_t lcd_x, lcd_y, lcd[LCD_W * LCD_H];
} s;

static uint8_t tx[256];
static int tx_count, activity, lcd_changed;

#define ST s.ram[STATUS]

static void lcd_data(uint8_t b) {
    uint8_t n = s.lcd_args;
    if (s.lcd_cmd == ILI_COLUMN_RANGE || s.lcd_cmd == ILI_PAGE_RANGE) {
        if (n == 4)
            return;
        uint16_t* value =
            &s.lcd_range[(s.lcd_cmd == ILI_PAGE_RANGE ? 2 : 0) + (n >> 1)];
        *value = (uint16_t)(*value << 8 | b);
        s.lcd_args++;
    } else if (s.lcd_cmd == ILI_MEMORY_WRITE) {
        s.lcd_args ^= 1;
        if (!n) {
            s.lcd_high = b;
            return;
        }
        if (s.lcd_x < LCD_W && s.lcd_y < LCD_H)
            s.lcd[s.lcd_y * LCD_W + s.lcd_x] = (uint16_t)(s.lcd_high << 8 | b);
        lcd_changed = 1;
        if (s.lcd_x++ == s.lcd_range[1]) {
            s.lcd_x = s.lcd_range[0];
            if (s.lcd_y++ == s.lcd_range[3])
                s.lcd_y = s.lcd_range[2];
        }
    }
}

// The display takes a bit on each rising edge of the clock.
static void lcd_clock(uint8_t old, uint8_t portc) {
    if ((old & LCD_CK) || !(portc & LCD_CK) || (s.ram[PORTD] & LCD_CS))
        return;
    s.lcd_shift = (uint8_t)(s.lcd_shift << 1 | !!(portc & LCD_DI));
    if (++s.lcd_bits != 8)
        return;
    s.lcd_bits = 0;
    if (s.ram[PORTD] & LCD_DC) {
        lcd_data(s.lcd_shift);
        return;
    }
    s.lcd_cmd = s.lcd_shift;
    s.lcd_args = 0;
    if (s.lcd_cmd == ILI_MEMORY_WRITE) {
        s.lcd_x = s.lcd_range[0];
        s.lcd_y = s.lcd_range[2];
    }
}

static uint64_t timer(void) { return s.cycles - 1 + s.timer_offset; }

static void tx_update(void) {
    if (s.tx_waiting && s.cycles > s.shift_end) {
        s.tx_waiting = 0;
        s.shift_end += CHAR_CYCLES;
    }
}

static uint8_t read_register(int a) {
    switch (a) {
    case PCL:
        return (uint8_t)s.pc;
    case PORTB:
        // The firmware only reads the buttons in the turn of the player, while
        // it waits or thinks. No button is ever pressed.
        if (s.rx_head == s.rx_tail)
            activity = s.cycles - s.buttons_read < WAIT_LOOP_CYCLES
                           ? WAITING
                           : PLAYER_TURN;
        s.buttons_read = s.cycles;
        return 0xFF;
    case PIR1:
        tx_update();
        if (timer() >> TIMER_WRAP_SHIFT != s.timer_wraps) {
            s.timer_wraps = timer() >> TIMER_WRAP_SHIFT;
            s.ram[PIR1] |= TMR1IF;
        }
        return (uint8_t)((s.ram[PIR1] & ~(RCIF | TXIF)) |
                         (s.rx_head != s.rx_tail ? RCIF : 0) |
                         (s.tx_waiting ? 0 : TXIF));
    case TMR1L:
        return (uint8_t)(timer() >> 3);
    case TMR1H:
        return (uint8_t)(timer() >> 11);
    case RCREG:
        if (s.rx_head != s.rx_tail)
            s.ram[RCREG] = s.rx[s.rx_tail++ % sizeof s.rx];
        break;
    }
    return s.ram[a];
}

static void write_register(int a, uint8_t v) {
    uint8_t old = s.ram[a];
    s.ram[a] = v;
    switch (a) {
    case PCL:
        s.pc = (uint16_t)((s.ram[PCLATH] & 0x1F) << 8 | v);
        s.cycles++;
        break;
    case PORTC:
        lcd_clock(old, v);
        break;
    case TXREG:
        tx_update();
        if (s.cycles >= s.shift_end)
            s.shift_end = s.cycles + CHAR_CYCLES;
        else
            s.tx_waiting = 1;
        if (tx_count < (int)sizeof tx)
            tx[tx_count++] = v;
        break;
    }
}

// Address in ram[] of the operand of an instruction, or 0 for INDF through
// itself, which is not a register.
static int address(int f) {
    int a;
    if (f == 0) {
        a = s.ram[FSR] | (ST & 0x80 ? 0x100 : 0);
        // On the chip, 0xF0, 0x170 and 0x1F0 are mirrors of the common RAM.
        // Here they are other memory, like in SimulIDE and tests/pic14emu.c.
        if (a >= 0x80 && (a & 0x7F) >= 0x70)
            return a;
    } else
        a = f | (ST & 0x60) << 2;
    if ((a & 0x7F) >= 0x70)
        return a & 0x7F; // common RAM
    switch (a & 0x7F) {
    case 0:
    case PCL:
    case STATUS:
    case FSR:
    case PCLATH:
    case 0x0B: // INTCON
        return a & 0x7F;
    case 1: // TMR0, OPTION
    case PORTB:
        return a & 0xFF;
    }
    return a;
}

static uint8_t rd(int f) {
    int a = address(f);
    return a < 0x20 ? read_register(a) : s.ram[a];
}

static void wr(int f, uint8_t v) {
    int a = address(f);
    if (a >= 0x20)
        s.ram[a] = v;
    else if (a)
        write_register(a, v);
}

static void flag(int bit, int on) { ST = (uint8_t)(on ? ST | bit : ST & ~bit); }

static uint8_t zero(int v) {
    flag(Z, !(v & 0xFF));
    return (uint8_t)v;
}

static uint8_t add(uint8_t a, uint8_t b) {
    flag(C, a + b > 255);
    flag(DC, (a & 15) + (b & 15) > 15);
    return zero(a + b);
}

static uint8_t sub(uint8_t a, uint8_t b) {
    flag(C, a >= b);
    flag(DC, (a & 15) >= (b & 15));
    return zero(a - b);
}

static void skip(void) {
    s.pc++;
    s.cycles++;
}

static void pop(void) {
    s.pc = s.stack[--s.sp & 7];
    s.cycles++;
}

static void file_instruction(uint16_t op) {
    int f = op & 0x7F, to_file = op & 0x80, skips = 0;
    uint8_t v;

    switch (op >> 8) {
    case 0x0:
        if (to_file)
            wr(f, s.w);
        else if (op == 0x08 || op == 0x09) // RETURN, RETFIE
            pop();
        return;
    case 0x1: // CLRF, CLRW
        v = zero(0);
        break;
    case 0x2: // SUBWF
        v = sub(rd(f), s.w);
        break;
    case 0x3: // DECF
        v = zero(rd(f) - 1);
        break;
    case 0x4: // IORWF
        v = zero(rd(f) | s.w);
        break;
    case 0x5: // ANDWF
        v = zero(rd(f) & s.w);
        break;
    case 0x6: // XORWF
        v = zero(rd(f) ^ s.w);
        break;
    case 0x7: // ADDWF
        v = add(rd(f), s.w);
        break;
    case 0x8: // MOVF
        v = zero(rd(f));
        break;
    case 0x9: // COMF
        v = zero(~rd(f));
        break;
    case 0xA: // INCF
        v = zero(rd(f) + 1);
        break;
    case 0xB: // DECFSZ
        v = (uint8_t)(rd(f) - 1);
        skips = !v;
        break;
    case 0xC: { // RRF
        uint8_t old = rd(f);
        v = (uint8_t)(old >> 1 | (ST & C) << 7);
        flag(C, old & 0x01);
        break;
    }
    case 0xD: { // RLF
        uint8_t old = rd(f);
        v = (uint8_t)(old << 1 | (ST & C));
        flag(C, old & 0x80);
        break;
    }
    case 0xE: // SWAPF
        v = rd(f);
        v = (uint8_t)(v << 4 | v >> 4);
        break;
    default: // INCFSZ
        v = (uint8_t)(rd(f) + 1);
        skips = !v;
        break;
    }
    if (to_file)
        wr(f, v);
    else
        s.w = v;
    if (skips)
        skip();
}

static void bit_instruction(uint16_t op) {
    int f = op & 0x7F, bit = 1 << (op >> 7 & 7);
    uint8_t v = rd(f);

    switch (op >> 10 & 3) {
    case 0:
        wr(f, (uint8_t)(v & ~bit));
        break;
    case 1:
        wr(f, (uint8_t)(v | bit));
        break;
    case 2:
        if (!(v & bit))
            skip();
        break;
    case 3:
        if (v & bit)
            skip();
        break;
    }
}

static void literal_instruction(uint16_t op) {
    uint8_t k = (uint8_t)op;

    switch (op >> 8 & 15) {
    case 0x4:
    case 0x5:
    case 0x6:
    case 0x7: // RETLW
        pop();
        // fallthrough
    case 0x0:
    case 0x1:
    case 0x2:
    case 0x3: // MOVLW
        s.w = k;
        break;
    case 0x8:
        s.w = zero(s.w | k);
        break;
    case 0x9:
        s.w = zero(s.w & k);
        break;
    case 0xA:
        s.w = zero(s.w ^ k);
        break;
    case 0xC:
    case 0xD:
        s.w = sub(k, s.w);
        break;
    case 0xE:
    case 0xF:
        s.w = add(s.w, k);
        break;
    }
}

static void step(void) {
    uint16_t op = rom[s.pc & 0x1FFF];

    s.pc = (s.pc + 1) & 0x1FFF;
    s.cycles++;
    switch (op >> 12) {
    case 0:
        file_instruction(op);
        break;
    case 1:
        bit_instruction(op);
        break;
    case 2: // CALL, GOTO
        if (!(op & 0x800))
            s.stack[s.sp++ & 7] = s.pc;
        s.pc = (uint16_t)((op & 0x7FF) | (s.ram[PCLATH] & 0x18) << 8);
        s.cycles++;
        break;
    case 3:
        literal_instruction(op);
        break;
    }
}

// Power-up. The firmware takes its random numbers from timer 1, so a different
// timer_offset gives different openings.
void EXPORT(reset)(uint32_t timer_offset) {
    __builtin_memset(&s, 0, sizeof s);
    ST = 0x18;
    s.ram[TRISB] = 0xFF;
    s.timer_offset = timer_offset;
    s.timer_wraps = timer_offset >> TIMER_WRAP_SHIFT;
    lcd_changed = 1;
}

// Runs for that many cycles, or until the firmware looks for an answer of the
// player. Returns RUNNING, PLAYER_TURN if the firmware may go on thinking, or
// WAITING if it does nothing else.
int EXPORT(run)(uint32_t cycles) {
    uint64_t end = s.cycles + cycles;
    activity = RUNNING;
    while (s.cycles < end && activity == RUNNING)
        step();
    return activity;
}

// The PIC is stopped while it waits for the player, but its random numbers need
// a timer that goes on.
void EXPORT(advance_timer)(uint32_t cycles) { s.timer_offset += cycles; }

void EXPORT(receive)(int c) { s.rx[s.rx_head++ % sizeof s.rx] = (uint8_t)c; }

// Number of characters sent since the last call. They are in tx_buffer().
int EXPORT(take_tx)(void) {
    int n = tx_count;
    tx_count = 0;
    return n;
}

int EXPORT(take_lcd_changed)(void) {
    int changed = lcd_changed;
    lcd_changed = 0;
    return changed;
}

double EXPORT(cycles)(void) { return (double)s.cycles; }
uint16_t* EXPORT(rom_buffer)(void) { return rom; }
uint8_t* EXPORT(tx_buffer)(void) { return tx; }
uint16_t* EXPORT(lcd_buffer)(void) { return s.lcd; }
void* EXPORT(state_buffer)(void) { return &s; }
int EXPORT(state_size)(void) { return sizeof s; }
