#version 450
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"

// a fullscreen triangle, no vertex data - except under Direct3D 9, whose
// shader model has no vertex index: there its three corners come in as a
// vertex each, (0,0) (2,0) (0,2)
layout(location = 0) out vec2 var_TexCoord;
#ifdef D3D9
layout(location = 0) in vec3 attr_Vertex;
#endif

void main()
{
#ifdef D3D9
    vec2 uv = attr_Vertex.xy;
#else
    vec2 uv = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2);
#endif
    // the viewport is flipped for the engine's y-up clip space, so the
    // triangle's bottom samples the scene's last row
    var_TexCoord = vec2(uv.x, 1.0 - uv.y);
    gl_Position = vec4(uv * 2.0 - 1.0, 0.0, 1.0);
}
