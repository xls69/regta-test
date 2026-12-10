#!/usr/bin/env python3
"""Insert menu-label keys into the MAIN table of the shipped VC GXTs.

The frontend options take an 8-char GXT key; a key missing from the GXT
renders as "KEY missing" on screen, so every new menu entry needs its label
inserted into all six gamefiles/TEXT/*.gxt. TKEY is sorted and the game
binary-searches it, so the entries go in in order, and growing MAIN shifts
every later table's TABL offset.

Five of the six languages store their text as plain UTF-16. russian.gxt
does not: it is a fan translation whose Cyrillic is stored as slots in its
own font atlas (gamefiles/models/fonts_r.txd), so it gets its own key set
and its own encoder, and it carries every reVC key the others do rather
than only the three graphics toggles.

Verifies afterwards that every pre-existing key in every table still
resolves to byte-identical text, and refuses to write otherwise.
"""

import struct
import sys
import os

# Every safety net in this tool is an assert - the format checks, the
# no-glyph guard, the whole post-write byte-identity verification. Under -O
# they all vanish and this becomes an unchecked writer of game files.
if not __debug__:
    raise SystemExit("gxt_add_keys.py: run without python -O; "
                     "all of its verification lives in asserts")

KEYS = {
    # The Standard/Classic switch as a "setting - value" row. Handheld reaches it
    # from the gamepad page, where every other row reads that way; vanilla's own
    # FET_STI/FET_CTI are whole sentences ("Standard Controls") and read as
    # nonsense next to a label.
    "FEC_CTM": "Controls",
    "FEC_CTS": "Standard",
    "FEC_CTC": "Classic",
    "FED_LDL": "DISTANT LIGHTS",
    # The PS2's own "pad out of its socket" line, which CPad::PrintErrorMessage draws and no PC GXT
    # carries. Its wording on the PS2 disc (v1.40): "Please reconnect a DUALSHOCK#2 analog controller
    # to controller port 1 to continue". Same sentence for the 360's pad, and without the port: the
    # game finds its pad in whichever XInput port it is in.
    "NOCONT": "Please reconnect an Xbox 360 controller to continue",
}

LANGS = ["american", "french", "german", "italian", "spanish"]

# KEYS goes in as English everywhere.
# These three are menu words rather than feature names, so they get translated -
# and they have to arrive through REPLACE rather than KEYS, because inject()
# leaves a key it already finds alone.
#
# Wording taken from each language's own FET_STI/FET_CTI so it matches the
# vocabulary the translation already uses: French "Commandes classiques",
# German "Classic-Steuerung" (which leaves Classic in English on purpose),
# Italian "Configurazione classica" - shortened to "Comandi" here, since
# FEC_CCF right below it is already "Configurazione".
#
# \x98 is a-acute and \x81 is A-acute: these GXTs do NOT store Unicode above
# ASCII, they store font-atlas codes. Spanish "estandar" is spelled est\x98ndar
# in its own FET_STI, so the accent is copied from there rather than typed as
# U+00E1, which would land on the wrong glyph.
LANG_TEXT = {
    "french":  {"FEC_CTM": "Commandes", "FEC_CTS": "Standard", "FEC_CTC": "Classiques",
                "NOCONT": "Veuillez reconnecter une manette Xbox 360 pour continuer"},
    "german":  {"FEC_CTM": "Steuerung", "FEC_CTS": "Standard", "FEC_CTC": "Classic",
                "NOCONT": "Bitte verbinden Sie einen Xbox 360 Controller erneut, um fortzufahren"},
    "italian": {"FEC_CTM": "Comandi",   "FEC_CTS": "Standard", "FEC_CTC": "Classici",
                "NOCONT": "Ricollega un controller Xbox 360 per continuare"},
    "spanish": {"FEC_CTM": "Controles", "FEC_CTS": "Est\x98ndar", "FEC_CTC": "Cl\x98sicos",
                "NOCONT": "Vuelve a conectar un mando de Xbox 360 para continuar"},
}
# NOCONT's translations follow each file's own word for the pad (FEO_CON, FEC_360): manette,
# Controller, controller, mando. All of them stay inside plain ASCII, so no font-atlas codes.

# russian.gxt encodes Cyrillic as font-atlas slots, not Unicode: 48 letters
# sit at codes 128..175 in this order, and the ones shaped like a Latin
# letter reuse that Latin code instead. Read off fonts_r.txd's atlas and
# cross-checked against text already in the file, so a mistake here shows up
# as the wrong letter rather than as a missing glyph.
CYR_SLOTS = "БВГЖФИЛПЗЦМЙТДЧШЩЬЫЭЮЯУбвгжфилпзцмйтдчшщьыэюяНнъ"
CYR_AS_LATIN = {
    "А": "A", "Е": "E", "Ё": "E", "К": "K", "О": "O", "Р": "P", "С": "C", "Х": "X",
    "а": "a", "е": "e", "ё": "e", "к": "k", "о": "o", "р": "p", "с": "c",
    "у": "y", "х": "x",
}

# Casing follows each key's English original, the way the rest of this
# translation does (FET_OPT is "НАСТРОЙКИ", FED_BRI is "Яркость").
RUS_KEYS = {
    "FEC_360": "ГЕЙМПАД XBOX 360",
    "FEC_CTC": "Классическое",
    "FEC_CTM": "Управление",
    "FEC_CTS": "Стандартное",
    "FEC_DS2": "DUALSHOCK 2",
    "FEC_DS3": "DUALSHOCK 3",
    "FEC_DS4": "DUALSHOCK 4",
    "FEC_FRC": "СВОБОДНАЯ КАМЕРА",
    "FEC_IVP": "ИНВЕРСИЯ ПО ВЕРТИКАЛИ",
    "FEC_JDE": "Найден джойстик",
    "FEC_JOD": "ОПРЕДЕЛИТЬ ДЖОЙСТИК",
    "FEC_JPR": "Нажмите любую кнопку на джойстике, который хотите "
               "использовать в игре, и он будет выбран.",
    "FEC_NSW": "ГЕЙМПАД NINTENDO SWITCH",
    "FEC_ONE": "ГЕЙМПАД XBOX ONE",
    "FEC_TYP": "ТИП ГЕЙМПАДА",
    "FED_AAS": "СГЛАЖИВАНИЕ",
    "FED_BIL": "БИЛИНЕЙНАЯ",
    "FED_CLF": "ЦВЕТОВОЙ ФИЛЬТР",
    "FED_FIL": "ФИЛЬТРАЦИЯ ТЕКСТУР",
    "FED_FLS": "ПОЛНЫЙ ЭКРАН",
    "FED_LDL": "ДАЛЬНИЕ ОГНИ",
    "FED_MBL": "РАЗМЫТИЕ В ДВИЖЕНИИ",
    "FED_MFX": "MATFX",
    "FED_MIP": "MIP-ТЕКСТУРИРОВАНИЕ",
    "FED_NEO": "NEO",
    "FED_PRM": "ПОДСВЕТКА КОНТУРА",
    "FED_RGL": "БЛЕСК ДОРОГ",
    "FED_TRL": "ТРИЛИНЕЙНАЯ",
    "FED_VPL": "КОНВЕЙЕР ТРАНСПОРТА",
    "FED_WLM": "КАРТЫ ОСВЕЩЕНИЯ",
    "FED_WND": "В ОКНЕ",
    "FEL_JAP": "ЯПОНСКИЙ",
    "FEL_POL": "ПОЛЬСКИЙ",
    "FEL_RUS": "РУССКИЙ",
    "FEM_2PR": "АЛЬФА-ТЕСТ PS2",
    "FEM_AUT": "АВТО",
    "FEM_CAR": "ПЛОТНОСТЬ ТРАФИКА",
    "FEM_CSB": "ПОЛОСЫ В РОЛИКАХ",
    "FEM_HIG": "ВЫСОКИЙ",
    "FEM_ISL": "ПАМЯТЬ ПОД КАРТУ",
    "FEM_LOW": "НИЗКИЙ",
    "FEM_MED": "СРЕДНИЙ",
    "FEM_MOB": "МОБИЛЬНЫЙ",
    "FEM_NON": "НЕТ",
    "FEM_NRM": "ОБЫЧНЫЙ",
    "FEM_PED": "ПЛОТНОСТЬ ПРОХОЖИХ",
    "FEM_PS2": "PS2",
    "FEM_SCF": "ФОРМАТ ЭКРАНА",
    "FEM_SIM": "ПРОСТОЙ",
    "FEM_XBX": "XBOX",
    "FESZ_RM": "ПОВТОРИТЬ?",
    "FET_AGS": "НАСТРОЙКИ ГЕЙМПАДА",
    "FET_GFX": "НАСТРОЙКИ ГРАФИКИ",
    "FET_RMS": "ПЕРЕИГРАТЬ МИССИЮ",
    "NOCONT": "Подключите геймпад Xbox 360, чтобы продолжить",
}

# Keys the file already carries but with wrong text. The repack this
# translation comes from replaced American, so its own language-name entry
# says "русский" where our build (Russian in its own slot) needs the real
# name. Replacements re-point TKEY at fresh TDAT text; the old bytes stay
# orphaned in TDAT, which keeps every other offset untouched.
RUS_REPLACE = {
    "FEL_ENG": "Английский",
    # The nine stations keep the names they are called by, in English. The
    # repack translated all of them - "Уaйлдcтaйл", "Гopячka-105", "OPВC" -
    # and the station names are what the game says out loud in the jingles
    # and prints on the retune display a second later.
    #
    # FEA_MP3 and FEA_NON are the other half of that list and are NOT names -
    # nothing in the audio calls them anything, so they read as Russian. Both
    # are translated from the English rather than kept from the repack, which
    # had them in two different cases and abbreviated RADIO OFF down to "ВЫK.".
    # Upper case like every other row now that the stations are.
    "FEA_FM0": "WILDSTYLE",
    "FEA_FM1": "FLASH FM",
    "FEA_FM2": "KCHAT",
    "FEA_FM3": "FEVER 105",
    "FEA_FM4": "VROCK",
    "FEA_FM5": "VCPR",
    "FEA_FM6": "ESPANTOSO",
    "FEA_FM7": "EMOTION 98.3",
    "FEA_FM8": "WAVE 103",
    "FEA_MP3": "MP3-ПЛЕЕР",
    "FEA_NON": "РАДИО ВЫКЛ.",
}


def encode_utf16(text):
    return text.encode("utf-16-le")


def encode_russian(text):
    out = b""
    for ch in text:
        ch = CYR_AS_LATIN.get(ch, ch)
        slot = CYR_SLOTS.find(ch)
        if slot >= 0:
            code = 128 + slot
        else:
            assert ord(ch) < 128, "no glyph in fonts_r.txd for %r" % ch
            code = ord(ch)
        out += struct.pack("<H", code)
    return out


def parse(d):
    """-> (tables, main) where tables = [(name, off)], main = {key: text-bytes}."""
    assert d[:4] == b"TABL"
    tabl_size = struct.unpack("<I", d[4:8])[0]
    tables = []
    for i in range(tabl_size // 12):
        name, off = struct.unpack("<8sI", d[8 + i*12:20 + i*12])
        tables.append((name, off))
    out = {}
    for name, off in tables:
        # Non-MAIN tables repeat their 8-byte name before TKEY.
        base = off if d[off:off+4] == b"TKEY" else off + 8
        assert d[base:base+4] == b"TKEY", (name, hex(off))
        tkey_size = struct.unpack("<I", d[base+4:base+8])[0]
        dat = base + 8 + tkey_size
        assert d[dat:dat+4] == b"TDAT", name
        dat += 8
        tab = {}
        for i in range(tkey_size // 12):
            o = base + 8 + i*12
            doff, kname = struct.unpack("<I8s", d[o:o+12])
            p = dat + doff
            s = b""
            while d[p:p+2] != b"\0\0":
                s += d[p:p+2]
                p += 2
            tab[kname] = s
        out[name] = tab
    return tables, out


def inject(d, keys, encode, replace={}):
    tabl_size = struct.unpack("<I", d[4:8])[0]
    ntab = tabl_size // 12
    main_off = struct.unpack("<I", d[16:20])[0]
    assert d[8:16].rstrip(b"\0") == b"MAIN"
    assert d[main_off:main_off+4] == b"TKEY"

    tkey_size = struct.unpack("<I", d[main_off+4:main_off+8])[0]
    tkey = main_off + 8
    tdat = tkey + tkey_size
    assert d[tdat:tdat+4] == b"TDAT"
    tdat_size = struct.unpack("<I", d[tdat+4:tdat+8])[0]
    dat = tdat + 8

    entries = []
    for i in range(tkey_size // 12):
        doff, kname = struct.unpack("<I8s", d[tkey + i*12:tkey + i*12 + 12])
        entries.append([kname, doff])

    new_dat = b""
    added = 0
    for key in sorted(replace):
        kname = key.encode("ascii").ljust(8, b"\0")
        hit = [e for e in entries if e[0] == kname]
        if not hit:
            # A translated key this GXT does not carry yet: it is inserted below
            # through keys, which main() merged with the same text. Only a
            # replace of something that is supposed to be there already is an
            # error worth stopping for.
            assert key in keys, "replace key %r not in this GXT" % key
            continue
        # Already says what it should - leave the entry pointing where it does.
        # Without this a re-run appends the same string again every time, since
        # a replace never reuses the bytes it orphans.
        p = dat + hit[0][1]
        cur = b""
        while d[p:p+2] != b"\0\0":   # 2 bytes at a time: a str.index would
            cur += d[p:p+2]          # happily stop on a misaligned 00 00
            p += 2
        if cur == encode(replace[key]):
            continue
        hit[0][1] = tdat_size + len(new_dat)
        new_dat += encode(replace[key]) + b"\0\0"
    for key in sorted(keys):
        # 7 chars max: struct.pack("<I8s") would silently truncate a longer
        # key, and an exactly-8-char one goes in unterminated - the game's
        # strcmp lookup then reads past the field.
        assert len(key) <= 7, "GXT key %r is over 7 characters" % key
        kname = key.encode("ascii").ljust(8, b"\0")
        if any(e[0] == kname for e in entries):
            continue                        # already carries it, leave it alone
        entries.append([kname, tdat_size + len(new_dat)])
        new_dat += encode(keys[key]) + b"\0\0"
        added += 1
    entries.sort(key=lambda e: e[0])

    new_tkey = b"".join(struct.pack("<I8s", doff, kname) for kname, doff in entries)
    delta = added*12 + len(new_dat)

    out = bytearray()
    out += d[:8]
    # TABL entries, offsets past MAIN shifted by what MAIN grew.
    for i in range(ntab):
        name, off = struct.unpack("<8sI", d[8 + i*12:20 + i*12])
        if off > main_off:
            off += delta
        out += struct.pack("<8sI", name, off)
    out += d[8 + tabl_size:main_off]
    out += b"TKEY" + struct.pack("<I", len(new_tkey)) + new_tkey
    out += b"TDAT" + struct.pack("<I", tdat_size + len(new_dat))
    out += d[dat:dat + tdat_size] + new_dat
    out += d[dat + tdat_size:]
    return bytes(out)


def strip(d, drop):
    """Remove keys from MAIN, rebuilding TKEY and TDAT so nothing is orphaned.

    The mirror of inject(). Dropping the TKEY entries alone would be enough to
    make the game blind to a key, but it would leave its string sitting in TDAT
    for good, and a later reader diffing two GXTs would find bytes with no owner
    and no explanation. Offsets in TKEY are relative to the start of TDAT, so
    the whole block is rebuilt in entry order and every offset reassigned.
    """
    tabl_size = struct.unpack("<I", d[4:8])[0]
    ntab = tabl_size // 12
    main_off = struct.unpack("<I", d[16:20])[0]
    assert d[8:16].rstrip(b"\0") == b"MAIN"
    assert d[main_off:main_off+4] == b"TKEY"

    tkey_size = struct.unpack("<I", d[main_off+4:main_off+8])[0]
    tkey = main_off + 8
    tdat = tkey + tkey_size
    assert d[tdat:tdat+4] == b"TDAT"
    tdat_size = struct.unpack("<I", d[tdat+4:tdat+8])[0]
    dat = tdat + 8

    want = {k.encode("ascii").ljust(8, b"\0") for k in drop}
    kept = []
    for i in range(tkey_size // 12):
        doff, kname = struct.unpack("<I8s", d[tkey + i*12:tkey + i*12 + 12])
        if kname in want:
            continue
        p = dat + doff
        sbytes = b""
        while d[p:p+2] != b"\0\0":
            sbytes += d[p:p+2]
            p += 2
        kept.append([kname, sbytes])

    new_dat = b""
    entries = []
    for kname, sbytes in kept:
        entries.append((kname, len(new_dat)))
        new_dat += sbytes + b"\0\0"
    new_tkey = b"".join(struct.pack("<I8s", off, kname) for kname, off in entries)
    delta = (len(new_tkey) + len(new_dat)) - (tkey_size + tdat_size)

    out = bytearray()
    out += d[:8]
    for i in range(ntab):
        name, off = struct.unpack("<8sI", d[8 + i*12:20 + i*12])
        if off > main_off:
            off += delta
        out += struct.pack("<8sI", name, off)
    out += d[8 + tabl_size:main_off]
    out += b"TKEY" + struct.pack("<I", len(new_tkey)) + new_tkey
    out += b"TDAT" + struct.pack("<I", len(new_dat)) + new_dat
    out += d[dat + tdat_size:]
    return bytes(out)


def main():
    root = os.path.join(os.path.dirname(__file__), "..", "gamefiles", "TEXT")
    # LANG_TEXT merged INTO the key set as well as passed as replace: the first
    # covers a language that does not carry the key yet, the second covers one
    # that already has the English in it from an earlier run.
    jobs = [(l, dict(KEYS, **LANG_TEXT.get(l, {})), encode_utf16, LANG_TEXT.get(l, {}))
            for l in LANGS]
    jobs.append(("russian", RUS_KEYS, encode_russian, RUS_REPLACE))
    for lang, keys, encode, replace in jobs:
        path = os.path.join(root, lang + ".gxt")
        d = open(path, "rb").read()
        before_tables, before = parse(d)
        nd = inject(d, keys, encode, replace)
        after_tables, after = parse(nd)

        assert [t[0] for t in before_tables] == [t[0] for t in after_tables]
        replaced = {k.encode("ascii").ljust(8, b"\0") for k in replace}
        for name, tab in before.items():
            for k, s in tab.items():
                if name == b"MAIN\0\0\0\0" and k in replaced:
                    continue
                assert after[name].get(k) == s, (lang, name, k)
        for key, text in keys.items():
            # A key listed in both is a translated one: KEYS carries the English
            # fallback and replace carries this language's wording, so the
            # loop below is the one that gets to check it.
            if key in replace:
                continue
            kname = key.encode("ascii").ljust(8, b"\0")
            assert after[b"MAIN\0\0\0\0"][kname] == encode(text), (lang, key)
        for key, text in replace.items():
            kname = key.encode("ascii").ljust(8, b"\0")
            assert after[b"MAIN\0\0\0\0"][kname] == encode(text), (lang, key)

        open(path, "wb").write(nd)
        print("%s: %d keys present, %d -> %d bytes, %d old keys intact" %
              (lang, len(keys), len(d), len(nd),
               sum(len(t) for t in before.values())))
    return 0


if __name__ == "__main__":
    sys.exit(main())
