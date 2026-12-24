; Move generator, attack detection, piece values and moves on the board for the PIC16F877.
;
; They do exactly the same as the functions of the same name in engine.c, in the same order.
; tests/gendiff.c compares both versions; change them together.
;
; The board is in bank 2 and the variables in bank 3, so FSR reaches everything with IRP set and there
; is no bank switching. Squares are handled as the low byte of their RAM address: the square number +
; BOARD0.
;
; The cells around the board hold a value with no color, like the OFF cells: neither side can capture
; it, and it stops the sliding pieces. Only a knight on the first or the last row can jump over that
; border.

    PROCESSOR 16F877
; goto and call take 11 bits of the address.
#define PAGEMASK(label) ((label) and 0x7FF)
#define GOTO(label) goto PAGEMASK(label)
#define CALL(label) call PAGEMASK(label)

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
WHITE   equ 0x08
BLACK   equ 0x10
COLORS  equ 0x18

BOARD0   equ 0x17               ; bd is at 0x117
BOARDEND equ BOARD0+78

; Addresses fixed in engine.c. First, the arrays indexed by ply, in this order.
MAXPLY  equ 12
DEPTH_MASK equ 0x0F
STFROM  equ 0x90
STTO    equ STFROM+MAXPLY
STCAP   equ STTO+MAXPLY
STEC    equ STCAP+MAXPLY
STSCORE equ STEC+MAXPLY         ; 2 bytes each

SIDE    equ 0x58
MVF     equ 0x59
MVT     equ 0x5A
ECREG   equ 0x5B
KINGW   equ 0x5C
KINGB   equ 0x5D
ASQ     equ 0x5E                ; attacked: the square. value: the square number
ABY     equ 0x5F                ; the enemy color
; Common RAM.
ALPHAL  equ 0x78
ALPHAH  equ 0x79
SCOREL  equ 0x7A
SCOREH  equ 0x7B
PLY     equ 0x7C
ENDGAME equ 0x7D

; asm_work in engine.c, used in different ways by the generator and by make() and unmake().
LASTF   equ 0x60                ; the last move returned
LASTT   equ 0x61
LASTK   equ 0x62                ; its victim; for quiet moves, the value of the origin square
BESTK   equ 0x63                ; best victim found
FLAGS   equ 0x64
FROMSQ  equ 0x65                ; the piece being moved
EPSQ    equ 0x66                ; en passant square, or 0
TMP     equ 0x67
KEY     equ 0x68                ; what PIECE_KEY returns
EPMASK  equ 0x69                ; COLORS if there is an en passant square, or 0
NEWL    equ 0x6A                ; the score after the move, for the side that moves
NEWH    equ 0x6B
TOVALUE equ 0x6C                ; for a quiet move with a filter, the value of the destination, or 0. With
                                ; LASTK, it saves make() some searches in the tables
MINK    equ KEY                 ; captures of this victim and of the cheaper ones are skipped
STEP    equ EPSQ                ; for quiet_ray, which never runs for pawns, the only users of EPSQ

PIECE   equ LASTF
CAPT    equ LASTT               ; what goes in st_captured
TOIDX   equ LASTK
NODE    equ BESTK               ; F_CHECK is also set if the king needs a full test
TOSQ    equ EPMASK
PAIR    equ FLAGS               ; the entry of TABLE_LINES. make() and checked() destroy MORE_CAPTURES

; st_captured, as in engine.c.
#define F_PROMOTION 5
; 'node', as in engine.c.
#define F_CHECK 7
SPECIAL equ COLORS              ; castling, en passant and null move

#define WHITE_MOVES   SIDE,3
#define WHITE_ATTACKS ABY,3

#define PASSED        FLAGS,0   // the scan is past the last move returned
#define ONLY_GOOD     FLAGS,1
#define WANT_BETTER   FLAGS,2
#define WANT_WORSE    FLAGS,3
#define ONE_CAPTURE   FLAGS,4   // engine.c also reads the next one
#define MORE_CAPTURES FLAGS,5
#define FOUND         FLAGS,6
#define MATCHING      FLAGS,7
FILTERS equ 0x0C                ; WANT_BETTER and WANT_WORSE, the same bits as in the mode

    GLOBAL _gen, _attacked_asm, _value_asm, _make, _unmake, _checked, _hash_board, _init_border
    GLOBAL _border_top, _border_end
    SIGNAT _gen,4217
    SIGNAT _attacked_asm,89
    SIGNAT _value_asm,4217
    SIGNAT _make,4217
    SIGNAT _unmake,89
    SIGNAT _checked,89
    SIGNAT _hash_board,89
    SIGNAT _init_border,89

; The tables and what uses them are in the same page of 2048 words, so only the tables need PCLATH. They
; are aligned so that an index is the low byte of the address of its entry.
    PSECT textgen,class=CODE,local,delta=2,reloc=256

; Bank 3 for the variables, and banks 2 and 3 for FSR.
BANK3 MACRO
    bsf STATUS,7
    bsf STATUS,6
    bsf STATUS,5
    ENDM

; W = type * 32, the start of the table of a piece. For Black, also flips the rank. Uses 'temp'.
PIECE_KEY MACRO piece,temp
    swapf piece,w
    movwf temp
    rlf temp,w
    andlw 0xE0
    btfsc piece,4
    iorlw 28
    ENDM

SELECT_VALUES MACRO
    movlw high(values_mg)
    addwf ENDGAME,w             ; values_eg is 256 words after
    movwf PCLATH
    ENDM

#include "tables.inc"

; Returns entry W of the table selected in PCLATH.
lookup:
    movwf PCL

; W = value on the square FSR of the piece in KEY. Uses TMP.
square_value:
    movlw high(indexes)
    movwf PCLATH
    movf FSR,w
    CALL(lookup)
    xorwf KEY,w
    movwf TMP
    SELECT_VALUES
    movf TMP,w
    movwf PCL

; W = value of the piece in W on square number ASQ.
_value_asm:
    BANK3
    movwf TMP
    movlw BOARD0
    addwf ASQ,w
    movwf FSR
    PIECE_KEY TMP,KEY
    movwf KEY
    GOTO(square_value)

    ORG 0x20                    ; the types start at 1
values_mg:
    TABLE_MG

score_add:
    addwf SCOREL,f
    btfsc CARRY
    incf SCOREH,f
    return

score_sub:
    subwf SCOREL,f
    btfss CARRY
    decf SCOREH,f
    return

; Removes the castling right of the rook of square number W.
lose_castling:
    xorlw 77
    btfsc ZERO
    bcf ECREG,0
    xorlw 77^70
    btfsc ZERO
    bcf ECREG,1
    xorlw 70^7
    btfsc ZERO
    bcf ECREG,2
    xorlw 7
    btfsc ZERO
    bcf ECREG,3
    return

    ORG 0x120
values_eg:
    TABLE_EG

    ORG 0x200+BOARD0            ; the index is the address of the square
indexes:
    TABLE_IDX
lines:
    TABLE_LINES

; Jumps to att_yes if the square at 'step' from FSR holds a piece of the attacker of this type.
ALEAP MACRO step,type
    IF step ne 0
    movlw low(step)
    addwf FSR,f
    ENDIF
    movf INDF,w
    xorwf ABY,w
    xorlw type
    btfsc ZERO
    GOTO(att_yes)
    ENDM

; Follows a line from ASQ, looking for the two types that attack along it.
ARAY MACRO step,t1,t2
    LOCAL again
    movf ASQ,w
    movwf FSR
    movlw low(step)
again:
    addwf FSR,f
    movf INDF,f
    btfsc ZERO
    GOTO(again)
    movf INDF,w
    xorwf ABY,w
    xorlw t1
    btfsc ZERO
    GOTO(att_yes)
    xorlw (t1)^(t2)
    btfsc ZERO
    GOTO(att_yes)
    ENDM

; W = 1 if ABY attacks square number ASQ.
_attacked_asm:
    BANK3
    movlw BOARD0
    addwf ASQ,f

; The same, with ASQ as an address and bank 3 selected. Does not use TMP.
attacked:
    ; The enemy king is next to the square if the difference d is 1, 9, 10 or 11, up or down.
    btfsc WHITE_ATTACKS
    movf KINGW,w
    btfss WHITE_ATTACKS
    movf KINGB,w
    addlw BOARD0-11
    subwf ASQ,w                 ; d + 11
    addlw 256-3                 ; d + 8; no carry if d is -11 to -9
    btfss CARRY
    GOTO(att_yes)
    xorlw 7                     ; d = -1
    btfsc ZERO
    GOTO(att_yes)
    xorlw 7^9                   ; d = 1
    btfsc ZERO
    GOTO(att_yes)
    xorlw 9                     ; back to d + 8
    addlw 256-17
    addlw 256-3                 ; no carry if d is 9 to 11
    btfss CARRY
    GOTO(att_yes)

    movlw 9                     ; white pawns attack from +9 and +11
    btfss WHITE_ATTACKS
    movlw low(-11)              ; and black pawns from -11 and -9
    addwf ASQ,w
    movwf FSR
    ALEAP 0,PAWN
    ALEAP 2,PAWN

    movf ASQ,w
    movwf FSR
    addlw 256-(BOARD0+10)
    btfss CARRY
    GOTO(att_top)
    ALEAP -21,KNIGHT
    ALEAP 2,KNIGHT
    ALEAP 7,KNIGHT
    ALEAP 4,KNIGHT
    movf ASQ,w
    addlw 256-(BOARD0+70)
    btfsc CARRY
    GOTO(att_lines)
att_down:                       ; from -8
    ALEAP 16,KNIGHT
    ALEAP 4,KNIGHT
    ALEAP 7,KNIGHT
    ALEAP 2,KNIGHT
att_lines:
    ARAY -11,BISHOP,QUEEN
    ARAY -9,BISHOP,QUEEN
    ARAY 9,BISHOP,QUEEN
    ARAY 11,BISHOP,QUEEN
    ARAY -10,ROOK,QUEEN
    ARAY -1,ROOK,QUEEN
    ARAY 1,ROOK,QUEEN
    ARAY 10,ROOK,QUEEN
    retlw 0
att_top:
    movlw low(-8)
    addwf FSR,f
    GOTO(att_down)
att_yes:
    retlw 1

; W = the step from ASQ towards the square in W, or jumps to 'none' if they do not share a line. Leaves
; in PAIR the entry of TABLE_LINES for these two squares. Uses TMP.
LINE_STEP MACRO none
    LOCAL up,done
    movwf TMP
    movlw high(lines)
    movwf PCLATH
    movf ASQ,w
    subwf TMP,w
    btfss CARRY
    GOTO(up)
    addlw low(lines)
    CALL(lookup)
    movwf PAIR
    andlw 0x0F
    btfsc ZERO
    GOTO(none)
    GOTO(done)
up:
    sublw low(lines)
    CALL(lookup)
    movwf PAIR
    andlw 0x0F
    btfsc ZERO
    GOTO(none)
    sublw 0
done:
    ENDM

line_none:
    retlw 0
; W = 1 if a sliding piece of ABY attacks ASQ along the line that goes through the square in W. Also
; sets PAIR, and uses TMP and STEP.
line_attacked:
    LINE_STEP line_none
line_walk:
    movwf STEP
    movf ASQ,w
    movwf FSR
    movf STEP,w
line_next:
    addwf FSR,f
    movf INDF,f
    btfsc ZERO
    GOTO(line_next)
    movf INDF,w
    xorwf ABY,w
    xorlw QUEEN
    btfsc ZERO
    retlw 1
    xorlw QUEEN^ROOK
    btfsc PAIR,6                ; diagonal
    xorlw ROOK^BISHOP
    btfsc ZERO
    retlw 1
    retlw 0

; ASQ = address of the king of SIDE, ABY = the other color.
OWN_KING MACRO
    movf KINGW,w
    btfss WHITE_MOVES
    movf KINGB,w
    addlw BOARD0
    movwf ASQ
    movlw COLORS
    xorwf SIDE,w
    movwf ABY
    ENDM

; W = 1 if SIDE is in check. The last move, the one of ply - 1, was made when it was not in check, so
; it is enough to look at the piece that moved and at the line that it left.
_checked:
    BANK3
    OWN_KING
    movf PLY,w
    btfsc ZERO
    GOTO(attacked)
    addlw STCAP-1
    movwf FSR
    movlw COLORS
    andwf INDF,w
    xorlw SPECIAL
    btfsc ZERO
    GOTO(attacked)
    movlw low(STFROM-STCAP)
    addwf FSR,f
    movlw BOARD0
    addwf INDF,w
    CALL(line_attacked)
    andlw 1
    btfss ZERO
    retlw 1
    movlw STTO-1
    addwf PLY,w
    movwf FSR
    movlw BOARD0
    addwf INDF,w
    movwf FSR
    btfsc INDF,2                ; a sliding piece
    GOTO(line_attacked)
    btfsc INDF,1
    GOTO(checked_knight)
    movf FSR,w                  ; a pawn: the distance to the king, forwards
    subwf ASQ,w
    btfsc WHITE_ATTACKS
    sublw 0
    xorlw 9
    btfsc ZERO
    retlw 1
    xorlw 9^11
    btfsc ZERO
    retlw 1
    retlw 0
checked_knight:
    btfsc INDF,0                ; a king
    retlw 0
    movf FSR,w
    CALL(line_attacked)         ; only for PAIR: the answer is 0
    btfsc PAIR,7
    retlw 1
    retlw 0

; Plays MVF-MVT. W is 'node', or any value with a depth of 0 or 1 if the next node is a leaf. Returns 0,
; without playing it, if the move leaves the king in check, or 2, also without playing it, if that leaf
; does not raise alpha.
_make:
    BANK3
    movwf NODE
    movlw BOARD0
    addwf MVF,w
    movwf FROMSQ
    movwf FSR
    movf INDF,w
    movwf PIECE
    movlw BOARD0
    addwf MVT,w
    movwf TOSQ
    movwf FSR
    movf INDF,w
    movwf CAPT

    movf SCOREH,w
    movwf NEWH
    movf TOVALUE,w
    btfsc ZERO
    GOTO(make_values)
    clrf TOVALUE
    addwf SCOREL,w
    movwf NEWL
    btfsc CARRY
    incf NEWH,f
    movf LASTK,w
    subwf NEWL,f
    btfss CARRY
    decf NEWH,f
    GOTO(make_leaf)

make_values:
    PIECE_KEY PIECE,KEY
    movwf KEY
    movlw high(indexes)
    movwf PCLATH
    movf TOSQ,w
    CALL(lookup)
    movwf TOIDX
    movf FROMSQ,w
    CALL(lookup)
    xorwf KEY,w
    movwf TMP
    SELECT_VALUES
    movf TMP,w
    CALL(lookup)
    subwf SCOREL,w
    movwf NEWL
    btfss CARRY
    decf NEWH,f
    movf TOIDX,w
    xorwf KEY,w
    CALL(lookup)
    addwf NEWL,f
    btfsc CARRY
    incf NEWH,f
    movf CAPT,w
    btfsc ZERO
    GOTO(make_leaf)
    PIECE_KEY CAPT,TMP
    xorwf TOIDX,w
    CALL(lookup)
    addwf NEWL,f
    btfsc CARRY
    incf NEWH,f

make_leaf:
    movlw 0x8E                  ; F_CHECK, or a depth of 2 or more
    andwf NODE,w
    btfss ZERO
    GOTO(make_move)
    movf NEWL,w                 ; alpha - new score
    subwf ALPHAL,w
    movf NEWH,w
    btfss CARRY
    addlw 1
    subwf ALPHAH,w
    andlw 0x80
    btfss ZERO
    GOTO(make_move)
    movf PLY,w                  ; the root and the deepest ply are special
    btfsc ZERO
    GOTO(make_move)
    xorlw MAXPLY-1
    btfsc ZERO
    GOTO(make_move)
    btfss PIECE,0
    GOTO(make_leaf_legal)
    btfsc PIECE,1               ; a king
    GOTO(make_move)
    btfsc PIECE,2
    GOTO(make_leaf_legal)
    movf TOSQ,w                 ; a pawn
    addlw 256-(BOARD0+70)
    btfsc CARRY
    GOTO(make_move)
    addlw 62                    ; TOSQ - (BOARD0 + 8)
    btfss CARRY
    GOTO(make_move)
    movf CAPT,f
    btfss ZERO
    GOTO(make_leaf_legal)
    movf MVF,w
    xorwf MVT,w
    andlw 1                     ; en passant: an odd distance to an empty square
    btfss ZERO
    GOTO(make_move)
make_leaf_legal:
    OWN_KING
    movf FROMSQ,w
    LINE_STEP make_leaf_done
    movwf STEP                  ; it leaves a line to its king
    movf TOSQ,w
    movwf FSR
    movf PIECE,w
    movwf INDF
    movf FROMSQ,w
    movwf FSR
    clrf INDF
    movf STEP,w
    CALL(line_walk)
    movwf TMP
    movf TOSQ,w
    movwf FSR
    movf CAPT,w
    movwf INDF
    movf FROMSQ,w
    movwf FSR
    movf PIECE,w
    movwf INDF
    btfsc TMP,0
    retlw 0
make_leaf_done:
    retlw 2

make_move:
    movlw STFROM
    addwf PLY,w
    movwf FSR
    movf MVF,w
    movwf INDF
    movlw STTO-STFROM
    addwf FSR,f
    movf MVT,w
    movwf INDF
    movlw STEC-STTO
    addwf FSR,f
    movf ECREG,w
    movwf INDF
    andlw 0x0F
    movwf ECREG
    movlw STSCORE-STEC
    addwf FSR,f
    movf PLY,w
    addwf FSR,f
    movf SCOREL,w
    movwf INDF
    incf FSR,f
    movf SCOREH,w
    movwf INDF
    movf NEWL,w
    movwf SCOREL
    movf NEWH,w
    movwf SCOREH
    movf FROMSQ,w
    movwf FSR
    clrf INDF
    movf TOSQ,w
    movwf FSR
    movf PIECE,w
    movwf INDF

    movlw 7
    andwf CAPT,w
    xorlw ROOK
    btfss ZERO
    GOTO(make_special)
    movf MVT,w
    CALL(lose_castling)

make_special:
    btfss PIECE,0               ; knights, bishops and queens
    GOTO(make_end)
    btfsc PIECE,1
    GOTO(make_king)
    btfss PIECE,2
    GOTO(make_pawn)
    movf MVF,w                  ; a rook
    CALL(lose_castling)

make_end:
    movlw STCAP
    addwf PLY,w
    movwf FSR
    movf CAPT,w
    movwf INDF
    comf SCOREL,f
    comf SCOREH,f
    incf SCOREL,f
    btfsc ZERO
    incf SCOREH,f
    OWN_KING
    movwf SIDE
    ; Without a previous check, only a piece that leaves a line to its king can expose it.
    btfsc NODE,F_CHECK
    GOTO(make_full)
    movf FROMSQ,w
    CALL(line_attacked)
make_test:
    andlw 1
    btfsc ZERO
    retlw 1
    CALL(unmake)
    retlw 0
make_full:
    CALL(attacked)
    GOTO(make_test)

make_pawn:
    movf MVF,w
    subwf MVT,w
    movwf TMP
    movf CAPT,f
    btfss ZERO
    GOTO(make_promotion)
    btfsc TMP,0                 ; an odd distance to an empty square
    GOTO(make_ep)
    btfss TMP,1                 ; 20 squares, not 10
    GOTO(make_double)
make_promotion:
    movf TOSQ,w
    addlw 256-(BOARD0+70)
    btfsc CARRY
    GOTO(make_queen)
    addlw 62                    ; TOSQ - (BOARD0 + 8)
    btfsc CARRY
    GOTO(make_end)
make_queen:
    bsf CAPT,F_PROMOTION
    movf TOSQ,w
    movwf FSR
    CALL(square_value)
    CALL(score_sub)
    movlw QUEEN-PAWN
    addwf PIECE,f
    movf PIECE,w
    movwf INDF
    PIECE_KEY PIECE,KEY
    movwf KEY
    CALL(square_value)
    CALL(score_add)
    GOTO(make_end)
make_double:
    movlw 256-59                ; the file + 1
    btfss WHITE_MOVES
    movlw 256-9
    addwf MVF,w
    movwf TMP
    swapf TMP,w
    iorwf ECREG,f
    GOTO(make_end)
make_ep:
    movlw 10
    btfss WHITE_MOVES
    movlw low(-10)
    addwf TOSQ,w
    movwf FSR
    PIECE_KEY INDF,KEY
    movwf KEY
    clrf INDF
    CALL(square_value)
    CALL(score_add)
    GOTO(make_full_later)

make_king:
    movf MVT,w
    btfss WHITE_MOVES
    GOTO(make_black_king)
    movwf KINGW
    bcf ECREG,0
    bcf ECREG,1
    GOTO(make_castling)
make_black_king:
    movwf KINGB
    bcf ECREG,2
    bcf ECREG,3
make_castling:
    bsf NODE,F_CHECK
    movf MVF,w
    subwf MVT,w
    xorlw 2
    btfsc ZERO
    GOTO(castle_short)
    xorlw 2^0xFE
    btfss ZERO
    GOTO(make_end)
    movlw 3                     ; the rook jumps 3 squares, from 2 squares away
    movwf STEP
    movlw low(-2)
    GOTO(make_rook)
castle_short:
    movlw low(-2)
    movwf STEP
    movlw 1
make_rook:
    addwf TOSQ,w
    movwf FSR
    PIECE_KEY INDF,KEY
    movwf KEY
    clrf INDF
    CALL(square_value)
    CALL(score_sub)
    movf STEP,w
    addwf FSR,f
    movlw ROOK
    iorwf SIDE,w
    movwf INDF
    CALL(square_value)
    CALL(score_add)
make_full_later:
    bsf NODE,F_CHECK
    movlw SPECIAL
    movwf CAPT
    GOTO(make_end)

; Takes back the move of ply.
_unmake:
    BANK3
unmake:
    movlw COLORS
    xorwf SIDE,f
    movlw STFROM
    addwf PLY,w
    movwf FSR
    movf INDF,w
    movwf MVF
    addlw BOARD0
    movwf FROMSQ
    movlw STTO-STFROM
    addwf FSR,f
    movf INDF,w
    movwf MVT
    addlw BOARD0
    movwf TOSQ
    movlw STCAP-STTO
    addwf FSR,f
    movf INDF,w
    movwf CAPT
    movlw STEC-STCAP
    addwf FSR,f
    movf INDF,w
    movwf ECREG
    movlw STSCORE-STEC
    addwf FSR,f
    movf PLY,w
    addwf FSR,f
    movf INDF,w
    movwf SCOREL
    incf FSR,f
    movf INDF,w
    movwf SCOREH

    movf TOSQ,w
    movwf FSR
    movf INDF,w
    movwf PIECE
    movlw QUEEN-PAWN
    btfsc CAPT,F_PROMOTION
    subwf PIECE,f
    movlw 0x1F
    andwf CAPT,w
    movwf INDF
    xorlw SPECIAL
    btfsc ZERO
    CALL(unmake_special)
    movf FROMSQ,w
    movwf FSR
    movf PIECE,w
    movwf INDF
    andlw 7
    xorlw KING
    btfss ZERO
    return
    movf MVF,w
    btfsc WHITE_MOVES
    movwf KINGW
    btfss WHITE_MOVES
    movwf KINGB
    return
unmake_special:
    clrf INDF
    btfsc PIECE,1
    GOTO(unmake_castling)
    movlw 10                    ; en passant: the pawn goes back
    btfss WHITE_MOVES
    movlw low(-10)
    addwf FSR,f
    movlw PAWN|COLORS
    xorwf SIDE,w
    movwf INDF
    return
unmake_castling:
    movf MVF,w
    subwf MVT,w
    movwf TMP
    movlw low(-1)
    btfsc TMP,7
    movlw 1
    addwf FSR,f
    clrf INDF
    movlw 2
    btfsc TMP,7
    movlw low(-3)
    addwf FSR,f
    movlw ROOK
    iorwf SIDE,w
    movwf INDF
    return

; Quiet moves use subroutines, which are slower than the macros of the captures but take much less
; flash. The subroutines set FOUND when the generator has to return.
STOP_IF_FOUND MACRO
    btfsc FOUND
    retlw 1
    ENDM

QLEAP MACRO step
    movlw low(step)
    CALL(quiet_leap)
    STOP_IF_FOUND
    ENDM

QRAY MACRO step
    movlw low(step)
    CALL(quiet_ray)
    STOP_IF_FOUND
    ENDM

; Checks the squares from FROMSQ in steps of W.
quiet_ray:
    movwf STEP
    movf FROMSQ,w
    movwf FSR
quiet_ray_next:
    movf STEP,w
    addwf FSR,f
    movf INDF,f
    btfss ZERO
    GOTO(quiet_piece)
    CALL(quiet_empty)
    btfss FOUND
    GOTO(quiet_ray_next)
    return

; Moves FSR by W and checks that square.
quiet_leap:
    addwf FSR,f
    movf INDF,f
    btfss ZERO
    GOTO(quiet_piece)

; FSR is an empty square that the piece can reach. Until the last move returned is found, only checks
; if this is that move. After it, checks if this is the next one.
quiet_empty:
    btfsc PASSED
    GOTO(quiet_test)
    movf FSR,w
    xorwf LASTT,w
    btfss ZERO
    return
    btfsc MATCHING
    bsf FOUND
    bsf PASSED
    return

; Sets FOUND if FSR is the wanted square and holds an enemy piece.
quiet_piece:
    btfss MATCHING
    return
match_piece:
    movf INDF,w
    andwf ABY,w
    btfsc ZERO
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
    GOTO(quiet_found)
    CALL(square_value)
    movwf TMP
    subwf LASTK,w
    btfss CARRY
    GOTO(quiet_better)
    btfss WANT_WORSE
    return
    GOTO(quiet_filtered)
quiet_better:
    btfss WANT_BETTER
    return
quiet_filtered:
    movf TMP,w
    movwf TOVALUE
quiet_found:
    bsf FOUND
    movlw BOARD0
    subwf FROMSQ,w
    movwf MVF
    movlw BOARD0
    subwf FSR,w
    movwf MVT
    return

quiet_start:                    ; W = mode
    andlw FILTERS
    iorwf FLAGS,f
    btfsc TMP,1
    bsf MATCHING
    movlw BOARD0
    btfss PASSED
    movf LASTF,w
    movwf FSR
    decf FSR,f
quiet_next:
    btfss WHITE_MOVES
    GOTO(quiet_black)
quiet_white:
    incf FSR,f
    btfss INDF,3                ; the cell after the border stops the loop
    GOTO(quiet_white)
    GOTO(quiet_own)
quiet_black:
    incf FSR,f
    btfss INDF,4
    GOTO(quiet_black)
quiet_own:
    movf FSR,w
    movwf FROMSQ
    movf INDF,w
    andlw 7
    btfsc ZERO
    retlw 0
    PIECE_KEY INDF,KEY
    movwf KEY
    CALL(square_value)
    movwf LASTK
    movf INDF,w
    andlw 7
    movwf TMP
    decfsz TMP,f
    GOTO(quiet_not_pawn)

    movlw low(-10)
    btfss WHITE_MOVES
    movlw 10
    addwf FSR,f
    movf INDF,f
    btfss ZERO
    GOTO(qpawn_sides)
    btfsc MATCHING              ; only a match looks for promotions here: G_CAPS returns them
    GOTO(qpawn_one)
    movf FSR,w
    addlw 256-(BOARD0+70)
    btfsc CARRY
    GOTO(quiet_done)
    addlw 62                    ; FSR - (BOARD0 + 8)
    btfss CARRY
    GOTO(quiet_done)
qpawn_one:
    CALL(quiet_empty)
    STOP_IF_FOUND
    movlw 256-(BOARD0+60)       ; two squares from the initial rank
    btfss WHITE_MOVES
    movlw 256-(BOARD0+10)
    addwf FROMSQ,w
    addlw 256-8
    btfsc CARRY
    GOTO(qpawn_sides)
    movlw low(-10)
    btfss WHITE_MOVES
    movlw 10
    addwf FSR,f
    movf INDF,f
    btfss ZERO
    GOTO(qpawn_sides)
    CALL(quiet_empty)
    STOP_IF_FOUND
qpawn_sides:
    btfss MATCHING
    GOTO(quiet_done)
    movlw low(-11)
    btfss WHITE_MOVES
    movlw 9
    addwf FROMSQ,w
    movwf FSR
    CALL(match_side)
    incf FSR,f
    incf FSR,f
    CALL(match_side)
    STOP_IF_FOUND
    retlw 0
match_side:
    movf FSR,w
    xorwf EPSQ,w
    btfss ZERO
    GOTO(match_piece)
    movf FSR,w
    xorwf LASTT,w
    btfsc ZERO
    bsf FOUND
    return

quiet_not_pawn:
    decfsz TMP,f
    GOTO(quiet_not_knight)
    movf FSR,w
    addlw 256-(BOARD0+10)
    btfss CARRY
    GOTO(quiet_knight_top)
    QLEAP -21
    QLEAP 2
    QLEAP 7
    QLEAP 4
    movf FROMSQ,w
    addlw 256-(BOARD0+70)
    btfsc CARRY
    GOTO(quiet_done)
quiet_knight_down:              ; from -8
    QLEAP 16
    QLEAP 4
    QLEAP 7
    QLEAP 2
    GOTO(quiet_done)
quiet_knight_top:
    movlw low(-8)
    addwf FSR,f
    GOTO(quiet_knight_down)
quiet_not_knight:
    decfsz TMP,f
    GOTO(quiet_slider)
    QLEAP -11
    QLEAP 2
    QLEAP 18
    QLEAP 2
    QLEAP -21
    QLEAP 9
    QLEAP 2
    QLEAP 9
    GOTO(castling)
quiet_slider:                   ; TMP is 1 for a bishop, 2 for a rook and 3 for a queen
    btfss TMP,0
    GOTO(quiet_rook)
    QRAY -11
    QRAY -9
    QRAY 9
    QRAY 11
    movf FROMSQ,w
    movwf FSR
    btfss INDF,1                ; clear in BISHOP, set in QUEEN
    GOTO(quiet_done)
quiet_rook:
    QRAY -10
    QRAY -1
    QRAY 1
    QRAY 10
quiet_done:
    btfsc MATCHING
    retlw 0
    movf FROMSQ,w
    movwf FSR
    GOTO(quiet_next)

; Castling from FROMSQ towards 'step'. make() checks that the destination is not attacked.
CASTLE MACRO bit_w,bit_b,step,far
    LOCAL ok,out
    btfss WHITE_MOVES
    goto ($+4) and 0x7FF
    btfss ECREG,bit_w
    GOTO(out)
    GOTO(ok)
    btfss ECREG,bit_b
    GOTO(out)
ok:
    movf FROMSQ,w
    movwf FSR
    movlw low(step)
    addwf FSR,f
    movf INDF,f
    btfss ZERO
    GOTO(out)
    addwf FSR,f
    movf INDF,f
    btfss ZERO
    GOTO(out)
    IF far
    addwf FSR,f
    movf INDF,f
    btfss ZERO
    GOTO(out)
    ENDIF
    movf FROMSQ,w
    movwf ASQ
    CALL(attacked)
    andlw 1
    btfss ZERO
    GOTO(out)
    movlw low(step)
    addwf ASQ,f
    CALL(attacked)
    andlw 1
    btfss ZERO
    GOTO(out)
    movlw low(step)
    addwf ASQ,w
    movwf FSR
    CALL(quiet_empty)
    STOP_IF_FOUND
out:
    ENDM
castling:
    CASTLE 0,2,1,0
    CASTLE 1,3,-1,1
    GOTO(quiet_done)

; The captures, in another page. Only offer_exchange and the quiet modes of _gen leave it.
    PSECT textcaps,class=CODE,local,delta=2,reloc=256

; There is a copy of the captures for each color, because testing one bit is the fastest way to find an
; enemy piece. 'enemy' is the bit of its color.
CLEAP MACRO enemy,step
    movlw low(step)
    addwf FSR,f
    btfsc INDF,enemy
    CALL(offer)
    ENDM

CRAY MACRO enemy,step
    LOCAL again
    movf FROMSQ,w
    movwf FSR
    movlw low(step)
again:
    addwf FSR,f
    movf INDF,f
    btfsc ZERO
    GOTO(again)
    btfsc INDF,enemy
    CALL(offer)
    ENDM

CAPS_DONE MACRO
    movf FROMSQ,w
    movwf FSR
    return
    ENDM

; The captures of the pieces that are not pawns. W is the piece type ^ PAWN.
CPIECE MACRO enemy
    LOCAL king,knight,top,down,diagonal,rook
    addwf PCL,f
    nop
    nop
    GOTO(king)
    GOTO(knight)
    GOTO(rook)
    GOTO(diagonal)
    nop
diagonal:
    CRAY enemy,-11
    CRAY enemy,-9
    CRAY enemy,9
    CRAY enemy,11
    movf FROMSQ,w
    movwf FSR
    btfss INDF,1                ; clear in BISHOP, set in QUEEN
    return
rook:
    CRAY enemy,-10
    CRAY enemy,-1
    CRAY enemy,1
    CRAY enemy,10
    CAPS_DONE
knight:
    movf FSR,w
    addlw 256-(BOARD0+10)
    btfss CARRY
    GOTO(top)
    CLEAP enemy,-21
    CLEAP enemy,2
    CLEAP enemy,7
    CLEAP enemy,4
    movf FROMSQ,w
    addlw 256-(BOARD0+70)
    btfsc CARRY
    GOTO(caps_done)
down:                           ; from -8
    CLEAP enemy,16
    CLEAP enemy,4
    CLEAP enemy,7
    CLEAP enemy,2
    CAPS_DONE
top:
    movlw low(-8)
    addwf FSR,f
    GOTO(down)
king:
    CLEAP enemy,-11
    CLEAP enemy,2
    CLEAP enemy,18
    CLEAP enemy,2
    CLEAP enemy,-21
    CLEAP enemy,9
    CLEAP enemy,2
    CLEAP enemy,9
    CAPS_DONE
    ENDM

; The captures of the piece at FSR, of the color 'own'. Most pawns have nothing to capture, so one test
; covers both sides. 'left' and 'right' are the steps to them, and 'limit' is where its last row before
; the promotion starts or ends.
CAPS MACRO own,enemy,left,right,limit
    LOCAL piece
    movf FSR,w
    movwf FROMSQ
    movf INDF,w
    xorlw own|PAWN
    btfss ZERO
    GOTO(piece)
    movlw low(left)
    addwf FSR,f
    movf INDF,w
    incf FSR,f
    incf FSR,f
    iorwf INDF,w
    iorwf EPMASK,w
    andlw enemy
    btfss ZERO
    GOTO(caps_pawn)
    movf FROMSQ,w
    movwf FSR
    addlw 256-(BOARD0+limit)
    IF limit eq 20
    btfsc CARRY
    ELSE
    btfss CARRY
    ENDIF
    return
    movlw low(right)
    addwf FSR,f
    GOTO(caps_pawn)
piece:
    ENDM

; The computed jumps of both copies must stay in the first 256 words of this section.
caps_white_own:
    CAPS WHITE,BLACK,-11,-9,20
    CPIECE 4
caps_black_own:
    CAPS BLACK,WHITE,9,11,60
    CPIECE 3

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
    GOTO(offer_new)
    btfsc PASSED
    GOTO(offer_new)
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
    btfss CARRY
    GOTO(offer_better)
    movf TMP,w
    subwf MINK,w
    btfss CARRY
    bsf MORE_CAPTURES           ; perhaps: it may lose material
    return
offer_better:
    btfsc ONLY_GOOD
    GOTO(offer_exchange)
offer_accept:
    btfsc ONE_CAPTURE
    bsf MORE_CAPTURES
    bsf ONE_CAPTURE
    movf TMP,w
    movwf BESTK
    movf FROMSQ,w
    movwf MVF
    movf FSR,w
    movwf MVT
    return

; Rejects a piece that takes a cheaper, defended one. Types are in order of value, but a bishop for a
; knight is an even trade.
offer_exchange:
    movf FSR,w
    movwf ASQ
    movf FROMSQ,w
    movwf FSR
    movlw 7
    andwf INDF,w
    subwf TMP,w
    btfsc CARRY
    GOTO(offer_even)
    btfsc INDF,0                ; a rook or a king, and the king never loses material
    btfsc INDF,2
    GOTO(offer_defended)
    GOTO(offer_even)
offer_defended:
    btfsc TMP,1                 ; the victim may be a knight
    GOTO(offer_minor)
offer_test:
    PAGESEL attacked
    CALL(attacked)
    andlw 1
    movlw high(caps_white_own)
    movwf PCLATH
    btfss ZERO
    GOTO(offer_reject)
offer_even:
    movf ASQ,w
    movwf FSR
    GOTO(offer_accept)
offer_minor:
    movlw 7
    andwf INDF,w
    xorlw BISHOP
    btfsc ZERO
    GOTO(offer_even)
    GOTO(offer_test)
offer_reject:
    movf ASQ,w
    movwf FSR
    return

; Calls 'own' for the pieces with this color bit, two rows per pass, skipping the OFF cells.
SCAN MACRO color,own
    LOCAL rows
rows:
    REPT 2
    REPT 8
    btfsc INDF,color
    CALL(own)
    incf FSR,f
    ENDM
    incf FSR,f
    incf FSR,f
    ENDM
    movf FSR,w
    xorlw BOARDEND+2
    btfss ZERO
    GOTO(rows)
    ENDM

; W = mode, one of G_* in engine.c.
_gen:
    BANK3
    movwf TMP
    clrf TOVALUE
    clrf FLAGS
    incf MVF,w
    btfsc ZERO
    bsf PASSED
    movlw BOARD0
    addwf MVF,w
    movwf LASTF
    movlw BOARD0
    addwf MVT,w
    movwf LASTT
    movlw COLORS
    xorwf SIDE,w
    movwf ABY
    clrf EPSQ
    clrf EPMASK
    swapf ECREG,w
    andlw 0x0F
    btfsc ZERO
    GOTO(gen_noep)
    addlw BOARD0+19
    btfss WHITE_MOVES
    addlw 30
    movwf EPSQ
    movlw COLORS
    movwf EPMASK
gen_noep:
    movlw 0x8F                  ; the bits of G_MATCH, G_QUIET, G_BETTER and G_WORSE
    andwf TMP,w
    btfsc TMP,4
    GOTO(caps_good)
    btfsc ZERO
    GOTO(caps_start)
    PAGESEL quiet_start
    GOTO(quiet_start)
caps_good:
    bsf ONLY_GOOD
caps_start:
    movwf MINK
    movwf BESTK
    movlw QUEEN+1               ; no last capture: any victim is new
    btfsc PASSED
    GOTO(caps_scan)
    movf LASTF,w
    movwf FSR
    movf INDF,w
    andlw 7
    xorlw PAWN
    btfss ZERO
    GOTO(lk_piece)
    movf MVT,w
    addlw 256-70
    btfsc CARRY
    GOTO(lk_promotion)
    addlw 62                    ; MVT - 8
    btfsc CARRY
    GOTO(lk_piece)
lk_promotion:
    movlw QUEEN                 ; promotions count as a queen
    GOTO(caps_scan)
lk_piece:
    movf LASTT,w
    movwf FSR
    movf INDF,w
    btfsc ZERO
    movlw PAWN                  ; en passant
    andlw 7
    movwf LASTK
    xorlw PAWN
    btfss ZERO
    GOTO(caps_from_start)
    movlw BOARD0                ; the pieces before the last one have nothing left to capture
    movwf FSR
caps_skip:
    movlw 20                    ; SCAN takes two rows
    addwf FSR,w
    subwf LASTF,w
    btfss CARRY
    GOTO(caps_color)
    movlw 20
    addwf FSR,f
    GOTO(caps_skip)
caps_scan:
    movwf LASTK
caps_from_start:
    movlw BOARD0
    movwf FSR
caps_color:
    movlw high(caps_white_own)
    movwf PCLATH
    btfss WHITE_MOVES
    GOTO(caps_black)
    SCAN 3,caps_white_own
    GOTO(caps_end)
caps_black:
    SCAN 4,caps_black_own
caps_end:
    movf BESTK,w
    xorwf MINK,w
    btfsc ZERO
    retlw 0
    movlw BOARD0
    subwf MVF,f
    subwf MVT,f
    movf BESTK,w
    return

; The captures of a pawn. FSR is the square on its right side.
CPSIDE MACRO
    movf INDF,w
    andwf ABY,w
    btfss ZERO
    CALL(offer)
    movf FSR,w
    xorwf EPSQ,w
    movlw PAWN
    btfsc ZERO
    CALL(offer_key)
    ENDM

CPPROMO MACRO
    movf INDF,w
    andwf ABY,w
    movlw QUEEN
    btfss ZERO
    CALL(offer_key)
    ENDM

caps_pawn:
    decf FSR,f
    movf FSR,w
    addlw 256-(BOARD0+70)
    btfsc CARRY
    GOTO(caps_promotion)
    addlw 62                    ; FSR - (BOARD0 + 8)
    btfss CARRY
    GOTO(caps_promotion)
    decf FSR,f
    CPSIDE
    incf FSR,f
    incf FSR,f
    CPSIDE
    GOTO(caps_done)
caps_promotion:
    movf INDF,f
    movlw QUEEN
    btfsc ZERO
    CALL(offer_key)
    decf FSR,f
    CPPROMO
    incf FSR,f
    incf FSR,f
    CPPROMO
    GOTO(caps_done)

caps_done:
    movf FROMSQ,w
    movwf FSR
    return

    PSECT texthash,class=CODE,local,delta=2
; Fills the cells around the board, before the first move. They need a value without a color, different
; from 0. The first four above the board are the registers EEDATA, EEADR, EEDATH and EEADRH, which are
; free because nothing uses the EEPROM. EEADRH has only 5 bits, so the value is a type that does not
; exist. Below the board there is st_move_count.
;
; The cell after the border looks like an own piece of type 0 for both sides, to stop the quiet moves.
; Its address, 0x170, is a mirror of 0x70. SimulIDE does not know that when FSR is used, so it must be
; written with FSR too.
NO_MOVES equ 0x20
_init_border:
    BANK3
    movlw low(_border_top-4)
    movwf FSR
border_above:
    movlw 7
    movwf INDF
    incf FSR,f
    movf FSR,w
    xorlw BOARD0
    btfss ZERO
    GOTO(border_above)
    movlw BOARDEND
    movwf FSR
border_below:
    movlw NO_MOVES
    movwf INDF
    incf FSR,f
    movf FSR,w
    xorlw low(_border_end)
    btfss ZERO
    GOTO(border_below)
    movlw COLORS
    movwf INDF
    return

; Leaves in the first two bytes of asm_work the hash of the position. See hash_board() in engine.c.
_hash_board:
    BANK3
    movf SIDE,w
    movwf LASTF
    clrf LASTT
    movlw BOARD0
    movwf FSR
hash_next:
    bcf CARRY
    rlf LASTF,f
    rlf LASTT,f
    btfss CARRY
    GOTO(hash_piece)
    movlw 0x21
    xorwf LASTF,f
    movlw 0x10
    xorwf LASTT,f
hash_piece:
    movf INDF,w
    xorwf LASTF,f
    incf FSR,f
    movf FSR,w
    xorlw BOARDEND
    btfss ZERO
    GOTO(hash_next)
    return

    END
