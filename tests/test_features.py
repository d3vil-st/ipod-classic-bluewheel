# SPDX-License-Identifier: GPL-3.0-or-later
"""Feature sets (build.py FEATURES, compose): any set an installer may
choose merges into a profile, and merging changes nothing that exists:

- one feature alone composes to exactly its own profile;
- every feature available on a firmware composes to `full` on it;
- the sets and the manifest follow the rules (one Bluetooth flavour, the
  resampler lock only without Bluetooth, demo only with Bluetooth).

No toolchain or Apple inputs needed: this compares the build recipes, and
test_images's golden hashes cover the bytes they produce.
"""

import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
import build  # noqa: E402

KEYS = ("sources", "ui", "hooks", "defines", "high_sources", "high", "extra", "ble", "addons")
PP_KEYS = ("pp_sources", "pp_defines", "pp_ui", "pp_extra", "pp_views")


def effective(profile, fw):
    """What build.py reads off a profile when building fw."""
    p = {k: profile.get(k) for k in KEYS}
    p["sources"] = sorted((profile.get("sources") or []) +
                          profile.get("firmware_sources", {}).get(fw, []))
    p["defines"] = sorted(profile.get("defines") or [])
    p["high_sources"] = profile.get("high_sources") or []
    p["ui"] = profile.get("ui") or []
    p["hooks"] = profile.get("hooks") or []
    p["high"] = bool(profile.get("high"))
    p["ble"] = fw in (profile.get("ble") or [])
    p["addons"] = sorted((profile.get("addons") or []) +
                         profile.get("firmware_addons", {}).get(fw, []))
    return p


def effective_pp(profile):
    """What build.py reads off a profile when building 1.3 (build_pp)."""
    return {k: sorted(profile.get(k) or []) for k in PP_KEYS}


class Features(unittest.TestCase):
    def test_one_feature_is_its_profile(self):
        for fw in build.CLASSIC:
            for f in build.FEATURES:
                if f == "lba48" or fw not in build.feature_firmwares(f):
                    continue
                with self.subTest(fw=fw, feature=f):
                    self.assertEqual(effective(build.compose([f], fw), fw),
                                     effective(build.PROFILES[f], fw))

    def test_everything_is_full(self):
        for fw, features in build.features_manifest()["presets"]["full"].items():
            with self.subTest(fw=fw):
                if fw in build.CLASSIC:
                    self.assertEqual(effective(build.compose(features, fw), fw),
                                     effective(build.PROFILES["full"], fw))
                else:
                    self.assertEqual(effective_pp(build.compose(features, fw)),
                                     effective_pp(build.PROFILES["full"]))

    def test_opt_in_stays_out_of_full(self):
        for fw, features in build.features_manifest()["presets"]["full"].items():
            allowed = set(build.FULL_OPT_IN.get(fw, ()))
            self.assertFalse(set(features) & (set(build.FEATURE_OPT_IN) - allowed), fw)

    def test_empty_set_is_core(self):
        for fw in build.CLASSIC:
            self.assertEqual(effective(build.compose([], fw), fw),
                             effective(build.PROFILES["core"], fw))
            self.assertEqual(build.resolve_profile("core", fw)[0], "core")

    def test_sets_follow_the_rules(self):
        counts = {}
        for fw in build.CLASSIC:
            sets = list(build.feature_sets(fw))
            counts[fw] = len(sets)
            self.assertEqual(len(sets), len(set(sets)))
            for s in sets:
                self.assertLessEqual(len({"bt", "ble"} & set(s)), 1, s)
                if "resampler" in s:
                    self.assertFalse({"bt", "ble"} & set(s), s)
                name = build.feature_set_name(s)
                self.assertEqual(build.resolve_profile(name, fw)[0], name)
        # simpleiap is on all three; 1.1.2 also has lba48, one more independent
        # feature than 2.0.x, so it doubles again over their shared base;
        # waveform (2.0.4 and 1.1.2) doubles those two again.
        self.assertEqual(counts, {"2.0.4": 1024, "2.0.5": 512, "1.1.2": 2048})

    def test_ipod_video_sets(self):
        """1.3 offers the features its port has (build.PP_FEATURES); each
        set builds as its own profile there, and core is the framework."""
        sets = [build.feature_set_name(s) for s in build.feature_sets("1.3")]
        self.assertEqual(len(sets), 128)  # every subset of the seven features
        self.assertEqual(sets[:7], ["core", "bt", "formats", "albumyear", "clicker", "sysinfo",
                                    "rating"])
        self.assertEqual(sets[-1], "albumyear+bt+clicker+formats+nowplaying+rating+sysinfo")
        for f in ("bt", "clicker", "formats", "sysinfo", "rating"):
            self.assertEqual(effective_pp(build.compose([f], "1.3")),
                             effective_pp(build.PROFILES[f]), f)
        self.assertEqual(effective_pp(build.compose([], "1.3")),
                         effective_pp(build.PROFILES["core"]))
        # A set carries every part's sources, defines, pages and CFW_EXTRA.
        merged = build.compose(["bt", "clicker", "formats", "sysinfo"], "1.3")
        for f in ("bt", "clicker", "formats", "sysinfo"):
            for key in PP_KEYS:
                self.assertLessEqual(set(build.PROFILES[f].get(key) or []),
                                     set(merged.get(key) or []), (f, key))
        self.assertEqual(merged["pp_ui"], ["bluetooth.ui"])
        self.assertEqual(merged["pp_extra"][0], "pp/extra_entry.S")  # CFW_EXTRA's entry first
        # sysinfo on 1.3 is the Classic's own source (the same keys).
        self.assertIn("features/sysinfo.c", merged["pp_sources"])
        for name in sets:
            self.assertEqual(build.resolve_profile(name, "1.3")[0], name)
        # ble (the companion) stays the Classic's.
        for bad in (["ble"], ["clock24"], ["clicker", "resampler"]):
            self.assertIsNotNone(build.valid_features(bad, "1.3"), bad)
        self.assertEqual(build.features_manifest()["presets"]["full"]["1.3"],
                         ["albumyear", "bt", "clicker", "formats", "nowplaying", "rating",
                          "sysinfo"])
        self.assertIn("1.3", build.feature_firmwares("bt"))
        self.assertNotIn("1.3", build.feature_firmwares("ble"))

    def test_names_are_canonical(self):
        name, _, description = build.resolve_profile("formats+bt+clicker", "2.0.4")
        self.assertEqual(name, "bt+clicker+formats")
        self.assertIn("FLAC", description)
        for bad in ("bt+ble", "bt+resampler", "rating+formats", "lba48+ble", "nope"):
            fw = "1.1.2" if bad == "rating+formats" else "2.0.4"
            with self.subTest(bad=bad), self.assertRaises(ValueError):
                build.resolve_profile(bad, fw)


class ProfileBits(unittest.TestCase):
    """The bitmask in sysinfo's Bluewheel key: the build's name
    (build.PROFILE_BITS), which installers decode with features.json."""

    # The bits, as first assigned (2026-11-08). Append-only from there: an
    # iPod keeps reporting the bits
    # of the build it runs, so a bit is never renumbered or reused; a new
    # feature, variant or flag takes the next free bit (add it here too).
    RELEASED = {"bt": 0, "ble": 1, "formats": 2, "albumyear": 3, "clicker": 4, "clock24": 5,
                "resampler": 6, "lba48": 7, "sysinfo": 8, "high": 9, "debug": 10,
                "btlog": 11, "demo": 12}

    def test_bits_are_append_only(self):
        for name, bit in self.RELEASED.items():
            self.assertEqual(build.PROFILE_BITS.get(name), bit, name)
        self.assertEqual(len(set(build.PROFILE_BITS.values())), len(build.PROFILE_BITS))
        for name in (*build.FEATURES, *build.FEATURE_VARIANTS, *build.NAME_FLAGS):
            self.assertIn(name, build.PROFILE_BITS)

    def test_every_sysinfo_build_round_trips(self):
        """Every set's name (and its +demo, +debug ...) decodes back to itself."""
        for fw in build.FEATURE_FIRMWARES:
            for features in build.feature_sets(fw):
                if "sysinfo" not in features:
                    continue
                base = build.feature_set_name(features)
                names = [base, base + "+debug", base + "+high+debug+btlog"]
                if {"bt", "ble"} & set(features):
                    names += [base + "+demo", base + "+debug+demo"]
                for name in names:
                    mask = build.profile_mask(name)
                    self.assertEqual(build.profile_name(mask), name, (fw, name))
        self.assertEqual(build.profile_mask("clicker+sysinfo"), 0x110)
        self.assertEqual(build.profile_mask("albumyear+ble+clicker+clock24+formats+sysinfo+demo"),
                         0x113e)

    def test_unknown_parts_and_bits(self):
        self.assertIsNone(build.profile_mask("clicker+sysinfo+nope"))
        self.assertIsNone(build.profile_name(0x100 | 1 << 30))  # a newer build's bit
        self.assertEqual(build.profile_name(0), "core")

    def test_sysinfo_defines_the_key(self):
        import argparse
        args = argparse.Namespace(revision="v1.2.3", build_name="bt+clicker+sysinfo")
        self.assertEqual(build.sysinfo_defines(args, "1.3"), ['-DCFW_SYSINFO_VALUE="v1.2.3+273"'])
        args = argparse.Namespace(revision="v0.1.2+dev-1b4e264",
                                  build_name="albumyear+ble+clicker+clock24+formats+sysinfo")
        self.assertEqual(build.sysinfo_defines(args, "2.0.4"),
                         ['-DCFW_SYSINFO_VALUE="v0.1.2+318+dev-1b4e264"'])
        # full on 1.3 has sysinfo (FULL_OPT_IN): named by its features,
        # albumyear+bt+clicker+formats+nowplaying+rating+sysinfo
        # = 8 + 1 + 4 + 16 + 16384 + 256 + 8192, + debug.
        for name, mask in (("full", 24861), ("full+debug", 25885)):
            args = argparse.Namespace(revision="v1.2.3", build_name=name)
            self.assertEqual(build.sysinfo_defines(args, "1.3"),
                             [f'-DCFW_SYSINFO_VALUE="v1.2.3+{mask}"'])
        with self.assertRaises(SystemExit):
            build.sysinfo_defines(argparse.Namespace(revision="v1", build_name="sysinfo+nope"),
                                  "2.0.4")

    def test_manifest_lists_the_bits(self):
        manifest = build.features_manifest()
        listed = {f["name"]: f["bit"] for f in manifest["features"]}
        listed.update({v: spec["bit"] for v, spec in manifest["variants"].items()})
        listed.update({f: spec["bit"] for f, spec in manifest["flags"].items()})
        self.assertEqual(listed, build.PROFILE_BITS)


class Manifest(unittest.TestCase):
    def test_committed_manifest_is_current(self):
        """firmware/features.json (installers embed it) matches build.py;
        regenerate with: python3 build.py --features-json > firmware/features.json"""
        import json
        committed = json.loads((build.ROOT / "firmware" / "features.json").read_text())
        self.assertEqual(committed, build.features_manifest())


if __name__ == "__main__":
    unittest.main()
