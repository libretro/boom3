#!/bin/sh
# Which renderers each target offers.
#
# The Direct3D renderers need the Windows headers and a frontend that serves a
# D3D device; the deko3d renderer is the Switch's and Switch 2's alone; the
# Metal renderer is for macOS, iOS and tvOS.  All
# are decided in neo/Makefile, and a build that offered one where it cannot
# exist would fail at the link rather than at the option, so the matrix is
# checked here instead.  Each case is tried with the variable forced on from
# the command line too, which a plain assignment would not have beaten.
set -e

NEO=$(dirname "$0")/../../neo
fail=0

value() {
	# value <platform> <variable> [extra make variables...]
	_platform=$1; _var=$2; shift 2
	make -C "$NEO" platform="$_platform" "$@" -p -n 2>/dev/null \
		| sed -n "s/^$_var :\\?= //p" | head -1
}

expect() {
	# expect <platform> <variable> <want> [extra make variables...]
	_platform=$1; _var=$2; _want=$3; shift 3
	_got=$(value "$_platform" "$_var" "$@")
	if [ "$_got" != "$_want" ]; then
		echo "FAIL  platform=$_platform $* : $_var is '$_got', want '$_want'"
		fail=1
	else
		echo "ok    platform=$_platform $* : $_var=$_got"
	fi
}

echo "-- deko3d: the Switch targets and no other"
for p in unix win osx libnx libounce; do
	case $p in
		libnx|libounce) want=1 ;;
		*)              want=0 ;;
	esac
	expect "$p" HAVE_DEKO3D_RENDERER "$want" BOOM3_DEKO3D_READY=1
done

echo "-- deko3d: not even when asked for"
for p in unix win osx; do
	expect "$p" HAVE_DEKO3D_RENDERER 0 BOOM3_DEKO3D_READY=1 HAVE_DEKO3D_RENDERER=1
done

echo "-- deko3d: on by default there, and left out when told to"
for p in libnx libounce; do
	expect "$p" HAVE_DEKO3D_RENDERER 1
	expect "$p" HAVE_DEKO3D_RENDERER 0 BOOM3_DEKO3D_READY=0
	expect "$p" HAVE_VULKAN_RENDERER 0
	for o in draw_vulkan vk/vk_thread native_dispatch deko3d/deko3d_device; do
		value "$p" OBJECTS | grep -q "/renderer/$o\.o" \
			|| { echo "FAIL  platform=$p : $o is not in the build"; fail=1; }
	done
done

echo "-- Metal: the Apple targets, by default, and no other"
for p in unix win osx osx-arm64 osx-x64 ios-arm64 tvos-arm64 libnx libounce; do
	case $p in
		osx*|ios-arm64|tvos-arm64) want=1 ;;
		*)                         want=0 ;;
	esac
	expect "$p" HAVE_METAL_RENDERER "$want" IOSSDK=/ TVOSSDK=/
done

echo "-- Metal: not even when asked for, and left out there when told to"
for p in unix win libnx libounce; do
	expect "$p" HAVE_METAL_RENDERER 0 HAVE_METAL_RENDERER=1
done
for p in osx ios-arm64 tvos-arm64; do
	expect "$p" HAVE_METAL_RENDERER 0 HAVE_METAL_RENDERER=0 IOSSDK=/ TVOSSDK=/
	expect "$p" BOOM3_NATIVE_DISPATCH 1 IOSSDK=/ TVOSSDK=/
	for o in draw_vulkan vk/vk_thread native_dispatch metal/metal_device metal/metal_draw; do
		value "$p" OBJECTS IOSSDK=/ TVOSSDK=/ | grep -q "/renderer/$o\.o" \
			|| { echo "FAIL  platform=$p : $o is not in the build"; fail=1; }
	done
done

echo "-- Metal: with no OpenGL beside it, and OpenGL kept where there is no Metal"
expect osx HAVE_OPENGL 0 HAVE_OPENGL=0
expect osx GL_LIB "" HAVE_OPENGL=0
expect osx HAVE_VULKAN_RENDERER 0 HAVE_OPENGL=0
expect osx HAVE_OPENGL 1 HAVE_OPENGL=0 HAVE_METAL_RENDERER=0
expect unix HAVE_OPENGL 1 HAVE_OPENGL=0

echo "-- Metal: a test build against a stand-in for the Objective-C runtime"
expect unix HAVE_METAL_RENDERER 1 METAL_HEADERS=/nowhere
expect win HAVE_METAL_RENDERER 1 METAL_HEADERS=/nowhere

echo "-- Direct3D: not on a platform that has no Direct3D, even when asked for"
for p in unix osx libnx libounce; do
	expect "$p" HAVE_D3D9_RENDERER 0 HAVE_D3D9_RENDERER=1
	expect "$p" HAVE_D3D11_RENDERER 0 HAVE_D3D11_RENDERER=1
	expect "$p" HAVE_D3D12_RENDERER 0 HAVE_D3D12_RENDERER=1
done

echo "-- Direct3D: available to ask for on Windows"
expect win HAVE_D3D9_RENDERER 1 HAVE_D3D9_RENDERER=1
expect win HAVE_D3D11_RENDERER 1 HAVE_D3D11_RENDERER=1
expect win HAVE_D3D12_RENDERER 1 HAVE_D3D12_RENDERER=1

if [ $fail -ne 0 ]; then
	echo "FAILED"
	exit 1
fi
echo "every target offers the renderers it can run and no others"
