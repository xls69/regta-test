#!/usr/bin/env python3
"""Builds the whole release on this machine and uploads it to GitVerse as a draft.

Why locally and not in their CI: their cloud runners give two cores and kill a job at 900
seconds, the cache between runs does not work (measured with a probe), and the spread between
their machines is wider than our whole margin — the same job took 8:50 and 14:55. Here there
are sixteen cores, every toolchain and the signing key, and the result does not depend on how
busy somebody else's fleet is.

    tools/release-build.py v0.4.3            # build, package, upload as a draft
    tools/release-build.py v0.4.3 --dry-run  # all of that, without the upload
    tools/release-build.py v0.4.3 --only linux,windows

The Switch is built here too, through tools/switch-build.sh: the devkitPro toolchain sits in
a user prefix and the build runs under bwrap, because the toolchain refers to /opt/devkitpro
by absolute path. Installing the toolchain: tools/setup-toolchains.sh.
"""

import argparse, base64, hashlib, json, os, shutil, subprocess, sys, urllib.parse
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
KEYS = Path.home() / '.archives/revc-signing-keys-2026-08-12'
SDK = Path.home() / 'Android/Sdk'
OUT = ROOT / 'dist'
API = 'https://api.gitverse.ru'
REPO = '18woldemar/reVC'
# GLFW's own Windows binaries, which the cross build links against. They used to be
# expected already unpacked in /tmp, which a reboot empties - so the first release after
# one stopped halfway through the Windows step, and where the directory was meant to come
# from was written down nowhere. Cached here and fetched once.
TOOLCACHE = Path.home() / '.cache/revc-toolchains'
GLFW = {'x64': TOOLCACHE / 'glfw-3.4.bin.WIN64', 'x86': TOOLCACHE / 'glfw-3.4.bin.WIN32'}
GLFWURL = 'https://github.com/glfw/glfw/releases/download/3.4/%s.zip'

def pack(cmd, out):
    """Run a packing command and refuse to accept an empty result.

    An empty archive once reached a release: tar reported success, the file was 0 bytes, the
    upload said ok and the asset sat there at zero. Nothing in the chain looks at the size,
    so this does."""
    run(cmd)
    if not out.exists() or out.stat().st_size == 0:
        sys.exit(f'!! {out.name} came out empty')

def run(cmd, cwd=None, env=None, quiet=True):
    e = dict(os.environ, **(env or {}))
    r = subprocess.run(cmd, cwd=cwd or ROOT, env=e, shell=isinstance(cmd, str),
                       capture_output=quiet, text=True)
    if r.returncode:
        if quiet:
            sys.stderr.write((r.stdout or '')[-3000:] + (r.stderr or '')[-3000:])
        sys.exit(f'!! failed: {cmd}')
    return r.stdout or ''

def api(method, path, **kw):
    token = (Path.home() / '.config/gitverse-token').read_text().strip()
    if len(token) < 20:
        sys.exit('!! the token in ~/.config/gitverse-token is empty or truncated')
    cmd = ['curl', '-s', '-w', '\n%{http_code}', '-X', method, API + path,
           '-H', 'Accept: application/vnd.gitverse.object+json;version=1',
           '-H', 'Authorization: Bearer ' + token]
    cmd += kw.get('extra', [])
    r = subprocess.run(cmd, capture_output=True, text=True, timeout=1800)
    body, _, code = r.stdout.rpartition('\n')
    return code, body

# --- builds -----------------------------------------------------------------------------

ARM64_TOOLCHAIN = Path.home() / 'arm64/toolchain-arm64.cmake'
WINVK = ROOT / 'build-win-vulkan'

def backends(arch):
    """The renderers to build for a Linux architecture, as (LIBRW_PLATFORM, extra, marker).

    Vulkan is a 64-bit build only, by the user's decision, and the arm64 sysroot has no
    Vulkan in it at all - its find_package fails outright - so x86_64 is the one that gets
    both. Everything else ships GL3, which is what every earlier release shipped."""
    out = [('GL3', ['-DLIBRW_GL3_GFXLIB=GLFW'], '')]
    if arch == 'x86_64':
        out.append(('VULKAN', [], '-vulkan'))
    return out

def build_linux(v):
    # Both architectures and both variants. A file without `jolt` in its name is the plain
    # game. The build directories differ, or the second pass would reuse the first pass's
    # object files, built with a different REVC_RAGDOLL.
    targets = [('x86_64', [])]
    if ARM64_TOOLCHAIN.exists():
        targets.append(('aarch64', [f'-DCMAKE_TOOLCHAIN_FILE={ARM64_TOOLCHAIN}']))
    else:
        print(f'   aarch64 skipped: no {ARM64_TOOLCHAIN} (tools/linux-arm64-sysroot.sh)')
    for arch, extra in targets:
        for platform, popt, btag in backends(arch):
            for ragdoll, tag in (('OFF', ''), ('ON', '-jolt')):
                d = f'build-rel-{arch}{tag}{btag}'
                run(['cmake', '-S', '.', '-B', d, '-G', 'Ninja', *extra,
                     '-DCMAKE_BUILD_TYPE=RelWithDebInfo', '-DREVC_AUDIO=OAL',
                     '-DREVC_WITH_OPUS=OFF', f'-DLIBRW_PLATFORM={platform}', *popt,
                     f'-DREVC_RAGDOLL={ragdoll}', '-DREVC_DEVTOOLS=OFF'])
                run(['cmake', '--build', d, '--parallel'])
                binary = next(p for p in (ROOT / d).rglob('reVC') if p.is_file())
                out = OUT / f'reVC-{v}{tag}{btag}-linux-{arch}.tar.xz'
                pack(['tar', '-C', str(binary.parent), '-cJf', str(out), 'reVC'], out)
    # The data does not depend on the platform, so it is packed exactly once.
    gf = OUT / f'reVC-{v}-gamefiles.zip'
    pack(f'cd gamefiles && zip -qr "{gf}" .', gf)

def ensure_glfw(name):
    d = GLFW[name]
    if (d / 'include').is_dir():
        return
    d.parent.mkdir(parents=True, exist_ok=True)
    z = d.with_name(d.name + '.zip')
    if not z.exists() or z.stat().st_size == 0:
        print(f'   fetching {GLFWURL % d.name}')
        run(['curl', '-sSL', '-o', str(z), GLFWURL % d.name])
    run(['unzip', '-q', '-o', str(z), '-d', str(d.parent)])
    if not (d / 'include').is_dir():
        sys.exit(f'!! {z.name} did not unpack into {d}')

def build_windows(v):
    for arch, name in (('amd64', 'x64'), ('x86', 'x86')):
        ensure_glfw(name)
        triple = 'x86_64-w64-mingw32' if arch == 'amd64' else 'i686-w64-mingw32'
        # Vulkan on the 64-bit build only. The import library and the headers a mingw cross
        # build needs are not in the toolchain and not in the tree; tools/win-vulkan.sh
        # makes them, and premake looks for them under that name by default.
        renderers = [('gl3', '')]
        if arch == 'amd64':
            if not (WINVK / 'lib/libvulkan-1.a').exists():
                sys.exit(f'!! no {WINVK} - run tools/win-vulkan.sh once on this machine')
            renderers.append(('vulkan', '-vulkan'))
        for extra, tag in (([], ''), (['--with-ragdoll'], '-jolt')):
            # One generate covers both renderers: they are two platforms of the same
            # project, and `make config=` picks between them.
            run(['./premake5Linux', '--with-librw', *extra, '--os=windows',
                 f'--glfwdir{"64" if arch == "amd64" else "32"}={GLFW[name]}', 'gmake2'])
            for rend, btag in renderers:
                cfg = f'win-{arch}-librw_{rend}_glfw-oal'
                # Passes that share a configuration name share an object directory, and
                # without the cleanup the second one links the first one's objects - built
                # with a different RAGDOLL_JOLT, once, and the jolt zip was a stock build
                # with Jolt merely linked in. premake's objdir is relative to the project
                # location, which is build/: aimed at ROOT this deleted nothing at all.
                shutil.rmtree(ROOT / f'build/obj/{cfg}', ignore_errors=True)
                run(['./printHash.sh', 'src/extras/GitSHA1.cpp'])   # else the prebuild races under -j
                run(['make', '-C', 'build', f'config=release_{cfg}',
                     f'CC={triple}-gcc', f'CXX={triple}-g++', f'AR={triple}-ar',
                     f'RESCOMP={triple}-windres', f'-j{os.cpu_count()}'])
                exe = ROOT / f'bin/{cfg}/Release/reVC.exe'
                run([f'{triple}-strip', str(exe)])
                stage = OUT / f'win-{name}{tag}{btag}'
                stage.mkdir(parents=True, exist_ok=True)
                shutil.copy(exe, stage)
                dll = 'Win64' if arch == 'amd64' else 'Win32'
                shutil.copy(ROOT / f'vendor/openal-soft/dist/{dll}/OpenAL32.dll', stage)
                shutil.copy(ROOT / f'vendor/mpg123/dist/{dll}/libmpg123-0.dll', stage)
                wz = OUT / f'reVC-{v}{tag}{btag}-win-{name}.zip'
                pack(f'cd "{stage}" && zip -qr "{wz}" .', wz)
                shutil.rmtree(stage)
    run(['./premake5Linux', '--with-librw', '--with-ragdoll', 'gmake2'])  # put the linux config back

def apk_native_hash(apk):
    """sha256 over the APK's native libraries.

    The GL3 and the Vulkan APK differ by one CMake argument and nothing else, and Gradle is
    perfectly willing to skip the native build when only a property changed. That would ship
    a GL3 build under a Vulkan name - the exact failure the release rule calls out - and
    nothing else in the chain would notice. Two APKs whose libraries hash the same are that
    failure."""
    names = run(['unzip', '-Z1', str(apk)]).split()
    h = hashlib.sha256()
    for n in sorted(n for n in names if n.startswith('lib/') and n.endswith('.so')):
        h.update(subprocess.run(['unzip', '-p', str(apk), n], capture_output=True).stdout)
    return h.hexdigest()

def build_android(v):
    ks = KEYS / 'revc.keystore'
    if not ks.exists():
        sys.exit(f'!! no signing key: {ks}')
    env = {'REVC_KEYSTORE': str(ks), 'REVC_KEYSTORE_PASSWORD': 'android',
           'REVC_KEY_ALIAS': 'revc', 'REVC_KEY_PASSWORD': 'android',
           'GITVERSE_REF_NAME': 'v' + v, 'ANDROID_SDK_ROOT': str(SDK), 'ANDROID_HOME': str(SDK)}
    run(['bash', 'android/setup_libs.sh'], env=env)
    builtnative = {}
    for flavor, task in (('stock', 'Stock'), ('ragdoll', 'Ragdoll')):
        for abi in ('arm64-v8a', 'armeabi-v7a'):
            # -PrevcVulkan builds the Vulkan backend instead of GLES3. 64-bit only, and
            # arm64-v8a is the only 64-bit ABI here.
            for vk, btag in ((False, ''), (True, '-vulkan')) if abi == 'arm64-v8a' else ((False, ''),):
                run(['./gradlew', f'assemble{task}Release', '--no-daemon',
                     f'-PrevcAbi={abi}'] + (['-PrevcVulkan'] if vk else []) +
                    ['-x', f'lintVital{task}Release'],
                    cwd=ROOT / 'android/launcher', env=env)
                apk = ROOT / f'android/launcher/app/build/outputs/apk/{flavor}/release/app-{flavor}-release.apk'
                tag = '-jolt' if flavor == 'ragdoll' else ''
                dest = OUT / f'reVC-{v}{tag}{btag}-android-{abi}.apk'
                shutil.copy(apk, dest)
                # The fallback to the debug key is silent by design — the signer has to be
                # looked at, not assumed. The release reVC one: B8:66:29:9D…
                certs = run([str(next(SDK.glob('build-tools/*/apksigner'))), 'verify',
                             '--print-certs', str(dest)])
                fp = next((l.split(':', 1)[1].strip() for l in certs.splitlines()
                           if 'SHA-256 digest' in l), '?')
                print(f'   {dest.name}: {fp[:23]}…')
                if not fp.lower().startswith('b866299d'):
                    sys.exit('!! the APK is NOT signed with the release key — no release from this')
                nat = apk_native_hash(dest)
                if btag and nat == builtnative.get((flavor, abi)):
                    sys.exit(f'!! {dest.name} carries the same native libraries as the GL3 one'
                             ' — gradle skipped the native build, so this is not a Vulkan APK')
                builtnative[(flavor, abi)] = nat

def build_switch(v):
    """Both Switch variants. The build runs under bwrap — switch-build.sh says why."""
    for ragdoll, tag in (('OFF', ''), ('ON', '-jolt')):
        shutil.rmtree(ROOT / 'build-switch', ignore_errors=True)
        run(['tools/switch-build.sh'], env={'REVC_RAGDOLL': ragdoll})
        pkg = next((ROOT / 'build-switch').glob('*.tar.xz'))
        shutil.move(str(pkg), OUT / f'reVC-{v}{tag}-switch-aarch64.tar.xz')

# --- upload ---------------------------------------------------------------------------

# The Vulkan files are 64-bit only: no 32-bit Windows, no armeabi-v7a, no Switch (the
# backend has never been built there), and no arm64 Linux (that sysroot has no Vulkan).
EXPECTED = lambda v: {
    f'reVC-{v}-gamefiles.zip',
    f'reVC-{v}-linux-x86_64.tar.xz', f'reVC-{v}-jolt-linux-x86_64.tar.xz',
    f'reVC-{v}-vulkan-linux-x86_64.tar.xz', f'reVC-{v}-jolt-vulkan-linux-x86_64.tar.xz',
    f'reVC-{v}-linux-aarch64.tar.xz', f'reVC-{v}-jolt-linux-aarch64.tar.xz',
    f'reVC-{v}-win-x64.zip', f'reVC-{v}-jolt-win-x64.zip',
    f'reVC-{v}-vulkan-win-x64.zip', f'reVC-{v}-jolt-vulkan-win-x64.zip',
    f'reVC-{v}-win-x86.zip', f'reVC-{v}-jolt-win-x86.zip',
    f'reVC-{v}-switch-aarch64.tar.xz', f'reVC-{v}-jolt-switch-aarch64.tar.xz',
    f'reVC-{v}-android-arm64-v8a.apk', f'reVC-{v}-android-armeabi-v7a.apk',
    f'reVC-{v}-vulkan-android-arm64-v8a.apk',
    f'reVC-{v}-jolt-android-arm64-v8a.apk', f'reVC-{v}-jolt-android-armeabi-v7a.apk',
    f'reVC-{v}-jolt-vulkan-android-arm64-v8a.apk',
}

def notes(tag, fatal=True):
    """The tag's message, which is where the release notes live.

    Nothing carries it across on its own: the release is created from a JSON document and
    the API never looks at git, so a release built from a properly annotated tag still came
    out reading "the notes are written before publishing" until this was passed through. It
    is read BEFORE anything is built, because the alternative is finding out once twenty-one
    files are already uploaded.

    A dry run says the same thing and carries on rather than stopping: catching this is
    exactly what a dry run is for, and the tag it will be published under does not have to
    exist yet when one is made."""
    body = run(['git', 'tag', '-l', '--format=%(contents)', tag]).rstrip('\n')
    if len(body.strip()) < 200:
        complaint = (f'!! the tag {tag} carries no notes ({len(body.strip())} chars).\n'
                     '   git tag -a --cleanup=verbatim -F <file> <tag> - and verbatim matters:\n'
                     '   without it git reads every line starting with # as a comment and drops\n'
                     '   it, which takes all the headings out of the notes.')
        if fatal:
            sys.exit(complaint)
        print(complaint)
        return ''
    return body

def publish(tag, v, files, body_text):
    code, body = api('GET', f'/repos/{REPO}/releases/tags/{tag}')
    if code == '200':
        rid = json.loads(body)['id']
        print(f'   release already exists, id={rid}')
        # A rerun re-sends the notes: the tag may have been re-annotated since, and the
        # release is a draft until someone reads it anyway.
        api('PATCH', f'/repos/{REPO}/releases/{rid}', extra=[
            '-H', 'Content-Type: application/json',
            '-d', json.dumps({'body': body_text})])
    else:
        code, body = api('POST', f'/repos/{REPO}/releases', extra=[
            '-H', 'Content-Type: application/json',
            '-d', json.dumps({'tag_name': tag, 'name': tag, 'draft': True,
                              'body': body_text})])
        if code not in ('200', '201'):
            sys.exit(f'!! the release was not created: {code} {body[:200]}')
        rid = json.loads(body)['id']
        print(f'   release created, id={rid}')
    code, body = api('GET', f'/repos/{REPO}/releases/{rid}/assets')
    have = {a['name'] for a in json.loads(body)} if code == '200' else set()
    for f in sorted(files):
        if f.name in have:
            print(f'   {f.name}: already uploaded'); continue
        code, body = api('POST',
                         f'/repos/{REPO}/releases/{rid}/assets?name={urllib.parse.quote(f.name)}',
                         extra=['-F', f'attachment=@{f}'])
        print(f'   {f.name}: {"ok" if code in ("200", "201") else "ERROR " + code}')
    # "ok" is the upload's word for it; the size is the server's. One asset once landed at
    # zero bytes with a 201 beside it.
    code, body = api('GET', f'/repos/{REPO}/releases/{rid}/assets')
    if code == '200':
        stored = {a['name']: a.get('size', 0) for a in json.loads(body)}
        for f in sorted(files):
            if stored.get(f.name) != f.stat().st_size:
                print(f'   !! {f.name}: {stored.get(f.name)} stored, {f.stat().st_size} local')
    # And the notes, for the same reason the sizes are checked: what the server holds is
    # the only thing that matters, and the write's own answer is not it.
    code, body = api('GET', f'/repos/{REPO}/releases/tags/{tag}')
    held = json.loads(body).get('body', '') if code == '200' else ''
    if held.strip() != body_text.strip():
        print(f'   !! the notes did not stick: {len(held)} chars stored, {len(body_text)} sent')
    else:
        print(f'   notes: {len(held)} chars, {held.count(chr(10) + "## ")} headings')

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('tag', help='e.g. v0.4.3')
    ap.add_argument('--dry-run', action='store_true', help='build, but do not upload')
    ap.add_argument('--only', default='linux,windows,android,switch')
    a = ap.parse_args()
    if not a.tag.startswith('v'):
        sys.exit('!! the tag has to start with v')
    v = a.tag[1:]
    only = set(a.only.split(','))

    if run(['git', 'status', '--porcelain']).strip():
        sys.exit('!! the working tree is dirty — the version in the binary would lie')
    # Before the first compiler runs, not after the last upload.
    body_text = notes(a.tag, fatal=not a.dry_run)
    OUT.mkdir(exist_ok=True)

    steps = [('linux', build_linux), ('windows', build_windows),
             ('android', build_android), ('switch', build_switch)]
    for name, fn in steps:
        if name in only:
            print(f'== {name}'); fn(v)

    # Only this version's files are uploaded. dist/ is not emptied between releases, so
    # it still holds the previous one's - and the whole directory used to go up, which
    # would have attached eleven files of another branch's release to this one. They were
    # named as unexpected and then sent anyway.
    present = sorted(p for p in OUT.iterdir() if p.is_file())
    expected = EXPECTED(v)
    files = [p for p in present if p.name in expected]
    missing = expected - {p.name for p in files}
    extra = {p.name for p in present} - expected
    for m in sorted(missing): print(f'   MISSING: {m}')
    for e in sorted(extra):   print(f'   left over from another release, not uploaded: {e}')
    print(f'== built {len(files)} files, {len(missing)} missing')

    if a.dry_run:
        print('== --dry-run: not uploading'); return
    if missing:
        sys.exit('!! the set is incomplete — nothing to upload')
    print('== uploading')
    publish(a.tag, v, files, body_text)

if __name__ == '__main__':
    main()
