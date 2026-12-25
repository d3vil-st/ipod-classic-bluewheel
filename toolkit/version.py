# SPDX-License-Identifier: GPL-3.0-or-later
"""bluewheel's version: the release a build was made at, or a development
build. recipe.json's bluewheel_version, and the first and last fields of
sysinfo's Bluewheel key (sysinfo_value).

A release build is one made at a commit that carries a release tag,
vMAJOR.MINOR.PATCH, with no uncommitted change to the build inputs
(BUILD_INPUTS): its version is the tag, "v0.2.0". So a release build's bytes
change only from one release to the next. Only release builds are pinned:
firmware/goldens.json and tests/golden.json are recorded by release.py, and
installers embed nothing else.

Every other build is a development build:

    v0.2.1+dev-1a2b3c4          the patch after the newest release tag the
                                commit contains (v0.0.1 with none), then
                                "+dev-" and the commit built (HEAD,
                                abbreviated)
    v0.2.1+dev-1a2b3c4-dirty    the same with uncommitted changes to the
                                build inputs

Installers don't order a development build against a release: an iPod
running one is "different". Tags that aren't vMAJOR.MINOR.PATCH (v0.1,
v0.2.0-rc1) are not releases. Outside a git checkout the version is
"unversioned".
"""

import re
import subprocess
from pathlib import Path

# What a build is made of: a commit touching none of these (docs, research,
# tests, flash.py, release.py) leaves every build's bytes as they were. Only
# their uncommitted changes make a build -dirty; the goldens record builds,
# so changing them changes none.
BUILD_INPUTS = ("src", "firmware", "toolkit", "build.py")
GOLDENS = ("firmware/goldens.json",)

RELEASE_RE = re.compile(r"v(\d+)\.(\d+)\.(\d+)")
UNVERSIONED = "unversioned"


def parse_release(text):
    """(major, minor, patch) for a release version "v0.2.0", else None."""
    m = RELEASE_RE.fullmatch(text or "")
    return tuple(int(n) for n in m.groups()) if m else None


def is_release(text):
    return parse_release(text) is not None


def git(root, *args):
    """What git answers in the repository at root; "" when it can't."""
    try:
        answer = subprocess.check_output(("git", *args), cwd=root, stderr=subprocess.DEVNULL)
    except (OSError, subprocess.CalledProcessError):
        return ""
    return answer.decode().strip()


def newest_release(tags):
    """The highest release tag among tags (semver order), or None."""
    releases = [t for t in tags if is_release(t)]
    return max(releases, key=parse_release) if releases else None


def release_tags(root, *selector):
    """Release tags of the repository at root: all, or those `git tag`
    selects (e.g. "--points-at", "HEAD")."""
    return [t for t in git(root, "tag", "--list", *selector).split() if is_release(t)]


def inputs_dirty(root):
    """Whether the build inputs have uncommitted changes (the goldens
    aside)."""
    spec = [*BUILD_INPUTS, *(f":(exclude){g}" for g in GOLDENS)]
    return bool(git(root, "status", "--porcelain", "--", *spec))


def git_version(root):
    """The version of a build from the checkout at root (module doc)."""
    root = Path(root)
    commit = git(root, "rev-parse", "--short=7", "HEAD")
    if not commit:
        return UNVERSIONED
    dirty = inputs_dirty(root)
    here = newest_release(release_tags(root, "--points-at", "HEAD"))
    if here and not dirty:
        return here
    last = newest_release(release_tags(root, "--merged", "HEAD"))
    major, minor, patch = parse_release(last) if last else (0, 0, 0)
    return f"v{major}.{minor}.{patch + 1}+dev-{commit}" + ("-dirty" if dirty else "")


def sysinfo_value(version, mask):
    """sysinfo's Bluewheel key, one string fixed at build time: the version's
    first field (vMAJOR.MINOR.PATCH), the build's features as a bitmask in
    decimal (build.py PROFILE_BITS), and for a development build its
    "dev-<commit>[-dirty]", joined by "+":

        v0.2.0+318                  a release
        v0.1.2+318+dev-1b4e264      a development build
    """
    head, _, rest = version.partition("+")
    return "+".join([head, str(mask), *([rest] if rest else [])])
