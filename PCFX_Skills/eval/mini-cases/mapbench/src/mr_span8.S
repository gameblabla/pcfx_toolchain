/* mr_span8.S -- one span of a raised tile's top for the 256-colour map (src/maprend.c, span() with MR8), in V810 assembly.
 *
 *   void mr_span8_v810(const SpanCtx *k, int y, int x0, int x1);    the untinted texels of [x0, x1) of row y, as span() draws them, pixel for pixel
 *
 * span() is the reference (the host build and tinted tops use it). The compiled one saved and restored ten registers and multiplied for its row's record on
 * every span (spans are ~25 pixels): this one uses only the scratch registers. The pixels go out four at a time in one word store: a texel load and a frame
 * store lie in different 2 KB DRAM pages, so byte by byte each pixel paid two page changes, and four loads in a row are cheaper than four apart.
 * A frame row: pixel x is byte x ^ 1 (KING shows a word's high byte as the left pixel). u and v step in one register (see label 82 and span_p in
 * maprend.c): one add a pixel, not two, and two registers free, so the 4-pixel body keeps every value in a register (5% off this function's time in
 * the map benchmark, 2026-12-08; an 8-pixel body that grouped eight loads together was slower: more code, more instruction-cache misses).
 * Checked pixel for pixel against the C span (a build with -DMR_SPAN_C) in the emulator.
 *
 * SpanCtx offsets (maprend.c checks them): s 0, fb 4, c 8, lv 12, tex 16, rows 24 (the level's row records, 20 bytes each: stamp, u, v, du, dv),
 * rx 28 (MrState.rx), stamp 32 (the picture's), clip 36 (MrState.clip), starts 40 (MrState.span_start), ytop 44 (MrState.L[2]).
 *
 *   void mr_top_spans8_v810(const SpanCtx *k, int xa, int xb, const int32_t *lo);    top()'s columns to spans (the C loop there is the reference), untinted
 *
 * Columns xa .. xb (xb: none, it closes the spans still open); column x's edge rows are lo[x] and hi[x] = lo[x + 256] (Q8, either order). Its own code is
 * small enough to share the 1 KB instruction cache with mr_span8_v810, which it calls for every span (the compiled loop in top() was not).
 */
	.equ	K_FB, 4
	.equ	K_C, 8
	.equ	K_LV, 12
	.equ	K_TEX, 16
	.equ	K_ROWS, 24
	.equ	K_RX, 28
	.equ	K_STAMP, 32
	.equ	K_CLIP, 36
	.equ	K_STARTS, 40
	.equ	K_YTOP, 44
	.equ	MR_H, 240

/* the span's start, the same at both depths: the row's record (worked out by \rowfn when it is not yet, then from \self again: SPAN_ROW), extend(), and u v
 * at x0 packed into P (r11) with the step D (r13); r6 k, r7 y, r8 x0, r9 x1 are kept */
.macro	SPAN_HEAD
	mov	r7, r11
	shl	2, r11
	mov	r11, r12
	shl	2, r12
	add	r12, r11			/* y * 20 */
	ld.w	K_ROWS[r6], r10
	ld.w	K_STAMP[r6], r12
	add	r11, r10			/* r10: the row's record */
	ld.w	0[r10], r11
	ld.w	K_RX[r6], r13
	cmp	r12, r11
	mov	r7, r14
	bne	90f				/* not yet worked out in this picture (out of line) */
	/* extend(): the row's written columns [a, b), a = x0 & ~1, b = (x1 + 1) & ~1 */
	shl	2, r14
	add	r14, r13			/* r13: rx[y] */
	ld.h	0[r13], r15			/* r0 */
	ld.h	2[r13], r16			/* r1 */
	movea	-2, r0, r17
	mov	r17, r18
	and	r8, r17				/* a */
	addi	1, r9, r19
	and	r19, r18			/* b */
	cmp	r15, r16
	ld.w	4[r10], r11			/* (the record's loads in the compares' slots) */
	ble	80f				/* empty: [a, b) */
	cmp	r15, r17
	ld.w	12[r10], r19
	bge	81f
	st.h	r17, 0[r13]
81:	cmp	r16, r18
	ld.w	8[r10], r12
	ble	82f
	st.h	r18, 2[r13]
	br	82f
80:	st.h	r17, 0[r13]
	st.h	r18, 2[r13]
	ld.w	12[r10], r19
	ld.w	8[r10], r12
82:	/* r11 u, r12 v, r19 du, r14 dv (Q16) at x0: u + du * x0, v + dv * x0. One accumulator steps both (P += D): u's 5 texel bits and 11 bits of fraction
	 * in the upper half, v's in the lower, so a texel is tex + ((P & 0xF800) >> 6) + (P >> 27). v's carry out of its 5 bits lands in u's last bit of
	 * fraction (1/2048 texel: the texture repeats anyway); the steps are rounded to 11 bits, so a span of 32 pixels may end ~1/128 texel off. */
	ld.w	16[r10], r14			/* dv */
	mov	r19, r13
	mul	r8, r19
	add	r19, r11			/* u at x0 */
	mov	r14, r19
	mul	r8, r19
	add	r19, r12			/* v at x0 */
	shl	11, r11
	movhi	0xFFFF, r0, r19
	and	r19, r11			/* u's half */
	shr	5, r12
	andi	0xFFFF, r12, r12
	or	r12, r11			/* P */
	shl	11, r13
	addi	0x4000, r13, r13		/* (rounded: + 0x8000 in two steps, addi takes 16 signed bits) */
	addi	0x4000, r13, r13
	and	r19, r13
	addi	16, r14, r14
	sar	5, r14
	add	r14, r13			/* D: v's step sign-extended (a negative one borrows from u's half, and the carry gives it back) */
.endm
.macro	SPAN_ROW self, rowfn
	/* the row's texture coordinates at this level: mr_span_row8(s, c, lv, y), then again from the start */
90:	addi	-20, sp, sp
	st.w	lp, 16[sp]
	st.w	r6, 0[sp]
	st.w	r7, 4[sp]
	st.w	r8, 8[sp]
	st.w	r9, 12[sp]
	mov	r7, r9
	ld.w	K_LV[r6], r8
	ld.w	K_C[r6], r7
	ld.w	0[r6], r6
	jal	\rowfn
	ld.w	0[sp], r6
	ld.w	4[sp], r7
	ld.w	8[sp], r8
	ld.w	12[sp], r9
	ld.w	16[sp], lp
	addi	20, sp, sp
	br	\self

.endm

	.section .text._mr_span8_v810,"ax",@progbits
	.align	2
	.global	_mr_span8_v810
_mr_span8_v810:
	SPAN_HEAD
	ld.w	K_FB[r6], r16
	ld.w	K_TEX[r6], r15
	shl	8, r7
	add	r16, r7				/* the row */
	add	r7, r9				/* r9: its end, q + x1 */
	add	r8, r7				/* r7: q + x0 */
	movea	-4, r9, r10			/* r10: the last word's start */
	/* the pixels before a word boundary, one at a time */
1:	andi	3, r7, r12
	mov	r11, r16			/* (flag-neutral ops between a compare and its branch: a branch right behind a flag write waits 2 clocks) */
	be	3f
	cmp	r9, r7
	mov	r11, r16
	bnl	9f
	andi	0xF800, r11, r12
	shr	6, r12
	shr	27, r16
	add	r15, r12
	add	r13, r11
	add	r12, r16
	ld.b	0[r16], r16
	xori	1, r7, r17
	add	1, r7
	st.b	r16, 0[r17]
	br	1b
3:	cmp	r10, r7
	mov	r11, r16
	bgt	6f
	/* four pixels a word: x x+1 x+2 x+3 are bytes 1 0 3 2 (the loads in a row: the texture's page, then the frame's for the store) */
4:
	andi	0xF800, r11, r12
	mov	r11, r16
	shr	6, r12
	shr	27, r16
	add	r15, r12
	add	r13, r11
	add	r12, r16
	andi	0xF800, r11, r12
	mov	r11, r17
	shr	6, r12
	shr	27, r17
	add	r15, r12
	add	r13, r11
	add	r12, r17
	andi	0xF800, r11, r12
	mov	r11, r18
	shr	6, r12
	shr	27, r18
	add	r15, r12
	add	r13, r11
	add	r12, r18
	andi	0xF800, r11, r12
	mov	r11, r19
	shr	6, r12
	shr	27, r19
	add	r15, r12
	add	r13, r11
	add	r12, r19
	ld.b	0[r16], r16
	ld.b	0[r17], r17
	ld.b	0[r18], r18
	ld.b	0[r19], r19
	andi	255, r17, r17
	andi	255, r16, r16
	shl	8, r16
	or	r16, r17
	andi	255, r19, r19
	shl	16, r19
	or	r19, r17
	shl	24, r18
	or	r18, r17
	add	4, r7
	cmp	r10, r7
	st.w	r17, -4[r7]
	ble	4b
	/* the pixels after the last word, one at a time */
6:	cmp	r9, r7
	mov	r11, r16
	bnl	9f
	andi	0xF800, r11, r12
	shr	6, r12
	shr	27, r16
	add	r15, r12
	add	r13, r11
	add	r12, r16
	ld.b	0[r16], r16
	xori	1, r7, r17
	add	1, r7
	st.b	r16, 0[r17]
	br	6b
9:	jmp	[lp]

	SPAN_ROW _mr_span8_v810, _mr_span_row8

/* 64K colours (span() without MR8): pixel x is halfword x, two make a word store. A texel is tex + 2 ((P & 0xF800) >> 6) + 2 (P >> 27): \dst holds P on
 * entry (a mov before, in a compare's slot), the texel's address after, and P steps */
.macro	PIX16 dst
	andi	0xF800, r11, r12
	shr	27, \dst
	shr	6, r12
	add	r13, r11
	add	r12, \dst
	add	\dst, \dst
	add	r15, \dst
.endm
	.section .text._mr_span16_v810,"ax",@progbits
	.align	2
	.global	_mr_span16_v810
_mr_span16_v810:
	SPAN_HEAD
	ld.w	K_FB[r6], r16
	ld.w	K_TEX[r6], r15
	shl	9, r7
	add	r16, r7				/* the row */
	shl	1, r9
	add	r7, r9				/* r9: its end, q + 2 x1 */
	shl	1, r8
	add	r8, r7				/* r7: q + 2 x0 */
	andi	2, r7, r12
	movea	-8, r9, r10			/* r10: the last 4-pixel group's start (flag-neutral ops between a compare and its branch) */
	mov	r11, r16
	be	3f
	cmp	r9, r7				/* a pixel before the word boundary */
	bnl	9f
	PIX16	r16
	ld.h	0[r16], r16
	add	2, r7
	st.h	r16, -2[r7]
3:	cmp	r10, r7
	mov	r11, r16
	bgt	6f
	/* four pixels, two word stores (the four loads in a row: the texture's page, then the frame's for the stores) */
4:	PIX16	r16
	mov	r11, r17
	PIX16	r17
	mov	r11, r18
	PIX16	r18
	mov	r11, r19
	PIX16	r19
	ld.h	0[r16], r16
	ld.h	0[r17], r17
	ld.h	0[r18], r18
	ld.h	0[r19], r19
	andi	0xFFFF, r16, r16
	shl	16, r17
	or	r16, r17
	andi	0xFFFF, r18, r18
	shl	16, r19
	or	r18, r19
	add	8, r7
	cmp	r10, r7
	st.w	r17, -8[r7]
	st.w	r19, -4[r7]
	mov	r11, r16
	ble	4b
	/* the pixels after the last group, one at a time */
6:	cmp	r9, r7
	mov	r11, r16
	bnl	9f
	PIX16	r16
	ld.h	0[r16], r16
	add	2, r7
	st.h	r16, -2[r7]
	br	6b
9:	jmp	[lp]
	SPAN_ROW _mr_span16_v810, _mr_span_row

/* top()'s columns to spans, calling \span for each */
.macro	TOP_SPANS span
	/* r20 k, r21 x, r22 xb, r23 &lo[x], r24 t1 (the last column's top, then the rows above it still open), r25 b1 (bottom, likewise), r26 t, r27 b
	 * (this column's rows, t > b: none), r28 starts, r29 &clip[x] */
	addi	-44, sp, sp
	st.w	lp, 40[sp]
	st.w	r20, 0[sp]
	st.w	r21, 4[sp]
	st.w	r22, 8[sp]
	st.w	r23, 12[sp]
	st.w	r24, 16[sp]
	st.w	r25, 20[sp]
	st.w	r26, 24[sp]
	st.w	r27, 28[sp]
	st.w	r28, 32[sp]
	st.w	r29, 36[sp]
	mov	r6, r20
	mov	r7, r21
	mov	r8, r22
	shl	2, r7
	add	r9, r7
	mov	r7, r23
	ld.w	K_CLIP[r6], r29
	ld.w	K_STARTS[r6], r28
	add	r21, r29
	movea	MR_H, r0, r24
	mov	-1, r25
1:	cmp	r22, r21
	movea	MR_H, r0, r26
	mov	-1, r27
	bge	3f				/* x == xb: no rows */
	ld.w	0[r23], r10			/* l */
	ld.w	1024[r23], r11			/* r */
	ld.w	K_YTOP[r20], r12
	cmp	r11, r10
	ld.b	0[r29], r13
	ble	2f
	mov	r10, r14
	mov	r11, r10
	mov	r14, r11
2:	addi	127, r10, r10
	andi	255, r13, r13			/* cl */
	sar	8, r10				/* ceil8(l) */
	addi	127, r11, r11
	cmp	r12, r10
	mov	r13, r14			/* (flag-neutral ops only between a compare and its branch) */
	bge	2f
	mov	r12, r10			/* t0 = max(ceil8(l), ytop) */
2:	sar	8, r11				/* ceil8(r) */
	cmp	r13, r11
	ble	2f
	mov	r13, r11			/* b0 = min(ceil8(r), cl) */
2:	sub	r11, r14
	cmp	1, r14
	bne	2f
	mov	r13, r11			/* the seam against the face below */
2:	cmp	r11, r10
	bge	3f
	mov	r10, r26
	addi	-1, r11, r27
	st.b	r10, 0[r29]			/* clip[x] = t0 */
	/* spans that end here: the old column's rows above this one's top, then those below its bottom */
3:	mov	r24, r7
	shl	1, r7
	add	r28, r7
	cmp	r26, r24
	ld.h	0[r7], r8			/* (starts[t1], read before the test: t1 is 0 .. 240) */
	bge	4f
	cmp	r25, r24
	mov	r24, r7
	bgt	4f
	mov	r20, r6
	mov	r21, r9
	jal	\span
	add	1, r24
	br	3b
4:	mov	r25, r7
	shl	1, r7
	add	r28, r7
	cmp	r27, r25
	ld.h	0[r7], r8			/* (b1 is -1 .. 239) */
	ble	5f
	cmp	r24, r25
	mov	r25, r7
	blt	5f
	mov	r20, r6
	mov	r21, r9
	jal	\span
	add	-1, r25
	br	4b
	/* spans that start here: this column's rows above the old top, then those below the old bottom */
5:	mov	r26, r10			/* t2, r12 &starts[t2] */
	mov	r26, r12
	shl	1, r12
	add	r28, r12
6:	cmp	r24, r10
	bge	7f
	cmp	r27, r10
	bgt	7f
	st.h	r21, 0[r12]
	add	1, r10
	add	2, r12
	br	6b
7:	mov	r27, r11			/* b2, r12 &starts[b2] */
	mov	r27, r12
	shl	1, r12
	add	r28, r12
8:	cmp	r25, r11
	ble	9f
	cmp	r10, r11
	blt	9f
	st.h	r21, 0[r12]
	add	-1, r11
	add	-2, r12
	br	8b
9:	mov	r26, r24
	add	1, r21
	add	4, r23
	add	1, r29
	cmp	r22, r21
	mov	r27, r25
	ble	1b
	ld.w	0[sp], r20
	ld.w	4[sp], r21
	ld.w	8[sp], r22
	ld.w	12[sp], r23
	ld.w	16[sp], r24
	ld.w	20[sp], r25
	ld.w	24[sp], r26
	ld.w	28[sp], r27
	ld.w	32[sp], r28
	ld.w	36[sp], r29
	ld.w	40[sp], lp
	addi	44, sp, sp
	jmp	[lp]
.endm
	.section .text._mr_top_spans8_v810,"ax",@progbits
	.align	2
	.global	_mr_top_spans8_v810
_mr_top_spans8_v810:
	TOP_SPANS _mr_span8_v810

	.section .text._mr_top_spans16_v810,"ax",@progbits
	.align	2
	.global	_mr_top_spans16_v810
_mr_top_spans16_v810:
	TOP_SPANS _mr_span16_v810
