#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
tools/apply_pbin_patch.py - install / remove the freeze-panel HUD resources
that myafx_povcard expects, inside csgo\\panorama\\code.pbin.

Why this exists
---------------
myafx_povcard drives the *native* freeze panel. The native flow needs a few
extra panorama nodes / styles to look right:

    #FreezePanelBlur / .FreezePanelBlur     -> blur target the engine can feed
    #FreezePanelDeathRed / .FreezePanelDeathRed -> fullscreen fade-to-dark vignette
    #FreezePanelMain  (scale 0.78431)        -> 400px killer card
    .FreezePanel__Damage, #NavigationSnapshot -> collapsed (damage lines / hint)
    .FreezePanel--FadeIn animation 0.3s -> 0.06s

Those live in code.pbin, so the DLL alone gives you the correct *behaviour*
(hold, slide-in, red death cam) but not the correct *look*. This script patches
the two panorama entries and nothing else.

What it touches (only these two zip entries)
--------------------------------------------
    panorama/layout/hud/hudfreezepanel.xml
    panorama/styles/hud/hudfreezepanel.css

Every other entry in code.pbin is copied byte-for-byte.

Usage
-----
    python tools/apply_pbin_patch.py --check
    python tools/apply_pbin_patch.py --apply
    python tools/apply_pbin_patch.py --revert
    python tools/apply_pbin_patch.py --pbin "D:\\...\\csgo\\panorama\\code.pbin" --check

Exit codes: 0 = ok, 1 = refused (unexpected state), 2 = bad arguments / IO.

Always back up: on --apply / --revert the original file is copied to
`code.pbin.bak.YYYYmmdd_HHMMSS` next to it before anything is written.
"""

from __future__ import print_function

import argparse
import hashlib
import os
import shutil
import struct
import sys
import time
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
RES = os.path.join(os.path.dirname(HERE), "resources", "freezepanel")

ENTRIES = [
    # zip entry name, basename inside resources/freezepanel/{orig,patched}
    ("panorama/layout/hud/hudfreezepanel.xml", "hudfreezepanel.xml"),
    ("panorama/styles/hud/hudfreezepanel.css", "hudfreezepanel.css"),
]

DEFAULT_PBIN = r"D:\steam\steamapps\common\csgo legacy\csgo\panorama\code.pbin"


def md5(b):
    return hashlib.md5(b).hexdigest()


def load_variant(variant, name):
    p = os.path.join(RES, variant, name)
    if not os.path.isfile(p):
        raise SystemExit("missing resource file: %s" % p)
    with open(p, "rb") as f:
        return f.read()


def rebuild(pbin, replacements):
    """Rewrite code.pbin with `replacements` swapped in, preserving all others.

    code.pbin is not a bare zip: it starts with a 516-byte `PAN\\x02` header and
    ends with a 5-byte trailer. Valve's reader needs them, so they are kept
    verbatim and only the zip offsets are shifted by the header length.
    """
    raw = open(pbin, "rb").read()
    prefix_len = raw.find(b"PK\x03\x04")
    eocd = raw.rfind(b"PK\x05\x06")
    if prefix_len < 0 or eocd < 0:
        raise SystemExit("ERROR: %s does not look like a code.pbin (zip not found)" % pbin)
    if raw.find(b"PK\x06\x06") >= 0:
        raise SystemExit("ERROR: zip64 code.pbin is not supported")
    prefix = raw[:prefix_len]
    trailer = raw[eocd + 22:]
    del raw

    tmp = pbin + ".tmp"
    zin = zipfile.ZipFile(pbin, "r")
    try:
        zout = zipfile.ZipFile(tmp, "w")
        try:
            for info in zin.infolist():
                data = zin.read(info.filename)
                if info.filename in replacements:
                    data = replacements[info.filename]
                zi = zipfile.ZipInfo(info.filename, date_time=info.date_time)
                zi.compress_type = info.compress_type
                zi.external_attr = info.external_attr
                zi.internal_attr = info.internal_attr
                zi.create_system = info.create_system
                zi.comment = info.comment
                zout.writestr(zi, data)
        finally:
            zout.close()
    finally:
        zin.close()

    # shift every central-directory offset by the header we are about to prepend
    blob = bytearray(open(tmp, "rb").read())
    e = blob.rfind(b"PK\x05\x06")
    cd_size, cd_off = struct.unpack("<II", bytes(blob[e + 12:e + 20]))
    p = cd_off
    end = cd_off + cd_size
    while p < end:
        if bytes(blob[p:p + 4]) != b"PK\x01\x02":
            raise SystemExit("ERROR: corrupt central directory at 0x%X" % p)
        name_len, extra_len, comment_len = struct.unpack("<HHH", bytes(blob[p + 28:p + 34]))
        off = struct.unpack("<I", bytes(blob[p + 42:p + 46]))[0]
        struct.pack_into("<I", blob, p + 42, off + prefix_len)
        p += 46 + name_len + extra_len + comment_len
    struct.pack_into("<I", blob, e + 16, cd_off + prefix_len)

    with open(tmp, "wb") as f:
        f.write(prefix)
        f.write(blob)
        f.write(trailer)
    os.replace(tmp, pbin)


def state_of(pbin):
    """Return per-entry state: 'orig', 'patched' or 'unknown'."""
    orig = {n: load_variant("orig", b) for n, b in ENTRIES}
    patched = {n: load_variant("patched", b) for n, b in ENTRIES}
    z = zipfile.ZipFile(pbin, "r")
    out = []
    try:
        names = set(z.namelist())
        for entry, _ in ENTRIES:
            if entry not in names:
                out.append((entry, "missing", None))
                continue
            data = z.read(entry)
            h = md5(data)
            if data == orig[entry]:
                st = "orig"
            elif data == patched[entry]:
                st = "patched"
            else:
                st = "unknown"
            out.append((entry, st, h))
    finally:
        z.close()
    return out


def main(argv):
    ap = argparse.ArgumentParser(add_help=True)
    ap.add_argument("--pbin", default=DEFAULT_PBIN, help="path to csgo\\panorama\\code.pbin")
    g = ap.add_mutually_exclusive_group()
    g.add_argument("--check", action="store_true", help="report per-entry state, change nothing")
    g.add_argument("--apply", action="store_true", help="install the patched entries")
    g.add_argument("--revert", action="store_true", help="restore the original entries")
    args = ap.parse_args(argv[1:])

    if not (args.check or args.apply or args.revert):
        ap.print_help()
        return 2
    if not os.path.isfile(args.pbin):
        print("ERROR: code.pbin not found: %s" % args.pbin)
        return 2

    print("pbin   : %s" % args.pbin)
    print("size   : %d bytes" % os.path.getsize(args.pbin))
    print("md5    : %s" % md5(open(args.pbin, "rb").read()))
    print("")

    st = state_of(args.pbin)
    for entry, s, h in st:
        print("  %-45s %-8s %s" % (entry, s, h or "-"))
    print("")

    if args.check:
        known = [s for _, s, _ in st]
        if all(s == "patched" for s in known):
            print("RESULT : PATCHED - freeze-panel resources are installed")
            return 0
        if all(s == "orig" for s in known):
            print("RESULT : ORIGINAL - stock freeze-panel resources (patch not applied)")
            return 0
        print("RESULT : MIXED/UNKNOWN - your code.pbin entries differ from both variants.")
        print("         You probably have your own HUD edits; merge by hand instead of")
        print("         letting this script overwrite them (see docs/RESOURCE-PATCH.md).")
        return 1

    want = "patched" if args.apply else "orig"
    cur = {e: s for e, s, _ in st}
    todo = [e for e, s, _ in st if s != want]
    if not todo:
        print("nothing to do: already %s" % want)
        return 0
    unknown = [e for e, s, _ in st if s == "unknown"]
    if unknown:
        print("REFUSED: these entries are neither the original nor the patched version:")
        for e in unknown:
            print("  " + e)
        print("Merge manually - refusing to overwrite your own HUD edits.")
        return 1

    backup = args.pbin + ".bak." + time.strftime("%Y%m%d_%H%M%S")
    shutil.copy2(args.pbin, backup)
    print("backup : %s" % backup)

    replacements = {}
    for entry, base in ENTRIES:
        replacements[entry] = load_variant("patched" if args.apply else "orig", base)
    rebuild(args.pbin, replacements)

    print("new md5: %s" % md5(open(args.pbin, "rb").read()))
    print("")
    st2 = state_of(args.pbin)
    for entry, s, h in st2:
        print("  %-45s %-8s %s" % (entry, s, h))
    ok = all(s == want for _, s, _ in st2)
    print("")
    print("RESULT : %s" % ("OK" if ok else "FAILED - verify the entries above"))
    if ok and args.apply:
        print("Rollback: python tools/apply_pbin_patch.py --revert")
        print("          (or copy %s back over code.pbin)" % os.path.basename(backup))
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv))
