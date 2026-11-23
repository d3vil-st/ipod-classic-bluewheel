#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Make a release commit: every set's goldens at the new version.

    python3 release.py v0.2.0 [--jobs N]

The only way goldens change (toolkit/version.py, toolkit/goldens.py). On a
clean checkout, with the ARM toolchain and the Apple inputs under inputs/
(prepare.py), it:

1. builds every --list-sets set with the stock firmware at the new version
   (build.py --record-goldens --revision <version>) into firmware/goldens.json,
   the goldens installers pin, version included;
2. re-records tests/golden.json, the images tests/test_images.py pins
   (UPDATE_GOLDEN=1);
3. rebuilds every set without the firmware and checks each takes its goldens
   (build.py --verify-goldens --without-firmware);
4. runs the whole test suite;
5. commits the two files as ONE commit, "release <version>".

It tags nothing and pushes nothing: it prints the commands that do. Once the
commit carries the tag, build.py --version is the tag, and every build of
that commit is the release build the goldens were recorded from. If a step
fails, nothing is committed (git checkout -- firmware/goldens.json
tests/golden.json undoes the files).
"""

import argparse
import os
import shutil
import subprocess
import sys
import time
from pathlib import Path

from toolkit import cache
from toolkit import version as bw_version

ROOT = Path(__file__).resolve().parent
GOLDEN_FILES = ("firmware/goldens.json", "tests/golden.json")


def git(*args, check=True):
    run = subprocess.run(["git", "-C", str(ROOT), *args], text=True, capture_output=True)
    if check and run.returncode:
        raise SystemExit(f"git {' '.join(args)}: {run.stderr.strip()}")
    return run.stdout.strip()


def step(title, command, env=None):
    """Run one step, its output passed through line by line as it comes (a
    log being followed shows the builds as they finish), and return it."""
    print(f"\n== {title}\n$ {' '.join(command)}", flush=True)
    start = time.monotonic()
    # A Python child block-buffers into a pipe: unbuffered, its lines come at once.
    env = {**(os.environ if env is None else env), "PYTHONUNBUFFERED": "1"}
    lines = []
    with subprocess.Popen(command, cwd=ROOT, env=env, text=True, stdout=subprocess.PIPE,
                          stderr=subprocess.STDOUT, bufsize=1) as run:
        for line in run.stdout:
            sys.stdout.write(line)
            sys.stdout.flush()
            lines.append(line)
    minutes, seconds = divmod(round(time.monotonic() - start), 60)
    print(f"-- {title}: {'failed' if run.returncode else 'done'} in {minutes}m{seconds:02d}s",
          flush=True)
    if run.returncode:
        raise SystemExit(f"release: {title} failed; nothing committed "
                         f"(git checkout -- {' '.join(GOLDEN_FILES)} undoes the files)")
    return "".join(lines)


def preflight(version):
    if not bw_version.is_release(version):
        raise SystemExit(f"release: {version!r} is not vMAJOR.MINOR.PATCH")
    if not git("rev-parse", "--is-inside-work-tree", check=False):
        raise SystemExit("release: not a git checkout")
    branch = git("symbolic-ref", "--quiet", "--short", "HEAD", check=False)
    if not branch:
        raise SystemExit("release: HEAD is detached; check out the branch to release")
    if git("status", "--porcelain"):
        raise SystemExit("release: the checkout has uncommitted changes; commit or stash them")
    if git("rev-parse", "--quiet", "--verify", f"refs/tags/{version}", check=False):
        raise SystemExit(f"release: tag {version} exists already")
    newest = bw_version.newest_release(bw_version.release_tags(ROOT))
    if newest and bw_version.parse_release(version) <= bw_version.parse_release(newest):
        raise SystemExit(f"release: {version} is not after the newest release, {newest}")
    if not (ROOT / "inputs").is_dir():
        raise SystemExit("release: no inputs/ (the stock firmware; prepare.py): the goldens "
                         "need a build with it")
    if not any(shutil.which(p + "gcc") for p in ("arm-none-eabi-", "arm-elf-eabi-")):
        raise SystemExit("release: no ARM toolchain (arm-none-eabi-gcc)")
    return branch, newest


def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("version", help="the new release, vMAJOR.MINOR.PATCH (e.g. v0.2.0)")
    parser.add_argument("--jobs", type=int, default=os.cpu_count() or 2,
                        help="builds at a time")
    parser.add_argument("--skip-tests", action="store_true",
                        help="leave out step 4, the whole test suite (the goldens are still "
                             "recorded and checked)")
    args = parser.parse_args()
    version = args.version
    branch, newest = preflight(version)
    print(f"release {version} on {branch} at {git('rev-parse', '--short=7', 'HEAD')} "
          f"(previous release: {newest or 'none'})")
    # Every set's scratch tree in RAM, each deleted once its set built
    # (toolkit/cache.py): a release would otherwise write GBs of it to disk.
    ram = cache.ram_work_dir()
    if ram and "BLUEWHEEL_WORK" not in os.environ:
        os.environ["BLUEWHEEL_WORK"] = str(ram)
    os.environ.setdefault("BLUEWHEEL_CLEAN_WORK", "1")
    print(f"scratch trees: {os.environ.get('BLUEWHEEL_WORK', ROOT / '.work')}, "
          f"deleted once built: {cache.clean_work()}")
    python = sys.executable
    jobs = ["--jobs", str(args.jobs)]
    step("every set's goldens, with the firmware",
         [python, "build.py", "--record-goldens", "--revision", version, *jobs])
    out = step("tests/golden.json, the images tests/test_images.py pins",
               [python, "-m", "unittest", "-v", "tests.test_images"],
               env={**os.environ, "UPDATE_GOLDEN": "1"})
    if "wrote tests/golden.json" not in out:
        raise SystemExit("release: tests/test_images.py did not write tests/golden.json "
                         "(skipped? it needs inputs/ and the toolchain); nothing committed")
    step("every set without the firmware (the goldens check)",
         [python, "build.py", "--verify-goldens", "--without-firmware", "--revision", version,
          *jobs])
    if args.skip_tests:
        print("== the test suite: skipped (--skip-tests)")
    else:
        # tests.test_images ran in step 2 (it wrote tests/golden.json and
        # checked every image against it): not again.
        step("the test suite", [python, "-m", "unittest", "discover", "-s", "tests"],
             env={**os.environ, "BLUEWHEEL_IMAGES_CHECKED": "1"})
    git("add", "--", *GOLDEN_FILES)
    changed = git("diff", "--cached", "--name-only").split()
    git("commit", "-q", "-m", f"release {version}", "-m",
        f"Goldens of every set at {version}: firmware/goldens.json (build.py "
        f"--record-goldens) and tests/golden.json (UPDATE_GOLDEN=1), recorded by "
        f"release.py. Changed: {', '.join(changed) or 'nothing but the version'}.")
    commit = git("rev-parse", "HEAD")
    print(f"""
Release commit {commit[:7]} ("release {version}") made on {branch}.
Nothing is tagged or pushed. To publish {version}, run:

    git tag -a {version} -m "bluewheel {version}" {commit[:7]} && git push --atomic origin {branch} {version}

Anyone can rebuild every set without the firmware
(build.py --verify-goldens --without-firmware) and check it against the
goldens just committed. To drop the release instead: git reset --hard HEAD~1""")
    if branch != "main":
        print(f"note: {branch} is not main; push the branch your installers pin from")
    return 0


if __name__ == "__main__":
    sys.exit(main())
