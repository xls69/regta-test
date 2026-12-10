#!/usr/bin/env python3
"""Set the text of keys that already exist in III's GXTs (gamefiles/TEXT/*.gxt).

III's GXT is one TKEY table (a sorted array of offset + 8-byte key) and one TDAT block of
UTF-16LE strings. A new text has a new length, so TDAT is rebuilt string by string and every
offset after it moves. The game reads the whole file into a 0x40000-byte buffer (Text.cpp).

Used for NOCONT, the PS2's "reconnect the controller" line that CPad::PrintErrorMessage draws
when the Xbox 360's pad comes out of its socket: every III GXT carries it, worded for the
DUALSHOCK and controller port 1. The 360 finds its pad in any port, so the port goes too.

Verifies afterwards that every other key still reads byte for byte the same, and refuses to
write otherwise. Run it again and nothing changes.
"""

import os
import struct
import sys

if not __debug__:
    raise SystemExit("gxt3_set_keys.py: run without python -O; its checks are asserts")

# Each file's own words: its FEC_360 for the pad, its NOCONT for the rest of the sentence.
# Polish and Russian store their letters as font-atlas codes, written here as escapes:
# Polish c-acute 0x9C, e-ogonek 0x9D, l-stroke 0x99, a-ogonek 0x9A (as in the file's own
# NOCONT); Russian capitals at 0x80 + index, a-p at 0xA0, r-ya at 0xB0 (as in its PAUSED).
TEXTS = {
    "american": {"NOCONT": "Please reconnect an Xbox 360 controller to continue"},
    "french":   {"NOCONT": "Reconnecte une manette Xbox 360 pour continuer."},
    "german":   {"NOCONT": "Bitte verbinden Sie einen Xbox 360 Controller erneut, um fortzufahren."},
    "italian":  {"NOCONT": "Ricollega un controller Xbox 360 per continuare."},
    "spanish":  {"NOCONT": "Vuelve a conectar un mando de Xbox 360 para continuar."},
    "polish":   {"NOCONT": "Aby kontynuowa\x9c, prosz\x9d ponownie pod\x99\x9aczy\x9c pad Xbox 360."},
    "russian":  {"NOCONT": "Подключите "
                           "контроллер Xbox 360, "
                           "чтобы продолжить"},
}


def russian(s):
    out = []
    for ch in s:
        c = ord(ch)
        if 0x410 <= c <= 0x42F:
            out.append(0x80 + c - 0x410)
        elif 0x430 <= c <= 0x43F:
            out.append(0xA0 + c - 0x430)
        elif 0x440 <= c <= 0x44F:
            out.append(0xB0 + c - 0x440)
        else:
            assert c < 0x80, "no glyph for %r" % ch
            out.append(c)
    return out


def load(path):
    d = open(path, "rb").read()
    assert d[:4] == b"TKEY"
    n = struct.unpack_from("<I", d, 4)[0]
    assert n % 12 == 0
    keys = []
    for i in range(n // 12):
        off, name = struct.unpack_from("<I8s", d, 8 + i * 12)
        keys.append((name, off))
    t = 8 + n
    assert d[t:t + 4] == b"TDAT"
    m = struct.unpack_from("<I", d, t + 4)[0]
    assert t + 8 + m == len(d)
    return keys, d[t + 8:t + 8 + m]


def string_at(data, off):
    end = off
    while struct.unpack_from("<H", data, end)[0] != 0:
        end += 2
    return data[off:end + 2]


def main():
    root = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "gamefiles", "TEXT")
    for lang, texts in sorted(TEXTS.items()):
        path = os.path.join(root, lang + ".gxt")
        keys, data = load(path)
        names = [k.rstrip(b"\0").decode("latin1") for k, _ in keys]
        for k in texts:
            assert k in names, "%s: no key %s to set" % (lang, k)
        # Rebuild TDAT in the order the strings were in, each once (keys may share one).
        order = sorted(set(off for _, off in keys))
        owners = {}
        for (k, off), name in zip(keys, names):
            owners.setdefault(off, []).append(name)
        new_data = b""
        moved = {}
        for off in order:
            s = string_at(data, off)
            wanted = [texts[n] for n in owners[off] if n in texts]
            if wanted:
                assert len(owners[off]) == 1, "%s: %s shares its string" % (lang, owners[off])
                codes = russian(wanted[0]) if lang == "russian" else [ord(c) for c in wanted[0]]
                assert all(0 < c < 0x10000 for c in codes)
                s = struct.pack("<%dH" % (len(codes) + 1), *(codes + [0]))
            moved[off] = len(new_data)
            new_data += s
        out = b"TKEY" + struct.pack("<I", len(keys) * 12)
        for k, off in keys:
            out += struct.pack("<I8s", moved[off], k)
        out += b"TDAT" + struct.pack("<I", len(new_data)) + new_data
        assert len(out) <= 0x40000, "%s: %d bytes, Text.cpp reads 0x40000" % (lang, len(out))

        # Every key that was not set reads the same; the set ones read what was asked.
        keys2, data2 = load_bytes(out)
        for (k, off), (k2, off2), name in zip(keys, keys2, names):
            assert k == k2
            if name in texts:
                continue
            assert string_at(data, off) == string_at(data2, off2), "%s: %s changed" % (lang, name)
        old = open(path, "rb").read()
        if out != old:
            open(path, "wb").write(out)
            print("%s: set %s (%d -> %d bytes)" % (lang, ", ".join(texts), len(old), len(out)))
        else:
            print("%s: unchanged" % lang)


def load_bytes(d):
    tmp = "/tmp/gxt3_check.gxt"
    open(tmp, "wb").write(d)
    return load(tmp)


if __name__ == "__main__":
    main()
