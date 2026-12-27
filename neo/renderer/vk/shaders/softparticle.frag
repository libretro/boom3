#version 450
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"

// a particle faded where it nears the scene's depth (#3878):
// vertexParms[0] the radius, 1/fade range and 1/radius; vertexParms[1]
// the channels the fade applies to; vertexParms[2] the channels the
// stage's blend changes, and vertexParms[3].x 1 where a fragment changing
// none of them may go; screenParms.xy 1/depth image size

// DROP 0: every fragment kept, for a draw a stencil test already prunes
#ifndef DROP
#define DROP 1
#endif

layout(location = 0) in vec2 var_TexCoord;
layout(location = 1) in vec4 var_Color;
#ifdef D3D9
// shader model 3 gives a fragment no depth: it comes from diffuse.vert, and
// the top of the depth range it is drawn in is vertexParms[3].y
layout(location = 2) in vec2 var_Depth;
#define FRAGMENT_DEPTH (var_Depth.x / var_Depth.y * u_draw.vertexParms[3].y)
#else
#define FRAGMENT_DEPTH gl_FragCoord.z
#endif
layout(location = 0) out vec4 fragColor;

layout(set = 0, binding = TEX_BINDING + 0) uniform sampler2D u_map0;
layout(set = 0, binding = TEX_BINDING + 1) uniform sampler2D u_depth;

void main()
{
    const vec2 depth_consts = vec2(0.33333333, -0.33316667);
    float scene_depth = min(texture(u_depth, gl_FragCoord.xy * u_draw.screenParms.xy).r, 0.9994);
    scene_depth = 1.0 / (scene_depth * depth_consts.x + depth_consts.y);
    float particle_depth = 1.0 / (FRAGMENT_DEPTH * depth_consts.x + depth_consts.y);
    float fade = clamp((particle_depth - scene_depth + u_draw.vertexParms[0].x) * u_draw.vertexParms[0].y, 0.0, 1.0);
    float near_fade = clamp(particle_depth * -u_draw.vertexParms[0].z, 0.0, 1.0);
    // a fragment faded to nothing is dropped before its fetch and its
    // blend where vertexParms[0].w says that leaves the colour unchanged
#if DROP
    if (fade * near_fade == 0.0 && u_draw.vertexParms[0].w != 0.0)
        discard;
#endif
    vec4 channels = clamp(vec4(fade * near_fade) + u_draw.vertexParms[1], 0.0, 1.0);
    vec4 c = texture(u_map0, var_TexCoord) * channels * u_draw.glColor * var_Color;
#if DROP
    // a fragment that changes nothing is dropped before its blend
    if (u_draw.vertexParms[3].x != 0.0 && dot(abs(c), u_draw.vertexParms[2]) == 0.0)
        discard;
#endif
    fragColor = vec4(c.rgb * u_draw.hdrParms.x, c.a);
}
