#!/bin/sh
# Make the two things a mingw cross build needs for Vulkan, neither of which mingw-w64
# ships and neither of which belongs in the repository.
#
#   headers - the Vulkan headers are platform-independent, so the system's own are the
#             right ones. They cannot simply be included with -I/usr/include: that
#             would put glibc's stdio.h ahead of mingw's. So they are copied into a
#             directory that holds nothing else.
#   libvulkan-1.a - an import library for vulkan-1.dll, which is what the Vulkan loader
#             is called on Windows. dlltool builds one from a list of names; the list
#             comes from the headers, and importing a name the DLL does not export
#             costs nothing unless something references it.
#
# Run it once per machine; the output lives outside the tree and is not tracked.
set -e

src="${VULKAN_HEADERS:-/usr/include}"
out="${1:-$PWD/build-win-vulkan}"
triple="${TRIPLE:-x86_64-w64-mingw32}"

[ -f "$src/vulkan/vulkan_core.h" ] || {
	echo "no Vulkan headers in $src - install them, or set VULKAN_HEADERS" >&2
	exit 1
}

rm -rf "$out"
mkdir -p "$out/include" "$out/lib"
cp -r "$src/vulkan" "$out/include/"
[ -d "$src/vk_video" ] && cp -r "$src/vk_video" "$out/include/"

{
	echo "LIBRARY vulkan-1.dll"
	echo "EXPORTS"
	grep -hoE 'VKAPI_CALL vk[A-Za-z0-9]+' "$out/include/vulkan/vulkan_core.h" \
		"$out/include/vulkan/vulkan_win32.h" | awk '{print $2}' | sort -u
} > "$out/vulkan-1.def"

"$triple-dlltool" -d "$out/vulkan-1.def" -l "$out/lib/libvulkan-1.a"
echo "$out: $(grep -c '^vk' "$out/vulkan-1.def") entry points"
