#version 450
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"

// blit.vert's fullscreen triangle with nothing handed to the fragment
// shader, for the ones that go by gl_FragCoord alone.  A fragment shader
// reads what its vertex shader writes, all of it and in its order: where
// one is left unread the position moves down a register under Direct3D,
// and the two shaders no longer fit.

#ifdef D3D9
layout(location = 0) in vec3 attr_Vertex;   // blit.vert's three corners
#endif

void main()
{
#ifdef D3D9
    vec2 uv = attr_Vertex.xy;
#else
    vec2 uv = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2);
#endif
    gl_Position = vec4(uv * 2.0 - 1.0, 0.0, 1.0);
}
