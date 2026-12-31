---
name: pcfx-king-framebuffer
description: Draw a bitmap on PC-FX using KING BG0 in 256-colour mode - the KRAM word/pixel layout, the I/O port access model, fast KRAM burst writes, double buffering and page flipping, BG sizes and affine scaling. Use for any bitmap/software-rendered output, when pixels land in the wrong place, when horizontal pixel pairs look swapped, or when the framebuffer blit is too slow.
---

# KING BG0 as a bitmap framebuffer

This is how nearly every project here draws. KING BG0 in `KING_BGMODE_256_PAL` is a
**linear 8bpp bitmap** in KRAM, composited by Tetsu like any other layer.

## 1. KRAM is I/O, not memory

**KRAM is not memory-mapped.** There is no pointer you can write. Every access goes
through two KING I/O ports:

| Port | Purpose |
|---|---|
| `0x600` | latch the KING register number |
| `0x604` | read/write that register's data |

Writing a pixel run is: latch register `0x0D` (`KRAM_AWR`) with a **word address plus an
auto-increment**, latch register `0x0E` (`KRAM_DATA`) once, then stream words to the data
port. The KING hardware advances the address automatically.

`king_set_kram_write()` and `king_kram_write()` are useful cold-path wrappers, but they
must not be in a per-word render loop: `king_kram_write()` reselects `KRAM_DATA` and pays
a `jal`/`jmp` pair for every word. For target code, use an inline helper pair like this:

```c
/* Match libpcfx's KWP encoding: A[17:0], signed increment field [27:18]. */
static inline __attribute__((always_inline)) void kram_set_write_inline(
    u32 addr, int incr)
{
    u32 command = addr | (((u32)incr & 0x000003ffu) << 18);
    __asm__ volatile (
        "out.h %[reg], 0x600[r0]\n"
        "out.w %[command], 0x604[r0]"
        : : [reg] "r" ((u16)0x000d), [command] "r" (command));
}

static inline __attribute__((always_inline)) void kram_begin_burst(void)
{
    __asm__ volatile (
        "out.h %[reg], 0x600[r0]"
        : : [reg] "r" ((u16)0x000e));
}

static inline __attribute__((always_inline)) void kram_write_latched(u16 word)
{
    __asm__ volatile ("out.h %[word], 0x604[r0]" : : [word] "r" (word));
}
```

The `out.w` above is only the one 32-bit KRAM address/increment control write; the hot
data stream is `out.h`. If a host test needs the libpcfx wrappers, hide that fallback
behind `#ifdef HOST_TEST`; target builds should emit the inline V810 path.

### Copy these helpers — the burst inner loop is mandatory

"Set the address once, then burst" means **one inline KRAM address setup followed by
MANY direct data-port writes**. A very common bug is setting the address per row but then
writing only *one* word, which leaves the rest of the row as uninitialised KRAM — the
screen comes out black with sparse coloured speckles. Use these:

```c
#define SCR_W          256u
#define WORDS_PER_ROW  (SCR_W / 2u)              /* 128: 2 pixels per word */
#define PAGE_WORDS     (WORDS_PER_ROW * 240u)    /* 30720 words per buffer */

/* Fill `count` consecutive KRAM words with `word`. */
static void kram_fill(u32 base, u16 word, u32 count)
{
    kram_set_write_inline(base, 1);     /* ONCE */
    kram_begin_burst();                 /* ONCE */
    while (count--)
        kram_write_latched(word);       /* MANY */
}

/* Solid rectangle. x and w must be even (a word is 2 pixels). */
static void draw_box(u32 base, unsigned x, unsigned y,
                     unsigned w, unsigned h, u8 colour)
{
    u16 pair = (u16)((colour << 8) | colour);
    unsigned row;

    for (row = 0; row < h; row++) {
        unsigned words = w / 2u;
        kram_set_write_inline(base + (y + row) * WORDS_PER_ROW + (x / 2u), 1);
        kram_begin_burst();
        while (words--)
            kram_write_latched(pair);
    }
}

/* A full-screen clear is then just: */
kram_fill(page_base, (colour << 8) | colour, PAGE_WORDS);

/* ...and a horizontal band (e.g. sky over ground): */
kram_fill(page_base,                          sky_pair,    120u * WORDS_PER_ROW);
kram_fill(page_base + 120u * WORDS_PER_ROW,   ground_pair, 120u * WORDS_PER_ROW);
```

Note the band fills need no per-row loop at all: rows are contiguous in KRAM, so one
`kram_fill` covers many rows in a single burst — which is also the fastest form.

### Two pitfalls that cost real hours here

- **Use `out.h` for the KRAM data stream.** The PC-FX has no 32-bit I/O write; `out.w` is
  split into two 16-bit writes and the emulator's instruction model charges it a larger
  consecutive-I/O penalty. Packing two KRAM words into one `out.w` was measurably
  **slower** in the existing renderer tests because of the split writes and packing
  cost. Keep the stream on `out.h` unless a target A/B says otherwise. The 2026
  real-hardware probe below measured `out.h` only, not `out.w`.
- **`in.*` only works on the I/O bus.** An `in.*` against main RAM returns 0 — this caused
  a real depacker bug. Use `ld.*`/`st.*` for RAM.

### Retail-hardware write timing

The emulator's `out.h` base/pairing cost is not the full cost of writing through KING's
KRAM data port. A cached dense `out.h` probe on retail hardware measured **530–533 ns per
16-bit KRAM word** on idle banks A and B (about **11.4 V810 clocks** at 21.477 MHz).
Four explicit NOPs between writes reduced the probe's corrected `out.h` service cost on
bank A to **344–346 ns** (about **7.4 clocks**, excluding the four spacer NOPs). The
spacer cycles still execute, so adding NOPs does not improve total throughput. The
useful optimization is to schedule independent work between stores so KING can drain a
word while the CPU computes the next one.

At that dense rate, a 30,720-word full-screen 8bpp clear costs roughly **16.3–16.4 ms**
before loop/setup overhead. Avoid clearing a whole page when dirty-region erasure or
full-screen coverage can do the job. The probe verified data and guard words over
4,096/16,384/30,720-write trials, but it did not capture the exact READY transition or
publish active-display contention timings. It used timed kernels from build
`7C1038B50E`; the prompt-only rebuild in the findings folder was not rerun on hardware.

The emulator's KING source models a nominal roughly 16-clock dense latch interval plus
display-fetch contention; that conflicts with this idle-bank measurement. Treat the
hardware result as scoped to its tested stream and keep the discrepancy unresolved.
See [pcfx-v810-performance] §2.1 and
`findings/king_write_test_20261014/README.md` plus
`findings/hardware_results.txt` for the measurement limits and summary.

## 2. Indexed pixel layout and the direct-color exception

These packed pixel-lane rules apply to palette-indexed `KING_BGMODE_4_PAL` (2bpp),
`KING_BGMODE_16_PAL` (4bpp), and `KING_BGMODE_256_PAL` (8bpp) data. In 2bpp and 4bpp,
the leftmost index occupies the most-significant bit fields. In 8bpp, one KRAM word
holds **two horizontally adjacent pixels**:

```
 bits 15..8 = LEFT pixel      bits 7..0 = RIGHT pixel
 word address = base + y * (width / 2) + x / 2
```

For a 256-wide buffer: `word = base + y * 128 + x / 2`, and one screen is
`256 * 240 / 2 = 30720` words.

**If every 8bpp horizontal pixel pair in your art comes out swapped**, this is why: the
V810 is little-endian, so a halfword read of art stored "left pixel first" puts the left
pixel in the low byte, but KING reads the left pixel from the **high** byte. Fix it
**once in the asset build**, not in the per-frame copy (for example, with a
`swap_pixel_pairs()` conversion step). A previous asset bake left a one-pixel comb along
every edge before this was found.

Writing a solid pair is therefore `(colour << 8) | colour`.

**Do not apply the indexed lane rule to HiColor.** In `KING_BGMODE_64K`, one pixel is
one 16-bit Y8U4V4 KRAM word: `Y` occupies bits 15..8, `U4` bits 7..4, and `V4` bits
3..0. If those words are stored as bytes for the V810 to load, serialize each word
little-endian (low byte, then high byte); once loaded as a `u16`, write that numeric
value unchanged to KRAM. This is CPU byte serialization, not a swap between neighboring
pixels. `KING_BGMODE_16M` uses its own YUV888 pair layout; see [pcfx-2d-picture].

**For 8bpp, keep indexed pixel lanes separate from CPU byte order.** The V810 is
little-endian, but KING still interprets the numeric halfword with the left/even-x pixel
in the high byte and the right/odd-x pixel in the low byte. If `pixels[]` is a
byte-per-pixel RAM buffer with `pixels[even_x] = left` and
`pixels[even_x + 1] = right`, compose the KRAM word as `((u16)left << 8) | right`.
Blindly reading those two RAM bytes as a `u16` produces the opposite numeric value on
the V810. If the renderer already stores a packed `u16`, write that numeric word
unchanged with `st.h`/`out.h`.
For a one-pixel span in 8bpp, even x updates `word[15:8]` and odd x updates
`word[7:0]`.

Use this two-colour 8bpp check whenever changing a span writer or upload path: choose
clearly different palette indices `left = 0x12`, `right = 0x34`; the expected KRAM word is
`0x1234`, and the capture must show index `0x12` on the left and `0x34` on the right.
Then test a span containing only x=1 (update the low byte) and only x=2 (update the high
byte) to catch incorrect leading and trailing pixel handling.

## 3. Required setup

See [pcfx-bringup] §3 for the full mandatory sequence. The parts specific to the bitmap:

```c
king_set_bg_mode(KING_BGMODE_256_PAL, 0, 0, 0);
king_set_bg_size(KING_BG0, KING_BGSIZE_256, KING_BGSIZE_256,
                 KING_BGSIZE_256, KING_BGSIZE_256);   /* (h, w, subh, subw) */
king_set_bat_cg_addr(KING_BG0, 0, page_base >> 10);  /* 1024-word units */
king_set_bat_cg_addr(KING_BG0SUB, 0, page_base >> 10);
```

BG0 has one scroll pair. Call `king_set_scroll(KING_BG0, x, y)` once.
In endless mode (0x16 bit 0), KING tiles the subscreen beyond the main
rectangle (C6272_2 §3.6.5). For seamless repetition mirror both dimensions
in 0x2C and both bases on every flip (main BAT/CG 0x20/0x21, sub 0x22/0x23).
A bitmap uses only CG. A tiled map needs BAT too. Separate sub content is
valid when intentional. See [pcfx-affine-floor] §1 for the hardware failure.

Sizes are enum steps, not pixels: `KING_BGSIZE_8/16/32/64/128/256/512/1024` (1024 is BG0
only). Modes: `4_PAL`, `16_PAL`, `256_PAL`, `64K`, `16M`, and `| KING_BGMODE_BAT` for
block-attribute-table (tiled) variants.

The [pcfx-bringup] template enables BG0 rotation, so it needs eight
`KING_CODE_ROTATE` slots and explicit affine coefficients at registers `0x38..0x3d`.
For a normal bitmap, clear REG.12's rotation switch and use direct-CG fetches instead:
two slots for 4bpp, four for 8bpp, or eight for 64K/16M, in the microprogram bank
selected by the CG base address. The original C6272 manual lists 16M only for the
non-rotation path. Do not mix normal direct-CG instructions with rotation enabled.

Keep every rotated CG read in **one half** of the BG microprogram (slots 0..7 *or*
8..15). C6272_2 3.6.7 4)(D) allows only one half; the tank3d demo fills all 16 slots
with `ROT DIR CG0` and the console draws **no** BG0 at all (hwtest6 capture; pcfxemu
2d5b846 now does the same). A BG plane whose mode is 0 is "not used" (C6272_1
REG.10): its slots fetch nothing, `KING_CODE_ROTATE` included, so give a rotated BG a
real colour mode.

### Free 2:1 horizontal scaling

The affine `A` coefficient (register `0x38`, 8.8 fixed) is source-x step per display-x:

| A | Effect |
|---|---|
| `0x0100` | 1:1 — a 256-wide buffer fills the 256-wide screen |
| `0x0200` | 2:1 — a **512-wide** buffer is sampled down onto 256 pixels |

Inverting this is the classic performance trick: render a **128-wide** buffer and set
`A = 0x0080` to stretch it to 256, halving your pixel count for fat pixels.
This uses a 128×240 logical canvas on a 256×240 physical BG0.

## 4. Double buffering

Never draw into the page being displayed — you will get tearing and half-drawn frames.
Keep two buffers in KRAM and flip by repointing BG0's CG address **during blanking**:

```c
#define PAGE_WORDS (256 * 240 / 2)     /* 30720 */
#define PAGE0 0
#define PAGE1 PAGE_WORDS

/* ... render everything into the hidden page ... */
u32 back = front ^ 1u;
u32 base = back ? PAGE1 : PAGE0;
/* ... draw only into `base` ... */
wait_frame();                                  /* see [pcfx-frame-timing] */
king_set_bat_cg_addr(KING_BG0, 0, base >> 10); /* 1024-word units */
king_set_bat_cg_addr(KING_BG0SUB, 0, base >> 10);
front = back;
```

The flip is one register write, so it fits easily in vertical blanking. **Palette writes
and KING mode changes must also happen in blanking** — doing them during active display
produces visible glitches (a real fix in the bundled Doom port).

Triple buffering lets game logic start the next frame without waiting for the flip; only
add it once double buffering is correct.

### Put the two buffers in different KRAM banks

PAGE0 and PAGE1 above both lie in **bank A** (word address bit 17 = 0). KRAM is two
16-bit DRAM chips, bank A (0x00000–0x1FFFF) and bank B (0x20000–0x3FFFF), each with its
own bus; a CPU write waits only while a BG fetches from **its** bank, and microprogram
slot j reads bank A for j < 8 and bank B for j ≥ 8. So with the back buffer in the other
bank (and the microprogram's slots moved to the shown buffer's bank at each flip), the
writes never compete with the display. This matters little for an 8bpp BG (4 slots: a
console write measured 698 ns against 566 in blanking) and a lot for 64K or 16M (8
slots: 2289 ns). KRAM *pages* (address bit 31, register 0x0F) are halves of the same
chips and do not help. A 16bpp renderer that moves the flip into a per-field KING IRQ
and uploads from a RAM frame: [pcfx-3d-pipeline] (template) and [pcfx-3d-rasterizer] §8.

## 5. Making the blit fast

The framebuffer blit is usually one of the top costs in a software renderer.

- **Burst, don't re-address.** One inline address setup per span/row, not per pixel.
- **Do not clear the whole page by default.** Initialize static background content once,
  then erase each page's previous moving-object bounds before drawing its new bounds.
- **Clear only what you must.** A full-screen clear is 30720 `out.h`s. If the renderer
  covers the screen anyway (a 3D world with a floor and ceiling), skip the clear entirely.
- **`out.h` beats `out.w` in the existing renderer tests** (§1). The real-hardware probe
  covered only `out.h`, so do not claim a hardware `out.w` comparison from it.
- In pcfxemu, consecutive `out.h` costs one extra instruction-model cycle. On real
  hardware, a following KRAM write can also wait for KING's prior word to drain. In a
  hot loop, schedule useful independent work between stores; do not add dummy NOPs.
  Confirm whole-loop time on the target because the emulator and the direct idle-bank
  probe disagree on the dense write interval.
- The KING profiler reports CPU KRAM writes per field — use it to check the blit is the
  size you think it is. See [pcfx-emulator-testing].

## 6. Other bit depths

For a still-picture path and full format/palette decision table, see [pcfx-2d-picture].
The KING format enum selects the pixel representation for each background plane:

| Mode | Pixels per 16-bit KRAM word | Storage at 256×240 | Color source |
|---|---:|---:|---|
| `KING_BGMODE_4_PAL` | 8 (2bpp) | 15,360 bytes | 4 Tetsu palette indices |
| `KING_BGMODE_16_PAL` | 4 (4bpp) | 30,720 bytes | 16 Tetsu palette indices |
| `KING_BGMODE_256_PAL` | 2 (8bpp) | 61,440 bytes | 256 Tetsu palette indices |
| `KING_BGMODE_64K` | 1 (16bpp) | 122,880 bytes | Direct Y8U4V4, no palette |
| `KING_BGMODE_16M` | 2 pixels / 2 words | 122,880 bytes | Direct YUV888 with U/V shared by a horizontal pixel pair |

For indexed formats, the leftmost pixel occupies the most-significant bits of the word.
Index 0 is transparent. In direct 64K/16M formats, Y=0 is transparent. Direct 64K/16M
are not RGB565/RGB888 storage; see [pcfx-2d-picture] for the YUV layout and the
unverified-on-retail-hardware boundary. Changing this enum alone does not provide a
matching KRAM asset or fetch microprogram.

`KING_BGMODE_16_PAL` halves KRAM write traffic per pixel vs 8bpp and is an
**unvalidated but promising** lever in doom-pcfx's notes (two 4bpp BGs ≈ same clear cost,
half the traffic). `KING_BGMODE_64K` is direct colour with no palette; one
character-renderer profile measured 8bpp at **2.7–3.0 fps** vs high-colour at
**2.6–2.7 fps** — roughly half
the surface cost, as expected, since every surface-touching stage doubles.

**All backgrounds must fit in the same KRAM page** — see [pcfx-kram-layout].

## Related

[pcfx-bringup] · [pcfx-yuv-palette] for colours · [pcfx-frame-timing] for the flip ·
[pcfx-kram-layout] for where buffers live · [pcfx-v810-performance] for the pixel loop.
