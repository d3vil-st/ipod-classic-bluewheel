# SPDX-License-Identifier: GPL-3.0-or-later
"""The generators of the DSP programs, and the images of them that were checked on a device: the build makes the
programs with the generators and takes only those images (a change to a generator is a new check on a device, then
a new hash here)."""
import importlib

GENERATORS = {"flac": "flac", "opus": "opus.joined", "vorbis": "vorbis.joined"}      # name: module with listing()
CHECKED = {                                                                          # name: SHA-256 of the image
    "flac": "e9c670f4ee17bf06b88d902d6b7c9c220b1916c34690e2e7c798740c662c4d9c",
    "opus": "db2c2ca87eea6fea7c748629591be25bad54bb940ea9ddc9a8dcad4b66c8c80b",
    "vorbis": "0841e26f7aed29624733427e168c85ab8bd5142b0618255765ea9ed3c0289eb6",
}


def listing(name):
    """A program's listing, as its generator writes it."""
    return importlib.import_module(f".{GENERATORS[name]}", __package__).listing()
