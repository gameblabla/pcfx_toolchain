/* Does something write to the RAM below the program? Fill it, let the suspect run, look what changed.
 *
 *     lowtest_fill();  my_save_code();  lowtest_scan(0);  my_cd_code();  lowtest_scan(1);
 *
 * then read g_lowtest from a RAM dump (its address is in the linker map), or print it:
 * changed[k] = 0 is a pass, else first[k] .. last[k] is the range that was written.
 *
 * Call it before the program keeps anything of its own there. If you have .zdata or .zbss, set LOWTEST_FROM
 * to the end of them (__zdaend in the map). To see that the test works, write to one address between the two. */
#ifndef LOWTEST_FROM
#define LOWTEST_FROM 0x0000u
#endif
#ifndef LOWTEST_TO
#define LOWTEST_TO 0x7F00u                 /* from here on the BIOS's RAM vector table and data: do not fill that */
#endif
#define LOWTEST_SCANS 8

struct lowtest { unsigned magic, scans, changed[LOWTEST_SCANS], first[LOWTEST_SCANS], last[LOWTEST_SCANS]; };
struct lowtest g_lowtest;

static unsigned char lowtest_pattern(unsigned i) { return (unsigned char)(i * 7 + (i >> 8) + 0x35); }

void lowtest_fill(void) {
    unsigned i;
    for (i = LOWTEST_FROM; i < LOWTEST_TO; i++) *(volatile unsigned char *)i = lowtest_pattern(i);
    g_lowtest.magic = 0x4C4F5754;
}

void lowtest_scan(unsigned k) {
    unsigned i;
    for (i = LOWTEST_FROM; i < LOWTEST_TO; i++) {
        volatile unsigned char *const p = (volatile unsigned char *)i;
        if (*p == lowtest_pattern(i)) continue;
        if (!g_lowtest.changed[k]++) g_lowtest.first[k] = i;
        g_lowtest.last[k] = i;
        *p = lowtest_pattern(i);
    }
    g_lowtest.scans |= 1u << k;
}
