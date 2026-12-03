# SPDX-License-Identifier: GPL-3.0-or-later
"""The pulse decoder of CELT (libopus cwrs.c: cwrsi) as the DSP program computes it, and its table (CELT_PVQ_U_DATA
with its row offsets, pvq_table.json) as Y words."""
import json
from pathlib import Path

_TABLE = json.loads((Path(__file__).resolve().parent / "pvq_table.json").read_text())
DATA, ROWS = _TABLE["data"], _TABLE["rows"]


def U(a, b):
    return DATA[ROWS[min(a, b)] + max(a, b)]


def decode(n, k, i):
    """The pulse vector of index i for n dimensions and k pulses."""
    y = []
    while n > 2:
        if k >= n:
            p = U(n, k + 1)
            s = i >= p
            if s:
                i -= p
            k0 = k
            if U(n, n) > i:
                k = n
                while True:
                    k -= 1
                    p = U(k, n)
                    if p <= i:
                        break
            else:
                p = U(n, k)
                while p > i:
                    k -= 1
                    p = U(n, k)
            i -= p
            y.append(-(k0 - k) if s else k0 - k)
        else:
            p, q = U(k, n), U(k + 1, n)
            if p <= i < q:
                i -= p
                y.append(0)
            else:
                s = i >= q
                if s:
                    i -= q
                k0 = k
                while True:
                    k -= 1
                    p = U(k, n)
                    if p <= i:
                        break
                i -= p
                y.append(-(k0 - k) if s else k0 - k)
        n -= 1
    p = 2 * k + 1
    s = i >= p
    if s:
        i -= p
    k0 = k
    k = (i + 1) >> 1
    if k:
        i -= 2 * k - 1
    y.append(-(k0 - k) if s else k0 - k)
    y.append(-k if i else k)
    return y


def y_words(base):
    """(row-base words, table words): the table as [low 16, high 16] per entry from `base`; a row's base word is the
    address of the high half of its entry 0, so that base + 2 * column is an entry's high half and two reads with the
    address stepping down give high, then low."""
    table = []
    for v in DATA:
        table += [v & 0xFFFF, v >> 16]
    return [base + 2 * r + 1 for r in ROWS], table
