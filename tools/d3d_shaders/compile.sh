#!/bin/sh
# compile.sh: the Direct3D and deko3d renderers' shader bytecode, from the
# same GLSL the Vulkan renderer draws with.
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
#   HLSL  -> DXIL     dxc, or               anywhere
#   SPIR-V-> DXIL     spirv2dxil            anywhere (Mesa's translator,
#                                           -Dspirv-to-dxil=true; it takes
#                                           the SPIR-V itself, so that path
#                                           has no HLSL in it at all)
#
#   SPIR-V-> GLSL     spirv-cross           anywhere   (temporary)
#   GLSL  -> DKSH     uam, and uam2 for the Switch 2 (ouncebrew's)
#                                           anywhere (devkitPro's compiler
#                                           for the Switch's GPU; it reads
#                                           GL's GLSL, not Vulkan's, which
#                                           is why the SPIR-V goes back to
#                                           GLSL on the way)
#
# Direct3D 9 takes shader model 3 bytecode, which fxc writes (/T vs_3_0).
# vkd3d-compiler writes it too (-b d3dbc), but as of 2.1 not by the rules
# Windows holds a shader to, two constant registers read by one instruction
# among them: Windows makes no such shader, where DXVK and Wine do.  That
# model has no vertex
# index, so the GLSL is compiled once more with D3D9 defined, which gives
# the fullscreen passes their three corners as vertexes; and it has no
# constant buffers, so d3dbc.py writes beside each shader where each
# constant register it reads lies in the engine's blocks.
#
# deko3d takes DKSH and nothing else, so that is what its renderer carries;
# the GLSL uam is handed is a temporary like the HLSL.  A push constant
# block is a uniform block at binding 0 there.  The caps' variants that say
# what becomes of denormals are not made: uam's compute shaders keep them,
# as the CPU does.
#
# D3D12 will not load a DXIL container without its hash.  The hash is the
# DXBC container's own checksum, which is all dxil.dll's "signing" writes
# once its validator has passed the module; dxbc.py sign writes it here, so
# no Windows host is needed for that either.
#
# fxc is used where it is on the path, vkd3d-compiler otherwise, and each
# generated header says which made it.  D3D11 gets the vertex and pixel
# shaders only: its backend builds no shadow volumes on the GPU, so the
# compute shaders are DXIL's alone.  Pass stages=cross to stop before the
# bytecode deliberately, which is what CI's check does.
#
# stages=d3d9 makes Direct3D 9's bytecode alone.
#
#   ./compile.sh [stages=cross|d3d9|all]      from tools/d3d_shaders
set -e
here=$(cd "$(dirname "$0")" && pwd)
src="$here/../../neo/renderer/vk/shaders"
dxbcout="$here/../../neo/renderer/d3d11/dxbc"
dxilout="$here/../../neo/renderer/d3d12/dxil"
dkshout="$here/../../neo/renderer/deko3d/dksh"
dksh2out="$here/../../neo/renderer/deko3d/dksh2"
d3dbcout="$here/../../neo/renderer/d3d9/d3dbc"

stages=all
dxbc_cc=
dxbc_by=
dxil_cc=
dxil_by=
dksh_cc=
dksh_by=
dksh2_cc=
dksh2_by=
d3dbc_cc=
d3dbc_by=
for arg in "$@"; do
	case $arg in
		stages=*) stages=${arg#stages=} ;;
		*) echo "unknown argument: $arg" >&2; exit 2 ;;
	esac
done

have() { command -v "$1" > /dev/null 2>&1; }

have glslangValidator || { echo "glslangValidator not found (glslang-tools)" >&2; exit 1; }
have spirv-cross     || { echo "spirv-cross not found (spirv-cross)" >&2; exit 1; }
if [ "$stages" = d3d9 ]; then
	have fxc || { echo "fxc not found, Direct3D 9 bytecode not built" >&2; exit 1; }
	d3dbc_cc=fxc
	d3dbc_by="fxc"
fi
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
	if have fxc; then
		d3dbc_cc=fxc
		d3dbc_by="fxc"
	else
		echo "note: fxc not found, Direct3D 9 bytecode not built" >&2
	fi
	if have dxc; then
		dxil_cc=dxc
		dxil_by=$(dxc --version 2>/dev/null | head -n 1)
		[ -n "$dxil_by" ] || dxil_by=dxc
	elif have spirv2dxil; then
		dxil_cc=spirv2dxil
		dxil_by="spirv2dxil (Mesa ${MESA_VERSION:-, version not given})"
	else
		echo "note: neither dxc nor spirv2dxil found, DXIL not built" >&2
	fi
	if have uam; then
		dksh_cc=uam
		dksh_by=$(uam --version 2>&1 | head -n 1 | sed 's/ - Built on.*//')
		[ -n "$dksh_by" ] || dksh_by=uam
	else
		echo "note: uam not found, DKSH not built" >&2
	fi
	if have uam2; then
		dksh2_cc=uam2
		dksh2_by=$(uam2 --version 2>&1 | head -n 1 | sed 's/ Built on.*//')
	else
		echo "note: uam2 not found, the Switch 2's DKSH not built" >&2
	fi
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
screen_vert screen.vert vs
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
heathaze_vert heathaze.vert vs -DMASK=0
heathaze_mask_vert heathaze.vert vs -DMASK=1
heathaze_mask_vertex_vert heathaze.vert vs -DMASK=2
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

# spirv2dxil's name for a profile's stage
dxil_stage() {
	case $1 in
		vs) echo vertex ;;
		ps) echo fragment ;;
		cs) echo compute ;;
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

	# Direct3D 9: shader model 3, from the GLSL with D3D9 defined.  No
	# compute, and not the in-place composite, which reads the frame as
	# an input attachment.
	d3d9=
	if [ "$profile" != cs ] && [ "$name" != hdr_composite_inplace_frag ]; then
		d3d9=1
		glslangValidator -V --target-env vulkan1.0 -S "$stage" -I"$src" -DD3D9=1 $defines \
			-o "$tmp/$name.d3d9.spv" "$src/$file" > "$tmp/log" 2>&1 \
			|| { echo "$name: GLSL to SPIR-V (Direct3D 9) failed"; cat "$tmp/log"; exit 1; }
		spirv-cross --hlsl --shader-model 30 --output "$hlsltmp/$name.sm30.hlsl" "$tmp/$name.d3d9.spv" \
			> "$tmp/log" 2>&1 || { echo "$name: SPIR-V to HLSL (SM 3.0) failed"; cat "$tmp/log"; exit 1; }
		# spirv-cross declares VPOS a float4; the model has its x and y
		# alone, and a shader that reads more of it does not compile here
		sed -e 's/^    float4 gl_FragCoord : VPOS;/    float2 gl_FragCoord : VPOS;/' \
			-e 's/^static float4 gl_FragCoord;/static float2 gl_FragCoord;/' \
			-e 's/= stage_input.gl_FragCoord + float4(0.5f, 0.5f, 0.0f, 0.0f)/= stage_input.gl_FragCoord + 0.5f/' \
			"$hlsltmp/$name.sm30.hlsl" > "$tmp/t.hlsl"
		mv "$tmp/t.hlsl" "$hlsltmp/$name.sm30.hlsl"
	fi

	# deko3d's compiler reads GL's GLSL: the bindings stay, the set goes
	dksh=
	case $name in
		*_ftz_comp|*_preserve_comp) ;;
		*)
			dksh=1
			spirv-cross --version 460 --no-es --separate-shader-objects --glsl-emit-push-constant-as-ubo \
				--output "$tmp/$name.glsl" "$tmp/$name.spv" \
				> "$tmp/log" 2>&1 || { echo "$name: SPIR-V to GLSL (deko3d) failed"; cat "$tmp/log"; exit 1; }
			sed 's/^layout(std140) uniform /layout(binding = 0, std140) uniform /' "$tmp/$name.glsl" > "$tmp/t.glsl"
			mv "$tmp/t.glsl" "$tmp/$name.glsl"
			;;
	esac

	if [ "$stages" = cross ]; then
		echo "$name: cross-compiled"
		continue
	fi

	if [ -n "$dksh_cc" ] && [ -n "$dksh" ]; then
		mkdir -p "$dkshout"
		uam -s "$stage" -o "$tmp/$name.dksh" "$tmp/$name.glsl" > "$tmp/log" 2>&1 \
			|| { echo "$name: GLSL to DKSH failed"; cat "$tmp/log"; exit 1; }
		# a warning from uam is a construct the GPU only approximates
		if grep -qi warning "$tmp/log"; then
			echo "$name: uam warned"; cat "$tmp/log"; exit 1
		fi
		emit "$tmp/$name.dksh" "dksh_$name" "$dkshout/$name.h" "$file $defines" \
			"$dksh_by" "$(python3 "$here/dxbc.py" srchash "$file" $defines)"
	fi

	if [ -n "$dksh2_cc" ] && [ -n "$dksh" ]; then
		mkdir -p "$dksh2out"
		uam2 -s "$stage" -o "$tmp/$name.dksh" "$tmp/$name.glsl" > "$tmp/log" 2>&1 \
			|| { echo "$name: GLSL to DKSH (Switch 2) failed"; cat "$tmp/log"; exit 1; }
		if [ -s "$tmp/log" ]; then
			echo "$name: uam2 warned"; cat "$tmp/log"; exit 1
		fi
		emit "$tmp/$name.dksh" "dksh_$name" "$dksh2out/$name.h" "$file $defines" \
			"$dksh2_by" "$(python3 "$here/dxbc.py" srchash "$file" $defines)"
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

	if [ -n "$d3dbc_cc" ] && [ -n "$d3d9" ]; then
		fxc /nologo /T "${profile}_3_0" /E main /O3 /Fo "$tmp/$name.d3dbc" \
			"$hlsltmp/$name.sm30.hlsl" > "$tmp/log" 2>&1 \
			|| { echo "$name: HLSL to shader model 3 failed"; cat "$tmp/log"; exit 1; }
		spirv-cross "$tmp/$name.d3d9.spv" --reflect > "$tmp/$name.json" 2> "$tmp/log" \
			|| { echo "$name: SPIR-V reflection failed"; cat "$tmp/log"; exit 1; }
		python3 "$here/d3dbc.py" emit "$name" "$profile" "$tmp/$name.d3dbc" "$hlsltmp/$name.sm30.hlsl" \
			"$tmp/$name.json" "$file -DD3D9=1 $defines" "$d3dbc_by" \
			"$(python3 "$here/dxbc.py" srchash "$file" $defines -DD3D9=1)"
	fi

	if [ -n "$dxil_cc" ]; then
		mkdir -p "$dxilout"
		if [ "$dxil_cc" = dxc ]; then
			dxc -nologo -T "${profile}_6_0" -E main -O3 -Fo "$tmp/$name.dxil" \
				"$hlsltmp/$name.sm60.hlsl" > "$tmp/log" 2>&1 \
				|| { echo "$name: HLSL to DXIL failed"; cat "$tmp/log"; exit 1; }
		else
			# -m is the minor version: shader model 6.0, which every
			# D3D12 driver takes.  It exits 0 on a failed conversion, so
			# what is checked is that it wrote something.
			rm -f "$tmp/$name.dxil"
			spirv2dxil -s "$(dxil_stage "$profile")" -e main -m 0 \
				-o "$tmp/$name.dxil" "$tmp/$name.spv" > "$tmp/log" 2>&1 || true
			[ -s "$tmp/$name.dxil" ] \
				|| { echo "$name: SPIR-V to DXIL failed"; cat "$tmp/log"; exit 1; }
		fi
		# the container's hash, whoever made it: dxc leaves it for dxil.dll
		# where that is not beside it, spirv2dxil always
		python3 "$here/dxbc.py" sign "$tmp/$name.dxil"
		emit "$tmp/$name.dxil" "dxil_$name" "$dxilout/$name.h" "$file $defines" \
			"$dxil_by" "$(python3 "$here/dxbc.py" srchash "$file" $defines)"
	fi

	echo "$name: $(stat -c %s "$tmp/$name.spv") bytes SPIR-V"
done

# The D3D11 program table, from the Vulkan backend's, and a look over what
# was just written.
if [ -n "$dxbc_cc" ]; then
	python3 "$here/dxbc.py" index d3d11
	python3 "$here/dxbc.py" check d3d11
fi
if [ -n "$dxil_cc" ]; then
	python3 "$here/dxbc.py" index d3d12
	python3 "$here/dxbc.py" check d3d12
fi

if [ -n "$d3dbc_cc" ]; then
	python3 "$here/d3dbc.py" index
	python3 "$here/d3dbc.py" check
fi

if [ -n "$dksh_cc" ]; then
	python3 "$here/dxbc.py" index deko3d
	python3 "$here/dxbc.py" check deko3d
fi

if [ -n "$dksh2_cc" ]; then
	python3 "$here/dxbc.py" index drako3d
	python3 "$here/dxbc.py" check drako3d
fi

# the trap removes $tmp, and the HLSL and GLSL inside it with it
echo "done"
