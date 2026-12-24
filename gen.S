; Move generator, attack detection and piece values for the PIC16F877.
;
; They return exactly what gen(), attacked() and value() return in engine.c, in the same order.
; tests/gendiff.c compares both versions; change them together.
;
; All the variables are in bank 3, so there is no bank switching. Squares are handled as the low byte
; of their RAM address: the square number + BOARD0.

    PROCESSOR 16F877
; goto and call take 11 bits of the address.
#define PAGEMASK(label) ((label) and 0x7FF)

INDF    equ 0
PCL     equ 2
STATUS  equ 3
FSR     equ 4
PCLATH  equ 0x0A
#define CARRY 3,0
#define ZERO  3,2

PAWN    equ 1
KNIGHT  equ 2
KING    equ 3
BISHOP  equ 4
ROOK    equ 5
QUEEN   equ 6
OFF     equ 0x18

BOARD0   equ 0x90               ; bd is at 0x190
BOARDEND equ BOARD0+78

; Addresses fixed in engine.c.
SIDE    equ 0x60
MVF     equ 0x61
MVT     equ 0x62
ECREG   equ 0x63
KINGW   equ 0x64
KINGB   equ 0x65
ASQ     equ 0x66                ; attacked: the square. value: the square number
ABY     equ 0x67                ; attacked: the attacking color. value: the piece
ENDGAME equ 0x7D                ; common RAM

; asm_work in engine.c.
LASTF   equ 0x68                ; the last move returned
LASTT   equ 0x69
LASTK   equ 0x6A                ; its victim; for quiet moves, the value of the origin square
BESTK   equ 0x6B                ; best victim found; for quiet moves, the piece
FLAGS   equ 0x6C
FROMSQ  equ 0x6D                ; the piece being moved
EPSQ    equ 0x6E                ; en passant square, or 0
TMP     equ 0x6F
STEP    equ EPSQ                ; for quiet_ray, which never runs for pawns, the only users of EPSQ

#define WHITE_MOVES   SIDE,3
#define WHITE_ATTACKS ABY,3
#define BLACK_PIECE   ABY,4

#define PASSED        FLAGS,0   // the scan is past the last move returned
#define BEST_POSSIBLE FLAGS,1   // no later capture can beat the one found
#define WANT_BETTER   FLAGS,2
#define WANT_WORSE    FLAGS,3
#define FOUND         FLAGS,6
#define MATCHING      FLAGS,7
FILTERS equ 0x0C                ; WANT_BETTER and WANT_WORSE, the same bits as in the mode

    GLOBAL _gen, _attacked_asm, _value_asm
    SIGNAT _gen,4217
    SIGNAT _attacked_asm,89
    SIGNAT _value_asm,4217

    PSECT textgen,class=CODE,local,delta=2

BANK3 MACRO
    bsf STATUS,7
    bsf STATUS,6
    bsf STATUS,5
    ENDM

BANK0 MACRO
    bcf STATUS,7
    bcf STATUS,6
    bcf STATUS,5
    ENDM

; Adds 'step' to FSR and jumps to 'out' if it leaves the board through its start (STEPUP) or its end
; (STEPDN). Sideways, the OFF cells stop the piece. There is none before a8, so steps to the left are
; STEPUP.
STEPUP   equ 1
STEPDN   equ 2
SIDEWAYS equ 0
MOVE MACRO dir,step,out
    movlw low(step)
    addwf FSR,f
    IF dir eq 1
    movlw BOARD0
    subwf FSR,w
    btfss CARRY
    goto PAGEMASK(out)
    ENDIF
    IF dir eq 2
    movlw BOARDEND
    subwf FSR,w
    btfsc CARRY
    goto PAGEMASK(out)
    ENDIF
    ENDM

; A separate section because each one must fit in a page of 2048 words.
    PSECT textvalue,class=CODE,local,delta=2

; Returns entry TMP of the table to the caller.
LOOKUP MACRO table
    movlw high(table)
    movwf PCLATH
    movlw low(table)
    addwf TMP,w
    btfsc CARRY
    incf PCLATH,f
    movwf PCL
    ENDM

; W = value of the piece in W on square number ASQ.
_value_asm:
    bsf STATUS,6
    bsf STATUS,5
    call PAGEMASK(value_core)
    bcf STATUS,6
    bcf STATUS,5
    return

; The same, with bank 3 selected. Uses TMP and ABY, and leaves PCLATH in this section.
value_core:
    movwf ABY
    movf ASQ,w
    movwf TMP
    call PAGEMASK(table_index)
    btfsc BLACK_PIECE
    xorlw 28                    ; flip the rank
    movwf TMP
    swapf ABY,f                 ; TMP += (type - 1) * 32
    rlf ABY,w
    andlw 0xE0
    addwf TMP,f
    movlw 256-32
    addwf TMP,f
    movf ENDGAME,f
    btfss ZERO
    goto PAGEMASK(value_end)
    LOOKUP table_mg
value_end:
    LOOKUP table_eg
table_index:
    LOOKUP table_idx
#include "tables.inc"

    PSECT textgen
; Jumps to att_yes if FSR holds a piece of the attacker of this type.
IS MACRO type
    movf INDF,w
    xorwf ABY,w
    xorlw type
    btfsc ZERO
    goto PAGEMASK(att_yes)
    ENDM

; Follows a line from ASQ, looking for the two types that attack along it.
ARAY MACRO mv,step,t1,t2
    LOCAL again,out
    movf ASQ,w
    movwf FSR
again:
    MOVE mv,step,out
    movf INDF,w
    btfsc ZERO
    goto PAGEMASK(again)
    xorwf ABY,w
    xorlw t1
    btfsc ZERO
    goto PAGEMASK(att_yes)
    xorlw (t1)^(t2)
    btfsc ZERO
    goto PAGEMASK(att_yes)
out:
    ENDM

AKNIGHT MACRO mv,step
    LOCAL out
    MOVE mv,step,out
    IS KNIGHT
out:
    ENDM

; W = 1 if ABY attacks square number ASQ.
_attacked_asm:
    BANK3
    movlw BOARD0
    addwf ASQ,f
    call PAGEMASK(attacked)
    BANK0
    return

; The same, with ASQ as an address and bank 3 selected.
attacked:
    ; The enemy king is next to the square if the difference d is 1, 9, 10 or 11, up or down.
    btfsc WHITE_ATTACKS
    movf KINGW,w
    btfss WHITE_ATTACKS
    movf KINGB,w
    addlw BOARD0+11
    movwf TMP
    movf ASQ,w
    subwf TMP,w                 ; d + 11
    addlw 256-3                 ; d + 8; no carry if d is -11 to -9
    btfss CARRY
    goto PAGEMASK(att_yes)
    xorlw 7                     ; d = -1
    btfsc ZERO
    goto PAGEMASK(att_yes)
    xorlw 7^9                   ; d = 1
    btfsc ZERO
    goto PAGEMASK(att_yes)
    xorlw 9                     ; back to d + 8
    addlw 256-17
    addlw 256-3                 ; no carry if d is 9 to 11
    btfss CARRY
    goto PAGEMASK(att_yes)

    ; Knights and pawns in a single walk over the board. Each step starts where the previous one ended.
    movf ASQ,w
    movwf FSR
    AKNIGHT STEPUP,-21
    AKNIGHT STEPUP,2
    AKNIGHT STEPUP,7
    btfsc WHITE_ATTACKS         ; black pawns attack from -11 and -9
    goto PAGEMASK(apawn_skip1)
    MOVE STEPUP,1,apawn_mid1
    IS PAWN
apawn_mid1:
    MOVE STEPUP,2,apawn_mid2
    IS PAWN
apawn_mid2:
    movlw 1
    goto PAGEMASK(apawn_j1)
apawn_skip1:
    movlw 4
apawn_j1:
    addwf FSR,f                 ; -8
    movlw BOARD0
    subwf FSR,w
    btfss CARRY
    goto PAGEMASK(akn8)
    IS KNIGHT
akn8:
    AKNIGHT STEPDN,16
    btfss WHITE_ATTACKS         ; white pawns attack from +9 and +11
    goto PAGEMASK(apawn_skip2)
    MOVE STEPDN,1,apawn_mid3
    IS PAWN
apawn_mid3:
    MOVE STEPDN,2,apawn_mid4
    IS PAWN
apawn_mid4:
    movlw 1
    goto PAGEMASK(apawn_j2)
apawn_skip2:
    movlw 4
apawn_j2:
    addwf FSR,f                 ; +12
    movlw BOARDEND
    subwf FSR,w
    btfsc CARRY
    goto PAGEMASK(akn12)
    IS KNIGHT
akn12:
    AKNIGHT STEPDN,7
    AKNIGHT STEPDN,2

    ARAY STEPUP,-11,BISHOP,QUEEN
    ARAY STEPUP,-9,BISHOP,QUEEN
    ARAY STEPDN,9,BISHOP,QUEEN
    ARAY STEPDN,11,BISHOP,QUEEN
    ARAY STEPUP,-10,ROOK,QUEEN
    ARAY STEPUP,-1,ROOK,QUEEN
    ARAY SIDEWAYS,1,ROOK,QUEEN
    ARAY STEPDN,10,ROOK,QUEEN
    retlw 0
att_yes:
    retlw 1

; Considers the capture FROMSQ to FSR. Captures are ordered by victim and then by the order of the
; scan; this keeps the first one that comes after LASTF-LASTT. offer_key takes the victim in W.
offer:
    movf INDF,w
    andlw 7
offer_key:
    movwf TMP
    subwf LASTK,w
    btfss CARRY
    return                      ; a better victim was already tried
    btfss ZERO
    goto PAGEMASK(offer_new)
    btfsc PASSED
    goto PAGEMASK(offer_new)
    movf FROMSQ,w
    xorwf LASTF,w
    btfss ZERO
    return
    movf FSR,w
    xorwf LASTT,w
    btfsc ZERO
    bsf PASSED
    return
offer_new:
    movf TMP,w
    subwf BESTK,w
    btfsc CARRY
    return
    movf TMP,w
    movwf BESTK
    xorwf LASTK,w
    btfsc ZERO
    bsf BEST_POSSIBLE
    movf FROMSQ,w
    movwf MVF
    movf FSR,w
    movwf MVT
    return

CRAY MACRO mv,step
    LOCAL again,out
    movf FROMSQ,w
    movwf FSR
again:
    MOVE mv,step,out
    movf INDF,w
    btfsc ZERO
    goto PAGEMASK(again)
    andwf SIDE,w
    btfsc ZERO
    call PAGEMASK(offer)
out:
    ENDM

CLEAP MACRO mv,step
    LOCAL out
    MOVE mv,step,out
    movf INDF,w
    btfsc ZERO
    goto PAGEMASK(out)
    andwf SIDE,w
    btfsc ZERO
    call PAGEMASK(offer)
out:
    ENDM

; W = mode, one of G_* in engine.c.
_gen:
    BANK3
    movwf TMP
    clrf BESTK
    clrf FLAGS
    btfsc TMP,1
    bsf MATCHING
    movlw FILTERS
    andwf TMP,w
    iorwf FLAGS,f
    clrf EPSQ
    swapf ECREG,w
    andlw 0x0F
    btfsc ZERO
    goto PAGEMASK(gen_noep)
    addlw BOARD0+19
    btfss WHITE_MOVES
    addlw 30
    movwf EPSQ
gen_noep:
    movlw BOARD0
    movwf FSR
    incf MVF,w
    btfsc ZERO
    bsf PASSED
    movlw BOARD0
    addwf MVF,w
    movwf LASTF
    movlw BOARD0
    addwf MVT,w
    movwf LASTT
    movf TMP,f
    btfss ZERO
    goto PAGEMASK(quiet_start)

    movlw QUEEN+1               ; no last capture: any victim is new
    movwf LASTK
    btfsc PASSED
    goto PAGEMASK(caps_loop)
    movf LASTF,w
    movwf FSR
    movf INDF,w
    andlw 7
    xorlw PAWN
    btfss ZERO
    goto PAGEMASK(lk_piece)
    movlw QUEEN                 ; promotions count as a queen
    movwf LASTK
    movf MVT,w
    addlw 256-8
    btfss CARRY
    goto PAGEMASK(lk_done)
    movf MVT,w
    addlw 256-70
    btfsc CARRY
    goto PAGEMASK(lk_done)
lk_piece:
    movf LASTT,w
    movwf FSR
    movf INDF,w
    btfsc ZERO
    movlw PAWN                  ; en passant
    andlw 7
    movwf LASTK
lk_done:
    movlw BOARD0
    movwf FSR

; One row per pass, skipping its two OFF cells.
caps_loop:
    REPT 8
    movf INDF,w
    andwf SIDE,w
    btfss ZERO
    call PAGEMASK(caps_own)
    incf FSR,f
    ENDM
    btfsc BEST_POSSIBLE
    goto PAGEMASK(gen_end)
    incf FSR,f
    incf FSR,f
    movf FSR,w
    xorlw BOARDEND+2
    btfss ZERO
    goto PAGEMASK(caps_loop)
gen_end:
    movlw BOARD0
    subwf MVF,f
    subwf MVT,f
    movf BESTK,w
    btfss ZERO
    goto PAGEMASK(gen_ret)
    movf LASTF,w                ; nothing found: leave the move as it was
    movwf MVF
    movf LASTT,w
    movwf MVT
    movlw BOARD0
    subwf MVF,f
    subwf MVT,f
    movlw 0
gen_ret:
    BANK0
    return

caps_own:
    movf FSR,w
    movwf FROMSQ
    movf INDF,w
    andlw 7
    movwf TMP
    decfsz TMP,f
    goto PAGEMASK(caps_not_pawn)

    btfss WHITE_MOVES
    goto PAGEMASK(cpawn_black)
    movlw low(-10)
    addwf FSR,f
    movf FSR,w
    addlw 256-(BOARD0+8)
    btfsc CARRY
    goto PAGEMASK(cpawn_sides)
    goto PAGEMASK(cpawn_promo)
cpawn_black:
    movlw 10
    addwf FSR,f
    movf FSR,w
    addlw 256-(BOARD0+70)
    btfss CARRY
    goto PAGEMASK(cpawn_sides)
cpawn_promo:
    movf INDF,f
    btfss ZERO
    goto PAGEMASK(cpromo1)
    movlw QUEEN
    call PAGEMASK(offer_key)
cpromo1:
    decf FSR,f
    movf INDF,w
    btfsc ZERO
    goto PAGEMASK(cpromo2)
    andwf SIDE,w
    btfss ZERO
    goto PAGEMASK(cpromo2)
    movlw QUEEN
    call PAGEMASK(offer_key)
cpromo2:
    incf FSR,f
    incf FSR,f
    movf INDF,w
    btfsc ZERO
    goto PAGEMASK(caps_done)
    andwf SIDE,w
    btfss ZERO
    goto PAGEMASK(caps_done)
    movlw QUEEN
    call PAGEMASK(offer_key)
    goto PAGEMASK(caps_done)

CPSIDE MACRO
    LOCAL empty,out
    movf INDF,w
    btfsc ZERO
    goto PAGEMASK(empty)
    andwf SIDE,w
    btfsc ZERO
    call PAGEMASK(offer)
    goto PAGEMASK(out)
empty:
    movf FSR,w
    xorwf EPSQ,w
    btfss ZERO
    goto PAGEMASK(out)
    movlw PAWN
    call PAGEMASK(offer_key)
out:
    ENDM
cpawn_sides:
    decf FSR,f
    CPSIDE
    incf FSR,f
    incf FSR,f
    CPSIDE
    goto PAGEMASK(caps_done)

caps_not_pawn:
    decfsz TMP,f
    goto PAGEMASK(caps_not_knight)
    CLEAP STEPUP,-21
    CLEAP STEPUP,2
    CLEAP STEPUP,7
    CLEAP STEPUP,4
    CLEAP STEPDN,16
    CLEAP STEPDN,4
    CLEAP STEPDN,7
    CLEAP STEPDN,2
    goto PAGEMASK(caps_done)
caps_not_knight:
    decfsz TMP,f
    goto PAGEMASK(caps_slider)
    CLEAP STEPUP,-11
    CLEAP STEPUP,2
    CLEAP STEPDN,18
    CLEAP STEPDN,2
    CLEAP STEPUP,-21
    CLEAP STEPUP,9
    CLEAP SIDEWAYS,2
    CLEAP STEPDN,9
    goto PAGEMASK(caps_done)
caps_slider:                    ; TMP is 1 for a bishop, 2 for a rook and 3 for a queen
    btfss TMP,0
    goto PAGEMASK(caps_rook)
    CRAY STEPUP,-11
    CRAY STEPUP,-9
    CRAY STEPDN,9
    CRAY STEPDN,11
    movf FROMSQ,w               ; offer changes TMP
    movwf FSR
    btfss INDF,1                ; clear in BISHOP, set in QUEEN
    goto PAGEMASK(caps_done)
caps_rook:
    CRAY STEPUP,-10
    CRAY STEPUP,-1
    CRAY SIDEWAYS,1
    CRAY STEPDN,10
caps_done:
    movf FROMSQ,w
    movwf FSR
    return

; Quiet moves use subroutines, which are slower than the macros of the captures but take much less
; flash. The subroutines set FOUND when the generator has to return.
STOP_IF_FOUND MACRO
    btfsc FOUND
    goto PAGEMASK(match_yes)
    ENDM

QLEAP MACRO step
    movlw low(step)
    call PAGEMASK(quiet_leap)
    STOP_IF_FOUND
    ENDM

QRAY MACRO step
    movlw low(step)
    call PAGEMASK(quiet_ray)
    STOP_IF_FOUND
    ENDM

; Moves FSR by W and checks that square. A single unsigned comparison detects both ends of the board.
quiet_leap:
    addwf FSR,f
    movlw 256-BOARD0
    addwf FSR,w
    addlw 256-(BOARDEND-BOARD0)
    btfsc CARRY
    return
    movf INDF,f
    btfsc ZERO
    goto PAGEMASK(quiet_empty)
quiet_piece:
    btfss MATCHING
    return
    goto PAGEMASK(match_piece)

; Checks the squares from FROMSQ in steps of W.
quiet_ray:
    movwf STEP
    movf FROMSQ,w
    movwf FSR
quiet_ray_next:
    movf STEP,w
    addwf FSR,f
    movlw 256-BOARD0
    addwf FSR,w
    addlw 256-(BOARDEND-BOARD0)
    btfsc CARRY
    return
    movf INDF,f
    btfss ZERO
    goto PAGEMASK(quiet_piece)
    call PAGEMASK(quiet_empty)
    btfss FOUND
    goto PAGEMASK(quiet_ray_next)
    return

; FSR is an empty square that the piece can reach. Until the last move returned is found, only checks
; if this is that move. After it, checks if this is the next one.
quiet_empty:
    btfsc PASSED
    goto PAGEMASK(quiet_test)
    movf FSR,w
    xorwf LASTT,w
    btfss ZERO
    return
    btfsc MATCHING
    bsf FOUND
    bsf PASSED
    return

; Sets FOUND if FSR is the wanted square and holds an enemy piece.
match_piece:
    movf INDF,w
    btfsc ZERO
    return
    andwf SIDE,w
    btfss ZERO
    return
    movf FSR,w
    xorwf LASTT,w
    btfsc ZERO
    bsf FOUND
    return

; Returns the quiet move FROMSQ to FSR, and sets FOUND, if it meets the filter of the mode.
quiet_test:
    movlw FILTERS
    andwf FLAGS,w
    btfsc ZERO
    goto PAGEMASK(quiet_found)
    movlw BOARD0
    subwf FSR,w
    movwf ASQ
    call PAGEMASK(piece_value)
    subwf LASTK,w
    btfss CARRY
    goto PAGEMASK(quiet_better)
    btfss WANT_WORSE
    return
    goto PAGEMASK(quiet_found)
quiet_better:
    btfss WANT_BETTER
    return
quiet_found:
    bsf FOUND
    movf FROMSQ,w
    movwf MVF
    movf FSR,w
    movwf MVT
    movlw BOARD0
    subwf MVF,f
    subwf MVT,f
    return

; W = value of piece BESTK on square number ASQ. Uses TMP and ABY.
piece_value:
    PAGESEL value_core
    movf BESTK,w
    call PAGEMASK(value_core)
    PAGESEL quiet_test
    return

match_yes:
    BANK0
    retlw 1

quiet_start:
    btfsc PASSED
    goto PAGEMASK(quiet_loop)
    movf LASTF,w
    movwf FSR
    goto PAGEMASK(quiet_own)
quiet_border:                   ; OFF looks like an own piece of type 0
    movf FSR,w
    xorlw BOARDEND
    btfsc ZERO
    goto PAGEMASK(quiet_none)
    incf FSR,f
quiet_next:
    incf FSR,f
quiet_loop:
    movf INDF,w
    andwf SIDE,w
    btfsc ZERO
    goto PAGEMASK(quiet_next)
    goto PAGEMASK(quiet_own)
quiet_none:
    BANK0
    retlw 0

quiet_own:
    movf FSR,w
    movwf FROMSQ
    movf INDF,w
    andlw 7
    btfsc ZERO
    goto PAGEMASK(quiet_border)
    btfsc MATCHING
    goto PAGEMASK(quiet_kind)
    movf INDF,w
    movwf BESTK
    movlw BOARD0
    subwf FSR,w
    movwf ASQ
    call PAGEMASK(piece_value)
    movwf LASTK
    movf FROMSQ,w
    movwf FSR
    movf INDF,w
    andlw 7
quiet_kind:
    movwf TMP
    decfsz TMP,f
    goto PAGEMASK(quiet_not_pawn)

    movlw low(-10)
    btfss WHITE_MOVES
    movlw 10
    addwf FSR,f
    movf INDF,f
    btfss ZERO
    goto PAGEMASK(qpawn_sides)
    btfsc MATCHING               ; only a match looks for promotions here: G_CAPS returns them
    goto PAGEMASK(qpawn_one)
    btfss WHITE_MOVES
    goto PAGEMASK(qpawn_bpromo)
    movf FSR,w
    addlw 256-(BOARD0+8)
    btfss CARRY
    goto PAGEMASK(quiet_done)
    goto PAGEMASK(qpawn_one)
qpawn_bpromo:
    movf FSR,w
    addlw 256-(BOARD0+70)
    btfsc CARRY
    goto PAGEMASK(quiet_done)
qpawn_one:
    call PAGEMASK(quiet_empty)
    STOP_IF_FOUND
    movlw 256-(BOARD0+60)       ; two squares from the initial rank
    btfss WHITE_MOVES
    movlw 256-(BOARD0+10)
    addwf FROMSQ,w
    addlw 256-8
    btfsc CARRY
    goto PAGEMASK(qpawn_sides)
    movlw low(-10)
    btfss WHITE_MOVES
    movlw 10
    addwf FSR,f
    movf INDF,f
    btfss ZERO
    goto PAGEMASK(qpawn_sides)
    call PAGEMASK(quiet_empty)
    STOP_IF_FOUND
qpawn_sides:
    btfss MATCHING
    goto PAGEMASK(quiet_done)
    movlw low(-10)
    btfss WHITE_MOVES
    movlw 10
    addwf FROMSQ,w
    movwf FSR
    decf FSR,f
    call PAGEMASK(match_piece)
    call PAGEMASK(match_ep)
    incf FSR,f
    incf FSR,f
    call PAGEMASK(match_piece)
    call PAGEMASK(match_ep)
    btfsc FOUND
    goto PAGEMASK(match_yes)
    goto PAGEMASK(quiet_done)
match_ep:
    movf FSR,w
    xorwf EPSQ,w
    btfss ZERO
    return
    movf FSR,w
    xorwf LASTT,w
    btfsc ZERO
    bsf FOUND
    return

quiet_not_pawn:
    decfsz TMP,f
    goto PAGEMASK(quiet_not_knight)
    QLEAP -21
    QLEAP 2
    QLEAP 7
    QLEAP 4
    QLEAP 16
    QLEAP 4
    QLEAP 7
    QLEAP 2
    goto PAGEMASK(quiet_done)
quiet_not_knight:
    decfsz TMP,f
    goto PAGEMASK(quiet_slider)
    QLEAP -11
    QLEAP 2
    QLEAP 18
    QLEAP 2
    QLEAP -21
    QLEAP 9
    QLEAP 2
    QLEAP 9
    goto PAGEMASK(castling)
quiet_slider:
    btfss TMP,0
    goto PAGEMASK(quiet_rook)
    QRAY -11
    QRAY -9
    QRAY 9
    QRAY 11
    movf FROMSQ,w
    movwf FSR
    btfss INDF,1                ; clear in BISHOP, set in QUEEN
    goto PAGEMASK(quiet_done)
quiet_rook:
    QRAY -10
    QRAY -1
    QRAY 1
    QRAY 10
quiet_done:
    btfsc MATCHING
    goto PAGEMASK(quiet_none)
    movf FROMSQ,w
    movwf FSR
    goto PAGEMASK(quiet_next)

; Castling from FROMSQ towards 'step'. make() checks that the destination is not attacked.
CASTLE MACRO bit_w,bit_b,step,far
    LOCAL ok,out
    btfss WHITE_MOVES
    goto ($+4) and 0x7FF
    btfss ECREG,bit_w
    goto PAGEMASK(out)
    goto PAGEMASK(ok)
    btfss ECREG,bit_b
    goto PAGEMASK(out)
ok:
    movf FROMSQ,w
    movwf FSR
    movlw low(step)
    addwf FSR,f
    movf INDF,f
    btfss ZERO
    goto PAGEMASK(out)
    addwf FSR,f
    movf INDF,f
    btfss ZERO
    goto PAGEMASK(out)
    IF far
    addwf FSR,f
    movf INDF,f
    btfss ZERO
    goto PAGEMASK(out)
    ENDIF
    movf SIDE,w
    xorlw OFF
    movwf ABY
    movf FROMSQ,w
    movwf ASQ
    call PAGEMASK(attacked)
    andlw 1
    btfss ZERO
    goto PAGEMASK(out)
    movlw low(step)
    addwf ASQ,f
    call PAGEMASK(attacked)
    andlw 1
    btfss ZERO
    goto PAGEMASK(out)
    movlw low(step)
    addwf ASQ,w
    movwf FSR
    call PAGEMASK(quiet_empty)
    STOP_IF_FOUND
out:
    ENDM
castling:
    CASTLE 0,2,1,0
    CASTLE 1,3,-1,1
    goto PAGEMASK(quiet_done)

    END
