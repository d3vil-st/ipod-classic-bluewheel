# SPDX-License-Identifier: GPL-3.0-or-later
"""The Vorbis packet decoder of the DSP, in the restricted Python of the Opus parser's compiler (../opus/compiler.py):
an audio packet's bits to the residues (X) and the operation list (Y) that the renderer (renderer.py) runs. As Python
it is the model; compiled (joined.py) it is the program.

The packet lies in PKT, two bytes a halfword, the first byte low, three halfwords of 0 behind it. The stream's setup
is in a table the ARM fills once a track (src/formats/vorbis_setup.c), read as TABU (unsigned halfwords) and, the
lattice books' vectors in it, as VAL (signed):

  [0] modes  [1] bits of a mode number  [2] -> modes: (block flag, -> mapping) each
  [3] coefficients of a short block  [4] of a long one  [5] channels  [6] -> books (= BOOKS_AT): (-> root, dimension
      (0: a book without vectors), -> fast table) each
  mapping: [0] coupling steps (0 / 1)  [1] magnitude channel  [2] angle channel  [3] [4] the channels' submaps
           [5] submaps, then (-> floor, -> residue) each
  floor:   [0] multiplier  [1] bits of a post's value  [2] the values' range  [3] partitions  [4] posts
           [5] -> partition classes  [6] -> classes: (dimension, subclass bits, master book, 8 books (NONE: none))
           [7] -> posts' places  [8] -> low neighbours  [9] -> high neighbours  [10] -> posts in rising order
  residue: [0] type  [1] begin  [2] end  [3] partition size  [4] classes  [5] the class book  [6] stages
           [7] classes a codeword  [8] class words (classes ^ [7])  [9] -> stage bits of a class
           [10] -> books (class * 8 + stage, NONE: none)  [11] -> the class words' digits ([7] each)
  a book's tree: nodes of two halfwords (bit 0, bit 1), from its root: 0x8000 | payload = a leaf, else the node's
           number in the book (* 2 + root). A leaf's payload: the entry (books without vectors), or where its
           vector starts in the table (value >> 8 each; they lie behind the tree).
  a book's fast table: for each value of the next FAST bits (the first bit lowest) two halfwords: the leaf those
           bits reach and its code's length, or the node they lead to and FAST.
All "->" count from the table's start. Conventions as the Opus parser's: values within 24 bits, no division but udiv.
"""
from . import renderer as _V
from ..opus.compiler import Arr

OP_END = _V.OP["END"]
OP_IMDCT = _V.OP["IMDCT"]
OP_OUTPUT = _V.OP["OUTPUT"]
OP_COPY = _V.OP["COPY"]
OP_YSET = _V.OP["YSET"]
OP_ZERO = _V.OP["ZERO"]
OP_COUPLE = _V.OP["COUPLE"]
OP_FLOOR = _V.OP["FLOOR"]
LEAD = _V.LEAD
X_DATA0 = _V.X_DATA[0]
X_AREA0 = _V.X_AREA[0]
X_AREA1 = _V.X_AREA[1]
X_D = _V.X_D
X_LEVELS = _V.X_LTAB
Y_PCM0 = _V.Y_PCM[0]
Y_PCM1 = _V.Y_PCM[1]
SCATTER_SHORT = _V.SCATTER[128]
SCATTER_LONG = _V.SCATTER[1024]
DESC_SHORT = _V.DESC[(128, 128)]
DESC_LONG = _V.DESC[(1024, 1024)]
DESC_MIXED = _V.DESC[(1024, 128)]
NONE = 0xFFFF
PKT_BYTES = 4096                              # the longest packet taken
POSTS_MAX = 65
BOOKS_AT = 7                                  # the books' entries in the table
FAST = 5                                      # bits of a book's fast table

TABU = Arr(0x7FFF, rom=True)                  # the setup
VAL = Arr(0x7FFF, signed=True, rom=True)      # the same halfwords, signed: the vectors
PKT = Arr(PKT_BYTES // 2 + 3)
RES = Arr(2048, bits=24)                      # the two channels' residues: X_DATA0 .., 1,024 each
LIST = Arr(_V.LIST_MAX)
FIT = Arr(2 * POSTS_MAX)                      # the floors' post values, a channel after the other
NONZERO = Arr(2)
SEGMENTS = Arr(2)                             # (the segments a channel's floor gave: 0 = no floor)
WORDS = Arr(128)                              # a residue's class words (-> their digits in TABU), a channel after the other

TABU.external = VAL.external = PKT.external = RES.external = LIST.external = True

prev_n = 0                                    # the block before: its coefficients (0 = none: a track's start, a seek)
ring = 0                                      # which of OSOS's two buffers the next start fills


# --- the runtime (hand-written routines on the DSP: runtime.py; these are their models) ---------------------------------
class _State:
    pos = nbits = at = 0


_S = _State()


def bs_init(nbytes):
    """The packet in PKT, nbytes long, from its first bit."""
    _S.pos, _S.nbits = 0, nbytes << 3


def bs_eop():
    """1 once a read went past the packet's end (every read after that fails as well)."""
    return int(_S.pos > _S.nbits)


def bits(n):
    """The packet's next n bits (n <= 8), the first one lowest; 0 past the end."""
    if _S.pos + n > _S.nbits:
        _S.pos = _S.nbits + 1
        return 0
    s = _S.pos & 15
    i = _S.pos >> 4
    v = ((PKT[i] >> s) | ((PKT[i + 1] & ((1 << s) - 1)) << (16 - s))) & ((1 << n) - 1)
    _S.pos += n
    return v


def book(k):
    """One codeword of book k: its leaf's payload, or -1 when the packet ends inside it."""
    root = TABU[BOOKS_AT + 3 * k]
    node = root
    while 1:
        if _S.pos + 1 > _S.nbits:
            _S.pos = _S.nbits + 1
            return -1
        b = bits(1)
        c = TABU[node + b]
        if c & 0x8000:
            return c & 0x7FFF
        node = root + 2 * c


def part2(vq, at, left):
    """A partition of a two-channel type-2 residue: codewords of book vq (an even dimension), their values added
    into the two channels in turn from coefficient `at`, `left` values. 0 when the packet ends inside it."""
    dim = TABU[BOOKS_AT + 3 * vq + 1]
    while left > 0:
        e = book(vq)
        if e < 0:
            return 0
        for d in range(0, dim, 2):
            RES[at] = RES[at] + (VAL[e + d] << 8)
            RES[1024 + at] = RES[1024 + at] + (VAL[e + d + 1] << 8)
            at += 1
        left -= dim
    return 1


def res_zero(at, n):
    """n residue words (an even count) from RES[at] to 0."""
    for i in range(n):
        RES[at + i] = 0


def put(w):
    LIST[_S.at] = w & 0xFFFF
    _S.at += 1


def list_pos():
    return _S.at


def list_set(n):
    _S.at = n


def list_poke(at, w):
    LIST[at] = w & 0xFFFF


def udiv(a, b):
    assert 0 <= a < 1 << 23 and 0 < b < 1 << 16
    return a // b


# --- the floor ---------------------------------------------------------------------------------------------------------
def render_point(x0, x1, y0, y1, x):
    y0 = y0 & 0x7FFF
    y1 = y1 & 0x7FFF
    dy = y1 - y0
    off = udiv(abs(dy) * (x - x0), x1 - x0)
    if dy < 0:
        return y0 - off
    return y0 + off


def floor_posts(fl, c):
    """Channel c's floor: 1 and its post values in FIT (0x8000: a post on its neighbours' line), or 0 (no floor)."""
    if bits(1) == 0:
        return 0
    at = c * POSTS_MAX
    ybits = TABU[fl + 1]
    quant = TABU[fl + 2]
    FIT[at] = bits(ybits)
    FIT[at + 1] = bits(ybits)
    j = 2
    for i in range(TABU[fl + 3]):
        cl = TABU[fl + 6] + 11 * TABU[TABU[fl + 5] + i]
        cdim = TABU[cl]
        csub = TABU[cl + 1]
        cval = 0
        if csub:
            cval = book(TABU[cl + 2])
            if cval < 0:
                return 0
        for k in range(cdim):
            bk = TABU[cl + 3 + (cval & ((1 << csub) - 1))]
            cval = cval >> csub
            v = 0
            if bk != NONE:
                v = book(bk)
                if v < 0:
                    return 0
            FIT[at + j + k] = v
        j += cdim
    if bs_eop():
        return 0
    posts = TABU[fl + 7]
    for i in range(2, TABU[fl + 4]):
        lo = TABU[TABU[fl + 8] + i - 2]
        hi = TABU[TABU[fl + 9] + i - 2]
        predicted = render_point(TABU[posts + lo], TABU[posts + hi], FIT[at + lo], FIT[at + hi], TABU[posts + i])
        hiroom = quant - predicted
        loroom = predicted
        room = min(hiroom, loroom) << 1
        val = FIT[at + i]
        if val:
            if val >= room:
                if hiroom > loroom:
                    val = val - loroom
                else:
                    val = -1 - (val - hiroom)
            elif val & 1:
                val = -((val + 1) >> 1)
            else:
                val = val >> 1
            FIT[at + i] = (val + predicted) & 0x7FFF
            FIT[at + lo] = FIT[at + lo] & 0x7FFF
            FIT[at + hi] = FIT[at + hi] & 0x7FFF
        else:
            FIT[at + i] = predicted | 0x8000
    return 1


def segment(count, level, dy, adx):
    """One line of a floor into the list: count, level's address, base, ady, -adx, sy."""
    ady = abs(dy)
    base = udiv(ady, adx)
    put(count)
    put(X_LEVELS + level)
    if dy < 0:
        put(-base)
    else:
        put(base)
    put(ady - base * adx)
    put(-adx)
    if dy < 0:
        put(-1)
    else:
        put(1)


def floor_segments(fl, c, n):
    """Channel c's floor as the FLOOR operation's segments; returns how many."""
    at = c * POSTS_MAX
    mult = TABU[fl]
    posts = TABU[fl + 7]
    count = 0
    lx = 0
    hx = 0
    ly = min(FIT[at] * mult, 255)
    for j in range(1, TABU[fl + 4]):
        cur = TABU[TABU[fl + 10] + j]
        hy = FIT[at + cur]
        if hy < 0x8000:
            hx = TABU[posts + cur]
            hy = min(hy * mult, 255)
            if lx < n and hx > lx:
                segment(min(hx, n) - lx, ly, hy - ly, hx - lx)
                count += 1
            lx = hx
            ly = hy
    if hx < n:
        segment(n - hx, ly, 0, 1)
        count += 1
    return count


# --- the residue -------------------------------------------------------------------------------------------------------
def partition(rs, vq, c0, ch, i):
    """One partition's codewords of book vq added into the residue: for type 2 over the `ch` channels in turn, else
    into channel c0. Returns 0 at the packet's end."""
    kind = TABU[rs]
    size = TABU[rs + 3]
    begin = TABU[rs + 1]
    dim = TABU[BOOKS_AT + 3 * vq + 1]
    if dim == 0:
        return 1
    if kind == 2 and ch == 2 and (dim & 1) == 0:
        return part2(vq, i * (size >> 1) + (begin >> 1), size)
    if kind == 2:
        at = i * udiv(size, ch) + udiv(begin, ch)
        c = 0
        left = size
        while left > 0:
            e = book(vq)
            if e < 0:
                return 0
            for d in range(dim):
                RES[c * 1024 + at] = RES[c * 1024 + at] + (VAL[e + d] << 8)
                c += 1
                if c == ch:
                    c = 0
                    at += 1
            left -= dim
    elif kind == 1:
        at = c0 * 1024 + begin + i * size
        o = 0
        while o < size:
            e = book(vq)
            if e < 0:
                return 0
            for d in range(dim):
                RES[at + o + d] = RES[at + o + d] + (VAL[e + d] << 8)
            o += dim
    else:
        at = c0 * 1024 + begin + i * size
        step = udiv(size, dim)
        # (type 0: all of the partition's codewords first, then their values a dimension after the other)
        for q in range(step):
            e = book(vq)
            if e < 0:
                return 0
            WORDS[64 + q] = e
        for d in range(dim):
            for q in range(step):
                RES[at + d * step + q] = RES[at + d * step + q] + (VAL[WORDS[64 + q] + d] << 8)
    return 1


def residue(rs, c0, ch, n):
    """A submap's residue into RES: the channels c0 .. c0 + ch - 1 (type 2: one vector over them in turn)."""
    kind = TABU[rs]
    vecs = ch
    limit = n
    if kind == 2:
        vecs = 1
        limit = n * ch
    end = min(TABU[rs + 2], limit)
    count = end - TABU[rs + 1]
    if count <= 0:
        return
    size = TABU[rs + 3]
    parts = udiv(count, size)
    per = TABU[rs + 7]
    total = TABU[rs + 8]
    digits = TABU[rs + 11]
    for s in range(TABU[rs + 6]):
        i = 0
        word = 0
        while i < parts:
            if s == 0:
                for j in range(vecs):
                    temp = book(TABU[rs + 5])
                    if temp < 0 or temp >= total:
                        return
                    WORDS[j * 32 + word] = digits + temp * per
            k = 0
            while k < per and i < parts:
                for j in range(vecs):
                    cls = TABU[WORDS[j * 32 + word] + k]
                    if (TABU[TABU[rs + 9] + cls] >> s) & 1:
                        vq = TABU[TABU[rs + 10] + cls * 8 + s]
                        if vq != NONE:
                            if partition(rs, vq, c0 + j, ch, i) == 0:
                                return
                k += 1
                i += 1
            word += 1


# --- a packet ----------------------------------------------------------------------------------------------------------
def output(pairs, nch):
    put(OP_OUTPUT)
    put(pairs)
    put(X_AREA0)
    if nch == 2:
        put(X_AREA1)
    else:
        put(X_AREA0)
    if ring:
        put(Y_PCM1)
    else:
        put(Y_PCM0)


def ring_header(pairs):
    """OSOS's output ring: two buffers of 0x800 words, this one's length, then its ready word; and the list's end."""
    global ring
    put(OP_YSET)
    put(1)
    put(2)
    put(OP_YSET)
    put(2)
    put(0x800)
    put(OP_YSET)
    put(4)
    put(0x10)
    put(OP_YSET)
    if ring:
        put(8)
    else:
        put(6)
    put(2 * pairs)
    put(OP_YSET)
    if ring:
        put(7)
    else:
        put(5)
    put(1)
    put(OP_END)
    ring = ring ^ 1


def silence():
    """The list of a packet that is not sound: LEAD pairs of silence, and the next block
    follows no other."""
    global prev_n
    list_set(0)
    put(OP_ZERO)
    put(X_AREA0)
    put(LEAD)
    put(OP_ZERO)
    put(X_AREA1)
    put(LEAD)
    output(LEAD, 2)
    ring_header(LEAD)
    prev_n = 0
    return LEAD


def decode_packet(nbytes):
    """The packet in PKT: its residues into RES and its list into LIST. Returns the sample pairs its start hands
    over."""
    global prev_n
    bs_init(nbytes)
    list_set(0)
    if bits(1):
        return silence()
    m = bits(TABU[1])
    if m >= TABU[0]:
        return silence()
    mode = TABU[2] + 2 * m
    n = TABU[3]
    if TABU[mode]:
        bits(2)
        n = TABU[4]
    if bs_eop():
        return silence()
    mp = TABU[mode + 1]
    nch = TABU[5]
    for c in range(nch):
        fl = TABU[mp + 6 + 2 * TABU[mp + 3 + c]]
        nz = floor_posts(fl, c)
        NONZERO[c] = nz
        SEGMENTS[c] = nz
    if TABU[mp]:
        if NONZERO[TABU[mp + 1]] or NONZERO[TABU[mp + 2]]:
            NONZERO[TABU[mp + 1]] = 1
            NONZERO[TABU[mp + 2]] = 1
    for c in range(nch):
        if NONZERO[c]:
            res_zero(c * 1024, n)
    for sub in range(TABU[mp + 5]):
        rs = TABU[mp + 7 + 2 * sub]
        # the submap's channels: all of them (one submap), or the one that names it
        c0 = 0
        ch = 0
        for c in range(nch):
            if TABU[mp + 3 + c] == sub:
                if ch == 0:
                    c0 = c
                ch += 1
        if TABU[rs] == 2:
            any_ = 0
            for c in range(c0, c0 + ch):
                any_ = any_ | NONZERO[c]
            if any_:
                residue(rs, c0, ch, n)
        else:
            for c in range(c0, c0 + ch):
                if NONZERO[c]:
                    residue(rs, c, 1, n)
    # the list
    first = prev_n == 0
    last = prev_n
    if first:
        last = n
    overlap = min(last, n)
    pairs = (last + n) >> 1
    if first:
        pairs = LEAD
    desc = DESC_LONG
    if n == 128:
        desc = DESC_SHORT
    elif overlap == 128:
        desc = DESC_MIXED
    if first:
        for c in range(nch):
            put(OP_ZERO)
            put(X_AREA0 + c * (X_AREA1 - X_AREA0))
            put(last >> 1)
        output(pairs, nch)
    if TABU[mp] and NONZERO[0] and NONZERO[1]:
        put(OP_COUPLE)
        put(X_DATA0 + 1024 * TABU[mp + 1])
        put(X_DATA0 + 1024 * TABU[mp + 2])
        put(n)
    for c in range(nch):
        done = 0
        if NONZERO[c] and SEGMENTS[c]:
            put(OP_FLOOR)
            put(X_DATA0 + 1024 * c)
            if n == 128:
                put(SCATTER_SHORT)
            else:
                put(SCATTER_LONG)
            at = list_pos()
            put(0)
            fl = TABU[mp + 6 + 2 * TABU[mp + 3 + c]]
            done = floor_segments(fl, c, n)
            list_poke(at, done)
        if done == 0:
            if NONZERO[c] and SEGMENTS[c]:
                list_set(list_pos() - 4)        # (a floor of no segment: nothing of it stays)
            put(OP_ZERO)
            put(X_D)
            put(n)
        put(OP_IMDCT)
        put(desc)
        put(X_D)
        put(X_AREA0 + c * (X_AREA1 - X_AREA0) + ((last - overlap) >> 1))
        put(1)
        put(n)
        put(n)
    if first == 0:
        output(pairs, nch)
    for c in range(nch):
        put(OP_COPY)
        put(X_AREA0 + c * (X_AREA1 - X_AREA0))
        put(X_AREA0 + c * (X_AREA1 - X_AREA0) + ((last + n) >> 1))
        put(n >> 1)
    ring_header(pairs)
    prev_n = n
    return pairs
