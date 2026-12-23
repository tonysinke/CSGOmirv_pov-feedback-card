#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
tools/verify_client.py - check whether a given CS:GO Legacy client.dll matches
the RVAs myafx_povcard.dll hard-codes.

Target: CS:GO Legacy LAST build - PatchVersion 1.38.8.1 / ClientVersion 1575 /
SourceRevision 8413246 (see csgo\\steam.inf). That build is the same everywhere,
so for a normal install this script is a 3-second sanity check, not a chore.
Re-derivation is only needed for an older build obtained by unusual means.

Usage:
    python tools/verify_client.py "D:\\steam\\steamapps\\common\\csgo legacy\\csgo\\bin\\client.dll"

Only stdlib is used (PE parsing is done by hand), so it runs on a bare Python 3.

What it checks (all offsets are ImageBase-independent RVAs):

    RVA_FSN_PATCH    0x262b33   A2 <imm32>            mov [g_bEngineIsHLTV], al
                                imm32 must equal ImageBase + 0x5334828
                                (the mov uses an absolute VA on this build)
    RVA_GETOBVMODE   0x209cb0   80 B9 34 36 00 00 00   cmp byte [ecx+0x3634], 0
    RVA_GETOBTARGET  0x2099a0   (hex dump only, no signature)

Exit code: 0 = all signature checks passed, 1 = mismatch/unsupported,
           2 = file could not be parsed.
"""

import hashlib
import struct
import sys

# ---------------------------------------------------------------- known RVAs
RVA_G_HLTV = 0x5334828
RVA_FSN_PATCH = 0x262B33
RVA_GETOBVMODE = 0x209CB0
RVA_GETOBTARGET = 0x2099A0

# prologue expected at RVA_GETOBVMODE (see src/myafx_povcard.cpp)
EXPECT_GETOBVMODE = bytes([0x80, 0xB9, 0x34, 0x36, 0x00, 0x00, 0x00])

# MD5 of the client.dll the offsets were originally derived from (reference only;
# a client.dll that was content-patched by other local mods still keeps its RVAs,
# and the Legacy last build is identical on every install anyway).
REFERENCE_MD5 = "f6a4cefc3587f4dca63b29394a4ed7a1"


class PE(object):
    """Minimal PE32/PE32+ reader: just enough to map RVA -> file offset."""

    def __init__(self, data):
        self.data = data
        if data[:2] != b"MZ":
            raise ValueError("not a PE file (missing MZ)")
        e_lfanew = struct.unpack_from("<I", data, 0x3C)[0]
        if data[e_lfanew:e_lfanew + 4] != b"PE\0\0":
            raise ValueError("not a PE file (missing PE signature)")
        coff = e_lfanew + 4
        n_sections = struct.unpack_from("<H", data, coff + 2)[0]
        opt_size = struct.unpack_from("<H", data, coff + 16)[0]
        opt = coff + 20
        magic = struct.unpack_from("<H", data, opt)[0]
        if magic == 0x10B:
            self.machine_bits = 32
            self.image_base = struct.unpack_from("<I", data, opt + 28)[0]
        elif magic == 0x20B:
            self.machine_bits = 64
            self.image_base = struct.unpack_from("<Q", data, opt + 24)[0]
        else:
            raise ValueError("unknown optional header magic 0x%04X" % magic)
        self.size_of_image = struct.unpack_from("<I", data, opt + 56)[0]
        self.sections = []
        sec = opt + opt_size
        for i in range(n_sections):
            base = sec + i * 40
            name = data[base:base + 8].rstrip(b"\0").decode("latin-1")
            vsize, vaddr, rawsize, rawptr = struct.unpack_from("<IIII", data, base + 8)
            self.sections.append((name, vaddr, vsize, rawptr, rawsize))

    def rva_to_off(self, rva):
        for name, vaddr, vsize, rawptr, rawsize in self.sections:
            span = max(vsize, rawsize)
            if vaddr <= rva < vaddr + span:
                delta = rva - vaddr
                if delta >= rawsize:
                    return None  # .bss-like tail, not backed by file data
                return rawptr + delta
        return None

    def read(self, rva, n):
        off = self.rva_to_off(rva)
        if off is None or off + n > len(self.data):
            return None
        return self.data[off:off + n]


def dump(pe, rva, n=16):
    b = pe.read(rva, n)
    if b is None:
        return "<not mapped>"
    return " ".join("%02X" % x for x in b)


def main(argv):
    if len(argv) < 2:
        print(__doc__.strip())
        return 2
    path = argv[1]

    with open(path, "rb") as f:
        data = f.read()

    md5 = hashlib.md5(data).hexdigest()
    print("file   : %s" % path)
    print("md5    : %s" % md5)
    print("size   : %d bytes" % len(data))
    if md5.lower() == REFERENCE_MD5:
        print("         (matches the reference client.dll the offsets were derived from)")
    else:
        print("         (differs from reference %s)" % REFERENCE_MD5)
        print("         this is fine as long as the signature checks below pass;")
        print("         content patches from other mods normally keep the RVAs")

    try:
        pe = PE(data)
    except Exception as exc:
        print("ERROR  : cannot parse PE: %s" % exc)
        return 2

    print("machine: PE%d, ImageBase=0x%X, SizeOfImage=0x%X"
          % (pe.machine_bits, pe.image_base, pe.size_of_image))
    print("")

    failed = []

    # ---- 1. FSN patch site: A2 <imm32 == g_bEngineIsHLTV>
    site = pe.read(RVA_FSN_PATCH, 6)
    if site is None:
        print("[FAIL] RVA 0x%08X (FSN patch site): RVA not mapped" % RVA_FSN_PATCH)
        failed.append("FSN patch site")
    elif site[0] != 0xA2:
        print("[FAIL] RVA 0x%08X (FSN patch site): opcode 0x%02X != 0xA2  [%s]"
              % (RVA_FSN_PATCH, site[0], dump(pe, RVA_FSN_PATCH)))
        failed.append("FSN patch site")
    else:
        imm = struct.unpack_from("<I", site, 1)[0]
        expect_imm = (pe.image_base + RVA_G_HLTV) & 0xFFFFFFFF
        if imm != expect_imm:
            print("[FAIL] RVA 0x%08X (FSN patch site): imm 0x%08X != ImageBase+RVA_G_HLTV 0x%08X"
                  % (RVA_FSN_PATCH, imm, expect_imm))
            failed.append("FSN patch site")
        else:
            print("[ OK ] RVA 0x%08X (FSN patch site): A2 %08X (ImageBase+0x%X) -> g_bEngineIsHLTV"
                  % (RVA_FSN_PATCH, imm, RVA_G_HLTV))

    # ---- 2. GetObserverMode prologue
    got = pe.read(RVA_GETOBVMODE, len(EXPECT_GETOBVMODE))
    if got == EXPECT_GETOBVMODE:
        print("[ OK ] RVA 0x%08X (GetObserverMode): %s"
              % (RVA_GETOBVMODE, " ".join("%02X" % x for x in got)))
    else:
        print("[FAIL] RVA 0x%08X (GetObserverMode): got [%s] expect [%s]"
              % (RVA_GETOBVMODE, dump(pe, RVA_GETOBVMODE, len(EXPECT_GETOBVMODE)),
                 " ".join("%02X" % x for x in EXPECT_GETOBVMODE)))
        failed.append("GetObserverMode")

    # ---- 3. GetObserverTarget: informational only
    print("[info] RVA 0x%08X (GetObserverTarget): %s  (no signature check)"
          % (RVA_GETOBTARGET, dump(pe, RVA_GETOBTARGET)))

    # ---- 4. data RVA must at least be addressable
    print("[info] RVA 0x%08X (g_bEngineIsHLTV ): %s" % (RVA_G_HLTV, dump(pe, RVA_G_HLTV, 4)))

    print("")
    if failed:
        print("RESULT : UNSUPPORTED - mismatch in: %s" % ", ".join(failed))
        print("         This is not the CS:GO Legacy last build (1.38.8.1 / 1575).")
        print("         Do NOT load myafx_povcard.dll into this build; re-derive the RVAs")
        print("         with the procedure in docs/VERIFIED-BUILDS.md first.")
        return 1
    print("RESULT : OK - this client.dll matches the hard-coded RVAs.")
    print("         (expected result for the Legacy last build; nothing else to do)")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
