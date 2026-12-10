#!/usr/bin/env bash
# Installs and checks everything this machine builds a release with. Idempotent: whatever is
# already in place is left alone. Meant for a new PC or a reinstalled system.
#
#     tools/setup-toolchains.sh          # check, and fetch what is missing
#     tools/setup-toolchains.sh --check  # check only, change nothing
#
# What the system has to provide first (from the distro's package manager):
#     cmake ninja mingw-w64 fakeroot bwrap(bubblewrap) curl unzip zip xz git jdk17-openjdk
# The Android SDK comes from Android Studio or from sdkmanager; the NDK version is pinned in
# android/launcher/app/build.gradle and is only verified here.
set -eu

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
PREFIX="${DEVKITPRO_PREFIX:-$HOME/devkitpro}"
DKP="$PREFIX/opt/devkitpro"
SDK="${ANDROID_SDK_ROOT:-$HOME/Android/Sdk}"
CHECK_ONLY=0
[ "${1:-}" = --check ] && CHECK_ONLY=1

# pkg.devkitpro.org and apt.devkitpro.org answer 403 to a client without a browser
# User-Agent. It is not a block: their own installer goes out as `wget -U "dkp apt"`.
UA='Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/140.0 Safari/537.36'
DEB_URL='https://apt.devkitpro.org/pool/main/devkitpro-pacman_6.0.1-2_amd64.deb'
# Everything the Switch build turned out to need, by name: the switch-dev group plus
# graphics and sound.
DKP_PKGS='switch-dev switch-glfw switch-mesa switch-libdrm_nouveau switch-glm
          switch-openal-soft switch-mpg123 switch-libvorbis switch-libogg'

ok()   { printf '  \033[32m✓\033[0m %s\n' "$1"; }
miss() { printf '  \033[31m✗\033[0m %s\n' "$1"; }

need_host_tools() {
	echo "== host tools"
	local missing=0
	for t in cmake ninja x86_64-w64-mingw32-g++ i686-w64-mingw32-g++ fakeroot bwrap curl unzip zip java git; do
		if command -v "$t" >/dev/null; then ok "$t"; else miss "$t — install it with the package manager"; missing=1; fi
	done
	return $missing
}

check_android() {
	echo "== Android SDK ($SDK)"
	local ndk
	# ndkVersion in build.gradle is written in SINGLE quotes, not double — the search has to
	# accept both, or the check silently skips the NDK and reports all is well.
	ndk=$(grep -oE "ndkVersion +['\"][^'\"]+" "$ROOT/android/launcher/app/build.gradle" | grep -oE '[0-9.]+' || true)
	[ -d "$SDK" ] && ok "SDK present" || { miss "no SDK — Android Studio or sdkmanager"; return 1; }
	[ -n "$ndk" ] && { [ -d "$SDK/ndk/$ndk" ] && ok "NDK $ndk" || miss "NDK $ndk not installed: sdkmanager \"ndk;$ndk\""; }
	ls "$SDK"/build-tools/*/apksigner >/dev/null 2>&1 && ok "build-tools with apksigner" || miss "build-tools"
}

install_devkitpro() {
	echo "== devkitPro ($DKP)"
	if [ -x "$DKP/devkitA64/bin/aarch64-none-elf-g++" ]; then
		ok "devkitA64 already installed: $("$DKP/devkitA64/bin/aarch64-none-elf-g++" --version | head -1)"
	else
		[ "$CHECK_ONLY" = 1 ] && { miss "no devkitA64"; return 0; }
		echo "   installing into a user prefix — no sudo required"
		local tmp; tmp=$(mktemp -d)
		curl -sSL -A "$UA" -o "$tmp/dkp.deb" "$DEB_URL"
		( cd "$tmp" && ar x dkp.deb && mkdir -p x && tar -C x -xf data.tar.* )
		mkdir -p "$PREFIX"
		cp -r "$tmp/x/opt/devkitpro/"* "$PREFIX/" 2>/dev/null || true
		mkdir -p "$PREFIX/pacman/etc" "$PREFIX/pacman/var/lib/pacman" "$PREFIX/pacman/var/cache/pacman/pkg"
		cat > "$PREFIX/pacman/etc/pacman.conf" <<EOF
[options]
Architecture = auto
XferCommand = /usr/bin/curl -L -C - -f -A '$UA' -o %o %u
SigLevel = Never

[dkp-libs]
Server = https://pkg.devkitpro.org/packages

[dkp-linux]
Server = https://pkg.devkitpro.org/packages/linux/\$arch
EOF
		# pacman refuses to run as anyone but root even with --root, hence fakeroot.
		# The download sometimes breaks on TLS — hence three attempts, which are idempotent.
		local pac=("$PREFIX/pacman/bin/pacman" --config "$PREFIX/pacman/etc/pacman.conf"
		           --root "$PREFIX" --dbpath "$PREFIX/pacman/var/lib/pacman"
		           --cachedir "$PREFIX/pacman/var/cache/pacman/pkg" --noconfirm)
		fakeroot "${pac[@]}" -Sy >/dev/null 2>&1 || true
		local i
		for i in 1 2 3; do
			# shellcheck disable=SC2086
			fakeroot "${pac[@]}" -S $DKP_PKGS >/dev/null 2>&1 || true
			[ -f "$DKP/portlibs/switch/lib/libopenal.a" ] && break
			echo "   attempt $i came back short of packages, retrying"
		done
		rm -rf "$tmp"
		[ -x "$DKP/devkitA64/bin/aarch64-none-elf-g++" ] && ok "devkitA64 installed" || { miss "install failed"; return 1; }
	fi
	for f in portlibs/switch/lib/libopenal.a portlibs/switch/lib/libmpg123.a \
	         portlibs/switch/lib/cmake/glfw3 portlibs/switch/bin/aarch64-none-elf-cmake; do
		[ -e "$DKP/$f" ] && ok "${f##*/}" || miss "$f — fetch it: pacman -S $DKP_PKGS"
	done
	# The toolchain refers to /opt/devkitpro by absolute path, so the build goes through
	# tools/switch-build.sh, which binds the prefix there with bwrap. No privileges.
	echo "   to build: tools/switch-build.sh (bwrap binds the prefix onto /opt/devkitpro)"
}

check_keys() {
	echo "== Android signing key"
	local ks="$HOME/.archives/revc-signing-keys-2026-08-12/revc.keystore"
	[ -f "$ks" ] && ok "keystore present" || miss "no $ks — get it out of the archive"
}

need_host_tools || true
check_android || true
install_devkitpro || true
check_keys || true
echo
echo "Build the whole release: tools/release-build.py vX.Y.Z --dry-run"
