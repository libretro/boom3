/*
 * dxbc_index: the shader bytecode the D3D11 renderer draws with.
 *
 * tools/d3d_shaders/compile.sh overwrites this file with one that includes
 * the per-variant headers it generated and sets DX11_DXBC_PRESENT to 1.
 * Building DXBC needs fxc, which is Windows only, so this placeholder is
 * what the tree carries until that has been run: the backend compiles
 * everywhere and refuses to come up where the bytecode is absent, rather
 * than failing to build.
 */
#ifndef DX11_DXBC_INDEX_H
#define DX11_DXBC_INDEX_H

#define DX11_DXBC_PRESENT 0

#endif
