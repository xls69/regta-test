#!/usr/bin/env bash
# A Switch build on this machine, without root.
#
# The devkitPro toolchain lives in ~/devkitpro/opt/devkitpro (there is no sudo here, hence
# not /opt). Its own files, however, refer to /opt/devkitpro by ABSOLUTE path — linking goes
# looking for /opt/devkitpro/devkitA64/aarch64-none-elf/lib/libm.a and does not find it. So
# the build runs inside bwrap, with the prefix bound where it is expected: no privileges
# needed and nothing on the system touched.
set -eu
PREFIX="${DEVKITPRO_PREFIX:-$HOME/devkitpro/opt/devkitpro}"
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
[ -d "$PREFIX/devkitA64" ] || { echo "!! no toolchain in $PREFIX"; exit 1; }

# --dev-bind / / hands over the real /opt, where a directory cannot be created without
# privileges. So /opt is covered by a tmpfs of its own, into which both the system packages
# and our prefix are then bound.
exec bwrap --dev-bind / / \
  --tmpfs /opt \
  --dev-bind-try /opt/android-studio /opt/android-studio \
  --bind "$PREFIX" /opt/devkitpro \
  --setenv DEVKITPRO /opt/devkitpro \
  --setenv DEVKITA64 /opt/devkitpro/devkitA64 \
  --setenv PATH "/opt/devkitpro/tools/bin:/opt/devkitpro/devkitA64/bin:$PATH" \
  bash -c '
    set -eu
    cd "'"$ROOT"'"
    /opt/devkitpro/portlibs/switch/bin/aarch64-none-elf-cmake -S. -Bbuild-switch \
      -DREVC_AUDIO=OAL -DLIBRW_PLATFORM=GL3 -DLIBRW_GL3_GFXLIB=GLFW \
      -DREVC_WITH_OPUS=False -DREVC_VENDORED_LIBRW=True -DREVC_INSTALL=True \
      -DREVC_RAGDOLL='"${REVC_RAGDOLL:-ON}"' -DREVC_DEVTOOLS=OFF >/dev/null
    cmake --build build-switch --parallel '"$(nproc)"'
    cd build-switch && cpack
  '
