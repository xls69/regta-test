#!/usr/bin/env python3
"""Every fixed table in the renderer, watched from the outside.

The bug this exists for has bitten three times in one week, and never looked the same
twice: a table with a fixed size fills up, hands out a stand-in - sampler zero, a white
texture, a dropped draw - and says nothing at all. The chrome went white, the menu text
vanished, every im2d draw died. Each time the symptom landed nowhere near the table, and
each time it was the user who found it rather than a check.

So the tables report themselves now (librw prints one line at shutdown, peak against
cap for each) and this suite reads that line. Two assertions, because either one alone
measures nothing:

  * the log carries no complaint - and the run must PROVE the validation layer was
    actually loaded, or an empty log is just an empty log;
  * every table peaked BELOW its cap. A table sitting AT the cap has been handing out
    stand-ins for some part of the run whether it said so or not, and the run after it
    will be worse.

Plus a floor under the run itself: it has to have left the menu and driven the tour, or
it exercised nothing. A frontend measures four pipelines and six textures.

    python3 tests/ceiling_test.py                # both backends
    python3 tests/ceiling_test.py vulkan         # one
    REVC_VK_BIN=reVC-verc-vk python3 tests/ceiling_test.py

Budget three minutes a launch: the tour is what fills the tables, and it needs the
streamer to churn through districts to do it.
"""

import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import revcrun

GAMEDIR = revcrun.GAMEDIR
GL3 = os.environ.get("REVC_GL3_BIN", "reVC")
VK = os.environ.get("REVC_VK_BIN", "reVC-vkpm")

# Every district of the map, so the streamer churns; the stops are the median object
# position of each map file, which puts every one of them inside the district it names.
TOUR = ("25,-961,11.5;465,-475,11.9;428,424,11.6;-35,-1354,10.3;"
        "-1021,-576,11.3;-698,1267,11.4;250,-1259,11.4;468,983,15.8;"
        "228,-348,11.6;-1235,-1053,15.7;-1026,-130,10.7;-448,-394,10.7;"
        "-752,-1306,15.2;-682,743,10.2;-24,1008,13.9;414,1123,19.8;"
        "-931,187,11.2;-1587,-555,15.9;80,255,13.1;-378,-574,15.0")

# Everything the fork can draw, on. A table is only filled by the pipelines that run,
# and the settings file ships with most of these at zero - a run under it would report
# healthy tables for code that never executed.
INI = {"VehiclePipeline": "1", "NeoRimLight": "1", "NeoLightMaps": "1",
       "NeoRoadGloss": "1", "NewRenderer": "1", "ColourFilter": "2",
       "PS2AlphaTest": "1", "MultiSampling": "2",
       "Width": "1280", "Height": "1024", "Windowed": "1"}

# Two of the tables are queues with a backstop rather than caches with a stand-in: full
# means "flush now", not "hand out something wrong", and both legitimately sit at the cap
# while a district loads. Reaching the ceiling is their normal working state, so asserting
# peak < cap on them would fail every healthy run and teach everyone to ignore the suite.
# What can go wrong with them is said in the log instead ("staging table full", which is a
# real loss) and counted by the stall counters below.
BACKSTOPPED = ("doomed", "staging")

STOPS = 8                       # tour stops a run has to reach
TOUR_EVERY = 12                 # seconds per stop
FRAMES = 30*(STOPS + 1)*TOUR_EVERY   # the game is locked to 30 fps
LAUNCH_SECONDS = int(os.environ.get("REVC_TEST_TIMEOUT", "300"))

# What a table says when it gives up. Not the bare word "full": the game's own file
# manager prints "full path was ..." thousands of times a run, which would make this
# grep fail on a healthy log and teach everyone to ignore it.
COMPLAINTS = ("VUID", "registry full", "cache full", "table full", "buffer full",
              "out of custom shader slots", "not SHADER_READ_ONLY",
              "validation layer asked for but not installed",
              "the draw is dropped", "a raster with no image")
# RWERROR prints file:line rather than any fixed word, so the renderer's own errors are
# caught by where they come from instead - that is every RWERROR in librw's two backends.
RWERR = re.compile(r"src/(vulkan|gl)/\w+\.\w+:\d+:")

failures = []


def check(case, cond, detail):
    revcrun.emit("  [%s] %s" % ("PASS" if cond else "FAIL", detail))
    if not cond:
        failures.append("%s: %s" % (case, detail))
    return cond


def drive(binary, extra=None):
    """One launch that autoloads, tours the map and then quits through the game's own
    shutdown - the table line is printed there, so a run killed by the timeout reports
    nothing at all."""
    with revcrun.sandbox(binary=binary) as box:
        box.ini_set(**INI)
        env = {"REVC_AUTOLOAD": "1", "REVC_NO_POLICE": "1", "REVC_TIME": "13",
               "REVC_WEATHER": "0", "REVC_TOUR": TOUR,
               "REVC_TOUR_EVERY": str(TOUR_EVERY), "REVC_QUIT_AFTER": str(FRAMES)}
        env.update(extra or {})
        log, rc = revcrun.launch(box, env, seconds=LAUNCH_SECONDS)
    return log, rc


def complaints(log):
    out = []
    for line in log.splitlines():
        if any(p in line for p in COMPLAINTS) or RWERR.search(line):
            out.append(line.strip())
    return out


def tables(log, prefix="Vulkan: tables "):
    """The shutdown line, as {name: (peak, cap)}. Absent means the run did not shut
    down cleanly, which is itself a failure - not a reason to skip the assertion."""
    for line in log.splitlines():
        if line.startswith(prefix):
            out = {}
            for field in line[len(prefix):].split():
                name, _, value = field.partition("=")
                nums = re.findall(r"\d+", value)
                out[name] = tuple(int(n) for n in nums)
            return out
    return None


def peak(t, name):
    """What a table reached, 0 if the line did not carry it at all. A missing name is
    what the assertions below exist to catch, so it has to reach the check rather than
    take the suite down through the format string next to it."""
    return t.get(name, (0,))[0]


def under_cap(case, t, skip=()):
    for name, pair in sorted(t.items()):
        if name in skip or name in BACKSTOPPED or len(pair) < 2:
            continue
        check(case, pair[0] < pair[1],
              "%s stayed under its cap (%d/%d)" % (name, pair[0], pair[1]))


def toured(log):
    return len([l for l in log.splitlines() if l.startswith("[Tour] stop")])


def case_vulkan():
    """Nothing complained, nothing reached its ceiling, and the run really did play."""
    log, rc = drive(VK, {"LIBRW_VK_VALIDATION": "1"})
    check("vulkan", "Vulkan: validation layer on" in log,
          "the validation layer was loaded (an empty log means nothing otherwise)")
    stops = toured(log)
    check("vulkan", stops >= STOPS, "the run toured the map (%d stops)" % stops)

    t = tables(log)
    if not check("vulkan", t is not None, "the game shut down and reported its tables"):
        return
    check("vulkan", peak(t, "pipelines") >= 20,
          "the pipeline table was exercised (%d, a frontend makes four)"
          % peak(t, "pipelines"))
    check("vulkan", peak(t, "texsets") >= 200,
          "the texture table was exercised (%d sets)" % peak(t, "texsets"))
    under_cap("vulkan", t, skip=("stalls", "stallsinframe"))
    # The doomed table fills legitimately while a district loads, where nothing is being
    # presented and its backstop costs nobody anything. The same stall inside a frame is
    # a hitch the player sees, so only that half is asserted on.
    inframe = peak(t, "stallsinframe")
    check("vulkan", inframe == 0, "no table stalled the device mid-frame (%d)" % inframe)

    bad = complaints(log)
    for line in bad[:5]:
        revcrun.emit("      " + line[:160])
    check("vulkan", not bad, "no complaint in the log (%d)" % len(bad))


def case_gl3():
    """The same drive on the other backend, whose ceilings are its two shader registries.
    The uniform one overflowed silently for a whole session once and killed every im2d
    draw in the game; it says so now, and prints how close it came at shutdown, which is
    what this reads. The block registry next to it answered -1 in silence until today."""
    log, rc = drive(GL3)
    stops = toured(log)
    check("gl3", stops >= STOPS, "the run toured the map (%d stops)" % stops)
    t = tables(log, "GL3: tables ")
    if check("gl3", t is not None, "the game shut down and reported its registries"):
        under_cap("gl3", t)
    bad = complaints(log)
    for line in bad[:5]:
        revcrun.emit("      " + line[:160])
    check("gl3", not bad, "no complaint in the log (%d)" % len(bad))


CASES = {"vulkan": case_vulkan, "gl3": case_gl3}


def main():
    args = sys.argv[1:]
    jobs = 1
    if "-j" in args:
        i = args.index("-j")
        jobs = int(args[i + 1])
        del args[i:i + 2]
    wanted = args or list(CASES)
    for name in wanted:
        if name not in CASES:
            raise SystemExit("unknown case %r, have: %s" % (name, ", ".join(CASES)))
    for name in wanted:
        binary = VK if name == "vulkan" else GL3
        if not os.path.exists(os.path.join(GAMEDIR, binary)):
            raise SystemExit("no %s in %s - build it and link it there first"
                             % (binary, GAMEDIR))
    failures.extend(revcrun.run_cases(wanted, CASES, jobs))
    print()
    if failures:
        print("FAILED %d:" % len(failures))
        for f in failures:
            print("  " + f)
        return 1
    print("all ceiling checks passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
