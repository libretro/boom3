#!/bin/sh
# compile.sh: the Direct3D renderers' shader bytecode, from the same GLSL
# the Vulkan renderer draws with.
#
# The pictures have to match, so the shaders are not written twice: the
# sources under neo/renderer/vk/shaders are compiled to SPIR-V exactly as
# tools/vk_shaders/compile.sh compiles them, cross-compiled to HLSL, and
# assembled into the bytecode each Direct3D renderer carries - DXBC for
# D3D11, DXIL for D3D12.  Run after changing anything under
# neo/renderer/vk/shaders and commit the output; the core itself links
# nothing of the shader toolchain.
#
# What the core carries is bytecode and nothing else: DXBC for D3D11, DXIL
# for D3D12.  HLSL exists only as something fxc and dxc have to be handed -
# neither takes SPIR-V - so it is written into a temporary directory and
# deleted with it.  No HLSL is written into the tree, and none ships.
#
# The stages, and where each can run:
#
#   GLSL  -> SPIR-V   glslangValidator      anywhere
#   SPIR-V-> HLSL     spirv-cross           anywhere   (temporary)
#   HLSL  -> DXBC     fxc, or               Windows only
#                     vkd3d-compiler        anywhere (vkd3d 2.1 or later:
#                                           earlier ones lack intrinsics
#                                           the display transform uses)
#   HLSL  -> DXIL     dxc                   anywhere to compile, Windows
#                                           to sign (dxil.dll); D3D12 will
#                                           not load unsigned bytecode
#                                           outside developer mode
#
# fxc is used where it is on the path, vkd3d-compiler otherwise, and each
# generated header says which made it.  D3D11 gets the vertex and pixel
# shaders only: its backend builds no shadow volumes on the GPU, so the
# compute shaders are DXIL's alone.  Pass stages=cross to stop before the
# bytecode deliberately, which is what CI's check does.
#
#   ./compile.sh [stages=cross|all]      from tools/d3d_shaders
set -e
here=$(cd "$(dirname "$0")" && pwd)
src="$here/../../neo/renderer/vk/shaders"
dxbcout="$here/../../neo/renderer/d3d11/dxbc"
dxilout="$here/../../neo/renderer/d3d12/dxil"

stages=all
dxbc_cc=
dxbc_by=
for arg in "$@"; do
	case $arg in
		stages=*) stages=${arg#stages=} ;;
		*) echo "unknown argument: $arg" >&2; exit 2 ;;
	esac
done

have() { command -v "$1" > /dev/null 2>&1; }

have glslangValidator || { echo "glslangValidator not found (glslang-tools)" >&2; exit 1; }
have spirv-cross     || { echo "spirv-cross not found (spirv-cross)" >&2; exit 1; }
if [ "$stages" = all ]; then
	if have fxc; then
		dxbc_cc=fxc
		dxbc_by="fxc"
	elif have vkd3d-compiler && vkd3d-compiler --print-source-types 2>/dev/null | grep -q '^ *hlsl '; then
		dxbc_cc=vkd3d
		dxbc_by=$(vkd3d-compiler --version | sed 's/^vkd3d shader compiler version /vkd3d-compiler /')
	else
		echo "note: neither fxc nor an HLSL-capable vkd3d-compiler found, DXBC not built" >&2
	fi
	have dxc || echo "note: dxc not found, DXIL not built" >&2
fi

tmp=$(mktemp -d)
hlsltmp="$tmp/hlsl"
mkdir -p "$hlsltmp"
trap 'rm -rf "$tmp"' EXIT

# The variants, and the stage each is.  This is tools/vk_shaders/compile.sh's
# list with the stage named, because fxc and dxc want a profile and the
# file extension does not reach them.
#
# name  source  stage  defines
variants="
zfill_vert zfill.vert vs
zfill_opaque_frag zfill.frag ps -DALPHA_TEST=0 -DCLIP=0
zfill_alpha_frag zfill.frag ps -DALPHA_TEST=1 -DCLIP=0
zfill_clip_frag zfill.frag ps -DALPHA_TEST=1 -DCLIP=1
diffuse_vert diffuse.vert vs
diffuse_frag diffuse.frag ps -DGUI=0
diffuse_gui_frag diffuse.frag ps -DGUI=1
skybox_vert cube.vert vs -DMODE=0
reflect_vert cube.vert vs -DMODE=1
diffuse_cube_vert cube.vert vs -DMODE=2
cube_frag cube.frag ps
blit_vert blit.vert vs
blit_frag blit.frag ps
interaction_vert interaction.vert vs -DPHONG=0
interaction_frag interaction.frag ps -DPHONG=0
interaction_phong_vert interaction.vert vs -DPHONG=1
interaction_phong_frag interaction.frag ps -DPHONG=1
shadow_vert shadow.vert vs
shadow_frag shadow.frag ps
fog_vert fog.vert vs -DBLEND=0
blendlight_vert fog.vert vs -DBLEND=1
fog_frag fog.frag ps
softparticle_frag softparticle.frag ps
softparticle_keep_frag softparticle.frag ps -DDROP=0
heathaze_vert heathaze.vert vs
heathaze_frag heathaze.frag ps -DMASK=0
heathaze_mask_frag heathaze.frag ps -DMASK=1
heathaze_mask_vertex_frag heathaze.frag ps -DMASK=2
colorprocess_vert colorprocess.vert vs
colorprocess_frag colorprocess.frag ps
bumpyenv_vert bumpyenv.vert vs
bumpyenv_frag bumpyenv.frag ps
hdr_bright_frag hdr_bright.frag ps
hdr_down_frag hdr_down.frag ps
hdr_down_karis_frag hdr_down_karis.frag ps
hdr_up_frag hdr_up.frag ps
hdr_blur_frag hdr_blur.frag ps
hdr_composite_frag hdr_composite.frag ps -DINPLACE=0
hdr_composite_inplace_frag hdr_composite.frag ps -DINPLACE=1
lowres_down_frag lowres_down.frag ps
lowres_mark_frag lowres_mark.frag ps
lowres_composite_frag lowres_composite.frag ps
shadow_caps_comp shadow_caps.comp cs -DDENORM=0
shadow_caps_ftz_comp shadow_caps.comp cs -DDENORM=1
shadow_caps_preserve_comp shadow_caps.comp cs -DDENORM=2
shadow_sil_comp shadow_sil.comp cs
"

# the glslang stage name for a profile
glsl_stage() {
	case $1 in
		vs) echo vert ;;
		ps) echo frag ;;
		cs) echo comp ;;
	esac
}

# Emit a bytecode file as the C array the core carries, in the shape
# tools/vk_shaders/compile.sh emits SPIR-V in.
emit() {
	# emit <file> <symbol> <out.h> <provenance> [<built by> <source hash>]
	{
		echo "/* $4 - made by tools/d3d_shaders/compile.sh, do not edit"
		[ -n "$5" ] && echo " * built by: $5"
		[ -n "$6" ] && echo " * source-sha256: $6"
		echo " */"
		echo "static const unsigned char $2[] = {"
		od -An -tx1 -v -w16 "$1" | sed 's/ \([0-9a-f][0-9a-f]\)/ 0x\1,/g'
		echo "};"
	} > "$3"
}

count=0
echo "$variants" | while read -r name file profile defines; do
	[ -z "$name" ] && continue
	stage=$(glsl_stage "$profile")

	glslangValidator -V --target-env vulkan1.0 -S "$stage" -I"$src" $defines \
		-o "$tmp/$name.spv" "$src/$file" > "$tmp/log" 2>&1 \
		|| { echo "$name: GLSL to SPIR-V failed"; cat "$tmp/log"; exit 1; }

	# D3D11 takes shader model 5.0, D3D12 6.0; the HLSL differs between
	# them, so each is cross-compiled for its own model.
	spirv-cross --hlsl --shader-model 50 --output "$hlsltmp/$name.sm50.hlsl" "$tmp/$name.spv" \
		> "$tmp/log" 2>&1 || { echo "$name: SPIR-V to HLSL (SM 5.0) failed"; cat "$tmp/log"; exit 1; }
	spirv-cross --hlsl --shader-model 60 --output "$hlsltmp/$name.sm60.hlsl" "$tmp/$name.spv" \
		> "$tmp/log" 2>&1 || { echo "$name: SPIR-V to HLSL (SM 6.0) failed"; cat "$tmp/log"; exit 1; }

	if [ "$stages" = cross ]; then
		echo "$name: cross-compiled"
		continue
	fi

	if [ -n "$dxbc_cc" ] && [ "$profile" != cs ]; then
		mkdir -p "$dxbcout"
		if [ "$dxbc_cc" = fxc ]; then
			fxc /nologo /T "${profile}_5_0" /E main /O3 /Fo "$tmp/$name.dxbc" \
				"$hlsltmp/$name.sm50.hlsl" > "$tmp/log" 2>&1 \
				|| { echo "$name: HLSL to DXBC failed"; cat "$tmp/log"; exit 1; }
		else
			vkd3d-compiler -x hlsl -b dxbc-tpf -p "${profile}_5_0" -e main \
				-o "$tmp/$name.dxbc" "$hlsltmp/$name.sm50.hlsl" > "$tmp/log" 2>&1 \
				|| { echo "$name: HLSL to DXBC failed"; cat "$tmp/log"; exit 1; }
		fi
		emit "$tmp/$name.dxbc" "dxbc_$name" "$dxbcout/$name.h" "$file $defines" \
			"$dxbc_by" "$(python3 "$here/dxbc.py" srchash "$file" $defines)"
	fi

	if have dxc; then
		mkdir -p "$dxilout"
		dxc -nologo -T "${profile}_6_0" -E main -O3 -Fo "$tmp/$name.dxil" \
			"$hlsltmp/$name.sm60.hlsl" > "$tmp/log" 2>&1 \
			|| { echo "$name: HLSL to DXIL failed"; cat "$tmp/log"; exit 1; }
		emit "$tmp/$name.dxil" "dxil_$name" "$dxilout/$name.h" "$file $defines"
	fi

	echo "$name: $(stat -c %s "$tmp/$name.spv") bytes SPIR-V"
done

# The D3D11 program table, from the Vulkan backend's, and a look over what
# was just written.
if [ -n "$dxbc_cc" ]; then
	python3 "$here/dxbc.py" index
	python3 "$here/dxbc.py" check
fi

# the trap removes $tmp, and the HLSL inside it with it
echo "done"
