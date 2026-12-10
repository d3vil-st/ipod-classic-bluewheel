# SPDX-License-Identifier: GPL-3.0-or-later
"""The Opus parser compiled for the DSP: its source (parser.py) through the compiler, with the runtime's routines,
and where its data lives."""
import json
from pathlib import Path

from . import compiler, parser, runtime
from . import rangedec as R
from .layout import SM1_Y_LIST, SM1_Y_PVQ
from ...asm import Asm

# (and ctx_remaining_bits: the bits left in eighths, past 16 bits in frames over 511 bytes - ranges.json has the
# globals' values at the ends of frames only)
WIDE = ["alloc_search.psum", "interp_bits2pulses.psum", "bits_search.psum", "bits_search.total", "alloc_search.total", "ctx_remaining_bits",
        "$res0", "$res1"]


def kinds():
    """The storage of the parser's variables: {qualified name: "u16" / "w24"} for those that are not signed 16-bit
    words, from the ranges their values had in the model over test streams (ranges.json: "big:" those of frames
    over 511 bytes, whose bit counts in eighths pass 16 bits)."""
    ranges = {}
    for k, (lo, hi) in json.loads((Path(__file__).resolve().parent / "ranges.json").read_text()).items():
        if k.startswith("["):
            continue
        k = k[4:] if k.startswith("big:") else k
        plo, phi = ranges.get(k, (lo, hi))
        ranges[k] = (min(lo, plo), max(hi, phi))
    out = {}
    for k, (lo, hi) in ranges.items():
        if lo >= 0 and hi > 32767:
            out[k] = "u16" if hi <= 65535 else "w24"
        elif lo < -32768 or hi > 32767:
            out[k] = "w24"
    for k in WIDE:
        out[k] = "w24"
    return out


# Where the parser's data lives. Y holds the frame's list from SM1_Y_LIST, then from Y_TAIL the range decoder's words,
# the parser's small arrays and its Y variables, then the stack: the list's room is Y_TAIL - SM1_Y_LIST less OP_MAX,
# 4,040 words. The model's longest lists over test streams (2026-12-09): 3,980 words (510 kb/s CBR, every frame 1,275
# bytes), 3,735 (320 kb/s VBR), 3,543 (450 kb/s CBR); 3,240 words, the room before, lost frames from about 1,000
# bytes on. For it the cache tables went to X with the other big tables, three small arrays the allocation searches
# take by address to Y's free words below the renderer's constants (Y_HIGH), and the X variables to the spectrum
# area. The big tables and the packet are in X's spectrum area, which nothing uses until the list is rendered (the
# ARM writes the tables before each start), and so are the X variables (a frame's own); what must outlive a frame is
# in Y and in the X arrays at X_KEEP.
Y_TAIL, X_FRAME, X_FRAME_END, X_KEEP, X_KEEP_END = 0x2060, 0x0040, 0x0D50, 0x1DD8, 0x2000
Y_HIGH, Y_HIGH_END = 0x3EE0, 0x3F20             # (frame's tables end below Y_HIGH, its constants start at Y_HIGH_END)
Y_HIGH_ARRAYS = ["BITS1", "BITS2", "CAP"]
X_RTAB = X_KEEP_END - 128                      # the reciprocal table (rangedec.RTAB), at the kept area's end
X_ROM = ["ALLOCW", "CACHE_CAPS", "CACHE_BITS", "CACHE_INDEX", "E_PROB", "EMEANS", "TF_SELECT", "LOG2_FRAC", "TRIM_ICDF", "SPREAD_ICDF", "TAPSET_ICDF", "SMALL_ENERGY_ICDF",
         "EXP2_TABLE8", "BIT_INTERLEAVE", "BIT_DEINTERLEAVE", "PRED_COEF", "BETA_COEF", "SPREAD_FACTOR", "COMB_GAINS", "ORDTABS"]
X_WORK = ["OLD_E", "OLD_LOGE", "OLD_LOGE2", "COLLAPSE", "THRESH", "TRIM_OFF"]
X_REVERSED = ["THRESH", "TRIM_OFF", "ALLOCW"]                        # stored last element first: hand-written loops walk them with the bands downwards
X_FUNCS = ["decode_frame", "synthesis", "anti_collapse", "tf_decode", "em_comb", "keep", "unquant_energy_finalise", "unquant_fine_energy",
           "em_synth", "em_channel", "transform", "em_stereo2", "em_anti", "celt_exp2", "celt_exp2_frac", "celt_rsqrt_norm", "celt_sqrt_shl",
           "em_band", "em_out", "em_begin", "em_halfsum", "em_renorm", "em_perm", "em_haar", "em_copy", "em_scale", "em_n1", "em_merge",
           "em_neg", "em_zero", "em_noise", "em_fold", "em_exprot", "em_pvq",
           # (2026-12-09: Y's room for the list - the big non-recursive ones; a recursive function's X variables would
           # take two stack words each)
           "quant_all_bands", "interp_bits2pulses", "unquant_coarse_energy", "compute_allocation"]
# What outlives a frame (the rest is the frame's own; libopus's CELTDecoder: oldBandE, oldLogE, oldLogE2, postfilter_*,
# rng): the ARM writes their starting values at a track's start and a seek (src/formats/formats.c).
PERSIST_CELLS = ["pf_period", "pf_gain", "pf_tapset", "pf_period_old", "pf_gain_old", "pf_tapset_old", "st_rng_lo", "st_rng_hi",
                 "prev_n", "ring", "chan"]
PERSIST_ARRAYS = ["OLD_E", "OLD_LOGE", "OLD_LOGE2"]
PKT_PAD = 16                                  # zero words in front of the packet and 32 behind it
PKT_ROOM = 1275                               # the packet's bytes at most (a CELT frame of 20 ms), one an X word
STACK = 96


# functions called from one place, compiled into their caller (no arguments through memory, no return chain)
INLINE = ["pvq_index", "compute_qn", "bitexact_log2tan", "em_pvq", "em_band", "em_merge", "celt_sqrt_shl", "exp_rotation", "quant_band_stereo"]
# (measured on the bench: alg_unquant, pvq_mask and celt_rcp_parts come out slower inlined - their callers' variables
# lose registers or are saved around the recursion -, em_exprot too with exp_rotation inlined, and the other emitters
# make no difference)


def build(test=False):
    """The program and its compiler. Sets the range decoder's addresses (rangedec's module variables)."""
    A = Asm()
    R.MEM = R.XPKT = True
    R.Y_CORR, R.Y_RSEED, R.Y_ENDW = Y_TAIL, Y_TAIL + 8, Y_TAIL + 72            # (Y_ENDW .. + 4: the end, the counters, a pointer's way)
    R.Y_PKT = X_FRAME + PKT_PAD
    R.RTAB_X = X_RTAB
    at_y, at_x, at_k, at_h = Y_TAIL + 80, R.Y_PKT + PKT_ROOM + 32, X_KEEP, Y_HIGH
    for name in sorted(k for k, v in vars(parser).items() if isinstance(v, compiler.Arr)):
        arr = getattr(parser, name)
        if getattr(arr, "external", False):
            continue
        arr.reverse = name in X_REVERSED
        if name in X_ROM:
            arr.mem, arr.addr, at_x = "X", at_x, at_x + len(arr)
        elif name in Y_HIGH_ARRAYS:
            at_h += name == "CAP"             # (a word apart: the searches read the word below band 0, and drop it)
            arr.mem, arr.addr, at_h = "Y", at_h, at_h + len(arr)
        elif name in X_WORK:
            arr.mem, arr.addr, at_k = "X", at_k, at_k + len(arr)
        else:
            arr.mem, arr.addr, at_y = "Y", at_y, at_y + len(arr)
    assert at_h <= Y_HIGH_END, hex(at_h)
    x_save, at_x = at_x, at_x + 8             # (the registers a hand-written routine borrows, for its run)
    assert at_x <= X_FRAME_END, hex(at_x)
    stack = SM1_Y_PVQ - STACK
    alloc = {"bits1": parser.BITS1.addr, "bits2": parser.BITS2.addr, "cap": parser.CAP.addr, "thresh": parser.THRESH.addr, "x_save": x_save,
             "allocw": parser.ALLOCW.addr, "trim": parser.TRIM_OFF.addr, "offsets": parser.OFFSETS.addr, "y_ptr": R.Y_ENDW + 4}
    rt = runtime.runtime(SM1_Y_LIST, parser.SM1_Y_PVQ, parser.CACHE_INDEX.addr, parser.CACHE_BITS.addr, Y_TAIL - SM1_Y_LIST, parser.OP_MAX,
                         alloc)
    # r9 a variable's register as well (the return chain in r3, which is free at a function's exit)
    regs = ([1, 2, 3, 4, 5], [7, 8, 9, 14, 15], 3, [14, 15])
    # (the X variables are a frame's own: in the spectrum area behind the tables, where the renderer's work goes
    # after the parse; what outlives a frame is in Y and in the X arrays at X_KEEP)
    C = compiler.Compiler(A, parser, at_y, at_x, kinds(), rt, None, stack, regs=regs, inline_calls=INLINE)
    C.arrays_end, C.x_rom_end = at_y, at_x
    C.carry_set, C.carry_use, C.carry_regs = {"ec_decode", "ec_decode_bin"}, {"ec_update"}, {14, 15}   # ext
    C.xcell_funcs = set(X_FUNCS)
    C.compile("decode_frame")
    assert C.y_next <= stack, f"Y cells end at {C.y_next:#x}, the stack starts at {stack:#x}"
    assert C.x_next <= X_FRAME_END, hex(C.x_next)
    assert at_k <= X_RTAB, hex(at_k)
    return A, C
