"""What the Vulkan port has to keep being true, checked without a hand on the keyboard.

    python3 tests/graphics_test.py            # every case
    python3 tests/graphics_test.py menu       # one
    python3 tests/graphics_test.py -j 3       # three at a time

Each case runs the game in its own sandbox (see re3run.py). RE3_BIN names the build under
test in the game folder; the backends compare against each other, so a case that needs both
launches both by name rather than trusting whatever ./re3 points at today.
"""
import os
import re
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import re3run

GAMEDIR = re3run.GAMEDIR
GL3 = os.environ.get("RE3_GL3_BIN", "re3-gl3")
VK = os.environ.get("RE3_VK_BIN", "re3-vk")

failures = []


def check(case, cond, detail):
    re3run.emit("  [%s] %s" % ("PASS" if cond else "FAIL", detail))
    if not cond:
        failures.append("%s: %s" % (case, detail))
    return cond


def run(binary, env, seconds=60, ini=None, tag=None):
    """One launch of a named build. Returns (log, [screenshots])."""
    with re3run.sandbox(binary=binary) as box:
        if ini:
            box.ini_set(**ini)
        log, rc = re3run.launch(box, env, seconds=seconds)
        shots = []
        for src in box.shots():
            dst = os.path.join(OUT, "%s-%s" % (tag or binary, os.path.basename(src)))
            os.replace(src, dst)	# the sandbox goes away with the context manager
            shots.append(dst)
    return log, shots


OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "out")


def stats(png, crop=None):
    """Mean and spread of a frame, in 0..255. A frame that drew nothing has a spread of
    zero, and so does one that drew a flat fill - which is what a blank menu looks like."""
    cmd = ["magick", png]
    if crop:
        cmd += ["-crop", crop, "+repage"]
    cmd += ["-colorspace", "gray", "-format",
            "%[fx:mean*255] %[fx:standard_deviation*255]", "info:"]
    out = subprocess.run(cmd, capture_output=True, text=True).stdout.split()
    return float(out[0]), float(out[1])


def rmse(a, b):
    out = subprocess.run(["magick", "compare", "-metric", "RMSE", a, b, "null:"],
                         capture_output=True, text=True).stderr
    try:
        return float(out.split("(")[1].split(")")[0]) * 100
    except Exception:
        return -1.0


MENU_ENV = {"RE3_SHOTS": "3", "RE3_SHOT_EVERY": "40", "RE3_SHOTS_MENU": "1",
            "RE3_WINSIZE": "1280x720"}


def case_menu():
    """The frontend, both backends, compared as pixels.

    This is the case the port needed and did not have: "does the menu text draw" had been
    ASSUMED on both, and on Vulkan it did not - every palettised texture came out blank
    because a raster lock refused to nest (librw 20497c6). A blank menu still has a
    background, so a mean-brightness check would have passed it; the two backends drawing
    the same 2D screen is the assertion that catches it.
    """
    _, a = run(GL3, MENU_ENV)
    _, b = run(VK, MENU_ENV)
    if not check("menu", a and b, "both backends shot the frontend (%d/%d)" % (len(a), len(b))):
        return
    d = rmse(a[-1], b[-1])
    check("menu", 0 <= d < 2.0, "frontend matches GL3 (RMSE %.3f%%)" % d)
    # ...and it is not two identical blanks: the text region has to carry contrast.
    mean, spread = stats(b[-1], "600x300+340+180")
    check("menu", spread > 8.0, "menu text has contrast (spread %.1f)" % spread)


def case_textures():
    """Every texture arrives on Vulkan exactly as it arrives on GL3.

    LIBRW_TRACECONV names each texture as it is read and sums the level it produced.
    The sum is compared BETWEEN BACKENDS, not against zero: a fifth of GTA III's
    textures are UI sprites whose top row - and in two cases whose whole level - is
    transparent, and an absolute test called those broken on both backends alike. What
    is a defect is one backend reading a texture the other one reads differently, which
    is what the palettised-texture bug was: 22 names blank on Vulkan and drawn on GL3.

    NOLOCK is not a finding either - a raster still in its native platform cannot be
    read here at all - as long as both backends say it about the same textures.
    """
    env = {"LIBRW_TRACECONV": "1", "RE3_WINSIZE": "1280x720",
           "RE3_SHOTS": "1", "RE3_SHOTS_MENU": "1"}
    sums = {}
    for name, binary in (("gl3", GL3), ("vk", VK)):
        log, _ = run(binary, env, seconds=50)
        rows = {}
        for line in log.splitlines():
            if not line.startswith("[tex]"):
                continue
            f = line.split()
            # The marker sits after the number, and NOIMAGE means the backend would
            # not decode this raster at all - GL3 refuses a compressed one, saying
            # so with ERR_INVRASTER. That is not a difference in the picture, and
            # comparing against it fails the case for a texture nobody can read:
            # siterocket and mainsc1 did exactly that.
            # By NAME, not by position: the trace grew an alpha sum after the colour
            # one, and reading "the last number" quietly turned this into a
            # comparison of ALPHA - which for a format that carries none is a
            # convention each backend invents differently. Two textures "differed by
            # 100%" whose colour sums were equal to the digit.
            tail = line.rstrip()
            if tail.endswith("NOIMAGE"):
                rows[f[1]] = "skip"		# one backend would not decode it at all
            else:
                rows[f[1]] = f[f.index("sum") + 1]
        sums[name] = rows
        check("textures", len(rows) > 50, "%s traced its textures (%d)" % (name, len(rows)))
    if not (sums["gl3"] and sums["vk"]):
        return
    shared = set(n for n in set(sums["gl3"]) & set(sums["vk"])
                 if sums["gl3"][n] != "skip" and sums["vk"][n] != "skip")
    skipped = len((set(sums["gl3"]) & set(sums["vk"])) - shared)
    if skipped:
        re3run.emit("      (%d skipped: one backend would not decode them)" % skipped)
    check("textures", len(shared) > 50, "both backends read the same textures (%d)" % len(shared))
    # A tolerance, because a small difference is not a defect here: a texture that
    # arrives compressed is decoded to an image by each backend's own path, and the two
    # decoders disagree in the last bits. Measured across GTA III's set, that noise is
    # under half a percent, while the bug this case exists for - a texture that does not
    # arrive at all - is a factor of several. One percent separates them with room.
    def off(name):
        a, b = float(sums["gl3"][name]), float(sums["vk"][name])
        if a == b:
            return 0.0
        return abs(a - b)/max(a, b, 1.0)*100.0
    differ = sorted((n for n in shared if off(n) > 1.0), key=off, reverse=True)
    for n in differ[:10]:
        re3run.emit("      %-24s gl3 %s   vk %s   %.1f%%"
                    % (n, sums["gl3"][n], sums["vk"][n], off(n)))
    noisy = [n for n in shared if 0 < off(n) <= 1.0]
    re3run.emit("      (%d more differ by under a percent)" % len(noisy))
    check("textures", not differ,
          "no texture differs between the backends (%d of %d)" % (len(differ), len(shared)))


def case_ingame():
    """Liberty City itself, on both backends.

    The menu case only ever exercises 2D. This one loads save slot 0 (RE3_AUTOLOAD - the
    menu cannot be driven any other way, since a fixture has no way to press a key) and
    photographs the world.

    It compares brightness and spread, NOT pixels: traffic and pedestrians are spawned
    from a clock that does not run the same twice, so two runs of the SAME backend do not
    match pixel for pixel either. What this catches is the gross kind - a black world,
    textures that did not arrive, a sky that is not there - which is exactly what a
    backend port gets wrong.
    """
    # A wide stride on purpose: the game reaches GS_PLAYING_GAME while the loading art
    # is still fading out, and a shot taken then is a photograph of the loading art.
    # Headless runs with vsync off, so hundreds of frames go by in those seconds.
    env = {"RE3_AUTOLOAD": "1", "RE3_WINSIZE": "1280x720",
           "RE3_SHOTS": "3", "RE3_SHOT_EVERY": "900"}
    stat = {}
    for name, binary in (("gl3", GL3), ("vk", VK)):
        _, shots = run(binary, env, seconds=140)
        if not check("ingame", len(shots) >= 1, "%s reached the game (%d shots)" % (name, len(shots))):
            return
        stat[name] = stats(shots[-1])
        check("ingame", stat[name][1] > 10.0,
              "%s drew a scene (mean %.1f spread %.1f)" % ((name,) + stat[name]))
    dm = abs(stat["gl3"][0] - stat["vk"][0])
    ds = abs(stat["gl3"][1] - stat["vk"][1])
    check("ingame", dm < 12.0, "brightness agrees (%.1f vs %.1f)" % (stat["gl3"][0], stat["vk"][0]))
    check("ingame", ds < 12.0, "contrast agrees (%.1f vs %.1f)" % (stat["gl3"][1], stat["vk"][1]))


def case_pipes():
    """The fork's own drawing - the four Neo pipelines and the leeds-like renderer -
    on both backends, in a scene that holds still.

    Everything this case turns on was OFF on the Vulkan build until it was ported,
    and the settings file the other cases inherit has all of it at zero: without
    this, "all checks passed" said nothing about any of it.

    Two things are asserted, and the first is why the second means anything. The
    deferred renderer must actually hold atomics back (RE3_NEWRENDER counts them) -
    at this site the difference between it on and off is 0.047%, which is exactly
    the noise between two runs of one build, so two frames that never went through
    it would agree beautifully. Then the backends are compared against that noise,
    measured in the same batch rather than taken from memory.
    """
    env = {"RE3_AUTOLOAD": "1", "RE3_WINSIZE": "1280x720", "RE3_TIME": "13:00",
           "RE3_WEATHER": "0", "RE3_STATIC": "1", "RE3_TELEPORT": "1009,-389",
           "RE3_SHOTS": "2", "RE3_SHOT_EVERY": "900", "RE3_NEWRENDER": "1"}
    ini = {"VehiclePipeline": "1", "NeoRimLight": "1", "NeoLightMaps": "1",
           "NeoRoadGloss": "1", "NewRenderer": "1"}
    held = {}
    shot = {}
    for name, binary in (("gl3", GL3), ("vk", VK), ("gl3b", GL3)):
        log, shots = run(binary if name != "gl3b" else GL3, env, seconds=150, ini=ini,
                         tag=name)
        held[name] = [l for l in log.splitlines() if "[NewRender]" in l]
        shot[name] = shots[-1] if shots else None
        if not check("pipes", shot[name], "%s drew a frame" % name):
            return
    for name in ("gl3", "vk"):
        check("pipes", held[name], "%s ran the deferred renderer (%d lines)"
              % (name, len(held[name])))
    noise = rmse(shot["gl3"], shot["gl3b"])
    backend = rmse(shot["gl3"], shot["vk"])
    check("pipes", 0 <= backend <= noise + 0.05,
          "backends agree within the noise (%.3f%% against %.3f%%)" % (backend, noise))


# Liberty City by district: the median object position of each map file, so every stop
# is inside the district it names. The streamer is what fills the renderer's tables, and
# it only churns when the player travels.
TOUR = ("164,-643,25;234,-181,16;327,-1238,25;42,-1290,26;1269,-230,24;"
        "911,-237,9;1269,-873,15;909,-763,15;-638,227,29;-1041,-213,33")
STOPS = 10                      # every stop on the list; the run quits when it has them
TOUR_EVERY = 12

# What a table says when it gives up. Not the bare word "full": the file manager prints
# "full path was ..." thousands of times a run.
COMPLAINTS = ("VUID", "registry full", "cache full", "table full", "buffer full",
              "out of custom shader slots", "not SHADER_READ_ONLY",
              "validation layer asked for but not installed",
              "the draw is dropped", "a raster with no image")
# RWERROR prints file:line rather than any fixed word, so where it comes from is the
# pattern - that catches every RWERROR in both of librw's backends. The old list here
# grepped for the string "RWERROR", which appears in no message the library ever prints.
RWERR = re.compile(r"src/(vulkan|gl)/\w+\.\w+:\d+:")

# Two of the tables are queues with a backstop rather than caches with a stand-in: full
# means "flush now" and both sit at the cap while a district loads, so a peak there is
# not a fault. What can go wrong with them is said in the log and counted by the stalls.
BACKSTOPPED = ("doomed", "staging")


def complaints(log):
    return [l.strip() for l in log.splitlines()
            if any(p in l for p in COMPLAINTS) or RWERR.search(l)]


def case_clean():
    """Nothing complained, no table reached its ceiling, and the run really did play.

    The bug class: a fixed table fills, hands out a stand-in - sampler zero, a white
    texture, a dropped draw - and says nothing. The uniform registry did it, then the
    environment descriptors, and each was found by a player rather than by a check.
    Every table reports its peak against its cap at shutdown now, and this reads that
    line; the validation layer is on for the neighbouring class, where a layout or a
    lifetime mistake is a message rather than a wrong pixel.

    Three things have to hold before an empty log means anything: the layer must say it
    loaded (asked for by an env variable, and a machine without it produces the same
    silence a clean run does), the run has to reach the game and tour the map, and the
    tables have to show that it did - a frontend fills four pipelines.
    """
    log, _ = run(VK, {"LIBRW_VK_VALIDATION": "1", "RE3_AUTOLOAD": "1",
                      "RE3_TIME": "13:00", "RE3_WEATHER": "0", "RE3_TOUR": TOUR,
                      "RE3_TOUR_EVERY": str(TOUR_EVERY), "RE3_TOUR_QUIT": "1"},
                  seconds=STOPS*TOUR_EVERY + 150,
                  ini={"VehiclePipeline": "1", "NeoRimLight": "1", "NeoLightMaps": "1",
                       "NeoRoadGloss": "1", "NewRenderer": "1", "MultiSampling": "2"})
    check("clean", "Vulkan: validation layer on" in log,
          "the validation layer was loaded (an empty log means nothing otherwise)")
    stops = len([l for l in log.splitlines() if l.startswith("[Tour] stop")])
    check("clean", stops >= STOPS, "the run toured the city (%d stops)" % stops)

    t = None
    for line in log.splitlines():
        if line.startswith("Vulkan: tables "):
            t = {}
            for field in line[len("Vulkan: tables "):].split():
                name, _sep, value = field.partition("=")
                t[name] = tuple(int(n) for n in re.findall(r"\d+", value))
    if check("clean", t is not None, "the game shut down and reported its tables"):
        check("clean", t.get("pipelines", (0,))[0] >= 20,
              "the pipeline table was exercised (%d, a frontend makes four)"
              % t.get("pipelines", (0,))[0])
        for name, pair in sorted(t.items()):
            if name in ("stalls", "stallsinframe") or name in BACKSTOPPED or len(pair) < 2:
                continue
            check("clean", pair[0] < pair[1],
                  "%s stayed under its cap (%d/%d)" % (name, pair[0], pair[1]))
        check("clean", t.get("stallsinframe", (0,))[0] == 0,
              "no table stalled the device mid-frame (%d)" % t.get("stallsinframe", (0,))[0])

    bad = complaints(log)
    for line in bad[:5]:
        re3run.emit("      " + line[:160])
    check("clean", not bad, "no complaint in the log (%d)" % len(bad))

    # The other backend's ceilings are its two shader registries. The uniform one
    # overflowed silently once and killed every im2d draw in the game; the block one
    # beside it answered -1 without a word until this week. Both print what they held.
    log, _ = run(GL3, {"RE3_AUTOLOAD": "1", "RE3_TIME": "13:00", "RE3_WEATHER": "0",
                       "RE3_TOUR": TOUR, "RE3_TOUR_EVERY": str(TOUR_EVERY),
                       "RE3_TOUR_QUIT": "1"},
                 seconds=STOPS*TOUR_EVERY + 150, tag="gl3clean")
    g = None
    for line in log.splitlines():
        if line.startswith("GL3: tables "):
            g = {}
            for field in line[len("GL3: tables "):].split():
                name, _sep, value = field.partition("=")
                g[name] = tuple(int(n) for n in re.findall(r"\d+", value))
    if check("clean", g is not None, "GL3 shut down and reported its registries"):
        for name, pair in sorted(g.items()):
            check("clean", pair[0] < pair[1],
                  "gl3 %s stayed under its cap (%d/%d)" % (name, pair[0], pair[1]))
    bad = complaints(log)
    for line in bad[:5]:
        re3run.emit("      " + line[:160])
    check("clean", not bad, "no complaint in the GL3 log (%d)" % len(bad))


CASES = {
    "menu": case_menu,
    "pipes": case_pipes,
    "ingame": case_ingame,
    "textures": case_textures,
    "clean": case_clean,
}


def main():
    os.makedirs(OUT, exist_ok=True)
    for name in (GL3, VK):
        if not os.path.exists(os.path.join(GAMEDIR, name)):
            raise SystemExit("no %s in %s - build and copy it there first" % (name, GAMEDIR))
    args = sys.argv[1:]
    jobs = int(os.environ.get("RE3_TEST_JOBS", "1"))
    if "-j" in args:
        i = args.index("-j")
        jobs = int(args[i + 1])
        del args[i:i + 2]
    wanted = args or list(CASES)
    for name in wanted:
        if name not in CASES:
            raise SystemExit("unknown case %r, have: %s" % (name, ", ".join(CASES)))
    re3run.run_cases(wanted, CASES, jobs)
    print()
    if failures:
        print("FAILED %d:" % len(failures))
        for f in failures:
            print("  " + f)
        return 1
    print("all graphics checks passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
