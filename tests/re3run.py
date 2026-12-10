"""Run re3 headless, several instances at once, without them treading on each other.

Everything the game writes is relative to its WORKING DIRECTORY - `re3.ini` (which it
rewrites on exit), `userfiles/` and every screenshot - and the game data is resolved the
same way. So one game folder means one instance: two runs share an ini, overwrite each
other's shot_N.png, and the second one to exit decides what the settings are.

A sandbox is a directory of symlinks back to the game folder plus its own writable copies
of the few things that are written. It costs a couple of dozen symlinks (no data is copied)
and it makes instances independent, which is what lets a sweep run in parallel.

    with sandbox() as box:
        log, rc = launch(box, {"RE3_SHOTS": "3"}, seconds=60)
        shots = box.shots()

This is reVC's tests/revcrun.py with the traps it learned, and only those: the shots in the
game folder that must not be linked in, the serialised context creation, and waiting on our
own child instead of `pkill -9 -x re3` - which killed every instance on the machine, the
one thing that made running two at once impossible.
"""

import contextlib
import os
import shutil
import subprocess
import sys
import tempfile
import threading
import time

GAMEDIR = os.environ.get("RE3_GAMEDIR", os.path.expanduser("~/Projects/GTAIII"))

# Written by the game, so each instance needs its own.
PRIVATE = ("re3.ini", "userfiles")

# Only one instance may be creating its context at a time - see launch().
STARTUP_STAGGER = float(os.environ.get("RE3_TEST_STAGGER", "3"))
_startup = threading.Lock()
_swept = False


class Sandbox(object):
    def __init__(self, path):
        self.path = path

    def shots(self):
        """The screenshots this instance took, in numeric order."""
        out = []
        for name in os.listdir(self.path):
            if name.startswith("shot_") and name.endswith(".png"):
                out.append(os.path.join(self.path, name))
        return sorted(out, key=lambda p: int(os.path.basename(p)[5:-4]))

    def clear_shots(self):
        for p in self.shots():
            os.remove(p)

    @property
    def ini(self):
        return os.path.join(self.path, "re3.ini")

    def ini_set(self, **kv):
        with open(self.ini) as f:
            lines = f.readlines()
        for i, line in enumerate(lines):
            key = line.split("=")[0]
            if key in kv:
                lines[i] = "%s=%s\n" % (key, kv.pop(key))
        with open(self.ini, "w") as f:
            f.writelines(lines)
        if kv:
            raise SystemExit("re3.ini has no key(s) %s - run the game once first"
                             % ", ".join(kv))


def sandbox_root():
    """Where the per-run sandboxes live - ON DISK, next to the game folder, not in /tmp,
    which is tmpfs here: every sandbox's ini, saves and screenshots would sit in RAM,
    competing with the instances the suite is running.

    Leftovers from an interrupted suite are swept ONCE per process, and only those
    belonging to a process that is GONE - which is why the pid is in the name. Sweeping
    everything is what reVC's first version did, and it deleted the sandboxes of runs that
    were still using them: with three in parallel that was fifteen failures with every case
    passing on its own. Once per process is not enough on its own either, since a second
    python started alongside the first sweeps while the first is running - which happened
    here, as a suite dying on a sandbox that had vanished mid-case.
    """
    global _swept
    root = os.environ.get("RE3_SANDBOX_ROOT") or os.path.join(
        os.path.dirname(os.path.abspath(GAMEDIR.rstrip("/"))), "re3-sandboxes")
    os.makedirs(root, exist_ok=True)
    with _startup:
        if not _swept:
            _swept = True
            for name in os.listdir(root):
                if not name.startswith("re3-box-"):
                    continue
                try:
                    pid = int(name.split("-")[2])
                except (IndexError, ValueError):
                    continue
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


@contextlib.contextmanager
def sandbox(gamedir=None, keep=False, binary=None):
    gamedir = gamedir or GAMEDIR
    path = tempfile.mkdtemp(prefix="re3-box-%d-" % os.getpid(), dir=sandbox_root())
    try:
        for name in os.listdir(gamedir):
            if name in PRIVATE:
                continue
            # Screenshots the game folder already holds must NOT be linked in: the game
            # writes shot_N.png into its cwd, and writing through a symlink lands on the
            # one shared file - so every sandbox would hand back the same image, which
            # turns an A/B into a comparison of one frame with itself.
            if name.endswith(".png") and (name.startswith("shot_") or name.startswith("vktex_")):
                continue
            if name == "re3":
                continue	# linked below, so RE3_BIN can point it elsewhere
            os.symlink(os.path.join(gamedir, name), os.path.join(path, name))
        # RE3_BIN=<name in the game folder> runs a different build under the name every
        # case launches. The whole point of a second backend is that the same checks pass
        # on it, and they cannot be pointed at it any other way: the launch is hardcoded
        # to ./re3 because everything the game writes is relative to its cwd.
        # `binary` beats the environment: two cases running at once must be able to
        # launch DIFFERENT builds, and a process-wide variable cannot say two things.
        os.symlink(os.path.join(gamedir, binary or os.environ.get("RE3_BIN", "re3")),
                   os.path.join(path, "re3"))
        # Copied, not linked, or the game rewrites the shared one at exit.
        shutil.copy(os.path.join(gamedir, "re3.ini"), os.path.join(path, "re3.ini"))
        src = os.path.join(gamedir, "userfiles")
        if os.path.isdir(src):
            shutil.copytree(src, os.path.join(path, "userfiles"))
        yield Sandbox(path)
    finally:
        if not keep:
            shutil.rmtree(path, ignore_errors=True)


def launch(box, env_extra, seconds=60, defaults=None, retries=1):
    """One instance, in its own sandbox. Returns (log, returncode).

    124 means it survived to the timeout, which is the healthy outcome - the game never
    quits on its own. Headless by default: a sweep should not take over the screen.

    A death by SIGNAL is retried once: an instance that starts while others are at their
    VRAM peak can fail to get a context, and that failure measures nothing at all.
    """
    env = dict(os.environ)
    env.setdefault("RE3_HEADLESS", "1")
    for k, v in (defaults or {}).items():
        env.setdefault(k, v)
    env.update(env_extra)
    for attempt in range(retries + 1):
        log, rc = _launch_once(box, env, seconds)
        if rc >= 0 or attempt == retries:
            return log, rc
        sys.stderr.write("re3run: instance died with signal %d, retrying (%d left)\n"
                         % (-rc, retries - attempt))
        box.clear_shots()	# or the retry's caller counts the dead run's frames too


def _launch_once(box, env, seconds):
    with _startup:
        # TERM first, because the game's own shutdown is what flushes its stdout, and the
        # tail of the log is what most cases assert on; -k adds a KILL a few seconds later
        # so one wedged instance cannot stall a sweep.
        proc = subprocess.Popen(["timeout", "-k", "10", str(seconds), "./re3"], cwd=box.path,
                                env=env, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                                text=True, errors="replace")
        # Bringing up a context does not parallelise: several created in the same instant
        # crashed inside the driver at the loading screen.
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
    """Run the named cases, `jobs` at a time, and print each one's block as a whole."""
    def one(name):
        _local.buf = [] if jobs > 1 else None
        if jobs <= 1:
            print("\n== %s" % name)
        try:
            table[name]()
        finally:
            if _local.buf is not None:
                print("\n== %s" % name)
                for line in _local.buf:
                    print(line)
                sys.stdout.flush()
            _local.buf = None

    if jobs <= 1:
        for name in names:
            one(name)
        return
    import concurrent.futures
    with concurrent.futures.ThreadPoolExecutor(max_workers=jobs) as pool:
        list(pool.map(one, names))
