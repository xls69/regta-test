#!/usr/bin/env bash
# Prepares everything for a Linux aarch64 build on this (x86_64) machine, without root.
#
# In release file names the architecture is called what the platform itself calls it:
# `aarch64`, the way uname prints it. Debian calls that same architecture `arm64`, and inside
# — in package paths and in the sysroot — that is the word that turns up. The discrepancy is
# theirs, not ours.
#
#     tools/linux-arm64-sysroot.sh          # toolchain + sysroot, idempotent
#     tools/linux-arm64-sysroot.sh --check  # check only
#
# The compiler is the system clang with `--target=aarch64-linux-gnu`, not a separate cross
# gcc. Not by preference: with the Bootlin toolchain the build died inside its own libstdc++
# (`cannot convert <brace-enclosed initializer list> to unsigned int` in std_mutex.h), because
# its headers are built against ITS glibc while we were compiling against Debian's glibc from
# the sysroot. Clang is not tied to a libc of its own, so everything — libc, libstdc++, the
# game's libraries — comes from one place.
#
# Sysroot: Debian arm64 packages unpacked without root (a .deb is ar+tar).
#
# Debian's absolute symlinks (`/lib/aarch64-linux-gnu/libfoo.so.1`) point, once unpacked, into
# OUR system, where no such files exist — and the linker then silently fails to find the
# library. So at the end they are rewritten as relative.
set -eu

PREFIX="${ARM64_PREFIX:-$HOME/arm64}"
SYSROOT="$PREFIX/sysroot"
SUITE=bookworm
MIRROR=https://deb.debian.org/debian

# What this game's cmake looks for, plus the transitive -dev packages that carry headers.
# libc6-dev and linux-libc-dev are no luxury: the sysroot REPLACES the toolchain's own, and
# without them the linker cannot even find Scrt1.o and crti.o. It also means the whole build
# goes against one and the same glibc — the one on the target machine.
PKGS="libc6 libc6-dev linux-libc-dev libstdc++-12-dev libgcc-12-dev libgcc-s1 libstdc++6 libglfw3-dev libglfw3 libopenal-dev libopenal1 libmpg123-dev libmpg123-0
      libsndfile1-dev libsndfile1 libgl-dev libgl1 libglx-dev libglvnd-dev libopengl-dev
      libx11-dev libx11-6 libxext-dev libxext6 libxrandr-dev libxrandr2 libxinerama-dev
      libxinerama1 libxcursor-dev libxcursor1 libxi-dev libxi6 libxrender-dev libxrender1
      libxfixes-dev libxfixes3 libxau-dev libxau6 libxdmcp-dev libxdmcp6 libxcb1-dev libxcb1
      x11proto-dev xorg-sgml-doctools libvorbis-dev libvorbisenc2 libvorbis0a libogg-dev
      libogg0 libflac-dev libflac12 libopus-dev libopus0 libmp3lame-dev libmp3lame0
      libmpg123-0 libwayland-dev libwayland-client0 libwayland-cursor0 libwayland-egl1
      libxkbcommon-dev libxkbcommon0 libdecor-0-dev libdecor-0-0"

ok()   { printf '  \033[32m✓\033[0m %s\n' "$1"; }
miss() { printf '  \033[31m✗\033[0m %s\n' "$1"; }

if [ "${1:-}" = --check ]; then
	echo "== Linux arm64 cross build"
	command -v clang >/dev/null && ok "clang: $(clang --version | head -1)" || miss "clang not installed"
	command -v ld.lld >/dev/null && ok "ld.lld" || miss "lld not installed"
	for f in usr/include/GLFW/glfw3.h usr/include/AL/al.h \
	         usr/include/aarch64-linux-gnu/mpg123.h usr/include/sndfile.h; do
		[ -e "$SYSROOT/$f" ] && ok "${f##*/}" || miss "$f"
	done
	exit 0
fi

mkdir -p "$PREFIX"


echo "== sysroot from Debian $SUITE/arm64 packages"
mkdir -p "$SYSROOT" "$PREFIX/debs"
idx="$PREFIX/Packages"
[ -s "$idx" ] || curl -sSL "$MIRROR/dists/$SUITE/main/binary-arm64/Packages.xz" | xz -d > "$idx"

python3 - "$idx" "$PREFIX/debs" "$MIRROR" $PKGS <<'PY'
import sys, os, urllib.request
idx, outdir, mirror, *want = sys.argv[1:]
pkgs, cur = {}, {}
for line in open(idx, encoding='utf-8', errors='ignore'):
    if line.strip():
        if ':' in line and not line.startswith(' '):
            k, _, v = line.partition(':')
            cur[k.strip()] = v.strip()
    else:
        if 'Package' in cur:
            pkgs[cur['Package']] = cur
        cur = {}
missing = [p for p in want if p not in pkgs]
for p in missing:
    print('   not in the index:', p)
todo = [p for p in want if p in pkgs]
for name in todo:
    fn = pkgs[name]['Filename']
    dest = os.path.join(outdir, os.path.basename(fn))
    if not os.path.exists(dest):
        urllib.request.urlretrieve(f'{mirror}/{fn}', dest)
print(f'   packages: {len(todo)}, downloaded into {outdir}')
PY

cd "$PREFIX/debs"
for d in *.deb; do
	rm -rf "$PREFIX/x" && mkdir -p "$PREFIX/x"
	( cd "$PREFIX/x" && ar x "$PREFIX/debs/$d" && tar -xf data.tar.* )
	cp -a "$PREFIX/x"/. "$SYSROOT"/ 2>/dev/null || true
done
rm -rf "$PREFIX/x"

# Absolute symlinks -> relative, or the linker wanders off into our own system.
echo "== fixing symlinks"
fixed=0
while IFS= read -r -d '' l; do
	t=$(readlink "$l")
	case "$t" in
		/*) rel=$(realpath -m --relative-to="$(dirname "$l")" "$SYSROOT$t")
		    ln -sfn "$rel" "$l"; fixed=$((fixed+1)) ;;
	esac
done < <(find "$SYSROOT" -type l -print0)
echo "   rewritten: $fixed"

cat > "$PREFIX/toolchain-arm64.cmake" <<EOF
# Linux arm64 cross build: system clang + a sysroot from Debian packages.
set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR aarch64)
set(CMAKE_C_COMPILER   clang)
set(CMAKE_CXX_COMPILER clang++)
set(CMAKE_C_COMPILER_TARGET   aarch64-linux-gnu)
set(CMAKE_CXX_COMPILER_TARGET aarch64-linux-gnu)
set(CMAKE_AR llvm-ar)
set(CMAKE_RANLIB llvm-ranlib)
set(CMAKE_SYSROOT $SYSROOT)
# Headers and libraries come ONLY from the sysroot: otherwise cmake finds the host's x86_64
# ones and builds something that will not link, complaining at the very end.
set(CMAKE_FIND_ROOT_PATH $SYSROOT)
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
# Debian puts some headers in a multiarch subdirectory (mpg123.h is one), and a compiler with
# --sysroot does not look there by itself: that is THEIR compiler's configuration, and ours is
# a different one.
include_directories(SYSTEM $SYSROOT/usr/include/aarch64-linux-gnu)
# lld: the system ld is built for x86_64 and will not link arm64; the llvm one serves every
# target. The paths are there because Debian keeps both the libraries and the startup objects
# (Scrt1.o, crti.o) in a multiarch directory the linker does not search by itself.
#
# The flags go into CMAKE_*_FLAGS_INIT, not only into CMAKE_EXE_LINKER_FLAGS_INIT: the latter
# never reaches the compiler test cmake runs FIRST, and that test fails on the system ld long
# before the game is reached. To the clang driver these switches are harmless at compile time.
set(_arm64_flags "-fuse-ld=lld -B$SYSROOT/usr/lib/aarch64-linux-gnu -L$SYSROOT/usr/lib/aarch64-linux-gnu -L$SYSROOT/lib/aarch64-linux-gnu -L$SYSROOT/usr/lib/gcc/aarch64-linux-gnu/12")
set(CMAKE_C_FLAGS_INIT   "\${_arm64_flags}")
set(CMAKE_CXX_FLAGS_INIT "\${_arm64_flags}")
set(CMAKE_EXE_LINKER_FLAGS_INIT "\${_arm64_flags}")
set(ENV{PKG_CONFIG_LIBDIR} $SYSROOT/usr/lib/aarch64-linux-gnu/pkgconfig:$SYSROOT/usr/share/pkgconfig)
EOF
ok "sysroot ready: $PREFIX/toolchain-arm64.cmake"
