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

/* What the generated file declares: one entry per program of the
 * dx11_program enumeration, in its order, naming the bytecode of its two
 * shaders.  Declared here as well so the draw module compiles against the
 * placeholder; with DX11_DXBC_PRESENT at 0 no table is defined and nothing
 * reads one. */
typedef struct dx11_program_source
{
   const unsigned char *vs;
   unsigned             vsBytes;
   const unsigned char *ps;
   unsigned             psBytes;
   unsigned char        layout;       /* enum dx11_vertex_layout */
   unsigned char        fullscreen;   /* takes its triangle from the vertex index */
} dx11_program_source_t;

#endif
