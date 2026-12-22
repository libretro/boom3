#version 450
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"

// blit.vert's fullscreen triangle with nothing handed to the fragment
// shader, for the ones that go by gl_FragCoord alone.  A fragment shader
// reads what its vertex shader writes, all of it and in its order: where
// one is left unread the position moves down a register under Direct3D,
// and the two shaders no longer fit.

void main()
{
    vec2 uv = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2);
    gl_Position = vec4(uv * 2.0 - 1.0, 0.0, 1.0);
}
