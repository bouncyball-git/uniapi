#!/usr/bin/env python3
# Copyright (C) 2026 bouncyball
# Licensed under the Apache License, Version 2.0; see the LICENSE file at the project's root.
# SPDX-License-Identifier: Apache-2.0
"""Makes the files beside it: releases and archives the updater must take or refuse.

Written without uniapi's code (the signatures come from Python's cryptography), so that the
updater is held to the format and not to itself. Only needed to change them: python3 make.py. expect.json says what each file must give: "" (taken) or a part of the error."""
import base64, io, json, pathlib, struct, zipfile
from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey
from cryptography.hazmat.primitives.serialization import Encoding, PublicFormat

HERE = pathlib.Path(__file__).parent
APP = "org.example.mixer"
# Test keys, known to everyone: never use them for an app.
first, second, stranger = (Ed25519PrivateKey.from_private_bytes(bytes([n]) * 32) for n in (1, 2, 3))
public = lambda key: base64.b64encode(key.public_key().public_bytes(Encoding.Raw, PublicFormat.Raw)).decode()

def release(**change):
    it = {"app": APP, "version": "1.4.0", "notes": "Größer, 速い & \"better\"\n",
          "files": {"linux-x64": {"url": "https://example.org/m.zip", "size": 1234, "sha512": "ab" * 64}}}
    it.update(change)
    return json.dumps({k: v for k, v in it.items() if v is not None}, ensure_ascii=False).encode()

def signed(body, key=first, said=b"uniapi-update-1\n", head=b"uniapi-update-1 "):
    return head + base64.b64encode(key.sign(said + body)) + b"\n" + body

good = signed(release())
WRONG, NONE = "signature is wrong", "no signature"
feeds = {
    "good": (good, ""),
    "good-second-key": (signed(release(), second), ""),
    "good-unknown-fields": (signed(release(later={"a": 1})), ""),
    "good-no-notes": (signed(release(notes=None)), ""),
    "stranger": (signed(release(), stranger), WRONG),
    "changed-version": (good.replace(b"1.4.0", b"1.5.0"), WRONG),
    "changed-end": (good + b"\n", WRONG),
    "changed-line-ends": (good.replace(b"\n", b"\r\n"), NONE),
    "signed-without-name": (signed(release(), said=b""), WRONG),  # a signature meant for something else
    "unsigned": (release(), NONE),
    "no-body": (good.split(b"\n")[0], NONE),
    "empty": (b"", NONE),
    "other-format": (signed(release(), head=b"uniapi-update-2 "), NONE),
    "short-signature": (b"uniapi-update-1 " + base64.b64encode(b"x" * 63) + b"\n" + release(), NONE),
    "two-spaces": (good.replace(b"-1 ", b"-1  ", 1), NONE),
    "other-app": (signed(release(app="org.example.player")), "another app"),
    "bad-version": (signed(release(version="1.4-beta")), "version isn't one"),
    "no-version": (signed(release(version=None)), "can't be read"),
    "no-json": (signed(b"hello"), "can't be read"),
    "no-files": (signed(release(files=None)), "can't be read"),
    "negative-size": (signed(release(files={"linux-x64": {"url": "https://example.org/m.zip", "size": -1, "sha512": "ab" * 64}})), "can't be read"),
}

def archive(*entries, tweak=None):
    out = io.BytesIO()
    with zipfile.ZipFile(out, "w") as z:
        for name, data, mode, method in entries:
            info = zipfile.ZipInfo(name)
            info.filename = name  # ZipInfo tidies names: put back as given
            info.external_attr = mode << 16
            info.create_system = 3
            info.compress_type = method
            z.writestr(info, data)
    data = bytearray(out.getvalue())
    if tweak:
        tweak(data)
    return bytes(data)

STORED, DEFLATED = zipfile.ZIP_STORED, zipfile.ZIP_DEFLATED
FILE, PROGRAM, LINK = 0o100644, 0o100755, 0o120777
big = b"".join(b"line %d\n" % n for n in range(30000))
program = ("bin/mixer", b"#!/bin/sh\necho mixer\n", PROGRAM, DEFLATED)
one = lambda name: archive(program, (name, b"x", FILE, STORED))

def last(data, at, fmt, value):  # changes a field of the last entry in the zip's list
    struct.pack_into(fmt, data, data.rfind(b"PK\1\2") + at, value)
def damage(data):
    data[data.find(b"echo") + 1] ^= 1
def smaller(data):
    last(data, 24, "<I", 1000)
ELSE, BAD, ODD = "leads elsewhere", "damaged", "cut off"
zips = {
    "good": (archive(program, ("lib/mixer/big.txt", big, FILE, DEFLATED), ("lib/mixer/größe.txt", b"stored", FILE, STORED),
                     ("lib/mixer/empty", b"", FILE, STORED), ("lib/mixer/folder/", b"", 0o040755, STORED)), ""),
    "up": (one("../evil"), ELSE),
    "up-inside": (one("lib/../../evil"), ELSE),
    "absolute": (one("/tmp/evil"), ELSE),
    "drive": (one("C:/evil"), ELSE),
    "backslash": (one("..\\evil"), ELSE),
    "up-folder": (archive(program, ("../evil/", b"", 0o040755, STORED)), ELSE),
    "device": (one("lib/NUL.txt"), ELSE),
    "dot-end": (one("lib/mixer."), ELSE),
    "link": (archive(program, ("lib/l", b"/etc", LINK, STORED)), "a link"),
    "twice": (archive(program, ("BIN/Mixer", b"x", FILE, STORED)), "two files"),
    "encrypted": (archive(program, tweak=lambda d: last(d, 8, "<H", 1)), "encrypted"),
    "damaged": (archive((*program[:3], STORED), tweak=damage), BAD),
    "bigger-than-said": (archive(program, ("big", big, FILE, DEFLATED), tweak=smaller), BAD),
    "cut-off": (archive(program, ("big", big, FILE, DEFLATED))[:-30], "no zip"),
    "list-outside": (archive(program, tweak=lambda d: struct.pack_into("<I", d, len(d) - 6, len(d) + 5)), ODD),
    "file-outside": (archive(program, tweak=lambda d: last(d, 42, "<I", 1 << 30)), ODD),
    "nothing": (archive(), "empty"),
    "no-zip": (b"hello " * 20, "no zip"),
}

for old in [*HERE.glob("*.feed"), *HERE.glob("*.zip")]:
    old.unlink()
expect = {"app": APP, "keys": [public(first), public(second)], "feeds": {}, "zips": {}}
for kind, files, end in (("feeds", feeds, ".feed"), ("zips", zips, ".zip")):
    for name, (data, error) in files.items():
        (HERE / (name + end)).write_bytes(data)
        expect[kind][name + end] = error
(HERE / "expect.json").write_text(json.dumps(expect, indent=1) + "\n")
