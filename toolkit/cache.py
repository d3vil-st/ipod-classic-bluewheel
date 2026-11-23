# SPDX-License-Identifier: GPL-3.0-or-later
"""Where build caches live: one directory per user, shared by every
checkout of bluewheel (a worktree, an installer's submodule), so a set
built in one reuses what another already made.

$BLUEWHEEL_CACHE names it (default $XDG_CACHE_HOME/bluewheel, else
~/.cache/bluewheel); BLUEWHEEL_CACHE=0 turns every cache off. Each cache
keys its entries by content, so checkouts at different commits share it
safely.

Each set is built in its own scratch tree, <work>/<fw>/<name> (generated
sources, objects, the linked ELFs and maps: about 1 MB a set). <work> is
the checkout's .work, or $BLUEWHEEL_WORK: batch builds (release.py, an
installer's recipe build) put it in RAM ($XDG_RUNTIME_DIR) and set
BLUEWHEEL_CLEAN_WORK=1, which deletes a set's tree once it built, so a
full build doesn't write GBs of scratch to the disk."""

import os
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent


def root():
    """The cache directory, or None when caching is off."""
    value = os.environ.get("BLUEWHEEL_CACHE")
    if value == "0":
        return None
    if value:
        return Path(value)
    base = os.environ.get("XDG_CACHE_HOME") or Path.home() / ".cache"
    return Path(base) / "bluewheel"


def work_dir():
    """Where the sets' scratch trees go: $BLUEWHEEL_WORK, else .work."""
    value = os.environ.get("BLUEWHEEL_WORK")
    return Path(value).resolve() if value else ROOT / ".work"


def ram_work_dir():
    """A scratch directory in RAM for batch builds, this checkout's own (so
    two checkouts building at once never share one): under $XDG_RUNTIME_DIR,
    or None without it."""
    import hashlib
    runtime = os.environ.get("XDG_RUNTIME_DIR")
    if not runtime or not os.path.isdir(runtime):
        return None
    return Path(runtime) / "bluewheel-work" / hashlib.sha256(str(ROOT).encode()).hexdigest()[:12]


def clean_work():
    """Whether a set's scratch tree goes once it built (BLUEWHEEL_CLEAN_WORK=1)."""
    return os.environ.get("BLUEWHEEL_CLEAN_WORK") == "1"


def store(path, data):
    """Write data to path atomically (concurrent builds may race; either
    copy is the same). A full disk only costs the cache."""
    import tempfile
    try:
        path.parent.mkdir(parents=True, exist_ok=True)
        fd, tmp = tempfile.mkstemp(dir=path.parent, suffix=".tmp")
        with os.fdopen(fd, "wb") as f:
            f.write(data)
        os.replace(tmp, path)
    except OSError:
        pass
