# SPDX-License-Identifier: GPL-3.0-or-later
"""Committed goldens: what a build without the stock firmware can't compute.

A recipe's goldens are the sha256 of the patched osos.bin and of the final
bundle (and the bundle's stamp, CFW Info's Hash line). Only a build with
Apple's firmware can compute them, and an installer embeds no recipe without
them: they prove the bundle it builds on the user's machine is the one built
and tested here. firmware/goldens.json records them, hashes only (no Apple
bytes), from a build with the firmware (build.py --record-goldens), so a
build without it (CI: build.py --without-firmware) can pin its recipes.
They are recorded only at a release (release.py), for the release's version
(toolkit/version.py), so they change only from one release to the next; CI
on the release tag rebuilds every set and checks each reproduces them
(build.py --verify-goldens, verify here).

Each entry also holds the fingerprint of what the build made: the sha256 of
every blob and of recipe.json without its goldens and its generator line
(which names the commit, docs commits included). A build without the
firmware takes the goldens only when its own fingerprint is identical and
the version (build.py --version) is the recorded one: a different compiler,
or an input changed since, leaves them empty, and the installer refuses the
recipe instead of flashing an untested bundle.
"""

import hashlib
import json
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
PATH = ROOT / "firmware" / "goldens.json"
SCHEMA = "bluewheel-goldens-v2"  # v2: the Classic's bundle_sha512_256 (recipe schema v2)
# Besides the patched osos: the Classic's bundle (firmware-*.mse), or the
# iPod Video's rsrc image.
SECOND_GOLDENS = ("bundle_sha512_256", "patched_rsrc_sha256")


def fingerprint(recipe_dir):
    """The sha256 of every file the build made in recipe_dir: the blobs as
    they are, recipe.json without its goldens and generator."""
    recipe_dir = Path(recipe_dir)
    out = {}
    for path in sorted(recipe_dir.iterdir()):
        if not path.is_file():
            continue
        data = path.read_bytes()
        if path.name == "recipe.json":
            recipe = json.loads(data)
            recipe.pop("goldens", None)
            recipe.pop("generator", None)
            data = json.dumps(recipe, sort_keys=True).encode()
        out[path.name] = hashlib.sha256(data).hexdigest()
    return out


def collect(build_root, version):
    """firmware/goldens.json from a tree of builds with the firmware
    (<build_root>/<fw>/<name>/recipe.json, goldens filled)."""
    recipes = {}
    for recipe_path in sorted(Path(build_root).glob("*/*/recipe.json")):
        data = json.loads(recipe_path.read_text())
        goldens = data.get("goldens", {})
        # The second golden: the Classic's bundle, or the iPod Video's rsrc
        # image (toolkit/recipe.py emit_pp).
        second = next((k for k in SECOND_GOLDENS if k in goldens), SECOND_GOLDENS[0])
        if not goldens.get("patched_osos_sha256") or not goldens.get(second):
            raise SystemExit(f"{recipe_path}: no goldens (build it with the firmware)")
        if data.get("bluewheel_version") != version:
            raise SystemExit(f"{recipe_path}: built at {data.get('bluewheel_version')}, not {version}")
        key = f"{data['firmware']}/{data['profile']}"
        recipes[key] = {
            "patched_osos_sha256": goldens["patched_osos_sha256"],
            second: goldens[second],
            "bundle_stamp": goldens.get("bundle_stamp", ""),
            "fingerprint": fingerprint(recipe_path.parent),
        }
    if not recipes:
        raise SystemExit(f"no recipes under {build_root}")
    PATH.write_text(json.dumps({"schema": SCHEMA, "version": version, "recipes": recipes},
                               indent=1, sort_keys=True) + "\n")
    return len(recipes)


def recorded_version():
    """The version firmware/goldens.json was recorded at, or None."""
    if not PATH.exists():
        return None
    return json.loads(PATH.read_text()).get("version")


def verify(build_root, version, with_firmware):
    """Check a tree of fresh builds of every set (<build_root>/<fw>/<name>/
    recipe.json) against firmware/goldens.json: the same sets, each with the
    recorded fingerprint, and the recorded goldens (computed, with the
    firmware; taken from the file by fill, without it). Returns (problems,
    the number of recipes checked); no problems means every output is the
    recorded one."""
    committed = json.loads(PATH.read_text()) if PATH.exists() else {}
    if committed.get("schema") != SCHEMA:
        return [f"{PATH.name}: unknown schema {committed.get('schema')!r}"], 0
    if committed.get("version") != version:
        return [f"{PATH.name} is for {committed.get('version')}, this build is {version}"], 0
    recorded = committed["recipes"]
    built = {}
    for recipe_path in sorted(Path(build_root).glob("*/*/recipe.json")):
        data = json.loads(recipe_path.read_text())
        built[f"{data['firmware']}/{data['profile']}"] = (recipe_path, data)
    problems = [f"{key}: recorded, not built" for key in sorted(set(recorded) - set(built))]
    problems += [f"{key}: built, not recorded" for key in sorted(set(built) - set(recorded))]
    for key in sorted(set(built) & set(recorded)):
        recipe_path, data = built[key]
        entry = recorded[key]
        if data.get("bluewheel_version") != version:
            problems.append(f"{key}: built at {data.get('bluewheel_version')}, not {version}")
        mine = fingerprint(recipe_path.parent)
        differ = sorted(n for n in set(mine) | set(entry["fingerprint"])
                        if mine.get(n) != entry["fingerprint"].get(n))
        if differ:
            problems.append(f"{key}: {', '.join(differ)} differ from the recorded build")
        goldens = data.get("goldens", {})
        for name in ("patched_osos_sha256", *SECOND_GOLDENS, "bundle_stamp"):
            if name not in entry or (name == "bundle_stamp" and not entry[name]):
                continue
            if goldens.get(name) != entry[name]:
                got = goldens.get(name) or "none"
                problems.append(f"{key}: {name} {got[:16]}, recorded {entry[name][:16]}"
                                + ("" if with_firmware else " (not taken from the file)"))
    return problems, len(built)


def fill(recipe_path, version):
    """Fill a recipe built without the firmware from firmware/goldens.json.
    Returns None when filled, else why not."""
    recipe_path = Path(recipe_path)
    if not PATH.exists():
        return f"no {PATH.relative_to(ROOT)} (build.py --record-goldens writes it)"
    committed = json.loads(PATH.read_text())
    if committed.get("schema") != SCHEMA:
        return f"{PATH.name}: unknown schema {committed.get('schema')!r}"
    if committed.get("version") != version:
        return (f"{PATH.name} is for {committed.get('version')}, this build is {version} "
                f"(goldens are recorded only at a release, by release.py)")
    data = json.loads(recipe_path.read_text())
    key = f"{data['firmware']}/{data['profile']}"
    entry = committed["recipes"].get(key)
    if entry is None:
        return f"{PATH.name} has no {key}"
    mine = fingerprint(recipe_path.parent)
    if mine != entry["fingerprint"]:
        differ = sorted(n for n in set(mine) | set(entry["fingerprint"])
                        if mine.get(n) != entry["fingerprint"].get(n))
        return (f"{key} differs from the recorded build ({', '.join(differ)}): another "
                f"compiler, or an uncommitted change")
    data["goldens"]["patched_osos_sha256"] = entry["patched_osos_sha256"]
    for second in SECOND_GOLDENS:
        if second in entry:
            data["goldens"][second] = entry[second]
    if entry.get("bundle_stamp"):
        data["goldens"]["bundle_stamp"] = entry["bundle_stamp"]
    recipe_path.write_text(json.dumps(data, indent=2) + "\n")
    return None
