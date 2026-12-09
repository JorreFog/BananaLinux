; stress-c64: BananaOS's Commodore 64 stress program (own code, GPL-3.0-or-later), ca65.
; A PAL C64 game-like load in 6 scenes, ~25 s each (1250 frames), looped, no input needed, fixed seed. One logic tick
; per frame (the raster IRQ at line 250). Top line: scene name, frame counter, lag (frames whose logic overran) and
; the scene's running hash; the last line keeps each finished scene's hash (scene order) so a build that draws or
; times anything differently shows different numbers. See README.md for what each scene models.
;   0 title    text + colour cycling, 8 sprites on sine paths, 3-voice SID music with a filter sweep
;   1 shooter  smooth horizontal scroll (coarse shift of 20 rows + colour RAM every 8 px: a frame-long spike),
;              24 sprites multiplexed in 3 raster bands, a status bar split, music + noise effects
;   2 raster   colour bars changed on every line of a 64-line band, FLD bounce ($D011), sprites over it
;   3 digi     4-bit samples into $D418 from CIA2 timer NMIs at ~7.8 kHz (speech/drums), text scroller
;   4 bitmap   multicolour bitmap, a rotating wire shape drawn (Bresenham) and erased each frame, sprites
;   5 loads    KERNAL LOAD of a 32-block file from drive 8 (true drive emulation) while the IRQ plays music
.setcpu "6502"
; text as screen codes (A-Z = 1-26, digits and space as they are)
.repeat 26, I
        .charmap $41+I, $01+I
.endrepeat

SCREEN   = $0400
COLRAM   = $D800
BITMAP   = $2000
SPRDATA  = $3F40            ; 3 sprite shapes after the bitmap's 8000 bytes, pointers $FD..$FF
RESULTS  = $C000            ; scene hashes, 2 bytes each
LOADBUF  = $5000            ; the loaded file lands here
FRAMES_PER_SCENE = 1250
NSCENES  = 6

.segment "ZEROPAGE"
frame:    .res 2            ; frames in this scene
total:    .res 2
lag:      .res 1
scene:    .res 1
tick:     .res 1            ; set by the frame IRQ, cleared by the main loop
hash:     .res 2
seed:     .res 2
ptr:      .res 2
ptr2:     .res 2
tmp:      .res 4
fine:     .res 1            ; fine scroll 0..7
mapx:     .res 1
bandidx:  .res 1
fld:      .res 1
spos:     .res 2            ; digi sample pointer
x0:       .res 1
y0:       .res 1
x1:       .res 1
y1:       .res 1
dx:       .res 1
dy:       .res 1
sx:       .res 1
sy:       .res 1
err:      .res 1
ang:      .res 1
musicpos: .res 1
musicdel: .res 1
sweep:    .res 1
loaded:   .res 1
busy:     .res 1

.segment "EXEHDR"
        .word basend, 2026
        .byte $9e, "2061", 0    ; SYS 2061
basend: .word 0

.segment "CODE"
start:
        sei
        lda #$36                ; BASIC out, KERNAL + I/O in (the LOAD scene uses the KERNAL)
        sta $01
        lda #$7f
        sta $dc0d               ; no CIA1 timer IRQ: raster IRQs only
        sta $dd0d
        lda $dc0d
        lda $dd0d
        lda #<irq
        sta $0314
        lda #>irq
        sta $0315
        lda #<nmi
        sta $0318
        lda #>nmi
        sta $0319
        lda #$01
        sta $d01a
        lda #$1b
        sta $d011
        lda #250
        sta $d012
        lda #$ff
        sta $d019
        ldx #0
        stx scene
        stx total
        stx total+1
        lda #$5a
        sta seed
        lda #$a5
        sta seed+1
        ldx #(NSCENES*2-1)
        lda #0
:       sta RESULTS,x
        dex
        bpl :-
        jsr makesprites
        jsr makesample
        jsr sidinit
        jsr enter
        cli
mainloop:
        lda tick
        beq mainloop
        lda #0
        sta tick
        lda #1
        sta busy
        jsr logic
        lda #0
        sta busy
        lda scene
        cmp #5
        bne mainloop
        lda loaded              ; scene 5: a LOAD every 4 s (it takes most of that with the stock serial routines)
        bne mainloop
        jsr doload
        jmp mainloop

; ---- the frame IRQ: music, counters, the scene's raster work --------------------------------------------------------
irq:
        lda $d019
        sta $d019
        bmi :+
        jmp $ea81
:       lda $d012
        cmp #240
        bcs frameirq
        jmp bandirq             ; (a band/split IRQ above line 200)
frameirq:
        lda tick                ; the logic didn't take the last tick: a lag frame
        beq :+
        inc lag
:       lda #1
        sta tick
        inc frame
        bne :+
        inc frame+1
:       inc total
        bne :+
        inc total+1
:       lda scene
        cmp #3
        beq :+                  ; (the digi scene's music is the samples)
        jsr music
:       jsr setbands
        jmp $ea81

; the next band's raster line and job (sprites multiplexed, the status bar split, the raster bars)
bandirq:
        ldx bandidx
        lda scene
        cmp #1
        bne @notshoot
        ; shooter: bands 0,1,2 move the 8 sprites down; band 3 = status bar (no fine scroll)
        cpx #3
        beq @status
        lda bandy,x
        clc
        adc #22
        ldy #14
:       sta $d001,y
        dey
        dey
        bpl :-
        txa
        and #1
        clc
        adc #$fe                ; the bands' shapes: $FE, $FF, $FE
        ldy #7
:       sta SCREEN+$3f8,y
        dey
        bpl :-
        inc bandidx
        ldx bandidx
        lda bandy,x
        sta $d012
        jmp $ea81
@status:
        lda #$c8
        sta $d016
        lda #0
        sta $d015
        lda #250
        sta $d012
        jmp $ea81
@notshoot:
        cmp #2
        bne @done
        ; raster bars: a colour per line for 64 lines (cycle-timed loop, badlines and all, as a demo's bars)
        ldy #0
@bars:  lda $d012
:       cmp $d012
        beq :-
        tya
        clc
        adc frame
        and #$0f
        tax
        lda barcol,x
        sta $d020
        sta $d021
        iny
        cpy #64
        bne @bars
        lda #0
        sta $d020
        lda #6
        sta $d021
        lda #250
        sta $d012
@done:  jmp $ea81

setbands:
        lda #0
        sta bandidx
        lda scene
        cmp #1
        bne :+
        lda #$ff
        sta $d015
        lda fine
        ora #$c0
        sta $d016
        lda bandy
        sta $d012
        rts
:       cmp #2
        bne :+
        lda #90
        sta $d012
        lda fld                 ; FLD: the first text row pushed down (the YSCROLL dance games use for bounces)
        and #7
        ora #$18
        sta $d011
        rts
:       lda #250
        sta $d012
        rts

; ---- the frame's logic, per scene -----------------------------------------------------------------------------------
logic:
        jsr showline
        lda scene
        asl
        tax
        lda scenejobs,x
        sta ptr
        lda scenejobs+1,x
        sta ptr+1
        jsr jmpptr
        ; the hash: frame, seed, sprite 0 x, fine scroll, the sample pointer
        lda hash
        asl
        rol hash+1
        adc #0
        eor frame
        eor seed
        eor $d000
        eor fine
        eor spos
        sta hash
        ; next scene?
        lda frame+1
        cmp #>FRAMES_PER_SCENE
        bcc @stay
        lda frame
        cmp #<FRAMES_PER_SCENE
        bcc @stay
        jsr leave
        inc scene
        lda scene
        cmp #NSCENES
        bcc :+
        lda #0
        sta scene
:       jsr enter
@stay:  rts
jmpptr: jmp (ptr)

rand:   lda seed                ; 16-bit Galois LFSR
        lsr seed+1
        ror seed
        bcc :+
        lda seed+1
        eor #$b4
        sta seed+1
:       lda seed
        rts

; ---- scene entry/exit -----------------------------------------------------------------------------------------------
enter:
        sei
        lda #0
        sta frame
        sta frame+1
        sta lag
        sta hash
        sta hash+1
        sta fine
        sta mapx
        sta loaded
        sta $d020
        lda #6
        sta $d021
        lda #$1b
        sta $d011
        lda #$15
        sta $d018
        lda #$c8
        sta $d016
        lda #$ff
        sta $d015
        jsr clearscreen
        lda scene
        cmp #1
        bne :+
        jsr fillmap
:       lda scene
        cmp #3
        bne :+
        jsr digion
:       lda scene
        cmp #4
        bne :+
        jsr bitmapon
:       lda #250
        sta $d012
        cli
        rts

leave:
        sei
        lda scene               ; the scene's hash into RESULTS and on the last line
        asl
        tax
        lda hash
        sta RESULTS,x
        lda hash+1
        sta RESULTS+1,x
        lda scene
        cmp #3
        bne :+
        jsr digioff
:       lda scene
        cmp #4
        bne :+
        jsr bitmapoff
:       cli
        rts

clearscreen:
        ldx #0
:       lda #32
        sta SCREEN,x
        sta SCREEN+$100,x
        sta SCREEN+$200,x
        sta SCREEN+$2e8,x
        lda #1
        sta COLRAM,x
        sta COLRAM+$100,x
        sta COLRAM+$200,x
        sta COLRAM+$2e8,x
        inx
        bne :-
        ldx #7
        lda #$fd
:       sta SCREEN+$3f8,x
        dex
        bpl :-
        jsr showresults
        rts

; ---- scene 0: title -------------------------------------------------------------------------------------------------
s_title:
        ldx #0
:       lda titletext,x
        beq :+
        sta SCREEN+40*10+8,x
        txa
        clc
        adc frame
        lsr
        lsr
        and #$0f
        tay
        lda barcol,y
        sta COLRAM+40*10+8,x
        inx
        bne :-
:       jmp sprites_sine

sprites_sine:
        ldx #0
        ldy #0
@l:     txa
        asl
        asl
        asl
        asl
        adc frame
        tay
        lda sine,y
        sta $d000,x
        tya
        adc #64
        tay
        lda sine,y
        lsr
        adc #60
        sta $d001,x
        inx
        inx
        cpx #16
        bne @l
        lda #0
        sta $d010
        rts

; ---- scene 1: shooter -----------------------------------------------------------------------------------------------
s_shoot:
        ldx #0                  ; the 8 sprites' x (each band reuses them with new y and shapes)
:       txa
        asl
        asl
        asl
        asl
        asl
        adc frame
        sta $d000,x
        inx
        inx
        cpx #16
        bne :-
        lda frame
        and #15
        bne :+
        jsr sfx                 ; a shot/explosion every 16 frames
:       dec fine
        lda fine
        and #7
        sta fine
        cmp #7
        bne :+
        jsr coarse              ; 8 px moved: the rows shifted a column (the spike)
:       rts

coarse:
        ldx #0
@row:   lda rowlo,x
        sta ptr
        lda rowhi,x
        sta ptr+1
        lda ptr
        sta ptr2
        lda ptr+1
        clc
        adc #(>COLRAM - >SCREEN)
        sta ptr2+1
        ldy #0
:       iny
        lda (ptr),y
        dey
        sta (ptr),y
        iny
        lda (ptr2),y
        dey
        sta (ptr2),y
        iny
        cpy #39
        bne :-
        jsr rand                ; the new column: the map's next tile
        and #3
        tay
        lda tiles,y
        ldy #39
        sta (ptr),y
        lda frame
        and #7
        ora #8
        sta (ptr2),y
        inx
        cpx #20
        bne @row
        inc mapx
        rts

fillmap:
        ldx #0
:       jsr rand
        and #3
        tay
        lda tiles,y
        sta SCREEN+80,x
        sta SCREEN+80+$100,x
        sta SCREEN+80+$200,x
        sta SCREEN+80+$220,x
        lda #9
        sta COLRAM+80,x
        sta COLRAM+80+$100,x
        sta COLRAM+80+$200,x
        sta COLRAM+80+$220,x
        inx
        bne :-
        rts

; ---- scene 2: raster bars + FLD -------------------------------------------------------------------------------------
s_raster:
        ldx frame
        lda sine,x
        lsr
        lsr
        lsr
        lsr
        lsr
        sta fld
        ldx #0
:       lda rastertext,x
        beq :+
        sta SCREEN+40*20+6,x
        inx
        bne :-
:       jmp sprites_sine

; ---- scene 3: digi --------------------------------------------------------------------------------------------------
s_digi:
        ldx #0                  ; a scrolling line of text (one char per 4 frames)
        lda frame
        lsr
        lsr
        sta tmp
:       txa
        clc
        adc tmp
        and #63
        tay
        lda digitext,y
        sta SCREEN+40*12,x
        inx
        cpx #40
        bne :-
        rts

digion:
        lda #$0f
        sta $d418
        lda #<126               ; ~7.8 kHz from the PAL clock (985248 / 126)
        sta $dd04
        lda #>126
        sta $dd05
        lda #$81
        sta $dd0d
        lda #$11
        sta $dd0e
        lda #<SAMPLE
        sta spos
        lda #>SAMPLE
        sta spos+1
        rts
digioff:
        lda #$7f
        sta $dd0d
        lda #0
        sta $dd0e
        lda $dd0d
        jmp sidinit

nmi:    pha                     ; the sample: one nibble per NMI (KERNAL's NMI entry saved nothing: we do)
        tya
        pha
        lda $dd0d
        ldy #0
        lda (spos),y
        sta $d418
        inc spos
        bne :+
        inc spos+1
        lda spos+1
        cmp #>(SAMPLE+$1000)
        bne :+
        lda #>SAMPLE
        sta spos+1
:       pla
        tay
        pla
        rti

; ---- scene 4: bitmap vectors ----------------------------------------------------------------------------------------
bitmapon:
        lda #0
        tax
        sta ptr
        lda #>BITMAP
        sta ptr+1
        ldy #0
:       sta (ptr),y             ; clear 8 KB
        iny
        bne :-
        inc ptr+1
        ldx ptr+1
        cpx #>(BITMAP+$2000)
        bne :-
        ldx #0
:       lda #$5e                ; multicolour: the screen's colours (5/14), colour RAM 1
        sta SCREEN,x
        sta SCREEN+$100,x
        sta SCREEN+$200,x
        sta SCREEN+$2e8,x
        lda #1
        sta COLRAM,x
        sta COLRAM+$100,x
        sta COLRAM+$200,x
        sta COLRAM+$2e8,x
        inx
        bne :-
        lda #$3b
        sta $d011
        lda #$d8
        sta $d016
        lda #$18
        sta $d018
        jmp makesprites         ; (the 8 KB clear took the shapes at $3F40 with it)
bitmapoff:
        lda #$1b
        sta $d011
        lda #$c8
        sta $d016
        lda #$15
        sta $d018
        rts

s_bitmap:
        lda #0                  ; erase the last shape (draw it again in colour 0), then the new one
        sta pen
        jsr shape
        inc ang
        lda #$aa
        sta pen
        jsr shape
        jmp sprites_sine

shape:  ldx #0                  ; 6 points around a circle at ang, joined
@e:     stx tmp+2
        txa
        asl
        asl
        asl
        asl
        asl
        asl                     ; x*64 -> 0,64,128,192,0,64 (a hexagon-ish star: points 0..5)
        clc
        adc ang
        sta tmp
        tay
        lda sine,y
        lsr
        clc
        adc #16
        sta x0
        tya
        adc #64
        tay
        lda sine,y
        lsr
        adc #36
        sta y0
        lda tmp
        clc
        adc #107
        tay
        lda sine,y
        lsr
        clc
        adc #16
        sta x1
        tya
        adc #64
        tay
        lda sine,y
        lsr
        adc #36
        sta y1
        jsr line
        ldx tmp+2
        inx
        cpx #6
        bne @e
        rts

pen:    .byte $aa
; Bresenham in multicolour pixels (x 0..159, y 0..199): plot() sets the 2-bit pixel to pen's pattern
line:   lda x1
        sec
        sbc x0
        bcs :+
        eor #$ff
        adc #1
        ldy #$ff
        bne :++
:       ldy #1
:       sta dx
        sty sx
        lda y1
        sec
        sbc y0
        bcs :+
        eor #$ff
        adc #1
        ldy #$ff
        bne :++
:       ldy #1
:       sta dy
        sty sy
        lda dx
        cmp dy
        bcc @ysteep
        lsr
        sta err
        ldx dx
@xl:    jsr plot
        lda x0
        clc
        adc sx
        sta x0
        lda err
        sec
        sbc dy
        sta err
        bcs :+
        adc dx
        sta err
        lda y0
        clc
        adc sy
        sta y0
:       dex
        bpl @xl
        rts
@ysteep:
        lda dy
        lsr
        sta err
        ldx dy
@yl:    jsr plot
        lda y0
        clc
        adc sy
        sta y0
        lda err
        sec
        sbc dx
        sta err
        bcs :+
        adc dy
        sta err
        lda x0
        clc
        adc sx
        sta x0
:       dex
        bpl @yl
        rts

plot:   lda y0                  ; address = BITMAP + (y/8)*320 + (x/4)*8 + (y&7)
        cmp #200
        bcs @out
        lsr
        lsr
        lsr
        tay
        lda bmrowlo,y
        sta ptr
        lda bmrowhi,y
        sta ptr+1
        lda x0
        cmp #160
        bcs @out
        and #$fc
        asl
        bcc :+
        inc ptr+1
        clc
:       adc ptr
        sta ptr
        bcc :+
        inc ptr+1
:       lda y0
        and #7
        tay
        lda x0
        and #3
        sta tmp+3
        stx tmp+1
        ldx tmp+3
        lda (ptr),y
        and pixmask,x
        sta tmp+3
        lda pen
        and pixbits,x
        ora tmp+3
        sta (ptr),y
        ldx tmp+1
@out:   rts

; ---- scene 5: loads -------------------------------------------------------------------------------------------------
s_load:
        jmp sprites_sine

doload: lda #1
        sta loaded
        lda #8                  ; LOAD "DATA",8,0 to LOADBUF
        ldx #8
        ldy #0
        jsr $ffba               ; SETLFS
        lda #4
        ldx #<dataname
        ldy #>dataname
        jsr $ffbd               ; SETNAM
        lda #0
        ldx #<LOADBUF
        ldy #>LOADBUF
        jsr $ffd5               ; LOAD
        lda $90                 ; the status into the hash (a failed load shows)
        eor hash+1
        sta hash+1
        lda LOADBUF+100
        eor hash+1
        sta hash+1
        lda frame               ; the next LOAD at the next multiple of 200 frames (4 s)
        clc
        adc #200
        sta nextload
        lda frame+1
        adc #0
        sta nextload+1
        rts
nextload: .word 0

; scene 5's logic also re-arms the load once the frame passes nextload
s_load2:
        lda frame+1
        cmp nextload+1
        bcc :+
        lda frame
        cmp nextload
        bcc :+
        lda #0
        sta loaded
:       jmp sprites_sine

; ---- SID: a 3-voice tune (bass, arpeggio, lead) with a filter sweep, and a noise effect ----------------------------
sidinit:
        ldx #$18
        lda #0
:       sta $d400,x
        dex
        bpl :-
        lda #$0f
        sta $d418
        lda #$09
        sta $d405
        sta $d40c
        lda #$00
        sta $d413
        lda #$a8
        sta $d406
        sta $d40d
        lda #$f8
        sta $d414
        lda #$08
        sta $d403
        sta $d40a
        lda #$f1                ; filter on voice 1, resonance $f
        sta $d417
        lda #$1f                ; low pass + volume 15
        sta $d418
        lda #0
        sta musicpos
        sta musicdel
        rts

music:  inc sweep               ; the filter cutoff sweeps every frame
        lda sweep
        tax
        lda sine,x
        sta $d416
        dec musicdel
        bpl @arp
        lda #5                  ; a step every 6 frames
        sta musicdel
        inc musicpos
        lda musicpos
        and #31
        tax
        lda bassline,x          ; voice 1: bass (pulse, filtered)
        tay
        lda freqlo,y
        sta $d400
        lda freqhi,y
        sta $d401
        lda #$40
        sta $d404
        lda #$41
        sta $d404
        lda leadline,x          ; voice 2: lead (saw)
        beq @arp
        tay
        lda freqlo+12,y
        sta $d407
        lda freqhi+12,y
        sta $d408
        lda #$20
        sta $d40b
        lda #$21
        sta $d40b
@arp:   lda frame               ; voice 3 arpeggio unless an effect plays (pulse, a chord every frame)
        and #3
        tax
        lda musicpos
        and #31
        tay
        lda bassline,y
        clc
        adc arpoff,x
        adc #12
        tay
        lda freqlo,y
        sta $d40e
        lda freqhi,y
        sta $d40f
        lda #$41
        sta $d412
        rts

sfx:    lda #$00                ; noise burst on voice 3 (the arpeggio takes it back next frame)
        sta $d40e
        lda #$08
        sta $d40f
        lda #$81
        sta $d412
        rts

; ---- the top and bottom lines ---------------------------------------------------------------------------------------
showline:
        lda scene
        asl
        asl
        asl
        tax
        ldy #0
:       lda scenenames,x
        sta SCREEN,y
        lda #7
        sta COLRAM,y
        inx
        iny
        cpy #8
        bne :-
        lda frame+1
        jsr hexat
        lda frame
        jsr hexat
        iny
        lda lag
        jsr hexat
        iny
        lda hash+1
        jsr hexat
        lda hash
        jmp hexat

hexat:  pha                     ; A as 2 hex digits at SCREEN+y (y += 2)
        lsr
        lsr
        lsr
        lsr
        tax
        lda hexdig,x
        sta SCREEN,y
        iny
        pla
        and #$0f
        tax
        lda hexdig,x
        sta SCREEN,y
        iny
        rts

showresults:                    ; the finished scenes' hashes on line 24
        ldx #0
        ldy #0
:       lda RESULTS+1,x
        jsr hexbot
        lda RESULTS,x
        jsr hexbot
        iny
        inx
        inx
        cpx #(NSCENES*2)
        bne :-
        rts
hexbot: pha
        lsr
        lsr
        lsr
        lsr
        stx tmp+1
        tax
        lda hexdig,x
        sta SCREEN+40*24,y
        iny
        pla
        and #$0f
        tax
        lda hexdig,x
        sta SCREEN+40*24,y
        iny
        ldx tmp+1
        rts

; ---- data made at the start -----------------------------------------------------------------------------------------
makesprites:
        ldx #0                  ; 3 shapes: a ship, an enemy, a ring (procedural)
:       txa
        and #$3f
        cmp #63
        bcs @z
        tay
        lda shapepat,y
        sta SPRDATA,x
        eor #$ff
        sta SPRDATA+$40,x
        lda shapepat,y
        and #$3c
        sta SPRDATA+$80,x
@z:     inx
        cpx #64
        bne :-
        ldx #7
:       lda sprcol,x
        sta $d027,x
        dex
        bpl :-
        lda #0
        sta $d01c
        sta $d017
        sta $d01d
        rts

SAMPLE = $6000                  ; 4 KB of 4-bit samples: a decaying drum hit and a vowel-like buzz, generated
makesample:
        lda #<SAMPLE
        sta ptr
        lda #>SAMPLE
        sta ptr+1
        ldx #0
@pg:    ldy #0
:       tya
        eor ptr+1
        and #$1f
        tax
        lda sine+0,x
        lsr
        lsr
        lsr
        lsr
        sta tmp
        tya
        lsr
        lsr
        lsr
        lsr
        eor #$0f
        and tmp
        ora #$10                ; (the filter bits stay off; volume nibble = sample)
        and #$1f
        sta (ptr),y
        iny
        bne :-
        inc ptr+1
        lda ptr+1
        cmp #>(SAMPLE+$1000)
        bne @pg
        rts

.segment "RODATA"
scenejobs:  .word s_title, s_shoot, s_raster, s_digi, s_bitmap, s_load2
scenenames: .byte "TITLE   ", "SHOOTER ", "RASTER  ", "DIGI    ", "BITMAP  ", "LOADS   "
hexdig:     .byte "0123456789", 1, 2, 3, 4, 5, 6    ; (screen codes for A-F)
titletext:  .byte "STRESS-C64  BANANAOS", 0
rastertext: .byte "RASTER BARS  FLD", 0
digitext:   .byte "DIGITISED SPEECH AND DRUMS THROUGH THE VOLUME REGISTER        "
dataname:   .byte "DATA"
bandy:      .byte 60, 110, 160, 214, 255
barcol:     .byte 0, 9, 2, 8, 10, 15, 7, 1, 1, 7, 15, 10, 8, 2, 9, 0
tiles:      .byte $a0, $66, $5d, $20
sprcol:     .byte 1, 2, 3, 4, 5, 7, 10, 14
arpoff:     .byte 0, 4, 7, 12
bassline:   .byte 0,0,12,0, 5,5,17,5, 7,7,19,7, 3,3,15,3, 0,0,12,0, 5,5,17,5, 8,8,20,8, 7,7,19,7
leadline:   .byte 24,0,27,0, 29,0,31,0, 29,0,27,0, 24,0,22,0, 24,0,27,0, 31,0,34,0, 32,0,31,0, 29,0,27,0
shapepat:   .byte $00,$18,$00, $00,$3c,$00, $00,$7e,$00, $00,$ff,$00, $01,$ff,$80, $03,$ff,$c0, $07,$ff,$e0
            .byte $0f,$ff,$f0, $1f,$ff,$f8, $3f,$ff,$fc, $7f,$ff,$fe, $ff,$ff,$ff, $ff,$ff,$ff, $7f,$ff,$fe
            .byte $3f,$ff,$fc, $1f,$ff,$f8, $0f,$ff,$f0, $07,$ff,$e0, $03,$ff,$c0, $01,$ff,$80, $00,$ff,$00
pixmask:    .byte $3f, $cf, $f3, $fc
pixbits:    .byte $c0, $30, $0c, $03
rowlo:      .repeat 20, I
            .byte <(SCREEN + 40*(I+2))
            .endrepeat
rowhi:      .repeat 20, I
            .byte >(SCREEN + 40*(I+2))
            .endrepeat
bmrowlo:    .repeat 25, I
            .byte <(BITMAP + 320*I)
            .endrepeat
bmrowhi:    .repeat 25, I
            .byte >(BITMAP + 320*I)
            .endrepeat
.include "tables.inc"
