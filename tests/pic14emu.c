// Cycle-exact emulator of the PIC16F877 core, without peripherals.
//   gcc -O2 -w -o build/pic14emu tests/pic14emu.c
//   build/pic14emu firmware.hex firmware.sym [hex_address length]
// Runs until the firmware raises RB7. Prints the time spent in each function
// and the requested RAM. With LINES set in the environment, it also prints the
// most expensive addresses.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

static uint16_t rom[8192];
static uint8_t ram[512], w;
static uint16_t stack[8], pc;
static uint8_t sp;
static uint64_t cyc, prof[8192];
static int depth, maxdepth;

#define ST ram[3]
#define C 1
#define DC 2
#define Z 4

static int ea(int f) {
    int a;
    if ((f & 0x7F) == 0) {
        a = ram[4] | (ST & 0x80 ? 0x100 : 0);
        // On the chip, this is a mirror of the common RAM. In SimulIDE it is
        // other memory, and the firmware must work there too.
        if (a >= 0x80 && (a & 0x7F) >= 0x70)
            return a;
    } else
        a = (f & 0x7F) | (ST & 0x60) << 2;
    if ((a & 0x7F) >= 0x70)
        return a & 0x7F; // common RAM
    switch (a & 0x7F) {
    case 2:
    case 3:
    case 4:
    case 10:
    case 11:
        return a & 0x7F;
    }
    if ((a & 0x17F) == 1 || (a & 0x17F) == 6)
        return a & 0xFF; // TMR0, OPTION, PORTB, TRISB
    return a;
}
static uint8_t rd(int f) { return ram[ea(f)]; }
static void wr(int f, uint8_t v) {
    int a = ea(f);
    if (!(f & 0x7F) && ram[4] == 0)
        return;
    ram[a] = v;
    if (a == 2) {
        pc = (ram[10] & 0x1F) << 8 | v;
        cyc++;
    }
}
static void flag(int bit, int on) {
    if (on)
        ST |= bit;
    else
        ST &= ~bit;
}
static uint8_t add(uint8_t a, uint8_t b) {
    int r = a + b;
    flag(C, r > 255);
    flag(DC, (a & 15) + (b & 15) > 15);
    flag(Z, !(r & 255));
    return r;
}
static uint8_t sub(uint8_t a, uint8_t b) {
    flag(C, a >= b);
    flag(DC, (a & 15) >= (b & 15));
    flag(Z, a == b);
    return a - b;
}
static void push(void) {
    stack[sp++ & 7] = pc;
    if (++depth > maxdepth)
        maxdepth = depth;
    if (depth > 8) {
        printf("STACK OVERFLOW at %04X\n", pc);
        exit(1);
    }
}
static void pop(void) {
    pc = stack[--sp & 7];
    depth--;
    cyc++;
}

static void step(void) {
    uint16_t at = pc & 0x1FFF, op = rom[at];
    uint64_t c0 = cyc;
    int f = op & 0x7F, d = op & 0x80, k = op & 0xFF, b;
    uint8_t v, x;

    pc = (pc + 1) & 0x1FFF;
    ram[2] = pc;
    cyc++;
#define OUT(e)                                                                 \
    do {                                                                       \
        x = (e);                                                               \
        if (d)                                                                 \
            wr(f, x);                                                          \
        else                                                                   \
            w = x;                                                             \
    } while (0)
    switch (op >> 12) {
    case 0:
        switch ((op >> 8) & 15) {
        case 0:
            if (d)
                wr(f, w);
            else if (op == 8 || op == 9)
                pop();
            break;
        case 1:
            if (d)
                wr(f, 0);
            else
                w = 0;
            flag(Z, 1);
            break;
        case 2:
            v = rd(f);
            v = sub(v, w);
            OUT(v);
            break;
        case 3:
            v = rd(f) - 1;
            flag(Z, !v);
            OUT(v);
            break;
        case 4:
            v = rd(f) | w;
            flag(Z, !v);
            OUT(v);
            break;
        case 5:
            v = rd(f) & w;
            flag(Z, !v);
            OUT(v);
            break;
        case 6:
            v = rd(f) ^ w;
            flag(Z, !v);
            OUT(v);
            break;
        case 7:
            v = rd(f);
            v = add(v, w);
            OUT(v);
            break;
        case 8:
            v = rd(f);
            flag(Z, !v);
            OUT(v);
            break;
        case 9:
            v = ~rd(f);
            flag(Z, !v);
            OUT(v);
            break;
        case 10:
            v = rd(f) + 1;
            flag(Z, !v);
            OUT(v);
            break;
        case 11:
            v = rd(f) - 1;
            OUT(v);
            if (!v) {
                pc++;
                cyc++;
            }
            break;
        case 12:
            v = rd(f);
            x = v;
            v = v >> 1 | (ST & C) << 7;
            flag(C, x & 1);
            OUT(v);
            break;
        case 13:
            v = rd(f);
            x = v;
            v = v << 1 | (ST & C);
            flag(C, x & 128);
            OUT(v);
            break;
        case 14:
            v = rd(f);
            OUT((uint8_t)(v << 4 | v >> 4));
            break;
        case 15:
            v = rd(f) + 1;
            OUT(v);
            if (!v) {
                pc++;
                cyc++;
            }
            break;
        }
        break;
    case 1:
        b = (op >> 7) & 7;
        v = rd(f);
        switch ((op >> 10) & 3) {
        case 0:
            wr(f, v & ~(1 << b));
            break;
        case 1:
            wr(f, v | 1 << b);
            break;
        case 2:
            if (!(v >> b & 1)) {
                pc++;
                cyc++;
            }
            break;
        case 3:
            if (v >> b & 1) {
                pc++;
                cyc++;
            }
            break;
        }
        break;
    case 2:
        if (!(op & 0x800))
            push();
        pc = (op & 0x7FF) | (ram[10] & 0x18) << 8;
        cyc++;
        break;
    case 3:
        switch ((op >> 8) & 15) {
        case 0:
        case 1:
        case 2:
        case 3:
            w = k;
            break;
        case 4:
        case 5:
        case 6:
        case 7:
            w = k;
            pop();
            break;
        case 8:
            w |= k;
            flag(Z, !w);
            break;
        case 9:
            w &= k;
            flag(Z, !w);
            break;
        case 10:
            w ^= k;
            flag(Z, !w);
            break;
        case 12:
        case 13:
            w = sub(k, w);
            break;
        case 14:
        case 15:
            w = add(w, k);
            break;
        default:
            printf("unknown instruction %04X at %04X\n", op, at);
            exit(1);
        }
        break;
    }
    prof[at] += cyc - c0;
}

static struct {
    char n[64];
    int a;
    uint64_t c;
} sym[2000];
static int nsym;
static int by_addr(const void* a, const void* b) {
    return ((int*)((char*)a + 64))[0] - ((int*)((char*)b + 64))[0];
}

static FILE* open_file(const char* path) {
    FILE* f = fopen(path, "r");
    if (!f) {
        perror(path);
        exit(1);
    }
    return f;
}

int main(int argc, char** argv) {
    char l[600], n[300], sec[64];
    unsigned base = 0, a;
    if (argc < 3) {
        printf("usage: pic14emu firmware.hex firmware.sym [hex_address "
               "length]\n");
        return 1;
    }
    FILE* f = open_file(argv[1]);
    while (fgets(l, sizeof l, f)) {
        unsigned len, ad, ty, i, lo, hi;
        sscanf(l, ":%2x%4x%2x", &len, &ad, &ty);
        if (ty == 4)
            sscanf(l + 9, "%4x", &base);
        if (ty == 0 && !base)
            for (i = 0; i < len; i += 2) {
                sscanf(l + 9 + i * 2, "%2x%2x", &lo, &hi);
                if ((ad + i) / 2 < 8192)
                    rom[(ad + i) / 2] = hi << 8 | lo;
            }
    }
    fclose(f);
    f = open_file(argv[2]);
    while (fgets(l, sizeof l, f))
        if (sscanf(l, "%299s %x 0 %63s", n, &a, sec) == 3 &&
            (!strcmp(sec, "CODE") || !strcmp(sec, "STRCODE")) && n[0] == '_' &&
            strncmp(n, "__", 2)) {
            strncpy(sym[nsym].n, n + 1, 63);
            sym[nsym++].a = a;
        }
    fclose(f);
    qsort(sym, nsym, sizeof *sym, by_addr);
    ST = 0x18;
    ram[0x86] = 0xFF;
    while (!(ram[6] & 0x80) && cyc < 2000000000ull)
        step();
    printf("%lu cycles = %.2f s at 20 MHz, maximum stack depth %d\n", cyc,
           cyc / 5e6, maxdepth);
    if (argc > 4) {
        a = strtoul(argv[3], 0, 16);
        printf("ram ");
        for (unsigned i = a, end = a + atoi(argv[4]); i < end && i < sizeof ram;
             i++)
            printf("%02x", ram[i]);
        printf("\n");
    }
    for (int i = 0; i < 8192; i++) {
        int j = nsym - 1;
        while (j > 0 && sym[j].a > i)
            j--;
        sym[j].c += prof[i];
    }
    for (int i = 0; i < nsym; i++)
        if (sym[i].c * 200 > cyc)
            printf("%5.1f%%  %s\n", 100.0 * sym[i].c / cyc, sym[i].n);
    if (getenv("LINES"))
        for (int i = 0; i < 8192; i++)
            if (prof[i] * 400 > cyc)
                printf("  %04X %5.2f%%\n", i, 100.0 * prof[i] / cyc);
    return 0;
}
