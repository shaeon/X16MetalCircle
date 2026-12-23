; term.s - a very small terminal for the X16's serial/network card, to try the modem:
; LOAD"TERM.PRG" and RUN. 115200 baud, 8N1, hardware flow control, ISO characters.
; F1 leaves. For BBSs with colours and graphics use a real one (ROMTERM, by David Murray).
;
; ca65 -t none term.s && ld65 -C term.cfg term.o -o TERM.PRG
; License: GPL-3.0-or-later (part of X16MetalCircle)

CHROUT = $FFD2
GETIN  = $FFE4
UART   = $9FE0
ptr    = $22

	.segment "LOADADDR"
	.word $0801
	.code
	.word next, 10                  ; 10 SYS 2061
	.byte $9E, "2061", 0
next:	.word 0

start:	lda #$0F                        ; ISO mode
	jsr CHROUT
	lda #$93                        ; clear
	jsr CHROUT
	ldx #0
@t:	lda text,x
	beq @u
	jsr CHROUT
	inx
	bne @t

@u:	lda #$80                        ; divisor 8: 115200
	sta UART+3
	lda #8
	sta UART
	stz UART+1
	lda #$03                        ; 8N1
	sta UART+3
	lda UART+7                      ; is there a card? the scratch register remembers
	lda #$5A
	sta UART+7
	cmp UART+7
	bne nocard
	lda #$87                        ; FIFO on and empty, level 8
	sta UART+2
	lda #$23                        ; DTR, RTS, automatic flow control
	sta UART+4

loop:	lda UART+5
	lsr
	bcc @key
	lda UART
	cmp #10                         ; CR already goes to the next line
	beq loop
	cmp #8                          ; backspace: left, blank, left
	beq @bs
	cmp #127
	beq @bs
	jsr CHROUT
	bra loop
@bs:	lda #$9D
	jsr CHROUT
	lda #' '
	jsr CHROUT
	lda #$9D
	jsr CHROUT
	bra loop
@key:	jsr GETIN
	beq loop
	cmp #$85                        ; F1
	beq done
	cmp #$14                        ; DEL
	bne @send
	lda #8
@send:	pha
@w:	lda UART+5
	and #$20
	beq @w
	pla
	sta UART
	bra loop

nocard:	ldx #0
@t:	lda none,x
	beq done
	jsr CHROUT
	inx
	bne @t
done:	rts

text:	.byte "X16 TERMINAL, 115200 (F1: LEAVE). TRY ATI, OR ATDT", 34, "HOST:PORT", 34, 13, 0
none:	.byte "NO CARD AT $9FE0", 13, 0
