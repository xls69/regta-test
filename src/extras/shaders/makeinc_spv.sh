#!/bin/sh
# Compiles one of the game's Vulkan shaders to SPIR-V, the way makeinc_glsl.sh does
# for the OpenGL ones: the build needs no compiler and the player needs no SDK.
# librw's own shader directory is on the include path, because these share its
# uniform block (common.glsl) - the layout has to match what the backend binds.
#
#   sh makeinc_spv.sh colourfilterVC_vk.frag
set -e
in="$1"
name=$(basename "$in" | tr '.' '_')
mkdir -p obj
glslangValidator --target-env vulkan1.1 -V -I. -I../../../vendor/librw/src/vulkan/shaders \
	"$in" -o "obj/$name.spv"
printf 'static const uint32_t %s_spv[] = {\n' "$name" > "obj/$name.inc"
od -A n -t x4 -v "obj/$name.spv" | sed -e 's/[0-9a-f]\{1,\}/0x&,/g' -e 's/^/\t/' >> "obj/$name.inc"
printf '};\n' >> "obj/$name.inc"
rm "obj/$name.spv"
