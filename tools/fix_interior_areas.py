#!/usr/bin/env python3
"""Retag the map instances Vice City put in the wrong area, in YOUR data files.

The third column of an IPL `inst` line is the area the instance belongs to, and
CEntity::m_area is compared against CGame::currArea by IsAreaVisible():

    area == CGame::currArea || area == AREA_EVERYWHERE

214 instances across eight IPLs carry the wrong one on PC. Most of them (144)
should be AREA_EVERYWHERE (13) and sit at AREA_MAIN_MAP (0) instead, so the city
outside vanishes the moment you step into an interior; the rest belong to the
Ocean View (AREA_HOTEL), the Malibu (AREA_MALIBU_CLUB), the police station and
the strip club, and are simply not drawn while you are standing in them - the
missing props people notice in the Malibu, the Ocean View and Pole Position.

WHY THIS IS A SCRIPT AND NOT A FIX IN THE ENGINE
------------------------------------------------
The selection is per instance and does not compress. It is not "every instance of
these models" (that over-applies 3-4x: 32 of 155 in littleha, 103 of 348 in
oceandN), and it is not "every instance of these models with this area" either -
the changed ones are the ones that stand inside the interior, which the data does
not say anywhere. So the correction IS a list of 214 map instances, and a
decompilation has no business carrying a copy of Rockstar's map. It lives where
it belongs: in your data files, applied from SilentPatch's own diffs.

The diffs come from SilentPatch (MIT, github.com/CookiePLMonster/SilentPatch),
under SilentPatchVC/Files/data/maps. Clone it and point --silentpatch at the
checkout.

    python3 tools/fix_interior_areas.py --silentpatch ~/src/SilentPatch --dry-run
    python3 tools/fix_interior_areas.py --silentpatch ~/src/SilentPatch --game ~/ViceCity

Matching is by line CONTENT, not by line number, so the script is idempotent (a
second run reports "already applied" rather than corrupting anything) and it does
not care about line endings or a reordered file. Each file it touches gets a
`.bak` beside it the first time, and it refuses to write anything unless every
line of that file's diff was located.
"""

import argparse
import os
import shutil
import sys


def parse_diff(path):
    """(old line, new area) out of a plain `diff` (not unified) file.

    Only `NcM` hunks are read, and only the AREA column is taken from them. Their
    diffs are against a re-exported IPL and carry two kinds of noise we do not
    want in your data: coordinates rounded down to six digits (212.3721313 ->
    212.372), scales and exponents reformatted (0.9999998808 -> 1,
    4.371138829e-008 -> e-08), and in one case a fan's rotation quaternion flipped.
    None of that is the fix. The `NdM` hunks only drop the empty cull/pick/path
    sections at the end of a file, which is cosmetic, so they are skipped too.

    Anything that changes a field OTHER than the area is reported rather than
    quietly ignored - see --show-skipped.
    """
    pairs, skipped = [], []
    olds, news = [], []

    def flush():
        for a, b in zip(olds, news):
            ca = [f.strip() for f in a.split(",")]
            cb = [f.strip() for f in b.split(",")]
            if len(ca) < 3 or len(cb) < 3:
                continue
            differ = [i for i in range(min(len(ca), len(cb))) if ca[i] != cb[i]]
            if 2 in differ:
                pairs.append((a, cb[2]))
            other = [i for i in differ if i != 2]
            if other:
                skipped.append((a, other))
        del olds[:], news[:]

    kind = None
    for line in open(path, encoding="latin-1"):
        if line[:1].isdigit():
            flush()
            kind = "c" if "c" in line else ("d" if "d" in line else "a")
        elif kind == "c" and line.startswith("< "):
            olds.append(line[2:].strip())
        elif kind == "c" and line.startswith("> "):
            news.append(line[2:].strip())
    flush()
    return pairs, skipped


def norm(s):
    """Compare on the fields, not the whitespace: the IPLs are hand-spaced."""
    return ",".join(f.strip() for f in s.split(","))


def find_game_file(gamedir, reldir, name):
    """The diffs say `hotel.IPL`, a given install may say `hotel.ipl`."""
    d = os.path.join(gamedir, "data", "maps", reldir)
    if not os.path.isdir(d):
        return None
    for cand in os.listdir(d):
        if cand.lower() == name.lower():
            return os.path.join(d, cand)
    return None


def retag(line, area):
    """That line with its area column replaced, everything else byte for byte."""
    fields = line.split(",")
    lead = len(fields[2]) - len(fields[2].lstrip())
    fields[2] = fields[2][:lead] + area
    return ",".join(fields)


def apply_to_file(target, pairs, dry_run):
    # newline="" or Python's universal-newline translation turns the file's CRLF into
    # LF on the way in and every untouched line gets rewritten. The IPLs ship CRLF.
    lines = open(target, encoding="latin-1", newline="").read().splitlines(True)
    index = {}
    for i, l in enumerate(lines):
        index.setdefault(norm(l.strip()), []).append(i)

    hits, already = [], 0
    for oldline, area in pairs:
        newline = retag(oldline, area)
        if index.get(norm(oldline)):
            hits.append((index[norm(oldline)].pop(0), area))
        elif index.get(norm(newline)):
            already += 1
        else:
            return None, "line not found: %s" % oldline[:60]

    if already == len(pairs):
        return 0, "already applied"
    if hits and already:
        return None, "half applied (%d of %d) - restore the .bak first" % (already, len(pairs))

    if not dry_run:
        # A game folder copied off the disc is often still read-only. Say so instead of
        # unwinding a traceback, and do not quietly chmod somebody's data.
        if not os.access(target, os.W_OK):
            return None, "read-only: chmod u+w %s" % target
        if not os.path.exists(target + ".bak"):
            shutil.copy2(target, target + ".bak")
        for i, area in hits:
            eol = "\r\n" if lines[i].endswith("\r\n") else "\n"
            lines[i] = retag(lines[i].rstrip("\r\n"), area) + eol
        open(target, "w", encoding="latin-1", newline="").write("".join(lines))
    return len(hits), None


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--silentpatch", required=True,
                    help="a SilentPatch checkout, or its SilentPatchVC/Files/data/maps directory")
    ap.add_argument("--game", default=os.path.expanduser("~/Projects/ViceCity"),
                    help="the game directory (the one with data/ in it)")
    ap.add_argument("--dry-run", action="store_true", help="report, change nothing")
    ap.add_argument("--show-skipped", action="store_true",
                    help="list the diff lines that change more than the area")
    args = ap.parse_args()

    maps = args.silentpatch
    if not os.path.basename(maps) == "maps":
        maps = os.path.join(maps, "SilentPatchVC", "Files", "data", "maps")
    if not os.path.isdir(maps):
        raise SystemExit("no diffs under %s" % maps)

    total, failed, skips = 0, 0, {}
    for reldir in sorted(os.listdir(maps)):
        sub = os.path.join(maps, reldir)
        if not os.path.isdir(sub):
            continue
        for diff in sorted(os.listdir(sub)):
            if not diff.endswith(".diff"):
                continue
            name = diff[:-len(".diff")]
            pairs, skipped = parse_diff(os.path.join(sub, diff))
            skips[name] = skipped
            target = find_game_file(args.game, reldir, name)
            if target is None:
                print("%-24s SKIP  no %s in the game's data/maps/%s" % (name, name, reldir))
                failed += 1
                continue
            n, err = apply_to_file(target, pairs, args.dry_run)
            if err and n is None:
                print("%-24s FAIL  %s" % (name, err))
                failed += 1
            elif n == 0:
                print("%-24s ok    %s" % (name, err))
            else:
                print("%-24s %s %d of %d instances retagged"
                      % (name, "would fix" if args.dry_run else "FIXED   ", n, len(pairs)))
                total += n

    nskip = sum(len(v) for v in skips.values())
    if nskip:
        print("\n%d line(s) in the diffs change something other than the area and were"
              " left alone (re-export noise, see parse_diff)%s"
              % (nskip, ":" if args.show_skipped else " - pass --show-skipped to list them"))
        if args.show_skipped:
            for name in sorted(skips):
                for line, fields in skips[name]:
                    print("  %-14s fields %s: %s" % (name, fields, line[:70]))
    print("\n%d instances %s, %d file(s) failed"
          % (total, "would be retagged" if args.dry_run else "retagged", failed))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
