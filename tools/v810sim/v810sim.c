/* v810sim: offline replay of a V810 cycle trace (pcfxemu's V810_KTRACE_OUT, mednafen/hw_cpu/v810/v810_ktrace.[ch]).
 *
 * The trace has every instruction the emulator ran in a window of fields, with the cycles it charged and the parts of them
 * that depend on machine state: instruction fetch (cache refill, cache-off fetch, the 4n+2 branch-target clock), the
 * flag-use stall, and for each data access the KING I/O-bus waits (posted-write queue, KRAM write latch, reads behind queued
 * writes), the DRAM page change and the DRAM write queue. The replay runs the same state machines as pcfxemu (the 1 KB
 * icache, the one open 2 KB DRAM page, KING's two-deep I/O write queue and KRAM latch) over that instruction stream:
 *   - unchanged, it reproduces the emulator's clock instruction for instruction (the identity check: "replay = trace");
 *   - with --latch / --uncached / --no-flag / --no-kwait it reruns the window with that one thing changed, everything else
 *     as recorded, and reports the new clock per instruction.
 * It also measures the KING writes: for each KRAM data write the CPU cycles stalled at it (the latch / queue still full),
 * the cycles since the previous one, and the cycles the latch sat idle before it.
 *
 *   v810sim TRACE.kt [options]
 *     --pages FILE       DRAM page changes by instruction, page, and the instruction / page / kind that had opened the page
 *     --csv FILE         per-instruction-address table (pc,count,cycles,...; the what-if run's columns too when one is given)
 *     --latch N          every KRAM write holds the latch N clk (default: as recorded; pcfxemu: 12 idle, more under BG fetch)
 *     --latch-idle N     only writes recorded at <= --idle-max clk (16) take N; contended ones keep theirs
 *     --latch-add N      add N clk to every write's latch time
 *     --uncached LO-HI   fetch the code in [LO,HI) (hex) with the cache off (as if CHCW's ICE were cleared around it)
 *     --unc-toggle C     clk charged each time execution enters or leaves an --uncached range (default 2: one ldsr each way)
 *     --no-flag LO-HI    no flag-use stalls in [LO,HI) ("all" for everywhere)
 *     --no-kwait         no KING-bus waits at all (an upper bound for overlapping work with KING writes)
 *     --verify N         print the first N instructions the identity replay does not reproduce
 *     --quiet            summary only
 * Emulator model only: a replay of pcfxemu, not a measurement of retail hardware. */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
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
} kt_hdr_t;
#pragma pack(push, 1)
typedef struct { uint8_t type, op, nmem, fl; uint32_t pc, cyc; uint8_t ic, unc, flag, bt2; } kt_ins_t;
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
} cfg_t;

/* ---- per-address statistics ---- */
#define RAMSZ 0x200000u
#define BURST_GAP 256                 /* a KRAM write this long after the previous one starts a burst: not counted in gap / idle */
#define NSLOT (RAMSZ / 2 + 1)          /* one per halfword of RAM, the last for everything outside RAM */
typedef struct
{
	uint64_t cnt, cyc, fetch, flag, kstall, iowait, ldw, pen, dramq, kw, kgap, kslack, kblock, kdrain, kbw, kburst, ldsolo;
} stat_t;
static inline uint32_t slot_of(uint32_t pc) { return pc < RAMSZ ? pc >> 1 : NSLOT - 1; }

typedef struct
{
	stat_t *s;                          /* NSLOT entries */
	uint64_t total, idle, insns, fields;
	uint64_t fetch, flag, kstall, kbwait, krwait, drainw, ldw, pen, dramq, refills, uncw, kw, kbw;
	uint64_t gap_hist[66], stall_hist[34];
	uint64_t mism, mism_fetch, mism_mem[8];
	uint64_t unc_entries, cache_clears, wpen, ldsolo;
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
		int64_t cost = (int64_t)r->cyc - r->ic - r->unc - r->bt2;
		int64_t fetch = 0;

		if(c->nunc && unc_here != prev_unc && (r->fl & 1)) { fetch += c->unc_toggle; R->unc_entries += unc_here; }
		prev_unc = unc_here;

		/* instruction fetch: the first halfword, then (32-bit formats) the second, as V810_RDOP does */
		if(bt2) { bt2 = 0; if(irq ? r->bt2 : (o6 >= 0x28)) fetch++; }
		for(int h = 0; h < (irq ? 1 : len / 2); h++)
		{
			const uint32_t a = pc + 2 * h;
			const int inram = a < RAMSZ;
			if(cache_on)
			{
				const int CI = (a >> 3) & 0x7F, SBI = (a & 4) >> 2;
				if(!(tag[CI] == (a >> 10) && valid[CI][SBI]))
				{
					int64_t f = REFILL;
					if(inram) { if((a & ~2047u) != lpa) f += 3; PG_OPEN(pc, 0, a) }
					else f += 2 * (1 + 2 * ROMW);
					tag[CI] = a >> 10; valid[CI][0] = valid[CI][1] = 1;
					fetch += f; R->refills++;
				}
			}
			else
			{
				if((a & ~3u) != unc_word) { fetch += UNC[bus_data]; unc_word = a & ~3u; bus_data = 0; R->uncw++; }
				if(inram) { if((a & ~2047u) != lpa) fetch += 3; PG_OPEN(pc, 0, a) }
				else fetch += ROMW;
			}
		}

		/* flag stall */
		int64_t flag = r->flag;
		if(flag && c->nnofl && (c->nofl[0].lo == 0 && c->nofl[0].hi == 0xFFFFFFFFu ? 1 : in_ranges(c->nofl, c->nnofl, pc))) { cost -= flag; flag = 0; }

		/* data accesses */
		int64_t dm = 0;                  /* this instruction's change so far */
		int64_t kst = 0, iow = 0, ldws = 0, pens = 0, dq = 0, kgap = 0, kslack = 0, kblock = 0, kdrain = 0, kw = 0, kbw = 0, kburst = 0;
		int mbad = -1;
		for(unsigned i = 0; i < r->nmem; i++)
		{
			const kt_mem_t *a = &m[i];
			const unsigned kind = a->kind & 15;
			const int64_t ta = t + a->off + (fetch - (r->ic + r->unc + r->bt2)) + dm;
			int64_t d = 0;
			switch(kind)
			{
			 case KT_RAMR:
			 {
				int64_t lw = 0, pn = 0;
				const int64_t tl = ta + a->turn;
				if(LDDRAIN) { const int64_t dr = busy_until > tl ? busy_until - tl : 0; if(dr) lw = dr + LDDRAIN - 1; }
				else if(LDWIN >= 0 && tl - wr_issued <= LDWIN) { const int64_t dr = (busy_until > tl ? busy_until - tl : 0) + LDADJ; if(dr > 0) lw = dr; }
				if(c->no_kwait) lw = 0;
				if(a->addr < 0x1000000u) { if((a->addr & ~2047u) != lpa) pn = 3; PG_OPEN(pc, 1, a->addr) }
				d = (lw - a->ldw) + (pn - a->pen);
				if(identity && d) mbad = kind;
				ldws += lw; pens += pn; dq += a->turn;
				bus_data = 1;
				break;
			 }
			 case KT_RAMW:
				if(a->addr < 0x1000000u) PG_OPEN(pc, 2, a->addr)
				dq += a->stq; R->wpen += a->pen;
				bus_data = 1;
				break;
			 case KT_KBUSW:
			 {
				int64_t w = prev_until > ta ? prev_until - ta : 0;
				if(c->no_kwait) w = 0;
				int64_t st = ta + w; if(busy_until > st) st = busy_until;
				if((a->kind & KT_F_KDATA) && kram_busy > st) st = kram_busy;
				st += a->hold;
				prev_until = busy_until; busy_until = st + a->len;
				wr_issued = ta + w + ISSUE;
				d = w - a->wait;
				if(identity && d) mbad = kind;
				iow += w; kbw++;
				bus_data = 2;
				break;
			 }
			 case KT_KRAMW:
			 {
				int64_t w = prev_until > ta ? prev_until - ta : 0;
				if(c->no_kwait) w = 0;
				int64_t rd = ta + w; if(busy_until > rd) rd = busy_until;
				if(kram_busy > rd) rd = kram_busy;
				rd += a->hold;
				int64_t D = a->drain;
				if(c->latch >= 0) D = c->latch;
				else if(c->latch_idle >= 0 && a->drain <= c->idle_max) D = c->latch_idle;
				D += c->latch_add;
				if(last_kram >= 0 && ta - last_kram < BURST_GAP) { if(kram_busy < ta) kslack += ta - kram_busy; kgap += ta - last_kram; }
				else kburst++;
				last_kram = ta;
				kblock += rd - (ta + w); kdrain += D;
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

		/* a taken branch: the next instruction is not the following one */
		if(!irq && ((o6 >= 0x20 && o6 <= 0x27) || o6 == 0x06 || o6 == 0x2A || o6 == 0x2B) && have_next && next_pc != pc + len)
		{
			if(cache_on) bt2 = (next_pc & 2) != 0;
			else { unc_word = ~0u; fetch += UNC_BR; }
		}

		cost += fetch + dm;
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
		s->cnt++; s->cyc += (uint64_t)cost; s->fetch += (uint64_t)fetch; s->flag += (uint64_t)flag;
		s->kstall += (uint64_t)kst; s->iowait += (uint64_t)iow; s->ldw += (uint64_t)ldws; s->pen += (uint64_t)pens; s->dramq += (uint64_t)dq;
		s->kw += (uint64_t)kw; s->kgap += (uint64_t)kgap; s->kslack += (uint64_t)kslack; s->kblock += (uint64_t)kblock; s->kdrain += (uint64_t)kdrain;
		s->kbw += (uint64_t)kbw; s->kburst += (uint64_t)kburst;
		if(kw && !kburst) { const int64_t g = kgap > 64 ? 65 : kgap; R->gap_hist[g < 0 ? 0 : g]++; R->stall_hist[kst > 32 ? 33 : kst]++; }
		if(o6 == 0x1A && !irq) R->idle += (uint64_t)cost;      /* HALT: waiting for an interrupt */
		R->total += (uint64_t)cost; R->insns++;
		R->fetch += (uint64_t)fetch; R->flag += (uint64_t)flag; R->kstall += (uint64_t)kst; R->kbwait += (uint64_t)iow;
		R->ldw += (uint64_t)ldws; R->pen += (uint64_t)pens; R->dramq += (uint64_t)dq; R->kw += (uint64_t)kw; R->kbw += (uint64_t)kbw;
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
	printf("  loads behind I/O writes %llu  DRAM page changes of loads %llu (of fetches: in fetch; of stores %llu, on the posted write)\n"
	       "  DRAM write queue/turnaround %llu  cache clears %llu  loads not paired (after a non-load: 1 clk more each) %llu\n",
		(unsigned long long)R->ldw, (unsigned long long)R->pen, (unsigned long long)R->wpen, (unsigned long long)R->dramq, (unsigned long long)R->cache_clears, (unsigned long long)R->ldsolo);
}

int main(int argc, char **argv)
{
	const char *tr = NULL, *csv = NULL, *pages = NULL; int quiet = 0, what = 0;
	cfg_t W; memset(&W, 0, sizeof(W)); W.latch = W.latch_idle = -1; W.idle_max = 16; W.unc_toggle = 2;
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
	if(TN < sizeof(kt_hdr_t) || memcmp(H->magic, "V8KT", 4) || H->version != 1) { fprintf(stderr, "%s: not a V8KT v1 trace\n", tr); return 1; }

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
		fprintf(f, "pc,count,cycles,fetch,flag,kram_stall,kbus_wait,ld_wait,dram_pen,dram_queue,kram_writes,kram_gap,kram_slack,kram_block,kram_drain,kbus_writes,kram_bursts,ld_solo%s\n",
			what ? ",new_cycles,new_fetch,new_kram_stall,new_kbus_wait" : "");
		for(uint32_t i = 0; i < NSLOT; i++)
		{
			const stat_t *s = &R0.s[i];
			if(!s->cnt) continue;
			fprintf(f, "%s%06x,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu", i == NSLOT - 1 ? "-" : "0x", i == NSLOT - 1 ? 0 : i * 2,
				(unsigned long long)s->cnt, (unsigned long long)s->cyc, (unsigned long long)s->fetch, (unsigned long long)s->flag,
				(unsigned long long)s->kstall, (unsigned long long)s->iowait, (unsigned long long)s->ldw, (unsigned long long)s->pen,
				(unsigned long long)s->dramq, (unsigned long long)s->kw, (unsigned long long)s->kgap, (unsigned long long)s->kslack,
				(unsigned long long)s->kblock, (unsigned long long)s->kdrain, (unsigned long long)s->kbw, (unsigned long long)s->kburst, (unsigned long long)s->ldsolo);
			if(what) { const stat_t *n = &R1.s[i]; fprintf(f, ",%llu,%llu,%llu,%llu", (unsigned long long)n->cyc, (unsigned long long)n->fetch, (unsigned long long)n->kstall, (unsigned long long)n->iowait); }
			fprintf(f, "\n");
		}
		fclose(f);
	}
	return R0.total == rec ? 0 : 3;
}
