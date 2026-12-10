"""Run reVC headless, several instances at once, without them treading on each other.

Everything the game writes is relative to its WORKING DIRECTORY - `reVC.ini` (which it
rewrites on exit), `userfiles/` and every screenshot - and the game data is resolved the same
way. So one game folder means one instance: two runs share an ini, overwrite each other's
shot_N.png, and the second one to exit decides what the settings are.

A sandbox is a directory of symlinks back to the game folder plus its own writable copies of
the few things that are written. It costs a couple of dozen symlinks (no data is copied) and
it makes instances independent, which is what lets a sweep run in parallel.

    with sandbox() as box:
        log, rc = launch(box, {"REVC_TIME": "13"}, seconds=70)
        shots = box.shots()

The other half of the problem is `pkill -9 -x reVC`, which the suites used between cases:
that kills every instance on the machine, including other people's. launch() waits on its own
child and kills only that.
"""

import contextlib
import os
import shutil
import subprocess
import sys
import tempfile
import threading
import time

GAMEDIR = os.environ.get("REVC_GAMEDIR", os.path.expanduser("~/Projects/ViceCity"))

# Written by the game, so each instance needs its own: the settings file it rewrites at exit,
# and the save folder. Everything else in the game folder is read-only data and is linked.
PRIVATE = ("reVC.ini", "userfiles")

# Only one instance may be creating its GL context at a time - see launch().
STARTUP_STAGGER = float(os.environ.get("REVC_TEST_STAGGER", "3"))
_startup = threading.Lock()
_swept = False   # sandbox_root() sweeps leftovers once, not per run


class Sandbox(object):
    def __init__(self, path):
        self.path = path

    def shots(self):
        """The screenshots this instance took, in numeric order.

        Not every frame is numbered: REVC_SHOTAT writes shot_at.png, and sorting that
        by int() took the whole sweep down with a ValueError. Unnumbered frames sort
        last, in name order."""
        out = []
        for name in os.listdir(self.path):
            if name.startswith("shot_") and name.endswith(".png"):
                out.append(os.path.join(self.path, name))

        def key(p):
            stem = os.path.basename(p)[5:-4]
            return (0, int(stem), "") if stem.isdigit() else (1, 0, stem)
        return sorted(out, key=key)

    def clear_shots(self):
        for p in self.shots():
            os.remove(p)

    @property
    def ini(self):
        return os.path.join(self.path, "reVC.ini")

    def ini_set(self, **kv):
        """Rewrite ini keys. Safe here in a way it is not in a shared folder: nothing else
        is running in this sandbox, so nobody rewrites the file behind us on exit."""
        with open(self.ini) as f:
            lines = f.readlines()
        for i, line in enumerate(lines):
            key = line.split("=")[0]
            if key in kv:
                lines[i] = "%s=%s\n" % (key, kv.pop(key))
        with open(self.ini, "w") as f:
            f.writelines(lines)
        if kv:
            raise SystemExit("reVC.ini has no key(s) %s - run the game once first"
                             % ", ".join(kv))


def sandbox_root():
    """Where the per-run sandboxes live - ON DISK, next to the game folder, not in /tmp.

    /tmp is tmpfs on this machine, so everything a sandbox holds - the copied saves, the ini,
    and every screenshot the run writes - sits in RAM, competing with the three or four game
    instances the suite is running at the same time. That is a real cost during a sweep: 630
    runs is 630 sandboxes created and removed, and a run killed from outside never reaches
    its cleanup, so the leftovers stay resident.

    Leftovers from an interrupted suite are swept ONCE, the first time this is called - and
    once is the whole point. Sweeping on every call is what the first version did, and with
    three runs in parallel a starting instance deleted the sandboxes of the two already
    running: fifteen failures, every case passing on its own. REVC_SANDBOX_ROOT overrides.

    Once per process is still not enough when a second python starts alongside the first -
    a fixture, or the other branch's suite - so the pid is in the name and only the boxes
    of a process that is GONE are swept. That was not theoretical: this branch's suite,
    run while an hour-long soak was going on the other branch, deleted the soak's sandbox
    out from under it and took the whole hour with it.
    """
    global _swept
    root = os.environ.get("REVC_SANDBOX_ROOT") or os.path.join(
        os.path.dirname(os.path.abspath(GAMEDIR.rstrip("/"))), "revc-sandboxes")
    if not os.path.isdir(root):
        os.makedirs(root, exist_ok=True)
    with _startup:
        if not _swept:
            _swept = True
            for name in os.listdir(root):
                if not name.startswith("revc-box-"):
                    continue
                try:
                    pid = int(name.split("-")[2])
                except (IndexError, ValueError):
                    continue	# a box from before the pid was in the name
                if _alive(pid):
                    continue
                shutil.rmtree(os.path.join(root, name), ignore_errors=True)
    return root


def _alive(pid):
    try:
        os.kill(pid, 0)
    except OSError:
        return False
    return True


# A known-good save for slot 0 - see sandbox() for why it is not the game folder's.
FIXTURE_SAVE = os.path.join(os.path.dirname(os.path.abspath(__file__)), "fixtures", "save-slot0.b")


@contextlib.contextmanager
def sandbox(gamedir=None, keep=False, binary=None):
    gamedir = gamedir or GAMEDIR
    path = tempfile.mkdtemp(prefix="revc-box-%d-" % os.getpid(), dir=sandbox_root())
    try:
        for name in os.listdir(gamedir):
            if name in PRIVATE:
                continue
            # Screenshots the game folder already holds must NOT be linked in. The game
            # writes shot_N.png into its cwd, and writing to a symlink writes THROUGH it -
            # so every sandbox would land on the one shared file, and shots() would hand
            # back the same image to every instance. That silently turned an A/B into a
            # comparison of one frame with itself.
            if (name.startswith("shot_") or name.startswith("screen_")) and name.endswith(".png"):
                continue
            if name == "reVC":
                continue	# linked below, so REVC_BIN can point it elsewhere
            os.symlink(os.path.join(gamedir, name), os.path.join(path, name))
        # REVC_BIN=<name in the game folder> runs a different build under the name every
        # suite launches. The whole point of a second backend is that the same checks pass
        # on it, and they cannot be pointed at it any other way: the launch is hardcoded to
        # ./reVC because everything the game writes is relative to its working directory.
        # binary= names it per sandbox, which is what a suite comparing two builds needs:
        # REVC_BIN is process-wide, so two cases running under -j would each overwrite the
        # other's choice and both would launch whichever build won the race.
        os.symlink(os.path.join(gamedir, binary or os.environ.get("REVC_BIN", "reVC")),
                   os.path.join(path, "reVC"))
        # The ini is copied, not linked, or the game would rewrite the shared one at exit.
        shutil.copy(os.path.join(gamedir, "reVC.ini"), os.path.join(path, "reVC.ini"))
        # Saves are copied too: REVC_AUTOLOAD reads slot 0, and a run that saves (F11, or the
        # game's own autosave paths) must not touch the folder every other instance reads.
        src = os.path.join(gamedir, "userfiles")
        dst = os.path.join(path, "userfiles")
        if os.path.isdir(src):
            shutil.copytree(src, dst)
        # ...and slot 0 comes from the suite's own fixture, not from whatever the game last
        # wrote there. Both game folders share one userfiles by symlink, so an F11 in play
        # lands on the slot every case autoloads - and one pressed during a cutscene took the
        # whole suite down with a null CPed in LocateCharCommand, which reads as twenty
        # unrelated graphics failures. The fixture is a save on foot, on a street, outdoors:
        # an interior or a cutscene gates the shadow map by design, so a save made in one
        # fails a third of the cases while looking perfectly valid.
        if os.path.isfile(FIXTURE_SAVE):
            if not os.path.isdir(dst):
                os.mkdir(dst)
            shutil.copy(FIXTURE_SAVE, os.path.join(dst, "GTAVCsf1.b"))
        yield Sandbox(path)
    finally:
        if not keep:
            shutil.rmtree(path, ignore_errors=True)


def launch(box, env_extra, seconds=70, defaults=None, retries=1):
    """One instance, in its own sandbox. Returns (log, returncode).

    124 means it survived to the timeout, which is the healthy outcome - the game never quits
    on its own. Headless by default: a sweep should not take over the screen, and it is also
    what makes several instances at once bearable to sit next to.

    A death by SIGNAL is retried once. An instance that starts while others are at their peak
    can fail to get a GL context, and the failure surfaces as a null glCreateShader inside
    RwEngineStart with nothing of ours on the stack. The cause is VRAM, measured during a
    -j 4 run on an 8 GB card: the baseline desktop holds 1.3 GB and four instances peak at
    7.8 GB of 8.2, so the fourth context is created with 380 MB left. A run that never got a
    context measured nothing at all. Three at a time fits with room to spare; a crash of our
    own reproduces on the retry and is still reported.
    """
    env = dict(os.environ)
    env.setdefault("REVC_HEADLESS", "1")
    for k, v in (defaults or {}).items():
        env.setdefault(k, v)
    env.update(env_extra)
    # TERM first, because the game's own shutdown is what flushes its stdout - a KILL would
    # take the tail of the log with it, and the tail is what most cases assert on. -k adds a
    # KILL a few seconds later so one wedged instance cannot stall a whole sweep.
    #
    # No pkill anywhere: it killed every reVC on the machine, which is precisely what made
    # running two at once impossible from a harness.
    for attempt in range(retries + 1):
        log, rc = _launch_once(box, env, seconds)
        if rc >= 0 or attempt == retries:
            return log, rc
        sys.stderr.write("revcrun: instance died with signal %d, retrying (%d left)\n"
                         % (-rc, retries - attempt))
        box.clear_shots()	# or the retry's caller counts the dead run's frames too


def _launch_once(box, env, seconds):
    with _startup:
        proc = subprocess.Popen(["timeout", "-k", "10", str(seconds), "./reVC"], cwd=box.path,
                                env=env, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                                text=True, errors="replace")
        # Bringing up a GL context is the one part of a run that does not parallelise: four
        # created in the same instant crashed inside libnvidia-eglcore at the loading screen.
        # Serialising just the first seconds costs nothing next to a case. It does not cover
        # a context created while the others are at their VRAM peak - see the docstring.
        time.sleep(STARTUP_STAGGER)
    out, err = proc.communicate()
    return out + err, proc.returncode


_local = threading.local()


def emit(line):
    """A case's output line. Printed immediately when running serially; buffered per case
    when running in parallel, so two cases cannot interleave their findings."""
    buf = getattr(_local, "buf", None)
    if buf is None:
        print(line)
    else:
        buf.append(line)


def run_cases(names, table, jobs):
    """Run the named cases, `jobs` at a time, and print each one's block as a whole.

    Returns one line per case that RAISED, which the caller adds to its own failure list.
    Printing the [FAIL] was not enough: a suite decides its exit code from the failures
    its own check() collected, and a case that dies before its first check collects none -
    so a case crashing on its first line printed [FAIL] and the suite still exited 0."""
    raised = []

    def one(name):
        _local.buf = [] if jobs > 1 else None
        if jobs <= 1:
            print("== %s" % name)
        try:
            table[name]()
        except Exception as exc:                     # a case that throws is a failure, not a
            emit("  [FAIL] %s raised %r" % (name, exc))   # crashed suite: the rest still run
            raised.append("%s: raised %r" % (name, exc))
        out = getattr(_local, "buf", None)
        _local.buf = None
        return name, out

    for name, out in parallel(jobs, one, names):
        if out is not None:
            print("== %s" % name)
            for line in out:
                print(line)
    return raised


def parallel(jobs, fn, items):
    """Map fn over items with `jobs` instances at a time, results in input order.

    Each call gets its own sandbox, so the only shared resource left is the GPU. The suites
    assert on solver output and on rendered pixels, neither of which depends on how many
    instances share the card - only on how long the run takes, and every case is driven by
    frame counters rather than wall clock.
    """
    if jobs <= 1:
        return [fn(x) for x in items]
    from concurrent.futures import ThreadPoolExecutor
    with ThreadPoolExecutor(max_workers=jobs) as pool:
        return list(pool.map(fn, items))
