#!/usr/bin/env python3
"""Lines of VDC + KING art that look the same in all four KING phases, and the check for it.

7 MHz grid: a VDC dot is 3 ticks, a KING dot 4. To scroll by single VDC dots KING needs four pictures, 1 tick
apart: dot k of phase p covers world ticks 4k+p .. 4k+p+3. A KING colour edge then moves by up to 3 ticks from
phase to phase, which is seen as edges that change width while the view moves. It is not seen if two clear VDC dots
side by side always have the same KING colour behind them: each change of KING's colour lies behind an opaque dot.

    solve(cost_vdc, cost_king)   the best such line, exactly (dynamic programme; the line is a ring, as a map row is)
    phases(choice)               KING's four pictures of it
    differing(choice, pictures)  ticks that do not look as in phase 0: must be 0 for art that scrolls
    solve_cells(..), cell_phases(..), cells_differing(..)   the same for a set of 8 dot cells that stand beside each
                                 other in maps in many ways
    python3 phase_mix.py         self-test: the solved line passes, one resampled for each phase by itself fails

Costs are yours (squared error in the colours the console shows, see pcfx-yuv-palette). A line is a multiple of 4
VDC dots long. A cell is right only beside certain cells: KING's last dot reaches 0 to 3 ticks into the next one.
"""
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


def _solve_lines(vdc, king, start, end):
    """Lines [n, w] with what each KING colour costs in the first dot and behind the last. -> choice, KING's last dot."""
    n, w, colours = king.shape
    clear, shown = np.empty(king.shape), np.empty(vdc.shape)              # the best line up to dot d that ends so
    clear[:, 0], shown[:, 0] = king[:, 0] + start, vdc[:, 0]
    for d in range(1, w):
        clear[:, d] = king[:, d] + np.minimum(clear[:, d - 1], shown[:, d - 1, None])
        shown[:, d] = vdc[:, d] + np.minimum(shown[:, d - 1], clear[:, d - 1].min(1))
    last = clear[:, -1] + end
    now = np.where(shown[:, -1] + end.min(1) <= last.min(1), VDC, last.argmin(1))
    reach = np.where(now == VDC, end.argmin(1), now)
    choice, rows = np.empty(vdc.shape, int), np.arange(n)
    for d in range(w - 1, -1, -1):
        choice[:, d] = now
        if d:
            a, b = clear[:, d - 1], shown[:, d - 1]
            now = np.where(now == VDC, np.where(b <= a.min(1), VDC, a.argmin(1)), np.where(b <= a[rows, now], VDC, now))
    return choice, reach


def solve_cells(cost_vdc, cost_king, pairs, plain_left=(), clear_right=(), apart=None, turns=60):
    """A tile set. cost_vdc [cells, rows, w], cost_king [cells, rows, w, colours], w a multiple of 4.
    pairs {(left, right): how often}: EVERY two cells that can stand so - in the maps, at a room's edge, a tile beside
    itself where it is repeated, replaced tiles, and pairs logged from the running game.
    plain_left: cells that may stand right of one KING draws nothing in; clear_right: cells left of one whose first dot
    shows the plane behind (sky). apart [colours, colours]: the cost of a wish for one colour where a neighbour has another.
    -> choice [cells, rows, w], reach [cells, rows]: KING's last dot, which runs into the next cell."""
    vdc, king = np.asarray(cost_vdc, float), np.asarray(cost_king, float)
    n, rows, w, colours = king.shape
    if w % 4:
        raise ValueError("a cell is a multiple of 4 VDC dots wide")
    if apart is None:
        apart = 4 * vdc.mean() * (1 - np.eye(colours))
    l, r, count = np.array([(a, b, c) for (a, b), c in pairs.items()], int).reshape(-1, 3).T
    of_r, of_l = count / np.bincount(r, count, n)[r], count / np.bincount(l, count, n)[l]
    plain, sky = np.isin(np.arange(n), list(plain_left)), np.isin(np.arange(n), list(clear_right))
    vdc, king = vdc.copy(), king.copy()
    never = 1 + 4 * w * max(vdc.max(), king.max(), np.max(apart))
    king[plain, :, 0] += never
    king[sky, :, -1] += never
    choice, reach = np.full((n, rows, w), VDC), np.zeros((n, rows), int)
    stale, rng = np.ones(n, bool), np.random.default_rng(1)
    for turn in range(turns):
        some = np.flatnonzero(stale & (rng.random(n) < (.5 if turn else 1)))   # half of them, or two would swap for ever
        if not stale.any():
            break
        if not len(some):
            continue
        stale[some] = turn == 0
        start, end = np.zeros((2, n, rows, colours))
        if turn:
            np.add.at(start, r, apart[reach[l]] * of_r[:, None, None])
            first = choice[r][..., 0]
            np.add.at(end, l, np.where((first != VDC)[..., None], apart[first], 0) * of_l[:, None, None])
        c, e = _solve_lines(vdc[some].reshape(-1, w), king[some].reshape(-1, w, colours),
                            start[some].reshape(-1, colours), end[some].reshape(-1, colours))
        c, e = c.reshape(-1, rows, w), e.reshape(-1, rows)
        moved_end, moved_start = some[(e != reach[some]).any(1)], some[(c[..., 0] != choice[some][..., 0]).any(1)]
        choice[some], reach[some] = c, e
        stale[r[np.isin(l, moved_end)]] = True
        stale[l[np.isin(r, moved_start)]] = True
    choice[plain, :, 0] = VDC                                              # what still disagrees: the VDC draws the first dot
    choice[sky, :, -1] = VDC
    reach[sky] = VDC
    bad = np.zeros((n, rows), bool)
    np.logical_or.at(bad, r, (choice[r][..., 0] != VDC) & (choice[r][..., 0] != reach[l]))
    choice[..., 0][bad] = VDC
    return choice, reach


def cell_phases(choice, reach, nothing=0):
    """[cells, 4, rows, 3w/4] KING colours. A dot wholly behind the VDC's gets `nothing`."""
    n, rows, w = choice.shape
    ticks = np.concatenate([np.repeat(choice, 3, 2), np.repeat(reach[..., None], 4, 2)], 2)
    out = np.stack([ticks[:, :, p:p + 3 * w].reshape(n, rows, 3 * w // 4, 4).max(-1) for p in range(4)], 1)
    return np.where(out == VDC, nothing, out)


def cells_differing(choice, pictures, pairs):
    """{(left, right): ticks of the right cell that do not look as in phase 0}, only those that have any: must be empty.
    Give it what is really shipped (decoded from the packed file) and every pair, not only those that were solved."""
    w = choice.shape[2]
    out = {}
    for a, b in pairs:
        dots = np.repeat(choice[b], 3, 1)
        look = []
        for p in range(4):
            line = np.repeat(np.concatenate([pictures[a, p], pictures[b, p]], 1), 4, 1)
            look.append(np.where(dots == VDC, VDC, line[:, 3 * w - p:6 * w - p]))
        k = int((np.array(look[1:]) != look[0]).any(0).sum())
        if k:
            out[a, b] = k
    return out


def _test_cells():
    rng = np.random.default_rng(2)
    n, rows, w, colours = 40, 16, 8, 5
    king, vdc = rng.random((n, rows, w, colours)), rng.random((n, rows, w)) * .6 + .1
    pairs = {(int(a), int(b)): int(c) for a, b, c in zip(*rng.integers(0, n, (2, 150)), rng.integers(1, 9, 150))}
    plain, sky = {3, 4}, {7}
    choice, reach = solve_cells(vdc, king, pairs, plain, sky)
    pictures = cell_phases(choice, reach)
    assert not cells_differing(choice, pictures, pairs)
    assert (choice[[3, 4], :, 0] == VDC).all() and (choice[7, :, -1] == VDC).all()
    alone, ends = solve_cells(vdc, king, {(i, i): 1 for i in range(n)})    # right beside themselves only
    assert cells_differing(alone, cell_phases(alone, ends), pairs), "the check does not see the fault"

    def error(c):
        return np.where(c == VDC, vdc, np.take_along_axis(king, np.maximum(c, 0)[..., None], 3)[..., 0]).sum()
    assert error(choice) < .97 * vdc.sum(), "KING is of no use"
    one, end = solve_cells(vdc[:1, :1], king[:1, :1], {(0, 0): 1})         # a cell beside itself is a ring
    assert error_of(one[0, 0], vdc[0, 0], king[0, 0]) >= solve(vdc[0, 0], king[0, 0])[1] - 1e-9
    print("ok: %d cells in %d pairs differ in 0 ticks; error %.0f, %.0f with the VDC alone" % (n, len(pairs), error(choice), vdc.sum()))


def error_of(choice, vdc, king):
    """What a line costs."""
    return sum(vdc[d] if c == VDC else king[d, c] for d, c in enumerate(choice))


def _test():
    rng = np.random.default_rng(1)
    naive = 0
    for _ in range(40):
        n, colours = 32, 6
        king, vdc = rng.random((n, colours)), rng.random(n) * .6 + .1
        choice, cost = solve(vdc, king)
        assert differing(choice, phases(choice)) == 0
        assert np.isclose(cost, error_of(choice, vdc, king))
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
    _test()
    _test_cells()
