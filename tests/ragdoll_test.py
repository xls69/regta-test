#!/usr/bin/env python3
"""Regression tests for the Jolt ragdolls (RAGDOLL_JOLT).

Drive the real game through its env harness and
assert on what the SOLVER reports back — [RagReport] positions, not what the
frame looks like. Every number asserted here was first measured on a healthy
build (2026-07-28); the ranges are that baseline plus slack, recorded in
RAGDOLL.md's Testing section.

    python3 tests/ragdoll_test.py                 # everything (~15 launches)
    python3 tests/ragdoll_test.py rest water      # named cases only
    REVC_GAMEDIR=/path/to/ViceCity python3 tests/ragdoll_test.py

Two rules inherited from the harness's own history:
- assert on the LAST sample per corpse, never the first (mid-flight numbers
  read as bugs);
- a case must prove the ragdolls actually SPAWNED before trusting any
  summary — an off-screen ped dies by animation and reports nothing.
"""

import os
import re
import sys
import threading

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import revcrun

GAMEDIR = os.environ.get("REVC_GAMEDIR", os.path.expanduser("~/Projects/ViceCity"))
EXE = os.path.join(GAMEDIR, "reVC")
BASE_SECONDS = int(os.environ.get("REVC_TEST_TIMEOUT", "70"))

failures = []
_lock = threading.Lock()


def run(env_extra, seconds=None):
    """One launch, in its own SANDBOX. Returns (log text, exit code). 124 = survived to the
    timeout, which is the healthy outcome — the game never quits on its own, so anything else
    is a crash.

    The sandbox is what lets cases run in parallel (-j): everything the game writes is
    relative to its working directory, so without one two launches share an ini and overwrite
    each other's screenshots. It also retired the `pkill -9 -x reVC` this used to run between
    cases, which killed every instance on the machine including anyone else's.

    The caller's display env is INHERITED: this box runs a Wayland
    session and the game runs natively on it. Forcing the X11 shape of the environment
    (WAYLAND_DISPLAY unset, a private XDG_RUNTIME_DIR) makes glfwInit fail — and the game
    then exits 0, which reads as a clean run with no ragdolls rather than as a failure.
        env WAYLAND_DISPLAY=wayland-0 XDG_RUNTIME_DIR=/run/user/1000 python3 tests/ragdoll_test.py
    """
    want = seconds or BASE_SECONDS
    with revcrun.sandbox() as box:
        log, rc = revcrun.launch(box, env_extra, seconds=want * 2 + 30,
                                 defaults={"REVC_AUTOLOAD": "1", "REVC_NO_POLICE": "1",
                                           "REVC_RAGREPORT": "1", "REVC_RAGDOLL_TRACE": "1",
                                           # The game thinks it is running at 30 fps; it just
                                           # does not know those 30 frames took a fraction of a
                                           # second. Logic is per-frame, so the whole program
                                           # runs as fast as it renders - a case that watched a
                                           # corpse settle for 78 s now takes 10, same result.
                                           "REVC_FIXEDSTEP": "1",
                                           # And it ends on a FRAME COUNT, not on the clock.
                                           # `seconds` used to be both the budget and the
                                           # measurement, so a loaded machine quietly gave every
                                           # case less game time than the one before it. The
                                           # timeout above is now only a net for a wedged run.
                                           "REVC_QUIT_AFTER": str(want * 30)})
    return log, rc


def reports(log):
    """All [RagReport] per-corpse lines, as dicts, in log order."""
    out = []
    for m in re.finditer(r"\[RagReport\] seq=(\d+) mi=(\d+) pos=([-\d.]+) ([-\d.]+) "
                         r"([-\d.]+) above=([-\d.]+) headup=([-\d.]+) joint01=[\d.]+/[\d.]+ "
                         r"spread=([\d.]+)( water=([-\d.]+))?( TORN)?( FELL)?", log):
        out.append({"seq": int(m.group(1)), "mi": int(m.group(2)),
                    "pos": (float(m.group(3)), float(m.group(4)), float(m.group(5))),
                    "above": float(m.group(6)),
                    # head height over the pelvis: posture, not position. A corpse on the
                    # ground is <= ~0.2; anything left standing or propped up is 0.5+.
                    "headup": float(m.group(7)),
                    "spread": float(m.group(8)),
                    "water": float(m.group(10)) if m.group(10) else None,
                    "torn": bool(m.group(11)), "fell": bool(m.group(12))})
    return out


def last_per_seq(rep):
    """Final sample per corpse — the resting state, not a mid-flight one."""
    out = {}
    for r in rep:
        out[r["seq"]] = r
    return out


def summary(log):
    """The LAST SUMMARY line: (healthy, torn, fell), or None."""
    ms = re.findall(r"\[RagReport\] SUMMARY healthy=(\d+) torn=(\d+) fell=(\d+)", log)
    return tuple(int(v) for v in ms[-1]) if ms else None


def summary_peak(log):
    """(max healthy, max torn, max fell) over the WHOLE run. The game deletes
    corpses on its own timer, so by the end of a long run the last SUMMARY can
    legitimately count 1 where 4 ragdolled — the peak is the spawn evidence,
    the maxima of torn/fell still catch any body that ever went bad."""
    ms = re.findall(r"\[RagReport\] SUMMARY healthy=(\d+) torn=(\d+) fell=(\d+)", log)
    if not ms:
        return None
    return tuple(max(int(row[i]) for row in ms) for i in range(3))


def check(case, cond, detail):
    revcrun.emit("  [%s] %s" % ("PASS" if cond else "FAIL", detail))
    if not cond:
        with _lock:
            failures.append("%s: %s" % (case, detail))


def sane(case, log, rc):
    """The crash-and-corruption net every case passes through."""
    # 0 is the healthy outcome now: the game quits itself after REVC_QUIT_AFTER frames,
    # through the real shutdown. 124 still passes - a case that sets its own longer budget
    # can still be caught by the net - and anything else is a crash.
    check(case, rc in (0, 124), "game alive to the end (rc=%d)" % rc)
    check(case, "NON-FINITE" not in log, "no non-finite bones")
    check(case, "ASSERT FAILED" not in log, "no asserts")
    check(case, log.count("Jolt:") == 0, "no Jolt diagnostics")


def ridercorpses(log, radius=15.0):
    """Final samples of the corpses belonging to the bike REVC_KILL_DRIVER staged - i.e. its
    rider, and nobody else. The harness prints where it put the machine and who it seated.

    Identified by the RIDER'S MODEL, which the fixture pins, with distance only as a sanity
    bound. It used to be distance alone, at 6 m, from when a thrown rider never left his
    machine: once the throw stopped being eaten by the bike's own collision the body landed
    10.65 m away and the case reported "no ragdoll" for a corpse lying perfectly on the
    ground. A radius wide enough for a real throw is too wide to tell a rider from whoever
    traffic ran over, so it can't be the only test."""
    m = re.search(r"\[KillDriver\] car mi \d+ at ([-\d.]+) ([-\d.]+) ([-\d.]+)", log)
    if not m:
        return []
    bike = tuple(float(v) for v in m.groups())
    seated = re.search(r"\[KillDriver\].*driver \w+ mi (\d+)", log)
    rider = int(seated.group(1)) if seated else None
    out = []
    for r in last_per_seq(reports(log)).values():
        d = sum((a - b) ** 2 for a, b in zip(r["pos"], bike)) ** 0.5
        if d <= radius and (rider is None or r["mi"] == rider):
            out.append(r)
    return out


def displacement_across(log, marker):
    """Max per-corpse movement between the last report before the first
    `marker` line and the last report after it. Proves an impulse moved a
    settled body — 'applied' alone is not evidence (the solver may eat it)."""
    at = log.find(marker)
    if at < 0:
        return None
    before = last_per_seq(reports(log[:at]))
    after = last_per_seq(reports(log[at:]))
    best = 0.0
    for seq, b in before.items():
        a = after.get(seq)
        if not a:
            continue
        d = sum((x - y) ** 2 for x, y in zip(a["pos"], b["pos"])) ** 0.5
        best = max(best, d)
    return best


# --------------------------------------------------------------------------
# Cases
# --------------------------------------------------------------------------

def case_rest():
    """flat-sand baseline: all 4 spawn, none tears or falls through, and each
    comes to rest ON the ground (0.14-0.36 measured; slack to 0.05-0.6)."""
    log, rc = run({"REVC_SCENARIO": "flat-sand"})
    sane("rest", log, rc)
    check("rest", summary(log) == (4, 0, 0), "summary is 4/0/0 (got %s)" % (summary(log),))
    finals = last_per_seq(reports(log))
    for seq, r in sorted(finals.items()):
        check("rest", 0.05 < r["above"] < 0.6,
              "corpse %d rests at %.2f above ground" % (seq, r["above"]))


def case_water():
    """Buoyancy: 4 corpses in open sea must FLOAT at the surface (pelvis
    z-water = -0.07 measured), not lie on the seabed 0.4-1.1m below. This was
    the harness's one blind spot until 2026-07-28: the sea spawn sat behind
    the save's camera heading, no ped ever rendered, and the scenario measured
    zero ragdolls forever while its log looked plausible."""
    log, rc = run({"REVC_SCENARIO": "water"})
    sane("water", log, rc)
    s = summary(log)
    check("water", s is not None and s[0] == 4 and s[2] == 0,
          "4 floating, none fell (got %s)" % (s,))
    finals = last_per_seq(reports(log))
    check("water", len(finals) == 4, "all 4 ragdolls spawned (%d)" % len(finals))
    for seq, r in sorted(finals.items()):
        if r["water"] is None:
            check("water", False, "corpse %d has no water level in its report" % seq)
            continue
        dz = r["pos"][2] - r["water"]
        check("water", -0.5 < dz < 0.2,
              "corpse %d floats at %.2f relative to the surface" % (seq, dz))


def case_spheres():
    """lobby: the ONLY scenario whose sectors cook collision SPHERES (3-26
    each measured; flat-sand cooks zero, so a sphere-extraction bug is
    invisible everywhere else)."""
    log, rc = run({"REVC_SCENARIO": "lobby"})
    sane("spheres", log, rc)
    spheres = [int(m) for m in re.findall(r"\[RagTile\] \+sector .* \+ (\d+) spheres", log)]
    check("spheres", any(n > 0 for n in spheres),
          "sectors cook spheres (%s)" % spheres[:6])
    s = summary_peak(log)
    check("spheres", s is not None and s[0] >= 2 and s[1] == 0 and s[2] == 0,
          "at least 2 healthy at peak, none ever torn/fell (got %s)" % (s,))


def case_crowd():
    """20 peds in a grid pile — the corpse-on-corpse stress. The exact recipe
    matters: without GRID+AT this collapses to 4-of-20 in shot and measures
    nothing (see revc-harness-scenario-gaps)."""
    log, rc = run({"REVC_SCENARIO": "crowd", "REVC_SPAWN_GRID": "1",
                   "REVC_SPAWN_SPREAD": "0.9", "REVC_SPAWN_AT": "772,571"}, seconds=80)
    sane("crowd", log, rc)
    s = summary_peak(log)
    check("crowd", s is not None and s[0] >= 8 and s[2] == 0,
          "a real pile: >=8 healthy at peak, none ever fell (got %s)" % (s,))


def case_limb():
    """Limbs must inherit the animation's motion: a ped dying mid-stride seeds
    several m/s into its bones. An idle ped measures 0.05 — so PUSH=0 isolates
    the limbs from body translation and RUNANIM provides real swing."""
    log, rc = run({"REVC_SCENARIO": "flat-sand", "REVC_SPAWN_RUNANIM": "1",
                   "REVC_SPAWN_PUSH": "0"})
    sane("limb", log, rc)
    seeded = [float(m) for m in re.findall(r"\[RagLimb\] .* seeded-max ([\d.]+) m/s", log)]
    check("limb", len(seeded) >= 4, "limb seeding ran per corpse (%d)" % len(seeded))
    check("limb", seeded and max(seeded) >= 1.0,
          "a mid-stride death carries limb speed (max %.2f m/s)" % (max(seeded) if seeded else 0))


def case_kick():
    """M9 impulse path without a weapon: settled (asleep) corpses get a shove
    and must MOVE — asserted as displacement across the [RagKick] marker,
    because a logged impulse that the solver eats looks identical without it."""
    # The env value IS the force (1 would be a featherweight tap) — 60 is the
    # harness's own default shove.
    log, rc = run({"REVC_SCENARIO": "flat-sand", "REVC_RAGDOLL_KICK": "60"}, seconds=80)
    sane("kick", log, rc)
    check("kick", "[RagKick]" in log, "kick fired")
    d = displacement_across(log, "[RagKick]")
    # Measured: force 60 shifts the pelvis 0.15m; force 1 (and pure sleep) reads
    # 0.00-0.01. A kick jerks one body of a constrained 70kg ragdoll — it does
    # NOT relocate the corpse; the whole-body fling assertion is case_blast's.
    check("kick", d is not None and d >= 0.05,
          "a settled corpse moved %.2fm on the kick (noise floor 0.01)" % (d or 0))
    s = summary_peak(log)
    check("kick", s is not None and s[1] == 0 and s[2] == 0,
          "no tear/fall from the impulse (got %s)" % (s,))


def case_blast():
    """M9 explosion path through the real game route (TriggerExplosion): a
    grenade at the group centre must wake and move the sleeping corpses, with
    per-body radial velocity — not slide them rigidly (the old bug)."""
    log, rc = run({"REVC_SCENARIO": "flat-sand", "REVC_SPAWN_BLAST": "1"}, seconds=80)
    sane("blast", log, rc)
    blasts = re.findall(r"\[RagBlast\] mi \d+ peak ([\d.]+) m/s", log)
    check("blast", len(blasts) >= 3, "blast reached the corpses (%d)" % len(blasts))
    d = displacement_across(log, "[RagBlast]")
    check("blast", d is not None and d >= 0.5,
          "a corpse moved %.2fm on the blast" % (d or 0))
    s = summary_peak(log)
    check("blast", s is not None and s[2] == 0, "none ever blown through the world (got %s)" % (s,))


def case_carspill():
    """A shot car driver spills out mid-animation the frame his pelvis clears
    the door (RagdollDriver_SpillFromCarNow) and must end as a corpse ON the
    road, not folded inside the cabin.

    Teleports, like the bike case: this was the last case still staging itself
    wherever save slot 0 happens to leave the player, and when that save moved
    to a spot with no ground under the spawn the car simply fell — no hand-over,
    no ragdoll, three failures that said nothing about the code.

    The clock is pinned for the same reason: this case needs a car that is BEING DRIVEN to
    copy its model from, and how many of those exist a second after the teleport is a
    function of the hour. Left to whatever save slot 0 holds, it spawns nothing at all often
    enough to fail the whole case with "no streamed car model" - which reads like a ragdoll
    bug and is not one. Midday and the traffic is there."""
    log, rc = run({"REVC_KILL_DRIVER": "1", "REVC_TELEPORT": "190,-1050",
                   "REVC_TIME": "13", "REVC_DEBUGCAM": "1"})
    sane("carspill", log, rc)
    check("carspill", "[KillDriver] car mi" in log, "traffic gave the fixture a car")
    check("carspill", "[RagSpill]" in log, "the early-handover fired")
    finals = last_per_seq(reports(log))
    check("carspill", len(finals) >= 1, "the driver ragdolled (%d)" % len(finals))
    ok = [r for r in finals.values() if r["above"] < 0.6 and not r["fell"]]
    check("carspill", len(ok) >= 1,
          "a corpse rests on the road (above: %s)" %
          ["%.2f" % r["above"] for r in finals.values()])


def case_bike():
    """KnockOffRider sweep over all four hit directions. Two things are asserted
    for every one of them, and both used to fail here (2026-07-30):

    - the rider RAGDOLLS AT ALL. A ped seated in a vehicle has no pose: the anim
      system skips an unseen clump and PreRender never runs for it, so the spawn
      was refused as degenerate and, with no render, never retried. Every
      direction reported nothing at all, and the case read as a pass because it
      only asserted on direction 0.
    - he does not end up STANDING. The wedge symptom was a corpse propped
      upright inside the bike's collision, and height alone cannot see it —
      posture can (headup), which is why the report now carries it.

    Where he lands is deliberately NOT pinned tight: thrown onto his own machine
    is a real outcome (measured 0.3-0.9 over the road, head always below the
    pelvis), and pinning it would only re-fail whenever the bike topples.

    FAILING, and it is a real defect rather than a staging fault (2026-08-02).
    One or two directions per run leave a corpse at above 1.08-1.12 with headup
    +0.30 to +0.49 - head above pelvis, i.e. still sitting. Three sites were
    tried: the original, 25 m up the same street, and the open beach. The
    beach removes the failure but only because there is no bike traffic there
    and direction 0 gets no rider at all; at the two street sites the number is
    1.12/0.32 in BOTH, identical to the hundredth, which is what a body resting
    at bike-seat height looks like and not what scenery looks like. A hedge at
    the first site briefly seemed to explain it - photographed, a corpse really
    is lying in a bush there - but that was one of four bodies in the frame and
    not the one being judged.

    So: the rider stays on his machine, upright. The case is doing its job."""
    # PIN THE RIDER. SetUpDriver picks the occupant from the zone's ped group, so the body
    # under test used to change with traffic and with anything that perturbed the random
    # draw - a heavier render path was enough. Two builds were compared that way and one of
    # them simply drew a different ped, which read as "the wedge is fixed".
    #
    # A sweep of all 104 civilian models (REVC_DRIVER_PED, one hit direction each) says the
    # outcome follows the MODEL, not the throw: 43 wedge and 61 do not, and the split is
    # almost exactly sex - 36 of the 37 female models wedge, WFYSK alone survives, against
    # 7 males out of 60. So the case runs one of each: a male that must land, which is a
    # real regression guard, and a female that is expected to wedge and is reported without
    # failing the suite over a defect already on the books.
    for d in range(4):
        log, rc = run({"REVC_KILL_DRIVER": "bike:%d" % d, "REVC_TELEPORT": "190,-1050",
                       "REVC_DEBUGCAM": "1", "REVC_DRIVER_PED": "29"})
        # Judge the RIDER, not every corpse in the city. The city kills its own - traffic runs
        # somebody over while the case watches, and under -j that happened often enough to
        # fail the case twice on peds that had nothing to do with the bike. The staged bike's
        # position is in the log, and the rider lands beside it; anyone further away is the
        # world's business.
        near = ridercorpses(log)
        posture = ["%.2f/%.2f" % (r["above"], r["headup"]) for r in near]
        sane("bike", log, rc)
        check("bike", len(near) >= 1, "dir %d: rider ragdolled" % d)
        check("bike", near and all(r["headup"] < 0.3 for r in near),
              "dir %d: nobody left standing (above/headup: %s)" % (d, posture or "no ragdoll"))
        check("bike", all(r["above"] < 1.3 and not r["torn"] and not r["fell"] for r in near),
              "dir %d: on or over the machine, intact (%s)" % (d, posture or "no ragdoll"))

    # The user's own criterion for stuck-vs-resting, 2026-08-05: a body LYING on a machine
    # comes off when the machine is moved, a body WEDGED in one does not, and while nothing
    # moves the two look the same. REVC_BIKE_SHAKE turns the bike 180 degrees ON THE SPOT -
    # the user's refinement over sliding it, and the better test: a sweep carries a resting
    # body sideways, which "it just slid along" cannot explain, while a wedged one comes round
    # with the frame and reports zero.
    #
    # Judged only when there IS a body up on the machine. With the birth clearance in place
    # most directions end on the ground, where turning the bike proves nothing. Measured while
    # writing this: direction 3 leaves a corpse draped over the machine (above 1.06, head
    # down) and the turn shifts it 0.78 m; a body already on the ground reports 0.00.
    log, rc = run({"REVC_KILL_DRIVER": "bike:1", "REVC_TELEPORT": "190,-1050",
                   "REVC_DEBUGCAM": "1", "REVC_DRIVER_PED": "29", "REVC_BIKE_SHAKE": "1"},
                  seconds=45)
    sane("bike", log, rc)
    # ON THE MACHINE means up AND beside it. Height alone is not enough: the first version of
    # this failed the suite on a corpse lying 4.2 m away whose torso happened to rest 0.62 m up
    # on a kerb, which is neither on the bike nor stuck.
    m = re.search(r"\[KillDriver\] car mi \d+ at ([-\d.]+) ([-\d.]+) ([-\d.]+)", log)
    bikepos = tuple(float(v) for v in m.groups()) if m else None
    def onmachine(r):
        if r["above"] <= 0.5 or not bikepos:
            return False
        return sum((a - b) ** 2 for a, b in zip(r["pos"], bikepos)) ** 0.5 <= 1.5
    near = ridercorpses(log)
    onbike = [r for r in near if onmachine(r)]
    moved = displacement_across(log, "[KillDriver] shaking the bike")
    if onbike:
        check("bike", moved is not None and moved > 0.2,
              "a corpse left on the machine answers when it is turned (%s m)" % moved)
    else:
        revcrun.emit("  [note] nobody ended up on the machine to rock off (%d corpses, all down)"
             % len(near))

    # mi 105 (WFYG1) was carried here as KNOWN-OPEN from July: a female rider wedged where a
    # male landed, and it was printed rather than asserted so the day it stopped would be
    # visible instead of silent. That day was 2026-08-04 - the wedge was the corpse being
    # born inside its own machine, and clearing the spawn pose fixed every model on every
    # bike. She lands on all six now (0.12-0.17 above ground, headup within 0.15 of flat),
    # so this is a real assertion and a real regression guard.
    log, rc = run({"REVC_KILL_DRIVER": "bike:1", "REVC_TELEPORT": "190,-1050",
                   "REVC_DEBUGCAM": "1", "REVC_DRIVER_PED": "105"})
    sane("bike", log, rc)
    near = ridercorpses(log)
    posture = ["%.2f/%.2f" % (r["above"], r["headup"]) for r in near]
    check("bike", len(near) >= 1, "female rider (mi 105) ragdolled")
    check("bike", near and all(r["headup"] <= 0.2 for r in near),
          "female rider is not left standing (%s)" % (posture or "no ragdoll"))


def case_churn():
    """Force the rare removal/respawn path in a loop: a world-bottom ABOVE the
    terrain removes and respawns every corpse continuously (87 in 100s
    measured), churning refreshBubbles -> Remove -> retry and the sector-tile
    release/re-acquire. This loop is what surfaced the 2026-07-28
    use-after-free; it also proves the tile cache returns one consistent
    cooked mesh per key."""
    log, rc = run({"REVC_SCENARIO": "flat-sand", "REVC_RAG_WORLDBOTTOM": "20"}, seconds=90)
    sane("churn", log, rc)
    removals = log.count("left the world")
    check("churn", removals >= 5, "removal path exercised %d times" % removals)
    tiles = {}
    for key, tris in re.findall(r"\[RagTile\] \+sector .* \(key (-?\d+)\) \w+ cooked=(\d+) tris", log):
        tiles.setdefault(key, set()).add(tris)
    bad = {k: v for k, v in tiles.items() if len(v) > 1}
    check("churn", len(tiles) > 0 and not bad,
          "tile cache consistent over %d keys%s" %
          (len(tiles), " — MISMATCH %s" % bad if bad else ""))


def case_getup():
    """M10: peds knocked down ALIVE (SetFall) must ragdoll while down and hand
    the body back to the get-up on the game's own timer — every ragdoll
    created gets released, nobody is left lying forever."""
    log, rc = run({"REVC_SCENARIO": "flat-sand", "REVC_SPAWN_FALL": "1"}, seconds=80)
    sane("getup", log, rc)
    created = [int(m) for m in re.findall(r"\[RagReport\] BEGIN frame=\d+ live=\d+ created=(\d+)", log)]
    total = created[-1] if created else 0
    released = len(re.findall(r"\[RagM10\].*(removing ragdoll|ClearFall)", log))
    check("getup", total >= 3, "knockdowns ragdolled (%d created)" % total)
    check("getup", released >= total,
          "every ragdoll handed back (%d released of %d)" % (released, total))


CASES = {
    "rest": case_rest,
    "water": case_water,
    "spheres": case_spheres,
    "crowd": case_crowd,
    "limb": case_limb,
    "kick": case_kick,
    "blast": case_blast,
    "carspill": case_carspill,
    "bike": case_bike,
    "churn": case_churn,
    "getup": case_getup,
}


def main():
    if not os.path.exists(EXE):
        raise SystemExit("no reVC in %s - build and copy it there first" % GAMEDIR)
    args = sys.argv[1:]
    # -j N runs N cases at once, each in its own sandbox. The physics does not care: the
    # solver runs on a fixed step off frame counters, not wall clock.
    jobs = int(os.environ.get("REVC_TEST_JOBS", "1"))
    if "-j" in args:
        i = args.index("-j")
        jobs = int(args[i + 1])
        del args[i:i + 2]
    wanted = args or list(CASES)
    for name in wanted:
        if name not in CASES:
            raise SystemExit("unknown case %r, have: %s" % (name, ", ".join(CASES)))
    failures.extend(revcrun.run_cases(wanted, CASES, jobs))
    print()
    if failures:
        print("FAILED %d:" % len(failures))
        for f in failures:
            print("  " + f)
        return 1
    print("all ragdoll checks passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
