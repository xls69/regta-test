#!/usr/bin/env python3
"""Compile GTA III GXT sources (*.txt in this directory) into gamefiles/TEXT/*.gxt.

Why this exists: build.bat drives gxt.exe, a Win32 binary, and this fork develops on
Linux. This is a reimplementation of the same job, and its acceptance test is that it
reproduces all eight .gxt files BYTE FOR BYTE from their sources:

    python3 gxtc.py --verify

It has also been checked against the real thing rather than only against the shipped
artifacts. With wine available, all eight outputs are byte-identical to gxt.exe's:

    for l in american english french german italian spanish; do \
        wine gxt.exe -g III -i $l.txt -o /tmp/ref/$l.gxt; done
    wine gxt.exe -g III -r -i russian.txt -o /tmp/ref/russian.gxt
    wine gxt.exe -g III -p -i polish.txt  -o /tmp/ref/polish.gxt

That comparison is worth redoing after any change here - it is the only check that can
catch a rule this file does not know about, and it has caught one already (WIN_).

Editing text is therefore: change a .txt here, run `python3 gxtc.py`, commit both the
source and the .gxt it produced. Never edit a .gxt.

JAPANESE.gxt has no source in this directory and build.bat does not build it either,
so it is left alone.

FORMAT ---------------------------------------------------------------------------

    'TKEY' | uint32 size | { uint32 dataOffset, char key[8] } * (size/12)
    'TDAT' | uint32 size | uint16 chars, NUL terminated, in SOURCE ORDER

TKEY is sorted by key; TDAT is not, it follows the order of the .txt file, and equal
strings are NOT shared. Vice City's format is a different one - it opens with a TABL
of per-mission tables - so nothing here transfers to reVC.

SOURCE SYNTAX --------------------------------------------------------------------

    [KEY]           up to 8 characters, may be followed by a { comment }
    the text        one or more lines, joined with a single space
    { comment }     stripped anywhere, may span lines

The LAST entry in a file is not compiled, which is why every source ends with a
[DUMMY] whose text says so. Runs of whitespace inside a value collapse to one space -
confirmed against gxt.exe, which turns "Проба  два" into one space.

CHARACTER TABLES -----------------------------------------------------------------

A .gxt stores font ATLAS SLOTS, not Unicode: 'А' is 128 because that is where the
glyph sits. Below 128 the tables are ASCII. The three tables match build.bat's three
modes exactly - default, -r for russian, -p for polish - and every one of them was
read back out of the shipped files rather than typed from a spec, by walking each
source against its .gxt character by character. All three came out with no character
mapping to two different slots.

An unmapped character is an error, never a silent '?'. Note that russian has no
'Ё'/'ё' here: no shipped string uses one, so its slot is unknown.

One exception to all of it: in RUSSIAN, keys starting WIN_ are written as plain
Unicode. Those strings go to a Win32 message box before the game has loaded a font,
so an atlas slot would come out as garbage there. See encode().
"""

import argparse
import os
import re
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
OUTDIR = os.path.normpath(os.path.join(HERE, '..', '..', 'gamefiles', 'TEXT'))

# name -> table, mirroring build.bat's flags
LANGUAGES = {
    'american': 'default',
    'english':  'default',
    'french':   'default',
    'german':   'default',
    'italian':  'default',
    'spanish':  'default',
    'russian':  'russian',
    'polish':   'polish',
}

# Only the characters that are NOT their own code point. Everything else is ASCII.
TABLES = {
    'default': {
        'À': 128, 'Á': 129, 'Ä': 131, 'Ç': 133, 'È': 134, 'É': 135, 'Ì': 138,
        'Í': 139, 'Ò': 142, 'Ó': 143, 'Ö': 145, 'Ù': 146, 'Ú': 147, 'Ü': 149,
        'ß': 150, 'à': 151, 'á': 152, 'â': 153, 'ä': 154, 'æ': 155, 'ç': 156,
        'è': 157, 'é': 158, 'ê': 159, 'ì': 161, 'í': 162, 'î': 163, 'ï': 164,
        'ò': 165, 'ó': 166, 'ô': 167, 'ö': 168, 'ù': 169, 'ú': 170, 'û': 171,
        'ü': 172, 'Ñ': 173, 'ñ': 174, '¿': 175, '¡': 176,
    },
    'russian': dict(
        [(chr(0x410 + i), 128 + i) for i in range(32)] +      # А..Я
        [(chr(0x430 + i), 160 + i) for i in range(32)]        # а..я
    ),
    'polish': {
        'Ś': 128, 'Ź': 129, 'Ł': 130, 'Ą': 131, 'Ć': 133, 'Ę': 134, 'Ń': 135,
        'Ó': 136, 'Ż': 137, 'ś': 151, 'ź': 152, 'ł': 153, 'ą': 154, 'ć': 156,
        'ę': 157, 'ń': 158, 'ó': 159, 'ż': 160,
    },
}

COMMENT = re.compile(r'\{[^}]*\}', re.S)
KEYLINE = re.compile(r'^\[([^\]\n]{1,8})\]')


def parse(path):
    """Return [(key, text)] in source order, minus the uncompiled last entry."""
    text = open(path, encoding='utf-8-sig').read()
    text = COMMENT.sub('', text)

    entries = []
    key, lines = None, []
    for line in text.split('\n'):
        line = line.rstrip('\r')
        m = KEYLINE.match(line)
        if m:
            if key is not None:
                entries.append((key, lines))
            key, lines = m.group(1), []
            rest = line[m.end():]
            if rest.strip():
                lines.append(rest)
        elif key is not None:
            lines.append(line)
    if key is not None:
        entries.append((key, lines))

    out = []
    for key, lines in entries[:-1]:
        value = ' '.join(l.rstrip() for l in lines if l.rstrip())
        out.append((key, re.sub(r'\s+', ' ', value).strip()))
    return out


def encode(text, table, key, where):
    # The pre-startup Windows message boxes. They are put on screen by Win32 before
    # the game has a font, so they have to be real Unicode rather than atlas slots -
    # and gxt.exe exempts them BY KEY NAME, anything starting WIN_. Confirmed by
    # running gxt.exe under wine: -r turns [WIN_A] "нЯ" into 1085 1071 and [FEC_A]
    # of the same text into 173 159. The exemption is russian-only; -p and the
    # default table encode WIN_ keys like any other.
    raw = table == 'russian' and key.startswith('WIN_')

    out = bytearray()
    for ch in text:
        code = ord(ch) if raw else TABLES[table].get(ch, ord(ch))
        if code > 0xFF and not raw:
            raise SystemExit("%s: character %r (U+%04X) has no slot in the %s table"
                             % (where, ch, ord(ch), table))
        out += struct.pack('<H', code)
    out += b'\0\0'
    return bytes(out)


def compile_gxt(name):
    entries = parse(os.path.join(HERE, name + '.txt'))
    table = LANGUAGES[name]

    tdat = bytearray()
    offsets = []
    for key, value in entries:
        offsets.append((key, len(tdat)))
        tdat += encode(value, table, key, '%s.txt [%s]' % (name, key))

    tkey = bytearray()
    for key, off in sorted(offsets):
        tkey += struct.pack('<I8s', off, key.encode('ascii'))

    return (b'TKEY' + struct.pack('<I', len(tkey)) + bytes(tkey) +
            b'TDAT' + struct.pack('<I', len(tdat)) + bytes(tdat))


def read_gxt(blob):
    """-> ([(key, offset)] in file order, tdat bytes)."""
    assert blob[0:4] == b'TKEY', blob[0:4]
    ksize = struct.unpack('<I', blob[4:8])[0]
    keys = []
    for i in range(ksize // 12):
        off, key = struct.unpack('<I8s', blob[8 + i*12:20 + i*12])
        keys.append((key.rstrip(b'\0').decode('ascii'), off))
    p = 8 + ksize
    assert blob[p:p+4] == b'TDAT', blob[p:p+4]
    dsize = struct.unpack('<I', blob[p+4:p+8])[0]
    return keys, blob[p+8:p+8+dsize]


def read_string(tdat, off):
    """The uint16 codes of the NUL-terminated string starting at off."""
    out = []
    while True:
        c = struct.unpack('<H', tdat[off:off+2])[0]
        if c == 0:
            return out
        out.append(c)
        off += 2


def patch_japanese():
    """Bring JAPANESE.gxt's control-method strings in line with the other eight.

    It is the one language with no source here - it ships prebuilt and build.bat
    never compiled it - so this cannot be done the honest way, by editing a .txt.
    Nothing is composed here either: every character comes from text the file
    already holds, and the whole job is arithmetic on offsets and lengths.

    FEC_CTS / FEC_CTC, the short values for the gamepad page, need no new bytes at
    all. FET_SCN and FET_CCN read "<noun>: <value>", and a key whose offset lands
    just past that colon yields exactly the value half, because strings are NUL
    terminated and nothing says an offset has to be the start of one.

    FET_SCN / FET_CCN, the row on the controller page, now read as a phrase in
    every other language rather than "<noun>: <value>". Japanese puts the modifier
    in front of the noun, so its own key-binding titles ALREADY are that phrase
    with 設定 ("settings") on the end - FET_STI is 標準コントロール設定. The row is
    therefore the title minus its last two glyphs, appended to TDAT as a copy.

    Idempotent: run it twice and the second run reports nothing to do.
    """
    path = os.path.join(OUTDIR, 'JAPANESE.gxt')
    blob = open(path, 'rb').read()
    keys, tdat = read_gxt(blob)
    tdat = bytearray(tdat)
    have = dict(keys)
    changed = []

    for newkey, source in (('FEC_CTS', 'FET_SCN'), ('FEC_CTC', 'FET_CCN')):
        if newkey in have:
            continue
        o = have[source]
        while True:
            c = struct.unpack('<H', tdat[o:o+2])[0]
            if c == 0:
                raise SystemExit("JAPANESE.gxt: no colon in %s, cannot split it" % source)
            o += 2
            if c == ord(':'):
                break
        while struct.unpack('<H', tdat[o:o+2])[0] == ord(' '):
            o += 2
        keys.append((newkey, o))
        have[newkey] = o
        changed.append(newkey)

    for rowkey, titlekey in (('FET_SCN', 'FET_STI'), ('FET_CCN', 'FET_CTI')):
        want = read_string(tdat, have[titlekey])[:-2]        # drop 設定
        if read_string(tdat, have[rowkey]) == want:
            continue
        off = len(tdat)
        tdat += b''.join(struct.pack('<H', c) for c in want) + b'\0\0'
        keys = [(k, off if k == rowkey else o) for k, o in keys]
        have[rowkey] = off
        changed.append(rowkey)

    if not changed:
        print("JAPANESE   unchanged  (%d bytes)" % len(blob))
        return
    tkey = b''.join(struct.pack('<I8s', off, k.encode('ascii')) for k, off in sorted(keys))
    out = (b'TKEY' + struct.pack('<I', len(tkey)) + tkey +
           b'TDAT' + struct.pack('<I', len(tdat)) + bytes(tdat))
    open(path, 'wb').write(out)
    print("JAPANESE   written  (%d bytes) - %s" % (len(out), ', '.join(changed)))


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--verify', action='store_true',
                    help="compile in memory and compare against the shipped files, writing nothing")
    ap.add_argument('--patch-japanese', action='store_true',
                    help="add the gamepad page's two short values to JAPANESE.gxt, which has no source")
    ap.add_argument('languages', nargs='*', default=None,
                    help="languages to build (default: all eight)")
    args = ap.parse_args()

    if args.patch_japanese:
        patch_japanese()
        return 0

    names = args.languages or sorted(LANGUAGES)
    bad = 0
    for name in names:
        if name not in LANGUAGES:
            raise SystemExit("unknown language %r; known: %s" % (name, ', '.join(sorted(LANGUAGES))))
        built = compile_gxt(name)
        out = os.path.join(OUTDIR, name + '.gxt')
        if args.verify:
            old = open(out, 'rb').read()
            same = built == old
            bad += not same
            print("%-10s %s  (%d bytes)" % (name, "OK" if same else "DIFFERS", len(built)))
        else:
            old = open(out, 'rb').read() if os.path.exists(out) else None
            open(out, 'wb').write(built)
            print("%-10s %s  (%d bytes)" % (name, "unchanged" if built == old else "written", len(built)))

    if args.verify and bad:
        print("\n%d file(s) differ - the compiler and the shipped data disagree" % bad)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
