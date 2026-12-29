/* v810sim: offline replay of a V810 cycle trace (pcfxemu's V810_KTRACE_OUT, trace format v2: mednafen/hw_cpu/v810/v810_ktrace.[ch]).
 *
 * The trace has every instruction the emulator ran in a window of fields, with the cycles it charged and the parts of them
 * that depend on machine state. What the replay takes from the trace, and what it recomputes:
 *   - instruction fetch (cache misses with their 4-word burst, hit waits, cache-off words, the 4n+2 target clock): the trace's.
 *     The replay follows the cache's tags and valid bits and the open DRAM page through the same bursts, for --uncached and for
 *     the page conflicts (--pages); the clk of a cached fetch are not recomputed;
 *   - the load-address wait (AGEN: a load or store whose base register was written by one of the last two instructions waits
 *     until it is ready, 3 clk after an ALU writer's end, 4 after a load's): RECOMPUTED from the writer timeline (the trace has
 *     the base register and the written register of every instruction); checked against the emulator's (mism_agen);
 *   - the flag-use stall: the trace's;
 *   - for each data access the KING I/O-bus waits (posted-write queue, KRAM write latch, reads behind queued writes), recomputed;
 *     the DRAM page change of a load: the trace's (bus holds close the open page in pcfxemu, which the replay does not model:
 *     counted in mism_pen); the DRAM write queue and turnaround: the trace's.
 * The replay reproduces the emulator's clock (the identity check: "replay = trace"); the residue is listed in the summary.
 * With a what-if it reruns the window with one thing changed, everything else as recorded, and reports the new clock:
 *   --latch / --latch-idle / --latch-add  the KRAM write latch;
 *   --uncached LO-HI   cache-off fetch of a code range, with pcfxemu's 4-word cache-off prefetch queue (V810_RDOP);
 *                      each fetch word pays the once-a-line bus hold (RAMHOLD, from the header) and its page close;
 *   --no-flag LO-HI    no flag-use stalls;
 *   --no-agen LO-HI    no load-address waits;
 *   --no-kwait         no KING-bus waits (an upper bound for overlapping work with KING writes).
 * It also measures the KING writes: for each KRAM data write the CPU cycles stalled at it (the latch / queue still full),
 * the cycles since the previous one, and the cycles the latch sat idle before it.
 *
 *   v810sim TRACE.kt [options]
 *     --pages FILE       DRAM page changes by instruction, page, and the instruction / page / kind that had opened the page
 *     --csv FILE         per-instruction-address table (pc,count,cycles,fetch,flag,...,agen; the what-if run's columns too)
 *     --latch N          every KRAM write holds the latch N clk (default: as recorded; pcfxemu: 12 idle, more under BG fetch)
 *     --latch-idle N     only writes recorded at <= --idle-max clk (16) take N; contended ones keep theirs
 *     --latch-add N      add N clk to every write's latch time
 *     --uncached LO-HI   fetch the code in [LO,HI) (hex) with the cache off (as if CHCW's ICE were cleared around it)
 *     --unc-toggle C     clk charged each time execution enters or leaves an --uncached range (default 17: pcfxemu's ldsr to CHCW, each way)
 *     --no-flag LO-HI    no flag-use stalls in [LO,HI) ("all" for everywhere)
 *     --no-agen LO-HI    no load-address waits in [LO,HI) ("all" for everywhere)
 *     --no-kwait         no KING-bus waits at all (an upper bound for overlapping work with KING writes)
 *     --verify N         print the first N instructions the identity replay does not reproduce
 *     --quiet            summary only
 * Emulator model only: a replay of pcfxemu, not a measurement of retail hardware. */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>

enum { KT_RAMR = 0, KT_RAMW = 1, KT_KBUSR = 2, KT_KBUSW = 3, KT_KRAMW = 4, KT_OTHR = 5, KT_OTHW = 6, KT_CACHEOP = 7 };
#define KT_F_KDATA 0x10
#define KT_F_DRAIN 0x20
#define KT_F_PORT  0x40

typedef struct
{
	char magic[4]; uint32_t version, hdr_bytes;
	int32_t kpar[4], ppar[4], vpar[8], krel[4];
	uint32_t ram_lpa, unc_word; int32_t bus_data, bt2;
	uint32_t from_field, fields, rsv[2];
	uint32_t tag[128];
	uint8_t valid[128][2];
	uint32_t uq_addr; int32_t uq_len, uq_busfree, uq_ts[4];   /* since 2026-12-13 (hdr_bytes >= sizeof): the cache-off queue, times relative */
	int32_t ram_rel[2], busy[2];     /* since 2026-12-29: last posted write's end, last DRAM cycle (relative); the taken-branch clk's state, its size */
} kt_hdr_t;
#pragma pack(push, 1)
typedef struct { uint8_t type, op, nmem, fl; uint32_t pc, cyc; uint16_t ic, unc, flag, bt2, agen; int8_t areg, wreg; } kt_ins_t;
typedef struct { uint8_t type, kind, size, z; uint32_t addr; uint16_t off, cost, wait, start, len, drain; uint8_t hold, drainw, ldw, turn, stq, pen; } kt_mem_t;
typedef struct { uint8_t type, z[3]; uint32_t field; } kt_fld_t;
#pragma pack(pop)

/* ---- configuration of one replay ---- */
typedef struct { uint32_t lo, hi; } range_t;
typedef struct
{
	int latch, latch_idle, latch_add, idle_max, no_kwait, unc_toggle;
	range_t unc[64]; int nunc;
	range_t nofl[64]; int nnofl;
	range_t noagen[64]; int nnoagen;
} cfg_t;

/* ---- per-address statistics ---- */
#define RAMSZ 0x200000u
#define HAS(field) (H->hdr_bytes >= offsetof(kt_hdr_t, field) + sizeof(H->field))
#define RAM_WRITE_CLK 2                /* core.c: a posted store's DRAM cycle, + 3 for a page change */
#define BURST_GAP 256                 /* a KRAM write this long after the previous one starts a burst: not counted in gap / idle */
#define NSLOT (RAMSZ / 2 + 1)          /* one per halfword of RAM, the last for everything outside RAM */
typedef struct
{
	uint64_t cnt, cyc, fetch, flag, kstall, iowait, ldw, pen, dramq, kw, kgap, kslack, kblock, kdrain, kbw, kburst, ldsolo, agen, brbusy, mul;
} stat_t;
static inline uint32_t slot_of(uint32_t pc) { return pc < RAMSZ ? pc >> 1 : NSLOT - 1; }

typedef struct
{
	stat_t *s;                          /* NSLOT entries */
	uint64_t total, idle, insns, fields;
	uint64_t fetch, flag, kstall, kbwait, krwait, drainw, ldw, pen, dramq, refills, uncw, kw, kbw, agen, agen_n;
	uint64_t gap_hist[66], stall_hist[34];
	uint64_t mism, mism_fetch, mism_agen, mism_pen, mism_turn, mism_mem[8];
	uint64_t unc_entries, cache_clears, wpen, ldsolo, brbusy, unc_chk, unc_chk_ram, mism_unc;
} run_t;

static const uint8_t *T; static size_t TN; static const kt_hdr_t *H;

/* DRAM page changes, by who caused them and who had opened the page before: key = pc slot (20 bits) | kind (2) | page (10)
 * | previous kind (2) | previous page (10) | previous pc slot (20); kinds 0 code fetch, 1 load, 2 store (posted: its 3 clk
 * go to the write, not the CPU) */
#define PG_BITS 21
static uint64_t *pg_key, *pg_cnt; static uint64_t pg_lost;
static int pg_on;
static uint32_t own_slot, own_kind;
static void pg_note(uint32_t pc, uint32_t kind, uint32_t newpage, uint32_t oldpage)
{
	if(!pg_on) return;
	const uint64_t k = ((uint64_t)(slot_of(pc) & 0xFFFFF) << 44) | ((uint64_t)kind << 42) | ((uint64_t)((newpage >> 11) & 1023) << 32) |
	                   ((uint64_t)own_kind << 30) | ((uint64_t)((oldpage >> 11) & 1023) << 20) | (own_slot & 0xFFFFF);
	uint64_t h = (k * 0x9E3779B97F4A7C15ull) >> (64 - PG_BITS);
	for(int i = 0; i < 64; i++, h = (h + 1) & ((1u << PG_BITS) - 1))
	{
		if(pg_cnt[h] && pg_key[h] == k) { pg_cnt[h]++; return; }
		if(!pg_cnt[h]) { pg_key[h] = k; pg_cnt[h] = 1; return; }
	}
	pg_lost++;
}
#define PG_OPEN(pc, kind, addr) { const uint32_t np_ = (addr) & ~2047u; if(np_ != lpa) pg_note((pc), (kind), np_, lpa); lpa = np_; own_slot = slot_of(pc); own_kind = (kind); }
static int verify_left;

static int in_ranges(const range_t *r, int n, uint32_t pc)
{
	for(int i = 0; i < n; i++) if(pc >= r[i].lo && pc < r[i].hi) return 1;
	return 0;
}

/* ---- the replay ---- */
static void replay(const cfg_t *c, run_t *R, int identity)
{
	/* machine state */
	uint32_t tag[128]; uint8_t valid[128][2];
	memcpy(tag, H->tag, sizeof(tag)); memcpy(valid, H->valid, sizeof(valid));
	uint32_t lpa = H->ram_lpa, unc_word = H->unc_word;
	int bus_data = H->bus_data, bt2 = H->bt2;
	int64_t t = 0;
	int64_t prev_until = H->krel[0], busy_until = H->krel[1], kram_busy = H->krel[2], wr_issued = H->krel[3];
	int64_t last_kram = -1;          /* -1: no KRAM write yet */
	const int REFILL = H->vpar[0], UNC[3] = { H->vpar[1], H->vpar[2], H->vpar[3] }, UNC_BR = H->vpar[4], ROMW = H->vpar[7];
	const int IOR = H->kpar[1], SYSW = H->kpar[2], ISSUE = H->kpar[3];
	const int IODRAIN = H->ppar[0], LDWIN = H->ppar[1], LDADJ = H->ppar[2], LDDRAIN = H->ppar[3];
	int prev_unc = 0, prev_o6 = -1;
	/* the cache-off prefetch queue (pcfxemu v810_unc_qaddr / _qlen / _qts / _busfree): from the header, or empty (older traces) */
	uint32_t uq_addr = ~0u; int uq_len = 0; int64_t uq_ts[4] = { 0, 0, 0, 0 }, uq_busfree = -(1LL << 40);
	if(HAS(uq_ts))
	{
		uq_addr = H->uq_addr; uq_len = H->uq_len; uq_busfree = H->uq_busfree;
		for(int i = 0; i < 4; i++) uq_ts[i] = H->uq_ts[i];
	}
	/* the last two register writers (pcfxemu v810_wready_reg / _ts): the register, and when its value is ready */
	int wr_reg[2] = { -1, -1 }; int64_t wr_ts[2] = { -(1LL << 40), -(1LL << 40) };
	/* the once-a-line bus hold (core.c RAMHOLD / PCFX_BusHoldAt), from the header (pcfxemu 33304de+ with PCFX_KTBusHold; rsv[1] 0:
	 * an older trace, no hold): a DRAM cycle in the first W clk of each 1365-clk line period waits for its end (code fetches only if
	 * mask bit 8), and a hold since the last DRAM cycle closes the open page (close) */
	const int HB_ON = (H->rsv[1] >> 31) & 1, HB_W = H->rsv[1] & 0xFF, HB_MASK = (H->rsv[1] >> 8) & 0xFFF, HB_CLOSE = (H->rsv[1] >> 20) & 1;
	const int64_t HB_PH = H->rsv[0];
	int64_t ram_last = -(1LL << 40);
	/* when the last posted store leaves the DRAM (RAM_WrDone): a cache-off fetch waits for it, the prefetch does not start before it */
	int64_t wr_done = -(1LL << 40);
	/* a taken branch costs FIT_BUSY more if a load, store, port access or MUL ran since the last taken one, cache on (V810_BUSY_CLK) */
	int64_t wr_prev = -(1LL << 40); int wr_prev_w = 0, wr_done_w = 0;      /* the store before the last one: the queue is two deep */
	int busy = 0, FIT_BUSY = 1, was_cached = 0;
	if(HAS(busy)) { wr_done = H->ram_rel[0]; ram_last = H->ram_rel[1]; busy = H->busy[0]; FIT_BUSY = H->busy[1]; }
	/* DRAM cycle at x: moved past the hold if `held`, and the page closes if a hold began since the last cycle */
	#define DRAM_AT(x_, held_) ({ int64_t d_ = (x_); \
		if(HB_ON && HB_W > 0) { int64_t in_ = (HB_PH + d_) % 1365; if(in_ < 0) in_ += 1365; \
			int64_t h_ = d_; if(in_ < HB_W) { h_ += HB_W - in_; in_ = HB_W; } \
			const int64_t hs_ = h_ - in_; \
			if(held_) d_ = h_; \
			if(HB_CLOSE && ram_last < hs_) lpa = 1; } \
		ram_last = d_; d_; })

	size_t p = H->hdr_bytes;
	while(p < TN)
	{
		const uint8_t type = T[p];
		if(type == 3) { R->fields++; p += sizeof(kt_fld_t); continue; }
		if(type != 1) { fprintf(stderr, "v810sim: bad record type %u at %zu\n", type, p); exit(1); }
		const kt_ins_t *r = (const kt_ins_t *)(T + p);
		const kt_mem_t *m = (const kt_mem_t *)(T + p + sizeof(kt_ins_t));
		size_t q = p + sizeof(kt_ins_t) + (size_t)r->nmem * sizeof(kt_mem_t);
		while(q < TN && T[q] == 3) q += sizeof(kt_fld_t);
		const int have_next = q < TN;
		const uint32_t next_pc = have_next ? ((const kt_ins_t *)(T + q))->pc : 0;

		const uint32_t pc = r->pc;
		const int o6 = r->op >> 1, irq = r->op == 0xFF;
		const int len = (!irq && o6 >= 0x28) ? 4 : 2;
		const int unc_here = c->nunc && pc < RAMSZ && in_ranges(c->unc, c->nunc, pc);
		const int cache_on = (r->fl & 1) && !unc_here;
		int64_t cost = (int64_t)r->cyc - r->ic - r->unc - r->bt2 - r->agen;
		int64_t fetch_m = 0, toggle = 0;     /* the fetch model's clk (used only inside --uncached ranges) */

		if(c->nunc && unc_here != prev_unc && (r->fl & 1)) { toggle = c->unc_toggle; R->unc_entries += unc_here; }
		prev_unc = unc_here;

		if(!cache_on && was_cached) unc_word = ~0u;      /* the cache was on until here: the queue starts empty */
		was_cached = cache_on;

		/* instruction fetch: the first halfword, then (32-bit formats) the second, as V810_RDOP does */
		if(bt2) { bt2 = 0; if(irq ? r->bt2 : (o6 >= 0x28)) fetch_m++; }
		for(int h = 0; h < (irq ? 1 : len / 2); h++)
		{
			const uint32_t a = pc + 2 * h;
			const int inram = a < RAMSZ;
			if(cache_on)
			{
				const int CI = (a >> 3) & 0x7F, SBI = (a & 4) >> 2;
				if(!(tag[CI] == (a >> 10) && valid[CI][SBI]))
				{
					/* the emulator's fill (v810_cpu.c V810_IFill): a 4-word burst from the aligned word, and a second one 16 bytes
					 * on when the address is 4n+2. Each word validates its own subblock (a tag change clears both) and opens its
					 * DRAM page in order. The clk are recorded (fetch_rec); this is the state that decides the later page changes */
					int64_t f = REFILL;
					if(inram) { if((a & ~2047u) != lpa) f += 3; }
					else f += 2 * (1 + 2 * ROMW);
					for(uint32_t b = 0; b < ((a & 2u) ? 2u : 1u); b++)
						for(uint32_t w = 0; w < 4; w++)
						{
							const uint32_t wa = (a & ~3u) + 16u * b + 4u * w;
							const int wci = (wa >> 3) & 0x7F, wsb = (wa & 4) >> 2;
							if(tag[wci] != (wa >> 10)) { tag[wci] = wa >> 10; valid[wci][0] = valid[wci][1] = 0; }
							valid[wci][wsb] = 1;
							if(wa < RAMSZ) PG_OPEN(pc, 0, wa)
						}
					fetch_m += f; R->refills++; if(inram) ram_last = t + fetch_m;
				}
			}
			else
			{
				/* cache off: pcfxemu's 4-word (16-byte) prefetch queue (v810_cpu.c V810_RDOP, FE_game hwtest6 page 4 QOFF). While
				 * the last bus cycle was a fetch, the queue fills behind execution, one word per FILLWORD + 2 clk (a DRAM page
				 * change 3, ROM 1 + 2 waits), up to 4 words and never past RAM's end; a data access stops it. A word not in the
				 * queue starts a new one: the bus is free, + UNC_WORD after a data access, + FILLWORD + 2. A taken branch empties
				 * it (unc_word = ~0 below) */
				const uint32_t wa = a & ~3u;
				int64_t ts = t + toggle + fetch_m;
				const int64_t ts0 = ts;
				/* one fetch word at tt_ (V810_FILLWORD): RAM pays RAMHOLD, then the page change; ROM its waits. Returns the word's end */
				#define FILLAT(tt_, x_) ({ int64_t f_ = (tt_); \
					if((x_) < RAMSZ) { if(f_ < wr_done) f_ = wr_done; f_ = DRAM_AT(f_, HB_MASK & 8); if(((x_) & ~2047u) != lpa) f_ += 3; } \
					else f_ += 1 + 2 * ROMW; \
					f_ + 2; })
				if(unc_word == ~0u) { uq_len = 0; uq_addr = ~0u; }
				if(uq_len > 0 && bus_data == 0)
				{
					/* the second half of a load or port read: its data cycle has the bus */
					const int is_ld = h == 1 && (a & 2) && uq_addr == wa && !irq && (o6 == 0x30 || o6 == 0x31 || o6 == 0x33 || o6 == 0x38 || o6 == 0x39 || o6 == 0x3B);
					while(!is_ld && uq_len < 4 && uq_busfree <= ts)
					{
						const uint32_t pa = uq_addr + 4u * (uint32_t)uq_len;
						if(pa >= RAMSZ && pa < 0xFFF00000u) break;
						if(pa < RAMSZ && uq_busfree < wr_done) break;      /* a posted store first: this prefetch is dropped */
						const int64_t tt = FILLAT(uq_busfree, pa);
						if(pa < RAMSZ) PG_OPEN(pc, 0, pa)
						uq_ts[uq_len++] = tt; uq_busfree = tt;
					}
					if(uq_len == 4 && uq_busfree < ts) uq_busfree = ts;
				}
				else if(bus_data != 0 && uq_busfree < ts) uq_busfree = ts;
				if(uq_len > 0 && wa >= uq_addr && wa < uq_addr + 4u * (uint32_t)uq_len)
				{
					const int idx = (int)((wa - uq_addr) >> 2);
					for(int j = idx; j < uq_len; j++) uq_ts[j - idx] = uq_ts[j];
					uq_addr = wa; uq_len -= idx;
					if(uq_ts[0] > ts) ts = uq_ts[0];
					bus_data = 0;
				}
				else
				{
					const int seq = uq_len > 0 && wa == uq_addr + 4u * (uint32_t)uq_len;
					int64_t tt = ts > uq_busfree ? ts : uq_busfree;
					if(bus_data) tt += UNC[bus_data];
					tt = FILLAT(tt, wa);
					if(inram) PG_OPEN(pc, 0, wa)
					uq_addr = wa; uq_ts[0] = tt; uq_len = 1; uq_busfree = tt;
					if(tt > ts) ts = tt;
					bus_data = 0; R->uncw++;
					while(seq && uq_len < 3)       /* code that runs on: the next two words are requested at once */
					{
						const uint32_t pa = wa + 4u * (uint32_t)uq_len;
						if(pa >= RAMSZ && pa < 0xFFF00000u) break;
						tt = FILLAT(tt, pa);
						if(pa < RAMSZ) PG_OPEN(pc, 0, pa)
						uq_ts[uq_len++] = tt; uq_busfree = tt;
					}
				}
				#undef FILLAT
				unc_word = wa;
				fetch_m += ts - ts0;
			}
		}

		/* the fetch charged to this instruction: the trace's (the emulator's cache misses with their 4-word burst, hit waits, cache-off
		 * words, 4n+2 targets) unless a --uncached range makes it the model's */
		const int64_t fetch_rec = (int64_t)r->ic + r->unc + r->bt2;
		const int use_model = c->nunc && unc_here;
		int64_t fetch = (use_model ? fetch_m : fetch_rec) + toggle;

		/* load-address wait (v810_oploop.inc V810_AGEN_WAIT): a load or store that reads a base register written by one of the last two
		 * instructions waits until that value is ready (3 clk after an ALU writer's end, 4 after a load's); the access starts at
		 * instruction start + fetch. The trace gives the base register (areg) and the wait the emulator charged (agen): the replay
		 * recomputes the wait from its own writer timeline and counts where the two differ */
		int64_t agen = 0;
		if(r->areg >= 0)
		{
			const int64_t now = t + fetch;
			int64_t aw = 0;
			if(wr_reg[0] == r->areg) aw = wr_ts[0] - now;
			else if(wr_reg[1] == r->areg) aw = wr_ts[1] - now;
			agen = aw > 0 ? aw : 0;
			if(c->nnoagen && in_ranges(c->noagen, c->nnoagen, pc)) agen = 0;
			R->agen_n++;
			if(agen != r->agen) R->mism_agen++;
		}

		/* flag stall */
		int64_t flag = r->flag;
		if(use_model && flag && fetch > fetch_rec)     /* the reader's own slower fetch passes the time the flags take */
		{
			const int64_t less = fetch - fetch_rec < flag ? fetch - fetch_rec : flag;
			flag -= less; cost -= less;
		}
		if(flag && c->nnofl && (c->nofl[0].lo == 0 && c->nofl[0].hi == 0xFFFFFFFFu ? 1 : in_ranges(c->nofl, c->nnofl, pc))) { cost -= flag; flag = 0; }

		/* data accesses */
		int64_t dm = 0;                  /* this instruction's change so far */
		int64_t kst = 0, iow = 0, ldws = 0, pens = 0, dq = 0, kgap = 0, kslack = 0, kblock = 0, kdrain = 0, kw = 0, kbw = 0, kburst = 0;
		int mbad = -1;
		for(unsigned i = 0; i < r->nmem; i++)
		{
			const kt_mem_t *a = &m[i];
			const unsigned kind = a->kind & 15;
			const int64_t ta0 = t + a->off + (fetch - fetch_rec) + (agen - r->agen) + dm;
			const int64_t ta = ta0;     /* KING writes: tk = ta0 + the CPU's bus hold before KING sees them (below) */
			int64_t d = 0;
			switch(kind)
			{
			 case KT_RAMR:
			 {
				int64_t lw = 0, pn = 0;
				/* the turnaround behind a posted store, and (below) the page change: the model's when a --uncached range moves the
				 * fetches, which open pages and delay stores, else the trace's */
				int64_t turn = a->addr < 0x1000000u && ta < wr_done ? wr_done + 2 - ta : 0;
				if(turn != a->turn) R->mism_turn++;
				if(!c->nunc) turn = a->turn;
				const int64_t tl = ta + turn;
				if(LDDRAIN) { const int64_t dr = busy_until > tl ? busy_until - tl : 0; if(dr) lw = dr + LDDRAIN - 1; }
				else if(LDWIN >= 0 && tl - wr_issued <= LDWIN) { const int64_t dr = (busy_until > tl ? busy_until - tl : 0) + LDADJ; if(dr > 0) lw = dr; }
				if(c->no_kwait) lw = 0;
				/* the DRAM page change: the trace's (pcfxemu also closes the open page at each bus hold, RAMHOLD, which the replay
				 * does not model: the model's own answer is counted in mism_pen). The access then opens its page, as the emulator does */
				if(a->addr < 0x1000000u) { DRAM_AT(tl, HB_MASK & 1); if(((a->addr & ~2047u) != lpa ? 3 : 0) != a->pen) R->mism_pen++; pn = c->nunc ? ((a->addr & ~2047u) != lpa ? 3 : 0) : a->pen; PG_OPEN(pc, 1, a->addr) }
				d = (lw - a->ldw) + (pn - a->pen) + (turn - a->turn);
				if(identity && d) mbad = kind;
				ldws += lw; pens += pn; dq += turn;
				bus_data = 1;
				break;
			 }
			 case KT_RAMW:
				if(a->addr < 0x1000000u)
				{
					const int word = a->size == 4;
					int64_t stq = ta < wr_prev ? wr_prev + !(wr_prev_w && word) - ta : 0;
					if(stq != a->stq) R->mism_turn++;
					if(!c->nunc) stq = a->stq;
					d = stq - a->stq;
					/* the CPU goes on; the store's own cycle starts then, or behind the one before */
					const int64_t te = ta + a->cost + d, ws = DRAM_AT(te > wr_done ? te : wr_done, HB_MASK & 4);
					wr_prev = wr_done; wr_prev_w = wr_done_w;
					wr_done = ws + RAM_WRITE_CLK + ((a->addr & ~2047u) != lpa ? 3 : 0); wr_done_w = word;
					PG_OPEN(pc, 2, a->addr)
					dq += stq;
				}
				else dq += a->stq;
				R->wpen += a->pen;
				bus_data = 1;
				break;
			 case KT_KBUSW:
			 {
				/* the CPU's time before KING sees the write (core.c BUSHOLD_W: the posted-DRAM-write wait IO_WQWAIT and the display-line
				 * bus hold): the access's clk less KING's (KING_IOBusWrite returns wait + issue) */
				const int64_t pre = (int64_t)a->cost - a->wait - ISSUE > 0 ? (int64_t)a->cost - a->wait - ISSUE : 0;
				const int64_t tk = ta0 + pre;
				int64_t w = prev_until > tk ? prev_until - tk : 0;
				if(c->no_kwait) w = 0;
				int64_t st = tk + w; if(busy_until > st) st = busy_until;
				if((a->kind & KT_F_KDATA) && kram_busy > st) st = kram_busy;
				st += a->hold;
				prev_until = busy_until; busy_until = st + a->len;
				wr_issued = tk + w + ISSUE;
				d = w - a->wait;
				if(identity && d) mbad = kind;
				iow += w; kbw++;
				bus_data = 2;
				break;
			 }
			 case KT_KRAMW:
			 {
				/* as KT_KBUSW: KING_KRAMWriteWaitCycles returns wait + issue; the rest of the access's clk came before it */
				const int64_t pre = (int64_t)a->cost - a->wait - ISSUE > 0 ? (int64_t)a->cost - a->wait - ISSUE : 0;
				const int64_t tk = ta0 + pre;
				int64_t w = prev_until > tk ? prev_until - tk : 0;
				if(c->no_kwait) w = 0;
				int64_t rd = tk + w; if(busy_until > rd) rd = busy_until;
				if(kram_busy > rd) rd = kram_busy;
				rd += a->hold;
				int64_t D = a->drain;
				if(c->latch >= 0) D = c->latch;
				else if(c->latch_idle >= 0 && a->drain <= c->idle_max) D = c->latch_idle;
				D += c->latch_add;
				if(last_kram >= 0 && tk - last_kram < BURST_GAP) { if(kram_busy < tk) kslack += tk - kram_busy; kgap += tk - last_kram; }
				else kburst++;
				last_kram = tk;
				kblock += rd - (tk + w); kdrain += D;
				kram_busy = rd + D;
				prev_until = busy_until; busy_until = rd + a->len;
				d = w - a->wait;
				if(identity && d) mbad = kind;
				kst += w; kw++;
				bus_data = 2;
				break;
			 }
			 case KT_KBUSR:
			 {
				int64_t t1 = ta, dw = 0;
				if(a->kind & KT_F_DRAIN) { const int64_t x = ta - (IODRAIN - 1); dw = busy_until > x ? busy_until - x : 0; }
				if(c->no_kwait) dw = 0;
				t1 = ta + dw;
				int64_t st = busy_until > t1 ? busy_until : t1;
				if((a->kind & KT_F_KDATA) && kram_busy > st) st = kram_busy;
				st += a->hold;
				int64_t w = st - t1;
				if(c->no_kwait) w = a->hold;
				prev_until = busy_until = t1 + w + IOR + SYSW;
				d = (dw - a->drainw) + (w - a->wait);
				if(identity && d) mbad = kind;
				iow += dw + w;
				bus_data = 2;
				break;
			 }
			 case KT_OTHR:
			 {
				int64_t dw = 0;
				if(a->kind & KT_F_DRAIN) { const int64_t x = ta - (IODRAIN - 1); dw = busy_until > x ? busy_until - x : 0; }
				if(c->no_kwait) dw = 0;
				d = dw - a->drainw;
				if(identity && d) mbad = kind;
				iow += dw;
				if(a->kind & KT_F_PORT) bus_data = 2;
				break;
			 }
			 case KT_CACHEOP:      /* CHCW cache clear: entries addr .. addr + len (pcfxemu V810_CacheClear; tags and valid bits 0) */
				R->cache_clears++;
				if(a->size == 1)
					for(uint32_t e = 0; e < a->len && e + a->addr < 128; e++) { tag[e + a->addr] = 0; valid[e + a->addr][0] = valid[e + a->addr][1] = 0; }
				break;
			 default:
				if(a->kind & KT_F_PORT) bus_data = 2;
				break;
			}
			dm += d;
		}

		int brb = 0;
		if(o6 == 0x08 || o6 == 0x0A || (!irq && o6 >= 0x30 && o6 != 0x32 && o6 != 0x36 && o6 != 0x3A && o6 != 0x3E)) busy = 1;
		/* a taken branch: the next instruction is not the following one */
		if(!irq && ((o6 >= 0x20 && o6 <= 0x27) || o6 == 0x06 || o6 == 0x2A || o6 == 0x2B) && have_next && next_pc != pc + len)
		{
			if(busy && (r->fl & 1)) { if(cache_on) brb = FIT_BUSY; else cost -= FIT_BUSY; }
			busy = 0;
			if(cache_on) bt2 = (next_pc & 2) != 0;
			else { unc_word = ~0u; if(use_model) { fetch_m += UNC_BR; fetch += UNC_BR; } }
		}

		/* code the emulator itself ran cache-off (outside --uncached ranges): the queue model against the recorded fetch clk */
		/* (not the instruction that leaves the queue's last word after CHCW turned the cache on: part of its fetch is the cache's) */
		if(!(r->fl & 1) && !unc_here && !r->ic)
		{
			int64_t fm = fetch_m;
			if(!irq && ((o6 >= 0x20 && o6 <= 0x27) || o6 == 0x06 || o6 == 0x2A || o6 == 0x2B) && have_next && next_pc != pc + len) fm += UNC_BR;
			R->unc_chk++; R->unc_chk_ram += pc < RAMSZ; if(fm != fetch_rec) R->mism_unc++;
		}

		cost += fetch + agen + dm;
		if(identity && (cost != (int64_t)r->cyc))
		{
			R->mism++;
			if(mbad >= 0) R->mism_mem[mbad]++; else R->mism_fetch++;
			if(verify_left > 0)
			{
				verify_left--;
				fprintf(stderr, "mismatch pc %08x op %02x: trace %u replay %lld (fetch rec %u+%u+%u sim %lld, mem delta %lld, kind %d)\n",
					pc, r->op, r->cyc, (long long)cost, r->ic, r->unc, r->bt2, (long long)fetch, (long long)dm, mbad);
			}
		}

		stat_t *s = &R->s[slot_of(pc)];
		/* a load not right behind another load or a mul / div pays 2 issue clk, not 1 (pcfxemu lastop): what clustering could save */
		if(!irq && (o6 == 0x30 || o6 == 0x31 || o6 == 0x33) && !(prev_o6 == 0x30 || prev_o6 == 0x31 || prev_o6 == 0x33 || (prev_o6 >= 0x08 && prev_o6 <= 0x0B)))
			{ s->ldsolo++; R->ldsolo++; }
		prev_o6 = irq ? -1 : o6;
		s->cnt++; s->cyc += (uint64_t)cost; s->fetch += (uint64_t)fetch; s->flag += (uint64_t)flag; s->agen += (uint64_t)agen;
		s->kstall += (uint64_t)kst; s->iowait += (uint64_t)iow; s->ldw += (uint64_t)ldws; s->pen += (uint64_t)pens; s->dramq += (uint64_t)dq;
		s->kw += (uint64_t)kw; s->kgap += (uint64_t)kgap; s->kslack += (uint64_t)kslack; s->kblock += (uint64_t)kblock; s->kdrain += (uint64_t)kdrain;
		s->brbusy += (uint64_t)brb; R->brbusy += (uint64_t)brb; if(o6 == 0x08 || o6 == 0x0A) s->mul += (uint64_t)cost;
		s->kbw += (uint64_t)kbw; s->kburst += (uint64_t)kburst;
		if(kw && !kburst) { const int64_t g = kgap > 64 ? 65 : kgap; R->gap_hist[g < 0 ? 0 : g]++; R->stall_hist[kst > 32 ? 33 : kst]++; }
		if(o6 == 0x1A && !irq) R->idle += (uint64_t)cost;      /* HALT: waiting for an interrupt */
		R->total += (uint64_t)cost; R->insns++;
		R->agen += (uint64_t)agen;
		R->fetch += (uint64_t)fetch; R->flag += (uint64_t)flag; R->kstall += (uint64_t)kst; R->kbwait += (uint64_t)iow;
		R->ldw += (uint64_t)ldws; R->pen += (uint64_t)pens; R->dramq += (uint64_t)dq; R->kw += (uint64_t)kw; R->kbw += (uint64_t)kbw;
		if(r->wreg > 0)     /* the register this instruction wrote, ready 3 clk after an ALU instruction ends (4 after a load) */
		{
			wr_reg[1] = wr_reg[0]; wr_ts[1] = wr_ts[0];
			wr_reg[0] = r->wreg; wr_ts[0] = t + cost + ((o6 == 0x30 || o6 == 0x31 || o6 == 0x33) ? 4 : 3);
		}
		t += cost;
		p += sizeof(kt_ins_t) + (size_t)r->nmem * sizeof(kt_mem_t);
	}
}

static int parse_range(const char *s, range_t *r)
{
	char *e;
	if(!strcmp(s, "all")) { r->lo = 0; r->hi = 0xFFFFFFFFu; return 1; }
	r->lo = (uint32_t)strtoul(s, &e, 16);
	if(*e != '-') return 0;
	r->hi = (uint32_t)strtoul(e + 1, &e, 16);
	return *e == 0 && r->hi > r->lo;
}

static void summary(const char *name, const run_t *R)
{
	const double f = R->fields ? (double)R->fields : 1.0;
	printf("%s: %llu cycles (%.0f a field, %.4f fields of 357955), %llu instructions, %llu idle (HALT)\n", name,
		(unsigned long long)R->total, R->total / f, R->total / f / 357955.0, (unsigned long long)R->insns, (unsigned long long)R->idle);
	printf("  fetch %llu (%llu refills, %llu cache-off words)  flag stalls %llu  KRAM-write stalls %llu (%llu writes)  other KING-bus waits %llu (%llu writes)\n",
		(unsigned long long)R->fetch, (unsigned long long)R->refills, (unsigned long long)R->uncw, (unsigned long long)R->flag,
		(unsigned long long)R->kstall, (unsigned long long)R->kw, (unsigned long long)R->kbwait, (unsigned long long)R->kbw);
	printf("  load-address waits %llu clk (on %llu loads and stores)  taken branches after a load, store, port access or MUL %llu\n",
		(unsigned long long)R->agen, (unsigned long long)R->agen_n, (unsigned long long)R->brbusy);
	printf("  loads behind I/O writes %llu  DRAM page changes of loads %llu (of fetches: in fetch; of stores %llu, on the posted write)\n"
	       "  DRAM write queue/turnaround %llu  cache clears %llu  loads not paired (after a non-load: 1 clk more each) %llu\n",
		(unsigned long long)R->ldw, (unsigned long long)R->pen, (unsigned long long)R->wpen, (unsigned long long)R->dramq, (unsigned long long)R->cache_clears, (unsigned long long)R->ldsolo);
}

int main(int argc, char **argv)
{
	const char *tr = NULL, *csv = NULL, *pages = NULL; int quiet = 0, what = 0;
	cfg_t W; memset(&W, 0, sizeof(W)); W.latch = W.latch_idle = -1; W.idle_max = 16; W.unc_toggle = 17;
	for(int i = 1; i < argc; i++)
	{
		const char *a = argv[i];
#define NEXT() (i + 1 < argc ? argv[++i] : (fprintf(stderr, "%s needs a value\n", a), exit(2), ""))
		if(!strcmp(a, "--csv")) csv = NEXT();
		else if(!strcmp(a, "--pages")) pages = NEXT();
		else if(!strcmp(a, "--latch")) { W.latch = atoi(NEXT()); what = 1; }
		else if(!strcmp(a, "--latch-idle")) { W.latch_idle = atoi(NEXT()); what = 1; }
		else if(!strcmp(a, "--latch-add")) { W.latch_add = atoi(NEXT()); what = 1; }
		else if(!strcmp(a, "--idle-max")) W.idle_max = atoi(NEXT());
		else if(!strcmp(a, "--unc-toggle")) W.unc_toggle = atoi(NEXT());
		else if(!strcmp(a, "--uncached")) { if(W.nunc >= 64 || !parse_range(NEXT(), &W.unc[W.nunc++])) { fprintf(stderr, "bad --uncached\n"); return 2; } what = 1; }
		else if(!strcmp(a, "--no-flag")) { if(W.nnofl >= 64 || !parse_range(NEXT(), &W.nofl[W.nnofl++])) { fprintf(stderr, "bad --no-flag\n"); return 2; } what = 1; }
		else if(!strcmp(a, "--no-kwait")) { W.no_kwait = 1; what = 1; }
		else if(!strcmp(a, "--no-agen")) { if(W.nnoagen >= 64 || !parse_range(NEXT(), &W.noagen[W.nnoagen++])) { fprintf(stderr, "bad --no-agen\n"); return 2; } what = 1; }
		else if(!strcmp(a, "--verify")) verify_left = atoi(NEXT());
		else if(!strcmp(a, "--quiet")) quiet = 1;
		else if(a[0] == '-') { fprintf(stderr, "unknown option %s (see the comment at the top of v810sim.c)\n", a); return 2; }
		else tr = a;
	}
	if(!tr) { fprintf(stderr, "usage: v810sim TRACE.kt [--csv FILE] [--latch N | --latch-idle N | --latch-add N] [--uncached LO-HI] [--no-flag LO-HI|all] [--no-kwait] [--verify N]\n"); return 2; }
	int fd = open(tr, O_RDONLY); struct stat st;
	if(fd < 0 || fstat(fd, &st)) { perror(tr); return 1; }
	TN = (size_t)st.st_size;
	T = mmap(NULL, TN, PROT_READ, MAP_PRIVATE, fd, 0);
	if(T == MAP_FAILED) { perror("mmap"); return 1; }
	H = (const kt_hdr_t *)T;
	if(TN < sizeof(kt_hdr_t) || memcmp(H->magic, "V8KT", 4) || H->version != 2) { fprintf(stderr, "%s: not a V8KT v2 trace (record it with pcfxemu's profiler build from 2026-12-13 or later)\n", tr); return 1; }

	cfg_t B; memset(&B, 0, sizeof(B)); B.latch = B.latch_idle = -1; B.idle_max = 16;
	run_t R0, R1; memset(&R0, 0, sizeof(R0)); memset(&R1, 0, sizeof(R1));
	R0.s = calloc(NSLOT, sizeof(stat_t));
	if(!R0.s) { fprintf(stderr, "out of memory\n"); return 1; }
	if(pages)
	{
		pg_key = calloc((size_t)1 << PG_BITS, 8); pg_cnt = calloc((size_t)1 << PG_BITS, 8);
		if(!pg_key || !pg_cnt) { fprintf(stderr, "out of memory\n"); return 1; }
		pg_on = 1;
	}
	replay(&B, &R0, 1);
	pg_on = 0;
	if(pages)
	{
		FILE *f = fopen(pages, "w");
		if(!f) { perror(pages); return 1; }
		fprintf(f, "pc,kind,page,prev_pc,prev_kind,prev_page,count\n");
		for(size_t i = 0; i < ((size_t)1 << PG_BITS); i++) if(pg_cnt[i])
		{
			const uint64_t k = pg_key[i];
			const uint32_t ps = (uint32_t)(k >> 44) & 0xFFFFF, os = (uint32_t)k & 0xFFFFF;
			fprintf(f, "%s%06x,%u,%06x,%s%06x,%u,%06x,%llu\n", ps == NSLOT - 1 ? "-" : "0x", ps == NSLOT - 1 ? 0 : ps * 2, (unsigned)(k >> 42) & 3,
				((unsigned)(k >> 32) & 1023) << 11, os == NSLOT - 1 ? "-" : "0x", os == NSLOT - 1 ? 0 : os * 2, (unsigned)(k >> 30) & 3,
				((unsigned)(k >> 20) & 1023) << 11, (unsigned long long)pg_cnt[i]);
		}
		fclose(f);
		if(pg_lost) fprintf(stderr, "v810sim: %llu page changes not in the table (full)\n", (unsigned long long)pg_lost);
	}
	uint64_t rec = 0;
	{
		size_t p = H->hdr_bytes;
		while(p < TN) { if(T[p] == 3) { p += sizeof(kt_fld_t); continue; } const kt_ins_t *r = (const kt_ins_t *)(T + p); rec += r->cyc; p += sizeof(kt_ins_t) + (size_t)r->nmem * sizeof(kt_mem_t); }
	}
	printf("trace %s: fields %u..%u, parameters: refill %d, cache-off word %d/%d/%d branch %d, I/O write %d read %d wait states %d, IODrain %d LdWin %d LdAdj %d\n",
		tr, H->from_field, H->from_field + (unsigned)R0.fields - 1, H->vpar[0], H->vpar[1], H->vpar[2], H->vpar[3], H->vpar[4],
		H->kpar[0], H->kpar[1], H->kpar[2], H->ppar[0], H->ppar[1], H->ppar[2]);
	printf("identity: trace %llu cycles, replay %llu (%s); %llu of %llu instructions differ (fetch %llu, RAM load %llu, KING write %llu, KRAM write %llu, KING read %llu, port read %llu)\n",
		(unsigned long long)rec, (unsigned long long)R0.total, rec == R0.total ? "exact" : "DIFFERENT",
		(unsigned long long)R0.mism, (unsigned long long)R0.insns, (unsigned long long)R0.mism_fetch,
		(unsigned long long)R0.mism_mem[KT_RAMR], (unsigned long long)R0.mism_mem[KT_KBUSW], (unsigned long long)R0.mism_mem[KT_KRAMW],
		(unsigned long long)R0.mism_mem[KT_KBUSR], (unsigned long long)R0.mism_mem[KT_OTHR]);
	printf("load-address wait model: %llu of %llu loads and stores differ from the trace's (the replay's writer timeline vs the emulator's)\n",
		(unsigned long long)R0.mism_agen, (unsigned long long)R0.agen_n);
	printf("DRAM page model: %llu loads' page changes differ from the open-page model (the trace's are used, the model's with --uncached); store queue and turnaround: %llu differ\n",
		(unsigned long long)R0.mism_pen, (unsigned long long)R0.mism_turn);
	if(R0.unc_chk) printf("cache-off fetch model (prefetch queue): %llu of %llu instructions the emulator ran cache-off (%llu from RAM) differ from the trace's fetch clk\n",
		(unsigned long long)R0.mism_unc, (unsigned long long)R0.unc_chk, (unsigned long long)R0.unc_chk_ram);
	summary("trace", &R0);
	if(!quiet && R0.kw)
	{
		printf("KRAM writes: cycles from the previous one (the CPU reaching each write; %d or more starts a burst, not shown):", BURST_GAP);
		for(int g = 0; g < 66; g++) if(R0.gap_hist[g]) printf(" %s%d:%llu", g == 65 ? ">" : "", g == 65 ? 64 : g, (unsigned long long)R0.gap_hist[g]);
		printf("\nKRAM writes: CPU stall at the write (clk):");
		for(int g = 0; g < 34; g++) if(R0.stall_hist[g]) printf(" %s%d:%llu", g == 33 ? ">" : "", g == 33 ? 32 : g, (unsigned long long)R0.stall_hist[g]);
		printf("\n");
	}
	if(what)
	{
		R1.s = calloc(NSLOT, sizeof(stat_t));
		if(!R1.s) { fprintf(stderr, "out of memory\n"); return 1; }
		replay(&W, &R1, 0);
		summary("what-if", &R1);
		printf("what-if change: %+lld cycles (%+.3f%%), %+.0f a field%s\n", (long long)(R1.total - R0.total),
			100.0 * ((double)R1.total - (double)R0.total) / (double)R0.total, ((double)R1.total - (double)R0.total) / (R0.fields ? R0.fields : 1),
			W.nunc ? "" : "");
		if(W.nunc) printf("  (%llu entries into the cache-off ranges, %d clk each way)\n", (unsigned long long)R1.unc_entries, W.unc_toggle);
	}
	if(csv)
	{
		FILE *f = fopen(csv, "w");
		if(!f) { perror(csv); return 1; }
		fprintf(f, "pc,count,cycles,fetch,flag,kram_stall,kbus_wait,ld_wait,dram_pen,dram_queue,kram_writes,kram_gap,kram_slack,kram_block,kram_drain,kbus_writes,kram_bursts,ld_solo,agen,br_busy,mul%s\n",
			what ? ",new_cycles,new_fetch,new_kram_stall,new_kbus_wait" : "");
		for(uint32_t i = 0; i < NSLOT; i++)
		{
			const stat_t *s = &R0.s[i];
			if(!s->cnt) continue;
			fprintf(f, "%s%06x,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu", i == NSLOT - 1 ? "-" : "0x", i == NSLOT - 1 ? 0 : i * 2,
				(unsigned long long)s->cnt, (unsigned long long)s->cyc, (unsigned long long)s->fetch, (unsigned long long)s->flag,
				(unsigned long long)s->kstall, (unsigned long long)s->iowait, (unsigned long long)s->ldw, (unsigned long long)s->pen,
				(unsigned long long)s->dramq, (unsigned long long)s->kw, (unsigned long long)s->kgap, (unsigned long long)s->kslack,
				(unsigned long long)s->kblock, (unsigned long long)s->kdrain, (unsigned long long)s->kbw, (unsigned long long)s->kburst, (unsigned long long)s->ldsolo, (unsigned long long)s->agen, (unsigned long long)s->brbusy, (unsigned long long)s->mul);
			if(what) { const stat_t *n = &R1.s[i]; fprintf(f, ",%llu,%llu,%llu,%llu", (unsigned long long)n->cyc, (unsigned long long)n->fetch, (unsigned long long)n->kstall, (unsigned long long)n->iowait); }
			fprintf(f, "\n");
		}
		fclose(f);
	}
	return R0.total == rec ? 0 : 3;
}
