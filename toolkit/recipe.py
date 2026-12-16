# SPDX-License-Identifier: GPL-3.0-or-later
"""Emit a recipe.json + blobs for wheelhouse's OSOS applier.

Writes everything wheelhouse's `internal/bundle.LoadRecipeDir` needs to run
`PatchOSOS` without touching bluewheel at install time:

    recipe.json           metadata + hook list (no Apple bytes)
    payload.bin           dead-zone payload (our bytes)
    payload.high.bin      .high section if the profile has one
    CFW_EXTRA.BIN         if the profile builds it (not read by PatchOSOS
                          but needed for the MSE assembly step; wheelhouse
                          picks it up next to the OSOS recipe)

Schema v1 — wheelhouse/internal/bundle/recipe.go (`RecipeSchemaV1`) owns
the canonical description. Hook targets are pre-resolved at emit time, so
the installer never links against symbol names.
"""

import hashlib
import json
import struct
from pathlib import Path

from . import compile

SCHEMA_V1 = "freewheel-osos-recipe-v1"  # historical name (wheelhouse was called freewheel); data in every recipe.json
# v2 (bluewheel v0.7.2): the bundle's golden is bundle_sha512_256, the bundle's
# SHA-512/256 before its stamp, which is that hash's first 16 hex digits
# (toolkit/bundle.py stamp_bundle); v1's firmware_mse_sha256 was the stamped
# bundle's SHA-256, its stamp a second SHA-256.
SCHEMA_V2 = "freewheel-osos-recipe-v2"

_KIND_NAMES = {
    compile.WORD: "word",
    compile.POINTER: "pointer",
    compile.CALL: "call",
    compile.JUMP: "jump",
    compile.BRANCH: "branch",
}


def _resolve(hook, symbols):
    """Return the hook's target address (symbolic kinds) or literal (WORD).

    Mirrors toolkit/image.py:apply_hooks, with the range check so a bad
    recipe can never ship — the installer only revalidates alignment."""
    if hook.kind == compile.WORD:
        return hook.value
    value = symbols.get(hook.symbol)
    if value is None:
        raise SystemExit(f"recipe: hook target {hook.symbol!r} is not linked")
    start, end = symbols["__payload_start"], symbols["__payload_end"]
    high_start = symbols.get("__high_start", 0)
    high_end = symbols.get("__high_end", 0)
    in_payload = start <= value < end
    in_high = high_end > 0 and high_start <= value < high_end
    if value % 4 or not (in_payload or in_high):
        raise SystemExit(f"recipe: hook target {hook.symbol!r} must be ARM "
                         f"code in the payload (got {value:#x})")
    return value


def emit(out_dir, *, fw, profile_name, descriptor, blob, hooks, extra, mse_ops, generator,
         lba48=None, description="", version="", plugins=None):
    """Write recipe.json + payload{.bin,.high.bin} (+ CFW_EXTRA.BIN) to
    `out_dir` (already created by build.py).

    `descriptor` is firmware/<fw>/firmware.json parsed.
    `blob` is the linked payload (compile.Blob). `hooks` is the filtered
    list `image.apply_hooks` would receive (no SETTINGS_ITEM). `extra` is
    the CFW_EXTRA.BIN bytes or None. `mse_ops` is the MSE-level recipe
    dict (see build.py — drop list, osos_format, optional rsrc_add,
    optional cjk_glyphs, stamp_hash flag). `lba48` is lba48.describe()
    when the build carries that add-on (applied after the hooks and the
    high section, as build.py does). `version` is bluewheel's version
    (toolkit/version.py: "v0.2.0", "v0.2.1+dev-1a2b3c4"), the one a sysinfo
    build reports in its Bluewheel key, for an installer to tell whether an
    iPod runs an older build. `plugins`: for a base, the manifest of its
    plugins (build.py plugins_manifest), their blobs written by the caller.
    """
    out_dir = Path(out_dir)
    syms = blob.symbols

    payload_bytes = blob.code
    payload_path = out_dir / "payload.bin"
    payload_path.write_bytes(payload_bytes)

    high_bytes = blob.high or b""
    high_info = None
    if high_bytes:
        hp = out_dir / "payload.high.bin"
        hp.write_bytes(high_bytes)
        high_info = {
            "blob": hp.name,
            "size": len(high_bytes),
            "sha256": hashlib.sha256(high_bytes).hexdigest(),
            "base": syms["__high_start"],
            "end": syms["__high_end"],
        }

    if extra is not None:
        (out_dir / "CFW_EXTRA.BIN").write_bytes(extra)

    hook_records = _hook_records(hooks, syms)

    recipe = {
        "schema": SCHEMA_V2,
        "firmware": fw,
        "profile": profile_name,
        "description": description,
        "generator": generator,
        "bluewheel_version": version,
        "load_offset": descriptor["load_offset"],
        "runtime_base": descriptor.get("runtime_base", 0x08000000),
        "bss_end": descriptor["bss_end"],
        "relocator_tail": {
            "offset": descriptor["relocator_tail"]["offset"],
            "words": descriptor["relocator_tail"]["words"],
        },
        "payload": {
            "blob": payload_path.name,
            "size": len(payload_bytes),
            "sha256": hashlib.sha256(payload_bytes).hexdigest(),
            "file_offset": syms["__payload_file_offset"],
            "reservation": syms["__payload_limit"] - syms["__payload_start"],
            "start": syms["__payload_start"],
            "end": syms["__payload_end"],
        },
        "hooks": hook_records,
        "mse": mse_ops,
        "inputs": {
            "osos_sha256": descriptor["osos"]["sha256"],
            "mse_sha256": descriptor["mse"]["sha256"],
        },
        "goldens": {
            # Filled by build.py once the osos/MSE are assembled; placeholders
            # here keep the field order stable.
            "patched_osos_sha256": "",
            "bundle_sha512_256": "",
        },
    }
    if high_info is not None:
        recipe["high"] = high_info
    if plugins is not None:
        recipe["plugins"] = plugins
    if lba48 is not None:
        # Sorted keys, as firmware/<fw>/stock.json keeps it: a build without
        # the firmware (lba48 from stock.json) writes the same bytes as one
        # with it (lba48.describe()).
        recipe["lba48"] = json.loads(json.dumps(lba48, sort_keys=True))

    recipe_path = out_dir / "recipe.json"
    recipe_path.write_text(json.dumps(recipe, indent=2) + "\n")
    return recipe_path, recipe


def _hook_records(hooks, syms):
    """The hooks as recipe.json lists them, targets resolved."""
    hook_records = []
    for hook in hooks:
        name = _KIND_NAMES.get(hook.kind)
        if name is None:
            raise SystemExit(f"recipe: unexpected hook kind {hook.kind}")
        target = _resolve(hook, syms)
        before_hex = hook.before.hex()
        record = {
            "kind": name,
            "address": hook.address,
            "before_hex": before_hex,
        }
        if hook.kind == compile.WORD:
            record["value_hex"] = struct.pack("<I", target & 0xFFFFFFFF).hex()
        else:
            record["target_hex"] = struct.pack("<I", target & 0xFFFFFFFF).hex()
        hook_records.append(record)
    return hook_records


PP_SCHEMA_V1 = "bluewheel-pp502x-recipe-v1"
# v2: v1 plus `now_playing_rating` (the Now Playing View copies, rating).
# Only recipes with it are v2, so an installer that does not know the key
# refuses them instead of building an osos without the copies.
PP_SCHEMA_V2 = "bluewheel-pp502x-recipe-v2"


def emit_pp(out_dir, *, fw, profile_name, descriptor, blob, hooks, items, upto, extra,
            generator, version="", description="", rating=None):
    """recipe.json + payload.bin (+ CFW_EXTRA.BIN) for the iPod Video
    (build.py build_pp): what an installer replays on Apple's own plaintext
    osos and rsrc images (the IPSW's firmware file holds both) to get the
    build's osos and rsrc, with no Apple bytes in the recipe:

    1. the osos image grows with zeros to `image_limit`; the payload goes at
       `payload.file_offset`, after checking start..`payload.upto` is zero
       in stock (only up to the stock end: past it there is nothing);
    2. the hooks, each checking its stock word (`before_hex`) as on the
       Classic;
    3. `settings_menu` (when the build adds Settings rows): the stock Menu
       `menu` of the resource block at `resource_block` is copied from the
       user's osos to runtime address `at` with one row per item (a copy of
       the stock row `template`, given `label` and `key`, after the row
       `after`; toolkit/pp502x.py splice_settings_items), and its resource
       entry points there. The recipe has the item numbers only: the rows'
       bytes come from the user's osos;
    4. `now_playing_rating` (schema v2; the rating feature): Now Playing's
       two song-line Views of the block at `resource_block` copied right
       after the menu copy, or the payload (`upto`), at the next 4-byte
       boundary, each with five star slots
       asking for `slot_ids` (no cover, cover), `star` = width, height, gap,
       top (toolkit/pp502x.py splice_rating_views); the bytes come from the
       user's osos;
    5. the image is cut to whole `image_step`s after the payload or the
       copies, and the CFW Info placeholder stamped (bundle.stamp_hash);
    6. `rsrc_add`: CFW_EXTRA.BIN into the rsrc image's FAT volume (FAT12 on
       1.3), the whole image as the span.

    An osos past the room before rsrc (0x736800 on 1.3) needs rsrc moved
    when written (toolkit/pp502x.py Partition.make_room).

    goldens.patched_osos_sha256 / patched_rsrc_sha256 are the results'
    hashes (rsrc: stock's when nothing is added), filled by build.py with
    the firmware or from firmware/goldens.json without it."""
    out_dir = Path(out_dir)
    syms = blob.symbols
    payload_path = out_dir / "payload.bin"
    payload_path.write_bytes(blob.code)
    if extra is not None:
        (out_dir / "CFW_EXTRA.BIN").write_bytes(extra)
    recipe = {
        "schema": PP_SCHEMA_V1,
        "firmware": fw,
        "profile": profile_name,
        "description": description,
        "generator": generator,
        "bluewheel_version": version,
        "family": descriptor["family"],
        "load_offset": descriptor["load_offset"],
        "runtime_base": descriptor["runtime_base"],
        "image_limit": descriptor["image_limit"],
        "image_step": 0x800,
        "payload": {
            "blob": payload_path.name,
            "size": len(blob.code),
            "sha256": hashlib.sha256(blob.code).hexdigest(),
            "file_offset": syms["__payload_file_offset"],
            "reservation": syms["__payload_limit"] - syms["__payload_start"],
            "start": syms["__payload_start"],
            "end": syms["__payload_end"],
            "upto": upto,
        },
        "hooks": _hook_records(hooks, syms),
        "stamp_hash": True,
        "inputs": {
            "osos_sha256": descriptor["osos"]["sha256"],
            "rsrc_sha256": descriptor["rsrc"]["sha256"],
        },
        "goldens": {
            "patched_osos_sha256": "",
            "patched_rsrc_sha256": "",
        },
    }
    if items:
        rows = []
        for item in items:
            template, after = struct.unpack("<II", item.before)
            rows.append({"key": item.address, "label": item.value, "template": template,
                         "after": after})
        recipe["settings_menu"] = {
            "resource_block": descriptor["resource_block"],
            "menu": descriptor["settings_menu"],
            "at": upto,
            "items": rows,
        }
    if rating is not None:
        recipe["schema"] = PP_SCHEMA_V2
        recipe["now_playing_rating"] = {
            "resource_block": descriptor["resource_block"],
            "slot_ids": [list(ids) for ids in rating["slot_ids"]],
            "star": list(rating["star"]),
        }
    if extra is not None:
        recipe["rsrc_add"] = {"name": "CFW_EXTRA.BIN", "blob": "CFW_EXTRA.BIN"}
    recipe_path = out_dir / "recipe.json"
    recipe_path.write_text(json.dumps(recipe, indent=2) + "\n")
    return recipe_path, recipe


def fill_goldens(recipe_path, *, patched_osos_sha256, bundle_sha512_256=None,
                 patched_rsrc_sha256=None, bundle_stamp=""):
    """Re-read recipe.json, fill in the post-build goldens, write back.
    `bundle_stamp` is the hash stamp_hash wrote into the bundle (CFW Info's
    Hash line), "" when the build has none.
    The Classic's goldens name the bundle before its stamp (bundle_sha512_256), the iPod
    Video's its rsrc image (patched_rsrc_sha256).

    build.py calls this after it has produced osos.bin / firmware-*.mse so
    the recipe's `goldens` reflect the exact bytes wheelhouse's applier is
    expected to reproduce."""
    data = json.loads(Path(recipe_path).read_text())
    data["goldens"]["patched_osos_sha256"] = patched_osos_sha256
    if bundle_sha512_256 is not None:
        data["goldens"]["bundle_sha512_256"] = bundle_sha512_256
    if patched_rsrc_sha256 is not None:
        data["goldens"]["patched_rsrc_sha256"] = patched_rsrc_sha256
    if bundle_stamp:
        data["goldens"]["bundle_stamp"] = bundle_stamp
    Path(recipe_path).write_text(json.dumps(data, indent=2) + "\n")


def apply_pp(recipe_dir, osos, rsrc):
    """Replay an iPod Video recipe (emit_pp) on Apple's osos and rsrc
    images, as an installer does, and return the results (osos, rsrc): the
    reference for installers' own appliers, checked against build.py's own
    build by tests/test_pp_recipe.py. Raises SystemExit where a check
    fails, as the build does."""
    from . import bundle, image, pp502x

    recipe_dir = Path(recipe_dir)
    recipe = json.loads((recipe_dir / "recipe.json").read_text())
    if recipe.get("schema") not in (PP_SCHEMA_V1, PP_SCHEMA_V2):
        raise SystemExit(f"recipe: schema {recipe.get('schema')!r}, not {PP_SCHEMA_V1} or "
                         f"{PP_SCHEMA_V2}")
    if ("now_playing_rating" in recipe) != (recipe["schema"] == PP_SCHEMA_V2):
        raise SystemExit("recipe: now_playing_rating goes with schema v2, and only it")
    for name, data in (("osos", osos), ("rsrc", rsrc)):
        if hashlib.sha256(data).hexdigest() != recipe["inputs"][f"{name}_sha256"]:
            raise SystemExit(f"recipe: the {name} image is not the one the recipe is for")
    payload = recipe["payload"]
    code = (recipe_dir / payload["blob"]).read_bytes()
    if hashlib.sha256(code).hexdigest() != payload["sha256"]:
        raise SystemExit("recipe: payload.bin differs from its hash")
    symbols = {
        "__payload_start": payload["start"],
        "__payload_end": payload["end"],
        "__payload_limit": payload["start"] + payload["reservation"],
        "__payload_file_offset": payload["file_offset"],
        "__osos_load_offset": recipe["load_offset"],
    }
    kinds = {name: kind for kind, name in _KIND_NAMES.items()}
    hooks = []
    for i, h in enumerate(recipe["hooks"]):
        kind = kinds[h["kind"]]
        value = struct.unpack("<I", bytes.fromhex(h.get("value_hex") or h["target_hex"]))[0]
        symbol = "" if kind == compile.WORD else f"hook{i}"
        if symbol:
            symbols[symbol] = value
        hooks.append(compile.Hook(kind, h["address"], bytes.fromhex(h["before_hex"]), value,
                                  symbol))
    patched = image.Image(osos, recipe["load_offset"], recipe["runtime_base"])
    patched.data += bytes(recipe["image_limit"] - len(patched.data))
    end = payload["upto"]
    image.place_payload(patched, code, symbols, upto=end)
    image.apply_hooks(patched, hooks, symbols)
    menu = recipe.get("settings_menu")
    if menu:
        items = [compile.Hook(compile.SETTINGS_ITEM, item["key"],
                              struct.pack("<II", item["template"], item["after"]),
                              item["label"], "") for item in menu["items"]]
        end = pp502x.splice_settings_items(patched, menu["resource_block"], menu["menu"], items,
                                           menu["at"], recipe["image_limit"])
    rating = recipe.get("now_playing_rating")
    if rating:
        end = pp502x.splice_rating_views(patched, rating["resource_block"],
                                         [tuple(ids) for ids in rating["slot_ids"]],
                                         tuple(rating["star"]), -(-end // 4) * 4,
                                         recipe["image_limit"])
    step = recipe["image_step"]
    del patched.data[-(-patched.offset(end) // step) * step:]
    if recipe["stamp_hash"]:
        bundle.stamp_hash(patched.data)
    rsrc = bytearray(rsrc)
    if recipe.get("rsrc_add"):
        add = recipe["rsrc_add"]
        bundle.add_rsrc_file(rsrc, add["name"], (recipe_dir / add["blob"]).read_bytes(),
                             span=(0, len(rsrc)))
    for name, data, golden in (("osos", patched.data, "patched_osos_sha256"),
                               ("rsrc", rsrc, "patched_rsrc_sha256")):
        want = recipe["goldens"].get(golden)
        if want and hashlib.sha256(data).hexdigest() != want:
            raise SystemExit(f"recipe: the {name} built differs from the recipe's golden")
    return bytes(patched.data), bytes(rsrc)
