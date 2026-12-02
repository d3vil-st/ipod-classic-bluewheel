# SPDX-License-Identifier: GPL-3.0-or-later
"""The renderer as the parser sees it: the list's operation codes and the addresses that go into it."""
from . import bands, frame

_T = frame.Tables()
assert frame.Y_LIST < bands.Y_PVQ < frame.Y_TAB       # the list ends where the pulse decoder's table begins
OPS = {f"SM1_OP_{n}": i for i, n in enumerate(frame.OPS)}
ADDRESSES = {"SM1_LIST_MAX": bands.Y_PVQ - frame.Y_LIST, "SM1_Y_LIST": frame.Y_LIST, "SM1_XB": bands.XB, "SM1_NORM": bands.NORM,
             "SM1_FFTBUF": frame.FFTBUF, "SM1_X_STATE": frame.X_STATE, "SM1_OUT0": frame.OUT[0], "SM1_OUT1": frame.OUT[1],
             "SM1_HIST": frame.HIST, "SM1_OVERLAP": frame.OVERLAP, "SM1_Y_PCM": frame.Y_PCM, "SM1_Y_PVQ": bands.Y_PVQ, "SM1_FADE": _T.fade,
             "SM1_ORDTAB_PLAIN": bands.ORDTAB[0], **{f"SM1_ORDTAB_{k}": v for k, v in bands.ORDTAB.items() if k}}
_BIG, _SMALL = max(_T.desc), min(_T.desc)
TRANSFORMS = {f"SM1_DESC_{_BIG}": _T.desc[_BIG], f"SM1_DESC_{_SMALL}": _T.desc[_SMALL],
              f"SM1_DTAB_{_BIG}": _T.dtab[_BIG], f"SM1_DTAB_{_SMALL}": _T.dtab[_SMALL]}
globals().update({**OPS, **ADDRESSES, **TRANSFORMS})
__all__ = [*OPS, *ADDRESSES, *TRANSFORMS]
