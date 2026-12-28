#!/usr/bin/env python3
"""Lines of VDC + KING art that look the same in all four KING phases, and the check for it.

7 MHz grid: a VDC dot is 3 ticks, a KING dot 4. To scroll by single VDC dots KING needs four pictures, 1 tick
apart: dot k of phase p covers world ticks 4k+p .. 4k+p+3. A KING colour edge then moves by up to 3 ticks from
phase to phase, which is seen as edges that change width while the view moves. It is not seen if two clear VDC dots
side by side always have the same KING colour behind them: each change of KING's colour lies behind an opaque dot.

    solve(cost_vdc, cost_king)   the best such line, exactly (dynamic programme; the line is a ring, as a map row is)
    phases(choice)               KING's four pictures of it
    differing(choice, pictures)  ticks that do not look as in phase 0: must be 0 for art that scrolls
    python3 phase_mix.py         self-test: the solved line passes, one resampled for each phase by itself fails

Costs are yours (squared error in the colours the console shows, see pcfx-yuv-palette). A line is a multiple of 4
VDC dots long. If you build cells one at a time, their neighbours in the map count too: solve or check whole rows.
"""
import sys

import numpy as np

VDC = -1                                    # choice[d]: VDC, or the number of KING's colour where the VDC dot is clear


def solve(cost_vdc, cost_king):
    """cost_vdc[d]: of the VDC's best colour at dot d; cost_king[d, c]: of leaving it clear over KING's colour c."""
    cost_vdc, cost_king = np.asarray(cost_vdc, float), np.asarray(cost_king, float)
    n, colours = cost_king.shape
    if n % 4:
        raise ValueError("a line is a multiple of 4 VDC dots")
    cost = np.column_stack([cost_king, cost_vdc])                     # state `colours`: the VDC's dot is shown
    best = (np.inf, None)
    for first in range(colours + 1):                                  # the ring: the last dot stands beside the first
        at = np.full(colours + 1, np.inf)
        at[first] = cost[0, first]
        back = np.zeros((n, colours + 1), int)
        for d in range(1, n):
            via = np.where(at <= at[colours], np.arange(colours + 1), colours)      # same colour on, or from a VDC dot
            via[colours] = int(at.argmin())                                         # a VDC dot may follow anything
            back[d] = via
            at = at[via] + cost[d]
        ends = range(colours + 1) if first == colours else (first, colours)
        last = min(ends, key=lambda s: at[s])
        if at[last] < best[0]:
            line = [last]
            for d in range(n - 1, 0, -1):
                line.append(int(back[d, line[-1]]))
            best = at[last], line[::-1]
    choice = np.array(best[1])
    return np.where(choice == colours, VDC, choice), best[0]


def phases(choice, nothing=0):
    """[4][3n/4] KING colours. A dot wholly behind the VDC's gets `nothing`."""
    choice = np.asarray(choice)
    n = len(choice)
    out = np.full((4, n * 3 // 4), nothing)
    for p in range(4):
        for k in range(n * 3 // 4):
            seen = {int(choice[(4 * k + p + t) // 3 % n]) for t in range(4)} - {VDC}
            if len(seen) > 1:
                raise ValueError("KING's colour changes in the open near VDC dot %d" % ((4 * k + p) // 3 % n))
            if seen:
                out[p, k] = seen.pop()
    return out


def differing(choice, pictures):
    """Of 3 * len(choice) ticks, how many show something else in phase 1, 2 or 3 than in phase 0."""
    choice, pictures = np.asarray(choice), np.asarray(pictures)
    ticks = np.arange(3 * len(choice))
    clear = choice[ticks // 3] == VDC
    look = [np.where(clear, VDC, pictures[p][(ticks - p) // 4 % pictures.shape[1]]) for p in range(4)]
    return int((np.array(look[1:]) != look[0]).any(0).sum())


def _test():
    rng = np.random.default_rng(1)
    naive = 0
    for _ in range(40):
        n, colours = 32, 6
        king, vdc = rng.random((n, colours)), rng.random(n) * .6 + .1
        choice, cost = solve(vdc, king)
        assert differing(choice, phases(choice)) == 0
        assert np.isclose(cost, sum(vdc[d] if c == VDC else king[d, c] for d, c in enumerate(choice)))
        free = np.where(king.min(1) < vdc, king.argmin(1), VDC)         # each dot by itself, KING resampled a phase at a time
        pictures = np.array([[max(free[(4 * k + p + 1) // 3 % n], 0) for k in range(n * 3 // 4)] for p in range(4)])
        naive += differing(free, pictures)
    for _ in range(60):                                                 # against all lines of 4 dots over 2 colours
        king, vdc = rng.random((4, 2)), rng.random(4)
        every = np.array(np.meshgrid(*[[VDC, 0, 1]] * 4)).reshape(4, -1).T
        good = [sum(vdc[d] if c == VDC else king[d, c] for d, c in enumerate(e)) for e in every
                if all(e[d] == e[d - 1] or VDC in (e[d], e[d - 1]) for d in range(4))]
        assert np.isclose(solve(vdc, king)[1], min(good))
    assert naive > 0, "the check does not see the fault"
    print("ok: solved lines differ in 0 ticks, lines made a phase at a time in %d of %d" % (naive, 40 * 96))


if __name__ == "__main__":
    sys.exit(_test())
