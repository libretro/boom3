/*
 * This file is part of the D3wasm project (http://www.continuation-labs.com/projects/d3wasm)
 * Copyright (c) 2019 Gabriel Cuvillier.
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, version 3.
 *
 * This program is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program. If not, see <http://www.gnu.org/licenses/>.
*/

#include "sys/platform.h"
#include "renderer/VertexCache.h"

#include "tr_local.h"

#include "glsl/glsl_shaders.h"
#include "renderer/spectral_mix.h"

#ifdef HAVE_OPENGLES
#include "renderer/gles_compat.h"
#else
#include "renderer/glsl_desktop.h"
#endif

extern bool  hdr_output_active;
extern float hdr_emissive_gain;
extern float hdr_particle_gain;
extern float hdr_scene_encode_scale;
extern bool  HDR_GuiCorrectionActive( unsigned int *tex );

// the ES 2 renderer, beside the others in a desktop core
namespace gles2 {

using namespace glsl_es2;

shaderProgram_t interactionShader;
shaderProgram_t interactionPhongShader;
shaderProgram_t fogShader;
shaderProgram_t blendLightShader;
shaderProgram_t zfillShader;
shaderProgram_t zfillOpaqueShader;
shaderProgram_t zfillClipShader;
shaderProgram_t diffuseMapShader;
shaderProgram_t diffuseMapGuiShader;  // SS_GUI stages under the ACES 2.0 inverse
shaderProgram_t diffuseCubeShader;
shaderProgram_t skyboxCubeShader;
shaderProgram_t reflectionCubeShader;
shaderProgram_t stencilShadowShader;
// the custom stage programs, by glslStageProgram_t; GLSL_STAGE_NONE unused
shaderProgram_t stageShaders[GLSL_STAGE_COUNT];
shaderProgram_t softParticleShader;
// softParticleShader keeping every fragment: the half resolution particles' redraw
shaderProgram_t softParticleKeepShader;
static bool depthCopied;    // this view's depth is in _currentDepth


#define ATTR_VERTEX     0   // Don't change this, as WebGL require the vertex attrib 0 to be always bound
#define ATTR_COLOR      1
#define ATTR_TEXCOORD   2
#define ATTR_NORMAL     3
#define ATTR_TANGENT    4
#define ATTR_BITANGENT  5

/*
====================
GL_UseProgram
====================
*/
void GL_UseProgram(shaderProgram_t* program) {
  if ( backEnd.glState.currentProgram == program ) {
    return;
  }

  qglUseProgram(program ? program->program : 0);
  backEnd.glState.currentProgram = program;
}

/*
====================
GL_Uniform1fv
====================
*/
static void GL_Uniform1fv(GLint location, const GLfloat* value) {
  if ( GL_UniformChanged(backEnd.glState.currentProgram, location, value, 1) ) {
    qglUniform1fv(*( GLint * )((char*) backEnd.glState.currentProgram + location), 1, value);
  }
}

/*
====================
GL_Uniform4fv
====================
*/
static void GL_Uniform4fv(GLint location, const GLfloat* value) {
  if ( GL_UniformChanged(backEnd.glState.currentProgram, location, value, 4) ) {
    qglUniform4fv(*( GLint * )((char*) backEnd.glState.currentProgram + location), 1, value);
  }
}

/*
====================
GL_UniformMatrix4fv
====================
*/
static void GL_UniformMatrix4fv(GLint location, const GLfloat* value) {
  if ( GL_UniformChanged(backEnd.glState.currentProgram, location, value, 16) ) {
    qglUniformMatrix4fv(*( GLint * )((char*) backEnd.glState.currentProgram + location), 1, GL_FALSE, value);
  }
}

/*
====================
GL_EnableVertexAttribArray
====================
*/
void GL_EnableVertexAttribArray(GLuint index) {
  qglEnableVertexAttribArray(index);
}

/*
====================
GL_DisableVertexAttribArray
====================
*/
void GL_DisableVertexAttribArray(GLuint index) {
  qglDisableVertexAttribArray(index);
}

/*
====================
GL_VertexAttribPointer
====================
*/
static GLint GL_AttribLocation(GLuint index) {
  // the location every program binds the attribute to (R_LoadGLSLShader),
  // whether or not the current one reads it: the pointer is GL state the
  // next program finds in place
  switch ( index ) {
  case offsetof(shaderProgram_t, attr_Vertex):    return ATTR_VERTEX;
  case offsetof(shaderProgram_t, attr_Color):     return ATTR_COLOR;
  case offsetof(shaderProgram_t, attr_TexCoord):  return ATTR_TEXCOORD;
  case offsetof(shaderProgram_t, attr_Normal):    return ATTR_NORMAL;
  case offsetof(shaderProgram_t, attr_Tangent):   return ATTR_TANGENT;
  case offsetof(shaderProgram_t, attr_Bitangent): return ATTR_BITANGENT;
  }
  return *( GLint * )((char*) backEnd.glState.currentProgram + index);
}

static void GL_VertexAttribPointer(GLuint index, GLint size, GLenum type,
                                   GLboolean normalized, GLsizei stride,
                                   const GLvoid* pointer) {
  const GLint location = GL_AttribLocation(index);
  if ( location < 0 ) {
    return;
  }
  qglVertexAttribPointer(location, size, type, normalized, stride, pointer);
}

/*
=================
R_LoadGLSLShader

loads GLSL vertex or fragment shaders
=================
*/
static void R_LoadGLSLShader(const char* text, shaderProgram_t* shaderProgram, GLenum type) {
  if ( !glConfig.isInitialized ) {
    return;
  }

  idStr source( text );
  R_GLSLSourceForContext( source, type );
  const char* buffer = source.c_str();

  switch ( type ) {
    case GL_VERTEX_SHADER:
      // create vertex shader
      shaderProgram->vertexShader = qglCreateShader(GL_VERTEX_SHADER);
      qglShaderSource(shaderProgram->vertexShader, 1, (const GLchar**) &buffer, 0);
      qglCompileShader(shaderProgram->vertexShader);
      break;
    case GL_FRAGMENT_SHADER:
      // create fragment shader
      shaderProgram->fragmentShader = qglCreateShader(GL_FRAGMENT_SHADER);
      qglShaderSource(shaderProgram->fragmentShader, 1, (const GLchar**) &buffer, 0);
      qglCompileShader(shaderProgram->fragmentShader);
      break;
    default:
      common->Printf("R_LoadGLSLShader: no type\n");
      return;
  }
}

/*
=================
R_LinkGLSLShader

links the GLSL vertex and fragment shaders together to form a GLSL program
=================
*/
static bool R_LinkGLSLShader(shaderProgram_t* shaderProgram, const char* name) {
  char buf[BUFSIZ];
  int len;
  GLint linked;

  shaderProgram->program = qglCreateProgram();

  qglAttachShader(shaderProgram->program, shaderProgram->vertexShader);
  qglAttachShader(shaderProgram->program, shaderProgram->fragmentShader);

  // Bind attributes locations
  qglBindAttribLocation(shaderProgram->program, ATTR_VERTEX, "attr_Vertex");
  qglBindAttribLocation(shaderProgram->program, ATTR_COLOR, "attr_Color");
  qglBindAttribLocation(shaderProgram->program, ATTR_TEXCOORD, "attr_TexCoord");
  qglBindAttribLocation(shaderProgram->program, ATTR_NORMAL, "attr_Normal");
  qglBindAttribLocation(shaderProgram->program, ATTR_TANGENT, "attr_Tangent");
  qglBindAttribLocation(shaderProgram->program, ATTR_BITANGENT, "attr_Bitangent");

  qglLinkProgram(shaderProgram->program);
  R_ProgramBuilt( false );

  qglGetProgramiv(shaderProgram->program, GL_LINK_STATUS, &linked);

  if ( com_developer.GetBool()) {
    qglGetShaderInfoLog(shaderProgram->vertexShader, sizeof(buf), &len, buf);
    common->Printf("VS:\n%.*s\n", len, buf);
    qglGetShaderInfoLog(shaderProgram->fragmentShader, sizeof(buf), &len, buf);
    common->Printf("FS:\n%.*s\n", len, buf);
  }

  if ( !linked ) {
    common->Error("R_LinkGLSLShader: program failed to link: %s\n", name);
    return false;
  }

  return true;
}

/*
=================
R_ValidateGLSLProgram

makes sure GLSL program is valid
=================
*/
static bool R_ValidateGLSLProgram(shaderProgram_t* shaderProgram) {
  GLint validProgram;

  qglValidateProgram(shaderProgram->program);

  qglGetProgramiv(shaderProgram->program, GL_VALIDATE_STATUS, &validProgram);

  if ( !validProgram ) {
    common->Printf("R_ValidateGLSLProgram: program invalid\n");
    return false;
  }

  return true;
}

/*
=================
RB_GLSL_GetUniformLocations

=================
*/
static void RB_GLSL_GetUniformLocations(shaderProgram_t* shader) {
  int i;
  char buffer[32];

  GL_UseProgram(shader);

  shader->localLightOrigin = qglGetUniformLocation(shader->program, "u_lightOrigin");
  shader->localViewOrigin = qglGetUniformLocation(shader->program, "u_viewOrigin");
  shader->lightProjection = qglGetUniformLocation(shader->program, "u_lightProjection");
  shader->bumpMatrixS = qglGetUniformLocation(shader->program, "u_bumpMatrixS");
  shader->bumpMatrixT = qglGetUniformLocation(shader->program, "u_bumpMatrixT");
  shader->diffuseMatrixS = qglGetUniformLocation(shader->program, "u_diffuseMatrixS");
  shader->diffuseMatrixT = qglGetUniformLocation(shader->program, "u_diffuseMatrixT");
  shader->specularMatrixS = qglGetUniformLocation(shader->program, "u_specularMatrixS");
  shader->specularMatrixT = qglGetUniformLocation(shader->program, "u_specularMatrixT");
  shader->colorModulate = qglGetUniformLocation(shader->program, "u_colorModulate");
  shader->colorAdd = qglGetUniformLocation(shader->program, "u_colorAdd");
  shader->fogColor = qglGetUniformLocation(shader->program, "u_fogColor");
  shader->diffuseColor = qglGetUniformLocation(shader->program, "u_diffuseColor");
  shader->specularColor = qglGetUniformLocation(shader->program, "u_specularColor");
  shader->hdrParms = qglGetUniformLocation(shader->program, "u_hdrParms");
  shader->glColor = qglGetUniformLocation(shader->program, "u_glColor");
  shader->alphaTest = qglGetUniformLocation(shader->program, "u_alphaTest");
  shader->specularExponent = qglGetUniformLocation(shader->program, "u_specularExponent");
  shader->modelViewProjectionMatrix = qglGetUniformLocation(shader->program, "u_modelViewProjectionMatrix");
  shader->modelMatrix = qglGetUniformLocation(shader->program, "u_modelMatrix");
  shader->modelViewMatrix = qglGetUniformLocation(shader->program, "u_modelViewMatrix");
  shader->textureMatrix = qglGetUniformLocation(shader->program, "u_textureMatrix");
  shader->clipPlane = qglGetUniformLocation(shader->program, "u_clipPlane");
  shader->fogMatrix = qglGetUniformLocation(shader->program, "u_fogMatrix");
  shader->projectionMatrix = qglGetUniformLocation(shader->program, "u_projectionMatrix");
  shader->vertexParms = qglGetUniformLocation(shader->program, "u_vertexParms");
  shader->screenParms = qglGetUniformLocation(shader->program, "u_screenParms");

  shader->attr_TexCoord = qglGetAttribLocation(shader->program, "attr_TexCoord");
  shader->attr_Tangent = qglGetAttribLocation(shader->program, "attr_Tangent");
  shader->attr_Bitangent = qglGetAttribLocation(shader->program, "attr_Bitangent");
  shader->attr_Normal = qglGetAttribLocation(shader->program, "attr_Normal");
  shader->attr_Vertex = qglGetAttribLocation(shader->program, "attr_Vertex");
  shader->attr_Color = qglGetAttribLocation(shader->program, "attr_Color");

  // Init default values
  for ( i = 0; i < MAX_FRAGMENT_IMAGES; i++ ) {
    idStr::snPrintf(buffer, sizeof(buffer), "u_fragmentMap%d", i);
    shader->u_fragmentMap[i] = qglGetUniformLocation(shader->program, buffer);
    qglUniform1i(shader->u_fragmentMap[i], i);
  }

  for ( i = 0; i < MAX_FRAGMENT_IMAGES; i++ ) {
    idStr::snPrintf(buffer, sizeof(buffer), "u_fragmentCubeMap%d", i);
    shader->u_fragmentCubeMap[i] = qglGetUniformLocation(shader->program, buffer);
    qglUniform1i(shader->u_fragmentCubeMap[i], i);
  }

  if (shader->textureMatrix >= 0) {
    // Load identity matrix for Texture marix
    GL_UniformMatrix4fv(offsetof(shaderProgram_t, textureMatrix), mat4_identity.ToFloatPtr());
  }

  static const GLfloat one[1] = { 1.0f };
  if (shader->alphaTest >= 0) {
    // Alpha test always pass by default
    GL_Uniform1fv(offsetof(shaderProgram_t, alphaTest), one);
  }

  if (shader->colorModulate >= 0) {
    static const GLfloat zero[1] = { 0.0f };
    GL_Uniform1fv(offsetof(shaderProgram_t, colorModulate), zero);
  }

  if (shader->colorAdd >= 0) {
    GL_Uniform1fv(offsetof(shaderProgram_t, colorAdd), one);
  }

  GL_CheckErrors();

  GL_UseProgram(NULL);
}

/*
=================
RB_GLSL_InitShaders

=================
*/
static bool RB_GLSL_InitShaders(void) {
  // main Interaction shader
  common->Printf("Loading main interaction shader\n");
  memset(&interactionShader, 0, sizeof(shaderProgram_t));

  R_LoadGLSLShader(interactionShaderVP, &interactionShader, GL_VERTEX_SHADER);
  {
    /*
       Pseudo-spectral mixing, the GLES twin of the ARB rewrite in
       draw_arb2.cpp.  The interaction shader ends by multiplying the
       albedo side by the light's colour:

         gl_FragColor = vec4(dhewm3Epilogue(color), 1.0) * var_Color;

       and that one line becomes a basis change either side of the
       multiply.  Substituting at load rather than branching in the
       shader keeps the disabled path exactly the shader that shipped -
       no extra uniforms, no extra instructions - which matters more
       here than on the desktop.

       The mix happens where the stock multiply happens, which on this
       backend is after the gamma epilogue and on the ARB backend is
       before it.  With the matrix set to identity both reduce to their
       own stock product exactly, so the two agree wherever it counts;
       they differ only in a non-default gamma, and matching each
       backend's own multiply is what makes "off" provably free.
    */
    idStr fp( interactionShaderFP );

    /* Toksvig specular antialiasing: N is deliberately unnormalised
       above, so its length carries the mip variance; the falloff
       exponent 12 is what this backend hardcodes.  Load-time
       substitution for the same reason as the spectral mix: off is
       exactly the shader that shipped. */
    if ( r_specularAA.GetBool() ) {
      const char *tokStock = "  float NdotH2 = NdotH * NdotH;\n  float NdotH4 = NdotH2 * NdotH2;\n  float specularFalloff = NdotH4 * NdotH4 * NdotH4;";
      if ( fp.Find( tokStock ) != -1 ) {
        fp.Replace( tokStock,
          "  float tkLen = length(N);\n"
          "  float tkFt = tkLen / (tkLen + 12.0 * (1.0 - tkLen));\n"
          "  float specularFalloff = pow(max(NdotH, 0.0), 12.0 * tkFt);" );
      } else {
        common->Warning( "r_specularAA: GLES falloff lines not found; shader left stock" );
      }
    }
    const char *stockLine = "gl_FragColor = vec4(dhewm3Epilogue(color), 1.0) * var_Color;";
    if ( r_spectralMix.GetBool() && fp.Find( stockLine ) != -1 ) {
      idStr mix( "vec3 smBase = dhewm3Epilogue(color);\n" );
      mix += va( "  mat3 smM = mat3(%.7f, %.7f, %.7f, %.7f, %.7f, %.7f, %.7f, %.7f, %.7f);\n",
          spectral_mix_forward[0][0], spectral_mix_forward[1][0], spectral_mix_forward[2][0],
          spectral_mix_forward[0][1], spectral_mix_forward[1][1], spectral_mix_forward[2][1],
          spectral_mix_forward[0][2], spectral_mix_forward[1][2], spectral_mix_forward[2][2] );
      mix += va( "  mat3 smN = mat3(%.7f, %.7f, %.7f, %.7f, %.7f, %.7f, %.7f, %.7f, %.7f);\n",
          spectral_mix_inverse[0][0], spectral_mix_inverse[1][0], spectral_mix_inverse[2][0],
          spectral_mix_inverse[0][1], spectral_mix_inverse[1][1], spectral_mix_inverse[2][1],
          spectral_mix_inverse[0][2], spectral_mix_inverse[1][2], spectral_mix_inverse[2][2] );
      mix += "  gl_FragColor = vec4(smN * ((smM * smBase) * (smM * var_Color.rgb)), 1.0);\n";
      mix += "  gl_FragColor.a = var_Color.a;";
      fp.Replace( stockLine, mix.c_str() );
    }
    R_LoadGLSLShader( fp.c_str(), &interactionShader, GL_FRAGMENT_SHADER );
  }

  if ( !R_LinkGLSLShader(&interactionShader, "interaction") && !R_ValidateGLSLProgram(&interactionShader)) {
    return false;
  }
  else {
    RB_GLSL_GetUniformLocations(&interactionShader);
  }

  // main Interaction shader, Phong version
  common->Printf("Loading main interaction shader (Phong) \n");
  memset(&interactionPhongShader, 0, sizeof(shaderProgram_t));

  R_LoadGLSLShader(interactionPhongShaderVP, &interactionPhongShader, GL_VERTEX_SHADER);
  R_LoadGLSLShader(interactionPhongShaderFP, &interactionPhongShader, GL_FRAGMENT_SHADER);

  if ( !R_LinkGLSLShader(&interactionPhongShader, "interactionPhong") &&
       !R_ValidateGLSLProgram(&interactionPhongShader)) {
    return false;
  }
  else {
    RB_GLSL_GetUniformLocations(&interactionPhongShader);
  }

  // default diffuse shader
  common->Printf("Loading default diffuse shader\n");
  memset(&diffuseMapShader, 0, sizeof(shaderProgram_t));

  R_LoadGLSLShader(diffuseMapShaderVP, &diffuseMapShader, GL_VERTEX_SHADER);
  R_LoadGLSLShader(diffuseMapShaderFP, &diffuseMapShader, GL_FRAGMENT_SHADER);

  if ( !R_LinkGLSLShader(&diffuseMapShader, "diffuseMap") && !R_ValidateGLSLProgram(&diffuseMapShader)) {
    return false;
  }
  else {
    RB_GLSL_GetUniformLocations(&diffuseMapShader);
  }

  // the diffuse shader with the GUI's output-transform inverse on the texel
  common->Printf("Loading GUI diffuse shader\n");
  memset(&diffuseMapGuiShader, 0, sizeof(shaderProgram_t));

  R_LoadGLSLShader(diffuseMapShaderVP, &diffuseMapGuiShader, GL_VERTEX_SHADER);
  R_LoadGLSLShader(diffuseMapGuiShaderFP, &diffuseMapGuiShader, GL_FRAGMENT_SHADER);

  if ( !R_LinkGLSLShader(&diffuseMapGuiShader, "diffuseMapGui") && !R_ValidateGLSLProgram(&diffuseMapGuiShader)) {
    return false;
  }
  else {
    RB_GLSL_GetUniformLocations(&diffuseMapGuiShader);
  }

  // soft particles: the diffuse vertex program with the softening fragment program
  common->Printf("Loading soft particle shader\n");
  memset(&softParticleShader, 0, sizeof(shaderProgram_t));

  R_LoadGLSLShader(diffuseMapShaderVP, &softParticleShader, GL_VERTEX_SHADER);
  R_LoadGLSLShader(softParticleShaderFP, &softParticleShader, GL_FRAGMENT_SHADER);

  if ( !R_LinkGLSLShader(&softParticleShader, "softParticle") && !R_ValidateGLSLProgram(&softParticleShader)) {
    return false;
  }
  else {
    RB_GLSL_GetUniformLocations(&softParticleShader);
  }

  // and without its drop
  memset(&softParticleKeepShader, 0, sizeof(shaderProgram_t));
  {
    idStr keep(softParticleShaderFP);
    keep.Replace("  if (fade * near_fade == 0.0 && u_vertexParms[0].w != 0.0)\n    discard;\n", "");
    keep.Replace("  if (u_vertexParms[3].x != 0.0 && dot(abs(c), u_vertexParms[2]) == 0.0)\n    discard;\n", "");
    R_LoadGLSLShader(diffuseMapShaderVP, &softParticleKeepShader, GL_VERTEX_SHADER);
    R_LoadGLSLShader(keep.c_str(), &softParticleKeepShader, GL_FRAGMENT_SHADER);
  }
  if ( !R_LinkGLSLShader(&softParticleKeepShader, "softParticleKeep") && !R_ValidateGLSLProgram(&softParticleKeepShader)) {
    return false;
  }
  else {
    RB_GLSL_GetUniformLocations(&softParticleKeepShader);
  }

  // Skybox cubemap shader
  common->Printf("Loading skybox cubemap shader\n");
  memset(&skyboxCubeShader, 0, sizeof(shaderProgram_t));

  R_LoadGLSLShader(skyboxCubeShaderVP, &skyboxCubeShader, GL_VERTEX_SHADER);
  R_LoadGLSLShader(cubeMapShaderFP, &skyboxCubeShader, GL_FRAGMENT_SHADER);   // Use the common "cubeMapShaderFP"

  if ( !R_LinkGLSLShader(&skyboxCubeShader, "skyboxCube") && !R_ValidateGLSLProgram(&skyboxCubeShader)) {
    return false;
  }
  else {
    RB_GLSL_GetUniformLocations(&skyboxCubeShader);
  }

  // Reflection cubemap shader
  common->Printf("Loading reflection cubemap shader\n");
  memset(&reflectionCubeShader, 0, sizeof(shaderProgram_t));

  R_LoadGLSLShader(reflectionCubeShaderVP, &reflectionCubeShader, GL_VERTEX_SHADER);
  R_LoadGLSLShader(cubeMapShaderFP, &reflectionCubeShader, GL_FRAGMENT_SHADER); // Use the common "cubeMapShaderFP"

  if ( !R_LinkGLSLShader(&reflectionCubeShader, "reflectionCube") &&
       !R_ValidateGLSLProgram(&reflectionCubeShader)) {
    return false;
  }
  else {
    RB_GLSL_GetUniformLocations(&reflectionCubeShader);
  }

  // Diffuse cubemap shader
  common->Printf("Loading diffuse cubemap shader\n");
  memset(&diffuseCubeShader, 0, sizeof(shaderProgram_t));

  R_LoadGLSLShader(diffuseCubeShaderVP, &diffuseCubeShader, GL_VERTEX_SHADER);
  R_LoadGLSLShader(cubeMapShaderFP, &diffuseCubeShader, GL_FRAGMENT_SHADER); // Use the common "cubeMapShaderFP"

  if ( !R_LinkGLSLShader(&diffuseCubeShader, "diffuseCube") && !R_ValidateGLSLProgram(&diffuseCubeShader)) {
    return false;
  }
  else {
    RB_GLSL_GetUniformLocations(&diffuseCubeShader);
  }

  // Z Fill shader
  common->Printf("Loading Zfill shader\n");
  memset(&zfillShader, 0, sizeof(shaderProgram_t));

  R_LoadGLSLShader(zfillShaderVP, &zfillShader, GL_VERTEX_SHADER);
  R_LoadGLSLShader(zfillShaderFP, &zfillShader, GL_FRAGMENT_SHADER);

  if ( !R_LinkGLSLShader(&zfillShader, "zfill") && !R_ValidateGLSLProgram(&zfillShader)) {
    return false;
  }
  else {
    RB_GLSL_GetUniformLocations(&zfillShader);
  }

  // Z Fill shader, opaque surfaces: no texture, no discard
  common->Printf("Loading Zfill shader (opaque)\n");
  memset(&zfillOpaqueShader, 0, sizeof(shaderProgram_t));

  R_LoadGLSLShader(zfillShaderVP, &zfillOpaqueShader, GL_VERTEX_SHADER);
  R_LoadGLSLShader(zfillOpaqueShaderFP, &zfillOpaqueShader, GL_FRAGMENT_SHADER);

  if ( !R_LinkGLSLShader(&zfillOpaqueShader, "zfillOpaque") && !R_ValidateGLSLProgram(&zfillOpaqueShader)) {
    return false;
  } else {
    RB_GLSL_GetUniformLocations(&zfillOpaqueShader);
  }

  // Z Fill shader, Clip planes version
  common->Printf("Loading Zfill shader (Clip plane version)\n");
  memset(&zfillClipShader, 0, sizeof(shaderProgram_t));

  R_LoadGLSLShader(zfillClipShaderVP, &zfillClipShader, GL_VERTEX_SHADER);
  R_LoadGLSLShader(zfillClipShaderFP, &zfillClipShader, GL_FRAGMENT_SHADER);

  if ( !R_LinkGLSLShader(&zfillClipShader, "zfillClip") && !R_ValidateGLSLProgram(&zfillClipShader)) {
    return false;
  }
  else {
    RB_GLSL_GetUniformLocations(&zfillClipShader);
  }

  // Fog shader
  common->Printf("Loading Fog shader\n");
  memset(&fogShader, 0, sizeof(shaderProgram_t));

  R_LoadGLSLShader(fogShaderVP, &fogShader, GL_VERTEX_SHADER);
  R_LoadGLSLShader(fogShaderFP, &fogShader, GL_FRAGMENT_SHADER);

  if ( !R_LinkGLSLShader(&fogShader, "fog") && !R_ValidateGLSLProgram(&fogShader)) {
    return false;
  }
  else {
    RB_GLSL_GetUniformLocations(&fogShader);
  }

  // BlendLight shader
  common->Printf("Loading BlendLight shader\n");
  memset(&blendLightShader, 0, sizeof(shaderProgram_t));

  R_LoadGLSLShader(blendLightShaderVP, &blendLightShader, GL_VERTEX_SHADER);
  R_LoadGLSLShader(fogShaderFP, &blendLightShader, GL_FRAGMENT_SHADER);       // Reuse the common "FogShaderFP"

  if ( !R_LinkGLSLShader(&blendLightShader, "blendLight") && !R_ValidateGLSLProgram(&blendLightShader)) {
    return false;
  }
  else {
    RB_GLSL_GetUniformLocations(&blendLightShader);
  }

  // Stencil shadow shader
  common->Printf("Loading Stencil shadow shader\n");
  memset(&stencilShadowShader, 0, sizeof(shaderProgram_t));

  R_LoadGLSLShader(stencilShadowShaderVP, &stencilShadowShader, GL_VERTEX_SHADER);
  R_LoadGLSLShader(stencilShadowShaderFP, &stencilShadowShader, GL_FRAGMENT_SHADER);

  if ( !R_LinkGLSLShader(&stencilShadowShader, "stencilShadow") && !R_ValidateGLSLProgram(&stencilShadowShader)) {
    return false;
  }
  else {
    RB_GLSL_GetUniformLocations(&stencilShadowShader);
  }

  // the custom stage programs
  {
    static const struct { int id; const char* name; const char* const* vp; const char* const* fp; } stages[] = {
      { GLSL_STAGE_HEAT_HAZE, "heatHaze", &heatHazeShaderVP, &heatHazeShaderFP },
      { GLSL_STAGE_HEAT_HAZE_MASK, "heatHazeMask", &heatHazeShaderVP, &heatHazeMaskShaderFP },
      { GLSL_STAGE_HEAT_HAZE_MASK_VERTEX, "heatHazeMaskVertex", &heatHazeShaderVP, &heatHazeMaskVertexShaderFP },
      { GLSL_STAGE_COLOR_PROCESS, "colorProcess", &colorProcessShaderVP, &colorProcessShaderFP },
      { GLSL_STAGE_BUMPY_ENVIRONMENT, "bumpyEnvironment", &bumpyEnvironmentShaderVP, &bumpyEnvironmentShaderFP },
    };
    int i;
    memset(stageShaders, 0, sizeof(stageShaders));
    for ( i = 0; i < (int)( sizeof( stages ) / sizeof( stages[0] ) ); i++ ) {
      shaderProgram_t* const program = &stageShaders[stages[i].id];
      common->Printf("Loading %s stage shader\n", stages[i].name);
      R_LoadGLSLShader(*stages[i].vp, program, GL_VERTEX_SHADER);
      R_LoadGLSLShader(*stages[i].fp, program, GL_FRAGMENT_SHADER);
      if ( !R_LinkGLSLShader(program, stages[i].name) && !R_ValidateGLSLProgram(program)) {
        return false;
      }
      RB_GLSL_GetUniformLocations(program);
    }
  }

  return true;
}

/*
==================
R_ReloadGLSLPrograms_f
==================
*/
void R_ReloadGLSLPrograms_f(const idCmdArgs& args) {
  common->Printf("----- R_ReloadGLSLPrograms -----\n");

  if ( !RB_GLSL_InitShaders()) {
    common->Printf("GLSL shaders failed to init.\n");
  }

  common->Printf("-------------------------------\n");
}

/*
=================
RB_ComputeMVP

Compute the model view matrix, with eventually required projection matrix depth hacks
=================
*/
void RB_ComputeMVPHack( const drawSurf_t * const surf, bool modelHack, float mvp[16] );

void RB_ComputeMVP( const drawSurf_t * const surf, float mvp[16] )
{
  RB_ComputeMVPHack( surf, true, mvp );
}

/*
=================
RB_ComputeMVPHack

The same, with the model depth hack left out when modelHack is false: a
softened particle takes its depth from the fade instead (#3878).
=================
*/
void RB_ComputeMVPHack( const drawSurf_t * const surf, bool modelHack, float mvp[16] )
{
  // Get the projection matrix
  float localProjectionMatrix[16];
  memcpy(localProjectionMatrix, backEnd.viewDef->projectionMatrix, sizeof(localProjectionMatrix));

  // Quick and dirty hacks on the projection matrix
  if ( surf->space->weaponDepthHack ) {
    localProjectionMatrix[14] = backEnd.viewDef->projectionMatrix[14] * 0.25;
  }
  if ( modelHack && surf->space->modelDepthHack != 0.0 ) {
    localProjectionMatrix[14] = backEnd.viewDef->projectionMatrix[14] - surf->space->modelDepthHack;
  }

  // precompute the MVP
  myGlMultMatrix(surf->space->modelViewMatrix, localProjectionMatrix, mvp);
}

/*
==================
RB_GLSL_DrawInteraction
==================
*/
static void RB_GLSL_DrawInteraction(const drawInteraction_t* din) {
  static const GLfloat zero[1] = { 0 };
  static const GLfloat one[1] = { 1 };
  static const GLfloat oneScaled[1] = { 1 / 255.0f };
  static const GLfloat negOneScaled[1] = { -1.0f / 255.0f };

  // load all the vertex program parameters
  GL_Uniform4fv(offsetof(shaderProgram_t, localLightOrigin), din->localLightOrigin.ToFloatPtr());
  GL_Uniform4fv(offsetof(shaderProgram_t, localViewOrigin), din->localViewOrigin.ToFloatPtr());
  GL_UniformMatrix4fv(offsetof(shaderProgram_t, lightProjection), din->lightProjection.ToFloatPtr());
  GL_Uniform4fv(offsetof(shaderProgram_t, bumpMatrixS), din->bumpMatrix[0].ToFloatPtr());
  GL_Uniform4fv(offsetof(shaderProgram_t, bumpMatrixT), din->bumpMatrix[1].ToFloatPtr());
  GL_Uniform4fv(offsetof(shaderProgram_t, diffuseMatrixS), din->diffuseMatrix[0].ToFloatPtr());
  GL_Uniform4fv(offsetof(shaderProgram_t, diffuseMatrixT), din->diffuseMatrix[1].ToFloatPtr());
  GL_Uniform4fv(offsetof(shaderProgram_t, specularMatrixS), din->specularMatrix[0].ToFloatPtr());
  GL_Uniform4fv(offsetof(shaderProgram_t, specularMatrixT), din->specularMatrix[1].ToFloatPtr());

  switch ( din->vertexColor ) {
    case SVC_MODULATE: {
      GL_Uniform1fv(offsetof(shaderProgram_t, colorModulate), oneScaled);
      GL_Uniform1fv(offsetof(shaderProgram_t, colorAdd), zero);
      break;
    }
    case SVC_INVERSE_MODULATE: {
      GL_Uniform1fv(offsetof(shaderProgram_t, colorModulate), negOneScaled);
      GL_Uniform1fv(offsetof(shaderProgram_t, colorAdd), one);
      break;
    }
    default:
    case SVC_IGNORE:
      // This is already the default values (zero, one)
      break;
  }

  // set the constant colors
  GL_Uniform4fv(offsetof(shaderProgram_t, diffuseColor), din->diffuseColor.ToFloatPtr());
  /* HDR specular boost, the GLES counterpart of the one in draw_arb2.cpp and
     gated by the same rule: the boost only makes sense where the pipeline has
     somewhere above 1.0 to put the result, which means a float scene target
     with unbounded blending, or the encoding fold.  Folded into the constant
     rather than applied in the shader, so a fragment pays nothing for it.
     u_specularColor is mediump for exactly this - lowp guarantees only
     [-2,2], which a 2x or 3x gain would saturate for any specularColor above
     ~0.67. */
  const float specBoost = RB_HDRSpecularBoost();
  if ( specBoost != 1.0f ) {
    float sc[4];
    sc[0] = din->specularColor[0] * specBoost;
    sc[1] = din->specularColor[1] * specBoost;
    sc[2] = din->specularColor[2] * specBoost;
    sc[3] = din->specularColor[3];
    GL_Uniform4fv(offsetof(shaderProgram_t, specularColor), sc);
  } else {
    GL_Uniform4fv(offsetof(shaderProgram_t, specularColor), din->specularColor.ToFloatPtr());
  }

  /* GL_Uniform4fv addresses the location through backEnd.glState.currentProgram,
   * so the guard has to read the same object rather than a local. */
  const shaderProgram_t * const curProg =
      (const shaderProgram_t *)backEnd.glState.currentProgram;
  if ( curProg != NULL && curProg->hdrParms >= 0 ) {
    float hp[4];
    RB_GLSLEpilogueParms( false, hp );
    GL_Uniform4fv(offsetof(shaderProgram_t, hdrParms), hp);
  }

  // set the textures

  // texture 0 will be the per-surface bump map
  // NB: Texture 0 is expected to be active at this point
  din->bumpImage->Bind();

  // texture 1 will be the light falloff texture
  GL_SelectTexture(1);
  din->lightFalloffImage->Bind();

  // texture 2 will be the light projection texture
  GL_SelectTexture(2);
  din->lightImage->Bind();

  // texture 3 is the per-surface diffuse map
  GL_SelectTexture(3);
  din->diffuseImage->Bind();

  // texture 4 is the per-surface specular map
  GL_SelectTexture(4);
  din->specularImage->Bind();

  // Be sure to activate Texture 0 for next interaction, or next pass
  GL_SelectTexture(0);

  // draw it
  RB_DrawElementsWithCounters(din->surf->geo);

  // Restore color modulation state to default values
  if ( din->vertexColor != SVC_IGNORE ) {
    GL_Uniform1fv(offsetof(shaderProgram_t, colorModulate), zero);
    GL_Uniform1fv(offsetof(shaderProgram_t, colorAdd), one);
  }
}

/*
=============
RB_CreateSingleDrawInteractions

This can be used by different draw_* backends to decompose a complex light / surface
interaction into primitive interactions
=============
*/
static void
RB_GLSL_CreateSingleDrawInteractions(const drawSurf_t* surf, void (* DrawInteraction)(const drawInteraction_t*), const viewLight_t* vLight) {
  const idMaterial* surfaceShader = surf->material;
  const float* surfaceRegs = surf->shaderRegisters;
  const idMaterial* lightShader = vLight->lightShader;
  const float* lightRegs = vLight->shaderRegisters;
  drawInteraction_t inter;
  inter.diffuseMatrix[0].Zero();
  inter.diffuseMatrix[1].Zero();
  inter.specularMatrix[0].Zero();
  inter.specularMatrix[1].Zero();

  if ( r_skipInteractions.GetBool() || !surf->geo || !surf->geo->ambientCache ) {
    return;
  }

  // change the scissor if needed
  if ( r_useScissor.GetBool() && !backEnd.currentScissor.Equals(surf->scissorRect)) {
    backEnd.currentScissor = surf->scissorRect;
    if (( backEnd.currentScissor.x2 + 1 - backEnd.currentScissor.x1 ) < 0.0f ||
        ( backEnd.currentScissor.y2 + 1 - backEnd.currentScissor.y1 ) < 0.0f ) {
      backEnd.currentScissor = backEnd.viewDef->scissor;
    }
    qglScissor(backEnd.viewDef->viewport.x1 + backEnd.currentScissor.x1,
               backEnd.viewDef->viewport.y1 + backEnd.currentScissor.y1,
               backEnd.currentScissor.x2 + 1 - backEnd.currentScissor.x1,
               backEnd.currentScissor.y2 + 1 - backEnd.currentScissor.y1);
  }

  inter.surf = surf;
  inter.lightFalloffImage = vLight->falloffImage;

  R_GlobalPointToLocal(surf->space->modelMatrix, vLight->globalLightOrigin, inter.localLightOrigin.ToVec3());
  R_GlobalPointToLocal(surf->space->modelMatrix, backEnd.viewDef->renderView.vieworg, inter.localViewOrigin.ToVec3());
  inter.localLightOrigin[3] = 0;
  inter.localViewOrigin[3] = 1;
  inter.ambientLight = lightShader->IsAmbientLight();

  // the base projections may be modified by texture matrix on light stages
  idPlane lightProject[4];

  for ( int i = 0; i < 4; i++ ) {
    R_GlobalPlaneToLocal(surf->space->modelMatrix, vLight->lightProject[i], lightProject[i]);
  }

  for ( int lightStageNum = 0; lightStageNum < lightShader->GetNumStages(); lightStageNum++ ) {
    const shaderStage_t* lightStage = lightShader->GetStage(lightStageNum);

    // ignore stages that fail the condition
    if ( !lightRegs[lightStage->conditionRegister] ) {
      continue;
    }

    inter.lightImage = lightStage->texture.image;

    inter.lightProjection[0] = lightProject[0].ToVec4(); // S
    inter.lightProjection[1] = lightProject[1].ToVec4(); // T
    inter.lightProjection[2] = lightProject[3].ToVec4(); // CAUTION! this is the 4th vector. R = Falloff
    inter.lightProjection[3] = lightProject[2].ToVec4(); // CAUTION! this is the 3rd vector. Q

    // now multiply the texgen by the light texture matrix
    if ( lightStage->texture.hasMatrix ) {
      float lightTextureMatrix[16];
      RB_GetShaderTextureMatrix(lightRegs, &lightStage->texture, lightTextureMatrix);
      RB_BakeTextureMatrixIntoTexgen(inter.lightProjection, lightTextureMatrix);
    }

    inter.bumpImage = NULL;
    inter.specularImage = NULL;
    inter.diffuseImage = NULL;
    inter.diffuseColor[0] = inter.diffuseColor[1] = inter.diffuseColor[2] = inter.diffuseColor[3] = 0;
    inter.specularColor[0] = inter.specularColor[1] = inter.specularColor[2] = inter.specularColor[3] = 0;

    float lightColor[4];

    const float lightscale = r_lightScale.GetFloat();
    lightColor[0] = lightscale * lightRegs[lightStage->color.registers[0]];
    lightColor[1] = lightscale * lightRegs[lightStage->color.registers[1]];
    lightColor[2] = lightscale * lightRegs[lightStage->color.registers[2]];
    lightColor[3] = lightRegs[lightStage->color.registers[3]];

    // go through the individual stages
    for ( int surfaceStageNum = 0; surfaceStageNum < surfaceShader->GetNumStages(); surfaceStageNum++ ) {
      const shaderStage_t* surfaceStage = surfaceShader->GetStage(surfaceStageNum);

      switch ( surfaceStage->lighting ) {
        case SL_AMBIENT: {
          // ignore ambient stages while drawing interactions
          break;
        }
        case SL_BUMP: {
          // ignore stage that fails the condition
          if ( !surfaceRegs[surfaceStage->conditionRegister] ) {
            break;
          }

          // draw any previous interaction
          RB_SubmittInteraction(&inter, DrawInteraction);
          inter.diffuseImage = NULL;
          inter.specularImage = NULL;
          RB_SetDrawInteraction(surfaceStage, surfaceRegs, &inter.bumpImage, inter.bumpMatrix, NULL);
          break;
        }
        case SL_DIFFUSE: {
          // ignore stage that fails the condition
          if ( !surfaceRegs[surfaceStage->conditionRegister] ) {
            break;
          }

          if ( inter.diffuseImage ) {
            RB_SubmittInteraction(&inter, DrawInteraction);
          }

          RB_SetDrawInteraction(surfaceStage, surfaceRegs, &inter.diffuseImage,
                                inter.diffuseMatrix, inter.diffuseColor.ToFloatPtr());
          inter.diffuseColor[0] *= lightColor[0];
          inter.diffuseColor[1] *= lightColor[1];
          inter.diffuseColor[2] *= lightColor[2];
          inter.diffuseColor[3] *= lightColor[3];
          inter.vertexColor = surfaceStage->vertexColor;
          break;
        }
        case SL_SPECULAR: {
          // ignore stage that fails the condition
          if ( !surfaceRegs[surfaceStage->conditionRegister] ) {
            break;
          }

          if ( inter.specularImage ) {
            RB_SubmittInteraction(&inter, DrawInteraction);
          }

          RB_SetDrawInteraction(surfaceStage, surfaceRegs, &inter.specularImage,
                                inter.specularMatrix, inter.specularColor.ToFloatPtr());
          inter.specularColor[0] *= lightColor[0];
          inter.specularColor[1] *= lightColor[1];
          inter.specularColor[2] *= lightColor[2];
          inter.specularColor[3] *= lightColor[3];
          inter.vertexColor = surfaceStage->vertexColor;
          break;
        }
      }
    }

    // draw the final interaction
    RB_SubmittInteraction(&inter, DrawInteraction);
  }
}

/*
=============
RB_GLSL_CreateDrawInteractions

=============
*/
static void RB_GLSL_CreateDrawInteractions(const drawSurf_t* surf, const viewLight_t* vLight, const int depthFunc = GLS_DEPTHFUNC_EQUAL) {
  if ( !surf ) {
    return;
  }

  // perform setup here that will be constant for all interactions
  GL_State(GLS_SRCBLEND_ONE | GLS_DSTBLEND_ONE | GLS_DEPTHMASK | depthFunc);

  // bind the vertex and fragment shader
  if ( r_usePhong.GetBool()) {
    GL_UseProgram(&interactionPhongShader);

    // Set the specular exponent now (NB: it could be cached instead)
    const float f = r_specularExponent.GetFloat();
    GL_Uniform1fv(offsetof(shaderProgram_t, specularExponent), &f);
  }
  else {
    GL_UseProgram(&interactionShader);
  }

  // Setup attributes arrays
  // Vertex attribute is always enabled
  // Color attribute is always enabled
  // TexCoord attribute is always enabled
  // Enable the rest
  GL_EnableVertexAttribArray(ATTR_TANGENT);
  GL_EnableVertexAttribArray(ATTR_BITANGENT);
  GL_EnableVertexAttribArray(ATTR_NORMAL);

  backEnd.currentSpace = NULL;

  for ( ; surf; surf = surf->nextOnLight ) {
    // perform setup here that will not change over multiple interaction passes

    if ( surf->space != backEnd.currentSpace ) {
      float mvp[16];
      RB_ComputeMVP(surf, mvp);
      GL_UniformMatrix4fv(offsetof(shaderProgram_t, modelViewProjectionMatrix), mvp);
    }

    // Hack Depth Range if necessary
    bool bNeedRestoreDepthRange = false;
    if (surf->space->weaponDepthHack && surf->space->modelDepthHack == 0.0f) {
      qglDepthRangef(0.0f, 0.5f);
      bNeedRestoreDepthRange = true;
    }

    // set the vertex pointers
    idDrawVert* ac = (idDrawVert*) vertexCache.Position(surf->geo->ambientCache);

    GL_VertexAttribPointer(offsetof(shaderProgram_t, attr_Normal), 3, GL_FLOAT, false, sizeof(idDrawVert),
                           RB_DRAWVERT( ac, normal));
    GL_VertexAttribPointer(offsetof(shaderProgram_t, attr_Bitangent), 3, GL_FLOAT, false, sizeof(idDrawVert),
                           RB_DRAWVERT( ac, tangents[1]));
    GL_VertexAttribPointer(offsetof(shaderProgram_t, attr_Tangent), 3, GL_FLOAT, false, sizeof(idDrawVert),
                           RB_DRAWVERT( ac, tangents[0]));
    GL_VertexAttribPointer(offsetof(shaderProgram_t, attr_TexCoord), 2, GL_FLOAT, false, sizeof(idDrawVert),
                           RB_DRAWVERT( ac, st));
    GL_VertexAttribPointer(offsetof(shaderProgram_t, attr_Vertex), 3, GL_FLOAT, false, sizeof(idDrawVert),
                           RB_DRAWVERT( ac, xyz));
    GL_VertexAttribPointer(offsetof(shaderProgram_t, attr_Color), 4, GL_UNSIGNED_BYTE, false, sizeof(idDrawVert),
                           RB_DRAWVERT( ac, color ));

    // this may cause RB_GLSL_DrawInteraction to be exacuted multiple
    // times with different colors and images if the surface or light have multiple layers
    RB_GLSL_CreateSingleDrawInteractions(surf, RB_GLSL_DrawInteraction, vLight);

    // Restore the Depth Range in case it have been hacked
    if ( bNeedRestoreDepthRange ) {
      qglDepthRangef( 0.0f, 1.0f );
    }

    backEnd.currentSpace = surf->space;
  }

  backEnd.currentSpace = NULL;

  // Restore attributes arrays
  // Vertex attribute is always enabled
  // Color attribute is always enabled
  // TexCoord attribute is always enabled
  GL_DisableVertexAttribArray(ATTR_TANGENT);
  GL_DisableVertexAttribArray(ATTR_BITANGENT);
  GL_DisableVertexAttribArray(ATTR_NORMAL);
}


// the separate stencil ops the current shadow pass last set: -1 unknown,
// 0 depth-fail, 1 depth-pass; RB_GLSL_StencilShadowPass forgets them
static int rbShadowExternal = -1;

/*
=====================
RB_T_GLSL_Shadow

the shadow volumes face INSIDE
=====================
*/
static void RB_T_GLSL_Shadow(const drawSurf_t* surf, const viewLight_t* vLight) {
  const srfTriangles_t* tri = surf->geo;

  if ( !tri->shadowCache ) {
    return;
  }

  // set the light position for the vertex program to project the rear surfaces
  if ( surf->space != backEnd.currentSpace ) {
    idVec4 localLight;

    R_GlobalPointToLocal(surf->space->modelMatrix, vLight->globalLightOrigin, localLight.ToVec3());
    localLight.w = 0.0f;
    GL_Uniform4fv(offsetof(shaderProgram_t, localLightOrigin), localLight.ToFloatPtr());
  }

  GL_VertexAttribPointer(offsetof(shaderProgram_t, attr_Vertex), 4, GL_FLOAT, false, sizeof(shadowCache_t),
                         vertexCache.Position(tri->shadowCache));

  // we always draw the sil planes, but we may not need to draw the front or rear caps
  int numIndexes;
  bool external = false;

  if ( !r_useExternalShadows.GetInteger()) {
    numIndexes = tri->numIndexes;
  }
  else if ( r_useExternalShadows.GetInteger() == 2 ) {   // force to no caps for testing
    numIndexes = tri->numShadowIndexesNoCaps;
  }
  else if ( !( surf->dsFlags & DSF_VIEW_INSIDE_SHADOW )) {
    // if we aren't inside the shadow projection, no caps are ever needed needed
    numIndexes = tri->numShadowIndexesNoCaps;
    external = true;
  }
  else if ( !vLight->viewInsideLight && !( surf->geo->shadowCapPlaneBits & SHADOW_CAP_INFINITE )) {
    // if we are inside the shadow projection, but outside the light, and drawing
    // a non-infinite shadow, we can skip some caps
    if ( vLight->viewSeesShadowPlaneBits & surf->geo->shadowCapPlaneBits ) {
      // we can see through a rear cap, so we need to draw it, but we can skip the
      // caps on the actual surface
      numIndexes = tri->numShadowIndexesNoFrontCaps;
    }
    else {
      // we don't need to draw any caps
      numIndexes = tri->numShadowIndexesNoCaps;
    }

    external = true;
  }
  else {
    // must draw everything
    numIndexes = tri->numIndexes;
  }

  // depth-fail stencil shadows, else traditional depth-pass ones; most
  // surfaces of a light repeat the previous one's ops, sent only on a change
  if ( rbShadowExternal != (int)external ) {
    if ( !external ) {
      qglStencilOpSeparate(backEnd.viewDef->isMirror ? GL_FRONT : GL_BACK, GL_KEEP, GL_DECR, GL_KEEP);
      qglStencilOpSeparate(backEnd.viewDef->isMirror ? GL_BACK : GL_FRONT, GL_KEEP, GL_INCR, GL_KEEP);
    } else {
      qglStencilOpSeparate(backEnd.viewDef->isMirror ? GL_FRONT : GL_BACK, GL_KEEP, GL_KEEP, GL_INCR);
      qglStencilOpSeparate(backEnd.viewDef->isMirror ? GL_BACK : GL_FRONT, GL_KEEP, GL_KEEP, GL_DECR);
    }
    rbShadowExternal = (int)external;
  }
  RB_DrawShadowElementsWithCounters(tri, numIndexes);

  // patent-free work around
  /*if (!external) {
    // "preload" the stencil buffer with the number of volumes
    // that get clipped by the near or far clip plane
    qglStencilOp(GL_KEEP, GL_DECR, GL_DECR);
    GL_Cull(CT_FRONT_SIDED);
    RB_DrawShadowElementsWithCounters(tri, numIndexes);
    qglStencilOp(GL_KEEP, GL_INCR, GL_INCR);
    GL_Cull(CT_BACK_SIDED);
    RB_DrawShadowElementsWithCounters(tri, numIndexes);
  }

  // traditional depth-pass stencil shadows
  qglStencilOp(GL_KEEP, GL_KEEP, GL_INCR);
  GL_Cull(CT_FRONT_SIDED);
  RB_DrawShadowElementsWithCounters(tri, numIndexes);

  qglStencilOp(GL_KEEP, GL_KEEP, GL_DECR);
  GL_Cull(CT_BACK_SIDED);
  RB_DrawShadowElementsWithCounters(tri, numIndexes);*/
}


/*
======================
RB_RenderDrawSurfChainWithFunction
======================
*/
void RB_GLSL_RenderDrawSurfChainWithFunction(const drawSurf_t* drawSurfs,
                                             void (* triFunc_)(const drawSurf_t*, const viewLight_t*), const viewLight_t* vLight) {
  const drawSurf_t* drawSurf;

  backEnd.currentSpace = NULL;

  for ( drawSurf = drawSurfs; drawSurf; drawSurf = drawSurf->nextOnLight ) {

    // Change the MVP matrix if needed
    if ( drawSurf->space != backEnd.currentSpace ) {
      float mvp[16];
      RB_ComputeMVP(drawSurf, mvp);
      // We can set the uniform now, as the shader is already bound
      GL_UniformMatrix4fv(offsetof(shaderProgram_t, modelViewProjectionMatrix), mvp);
    }

    // Hack Depth Range if necessary
    bool bNeedRestoreDepthRange = false;
    if (drawSurf->space->weaponDepthHack && drawSurf->space->modelDepthHack == 0.0f) {
      qglDepthRangef(0.0f, 0.5f);
      bNeedRestoreDepthRange = true;
    }

    // change the scissor if needed
    if ( r_useScissor.GetBool() && !backEnd.currentScissor.Equals(drawSurf->scissorRect)) {
      backEnd.currentScissor = drawSurf->scissorRect;
      if (( backEnd.currentScissor.x2 + 1 - backEnd.currentScissor.x1 ) < 0.0f ||
          ( backEnd.currentScissor.y2 + 1 - backEnd.currentScissor.y1 ) < 0.0f ) {
        backEnd.currentScissor = backEnd.viewDef->scissor;
      }
      qglScissor(backEnd.viewDef->viewport.x1 + backEnd.currentScissor.x1,
                 backEnd.viewDef->viewport.y1 + backEnd.currentScissor.y1,
                 backEnd.currentScissor.x2 + 1 - backEnd.currentScissor.x1,
                 backEnd.currentScissor.y2 + 1 - backEnd.currentScissor.y1);

    }

    // render it
    triFunc_(drawSurf, vLight);

    // Restore the Depth Range in case it have been hacked
    if ( bNeedRestoreDepthRange ) {
      qglDepthRangef( 0.0f, 1.0f );
    }

    backEnd.currentSpace = drawSurf->space;
  }

  backEnd.currentSpace = NULL;
}

/*
=====================
RB_GLSL_StencilShadowPass

Stencil test should already be enabled, and the stencil buffer should have
been set to 128 on any surfaces that might receive shadows
=====================
*/
void RB_GLSL_StencilShadowPass(const drawSurf_t* drawSurfs, const viewLight_t* vLight) {

  //////////////
  // Skip cases
  //////////////

  if ( !r_shadows.GetBool()) {
    return;
  }

  if ( !drawSurfs ) {
    return;
  }

  //////////////////
  // Setup GL state
  //////////////////

  // Expected client GL state:
  // Vertex attribute enabled
  // Color attribute enabled

  // Use the stencil shadow shader
  GL_UseProgram(&stencilShadowShader);

  // Setup attributes arrays
  // Vertex attribute is always enabled
  // Disable Color attribute (as it is enabled by default)
  // Disable TexCoord attribute (as it is enabled by default)
  GL_DisableVertexAttribArray(ATTR_COLOR);
  GL_DisableVertexAttribArray(ATTR_TEXCOORD);

  // don't write to the color buffer, just the stencil buffer
  GL_State(GLS_DEPTHMASK | GLS_COLORMASK | GLS_ALPHAMASK | GLS_DEPTHFUNC_LESS);

  if ( r_shadowPolygonFactor.GetFloat() || r_shadowPolygonOffset.GetFloat()) {
    qglPolygonOffset(r_shadowPolygonFactor.GetFloat(), -r_shadowPolygonOffset.GetFloat());
    qglEnable(GL_POLYGON_OFFSET_FILL);
  }

  qglStencilFunc(GL_ALWAYS, 1, 255);

  // Culling will be done two side for shadows
  GL_Cull(CT_TWO_SIDED);

  rbShadowExternal = -1;
  RB_GLSL_RenderDrawSurfChainWithFunction(drawSurfs, RB_T_GLSL_Shadow, vLight);

  // Restore culling
  GL_Cull(CT_FRONT_SIDED);

  if ( r_shadowPolygonFactor.GetFloat() || r_shadowPolygonOffset.GetFloat()) {
    qglDisable(GL_POLYGON_OFFSET_FILL);
  }

  qglStencilFunc(GL_GEQUAL, 128, 255);
  qglStencilOp(GL_KEEP, GL_KEEP, GL_KEEP);


  // Restore attributes arrays
  // Vertex attribute is always enabled
  // Re-enable Color attribute (as it is enabled by default)
  // Re-enable TexCoord attribute (as it is enabled by default)
  GL_EnableVertexAttribArray(ATTR_COLOR);
  GL_EnableVertexAttribArray(ATTR_TEXCOORD);
}

/*
==================
RB_GLSL_DrawInteractions
==================
*/
void RB_GLSL_DrawInteractions(void) {

  ///////////////////////
  // For each light loop
  ///////////////////////

  const viewLight_t* vLight;
  //
  // for each light, perform adding and shadowing
  //
  for ( vLight = backEnd.viewDef->viewLights; vLight; vLight = vLight->next ) {

    //////////////
    // Skip Cases
    //////////////

    // do fogging later
    if ( vLight->lightShader->IsFogLight()) {
      continue;
    }

    if ( vLight->lightShader->IsBlendLight()) {
      continue;
    }

    if ( !vLight->localInteractions && !vLight->globalInteractions
         && !vLight->translucentInteractions ) {
      continue;
    }

    //////////////////
    // Setup GL state
    //////////////////

    // clear the stencil buffer if needed
    if ( vLight->globalShadows || vLight->localShadows ) {

      if ( r_useScissor.GetBool() && !backEnd.currentScissor.Equals(vLight->scissorRect)) {
        backEnd.currentScissor = vLight->scissorRect;
        if (( backEnd.currentScissor.x2 + 1 - backEnd.currentScissor.x1 ) < 0.0f ||
            ( backEnd.currentScissor.y2 + 1 - backEnd.currentScissor.y1 ) < 0.0f ) {
          backEnd.currentScissor = backEnd.viewDef->scissor;
        }
        qglScissor(backEnd.viewDef->viewport.x1 + backEnd.currentScissor.x1,
                   backEnd.viewDef->viewport.y1 + backEnd.currentScissor.y1,
                   backEnd.currentScissor.x2 + 1 - backEnd.currentScissor.x1,
                   backEnd.currentScissor.y2 + 1 - backEnd.currentScissor.y1);
      }

      qglClear(GL_STENCIL_BUFFER_BIT);
    }
    else {
      // no shadows, so no need to read or write the stencil buffer
      // we might in theory want to use GL_ALWAYS instead of disabling
      // completely, to satisfy the invarience rules
      qglStencilFunc(GL_ALWAYS, 128, 255);
    }

    RB_GLSL_StencilShadowPass(vLight->globalShadows, vLight);
    RB_GLSL_CreateDrawInteractions(vLight->localInteractions, vLight);
    RB_GLSL_StencilShadowPass(vLight->localShadows, vLight);
    RB_GLSL_CreateDrawInteractions(vLight->globalInteractions, vLight);

    // translucent surfaces never get stencil shadowed
    if ( r_skipTranslucent.GetBool()) {
      continue;
    }

    qglStencilFunc(GL_ALWAYS, 128, 255);
    RB_GLSL_CreateDrawInteractions(vLight->translucentInteractions, vLight, GLS_DEPTHFUNC_LESS);
  }

  // disable stencil shadow test
  qglStencilFunc(GL_ALWAYS, 128, 255);
}

// NB: oh, a nice global variable. Argh....
static idPlane fogPlanes[4];

/*
=====================
RB_T_BasicFog
=====================
*/
static void RB_T_GLSL_BasicFog(const drawSurf_t* surf, const viewLight_t* vLight) {
  if ( backEnd.currentSpace != surf->space ) {
    idPlane transfoFogPlane[4];

    //S
    R_GlobalPlaneToLocal(surf->space->modelMatrix, fogPlanes[0], transfoFogPlane[0]);
    transfoFogPlane[0][3] += 0.5;
    //T
    transfoFogPlane[1][0] = transfoFogPlane[1][1] = transfoFogPlane[1][2] = 0;
    transfoFogPlane[1][3] = 0.5;
    //T
    R_GlobalPlaneToLocal(surf->space->modelMatrix, fogPlanes[2], transfoFogPlane[2]);
    transfoFogPlane[2][3] += FOG_ENTER;
    //S
    R_GlobalPlaneToLocal(surf->space->modelMatrix, fogPlanes[3], transfoFogPlane[3]);

    idMat4 fogMatrix;
    fogMatrix[0] = transfoFogPlane[0].ToVec4();
    fogMatrix[1] = transfoFogPlane[1].ToVec4();
    fogMatrix[2] = transfoFogPlane[2].ToVec4();
    fogMatrix[3] = transfoFogPlane[3].ToVec4();

    GL_UniformMatrix4fv(offsetof(shaderProgram_t, fogMatrix), fogMatrix.ToFloatPtr());
  }

  idDrawVert* ac = (idDrawVert*) vertexCache.Position(surf->geo->ambientCache);

  GL_VertexAttribPointer(offsetof(shaderProgram_t, attr_Vertex), 3, GL_FLOAT, false, sizeof(idDrawVert),
                         RB_DRAWVERT( ac, xyz));

  RB_DrawElementsWithCounters(surf->geo);
}

/*
==================
RB_FogPass
==================
*/
void RB_GLSL_FogPass(const drawSurf_t* drawSurfs, const drawSurf_t* drawSurfs2, const viewLight_t* vLight) {

  drawSurf_t ds;
  const idMaterial* lightShader;
  const shaderStage_t* stage;
  const float* regs;

  // create a surface for the light frustom triangles, which are oriented drawn side out
  const srfTriangles_t* frustumTris = vLight->frustumTris;

  // if we ran out of vertex cache memory, skip it
  if ( !frustumTris->ambientCache ) {
    return;
  }

  // Initial expected GL state:
  // Texture 0 is active, and bound to NULL
  // Vertex attribute array is enabled
  // All other attributes array are disabled
  // No shaders active

  GL_UseProgram(&fogShader);

  // Setup attributes arrays
  // Vertex attribute is always enabled
  // Disable Color attribute (as it is enabled by default)
  // Disable TexCoord attribute (as it is enabled by default)
  GL_DisableVertexAttribArray(ATTR_COLOR);
  GL_DisableVertexAttribArray(ATTR_TEXCOORD);

  memset(&ds, 0, sizeof(ds));
  ds.space = &backEnd.viewDef->worldSpace;
  ds.geo = frustumTris;
  ds.scissorRect = backEnd.viewDef->scissor;

  // find the current color and density of the fog
  lightShader = vLight->lightShader;
  regs = vLight->shaderRegisters;
  // assume fog shaders have only a single stage
  stage = lightShader->GetStage(0);

  float lightColor[4];

  lightColor[0] = regs[stage->color.registers[0]];
  lightColor[1] = regs[stage->color.registers[1]];
  lightColor[2] = regs[stage->color.registers[2]];
  lightColor[3] = regs[stage->color.registers[3]];

  // FogColor
  GL_Uniform4fv(offsetof(shaderProgram_t, fogColor), lightColor);

  // calculate the falloff planes
  const float a = ( lightColor[3] <= 1.0 ) ? -0.5f / DEFAULT_FOG_DISTANCE : -0.5f / lightColor[3];

  // texture 0 is the falloff image
  // It is expected to be already active
  globalImages->fogImage->Bind();

  fogPlanes[0][0] = a * backEnd.viewDef->worldSpace.modelViewMatrix[2];
  fogPlanes[0][1] = a * backEnd.viewDef->worldSpace.modelViewMatrix[6];
  fogPlanes[0][2] = a * backEnd.viewDef->worldSpace.modelViewMatrix[10];
  fogPlanes[0][3] = a * backEnd.viewDef->worldSpace.modelViewMatrix[14];

  fogPlanes[1][0] = a * backEnd.viewDef->worldSpace.modelViewMatrix[0];
  fogPlanes[1][1] = a * backEnd.viewDef->worldSpace.modelViewMatrix[4];
  fogPlanes[1][2] = a * backEnd.viewDef->worldSpace.modelViewMatrix[8];
  fogPlanes[1][3] = a * backEnd.viewDef->worldSpace.modelViewMatrix[12];

  // texture 1 is the entering plane fade correction
  GL_SelectTexture(1);
  globalImages->fogEnterImage->Bind();
  // reactive texture 0 for next passes
  GL_SelectTexture(0);

  // T will get a texgen for the fade plane, which is always the "top" plane on unrotated lights
  fogPlanes[2][0] = 0.001f * vLight->fogPlane[0];
  fogPlanes[2][1] = 0.001f * vLight->fogPlane[1];
  fogPlanes[2][2] = 0.001f * vLight->fogPlane[2];
  fogPlanes[2][3] = 0.001f * vLight->fogPlane[3];

  // S is based on the view origin
  const float s = backEnd.viewDef->renderView.vieworg * fogPlanes[2].Normal() + fogPlanes[2][3];
  fogPlanes[3][0] = 0;
  fogPlanes[3][1] = 0;
  fogPlanes[3][2] = 0;
  fogPlanes[3][3] = FOG_ENTER + s;

  // draw it
  GL_State(GLS_DEPTHMASK | GLS_SRCBLEND_SRC_ALPHA | GLS_DSTBLEND_ONE_MINUS_SRC_ALPHA | GLS_DEPTHFUNC_EQUAL);
  RB_GLSL_RenderDrawSurfChainWithFunction(drawSurfs, RB_T_GLSL_BasicFog, vLight);
  RB_GLSL_RenderDrawSurfChainWithFunction(drawSurfs2, RB_T_GLSL_BasicFog, vLight);

  // the light frustum bounding planes aren't in the depth buffer, so use depthfunc_less instead
  // of depthfunc_equal
  GL_State(GLS_DEPTHMASK | GLS_SRCBLEND_SRC_ALPHA | GLS_DSTBLEND_ONE_MINUS_SRC_ALPHA | GLS_DEPTHFUNC_LESS);
  GL_Cull(CT_BACK_SIDED);
  RB_GLSL_RenderDrawSurfChainWithFunction(&ds, RB_T_GLSL_BasicFog, vLight);
  // Restore culling
  GL_Cull(CT_FRONT_SIDED);
  GL_State(GLS_DEPTHMASK | GLS_DEPTHFUNC_EQUAL); // Restore DepthFunc

  // Restore attributes arrays
  // Vertex attribute is always enabled
  // Re-enable Color attribute (as it is enabled by default)
  // Re-enable TexCoord attribute (as it is enabled by default)
  GL_EnableVertexAttribArray(ATTR_COLOR);
  GL_EnableVertexAttribArray(ATTR_TEXCOORD);
}

/*
==================
RB_T_FillDepthBuffer
==================
*/
/*
==================
RB_GLSL_DepthFillProgram

Switch the depth fill between its opaque and alpha-tested programs for one
surface; the program switched to gets the surface's MVP, as the pass only
sets it on the program current when the space changes.
==================
*/
static void RB_GLSL_DepthFillProgram(shaderProgram_t* program, const drawSurf_t* surf) {
  float mvp[16];
  if ( backEnd.glState.currentProgram == program ) {
    return;
  }
  GL_UseProgram(program);
  RB_ComputeMVP(surf, mvp);
  GL_UniformMatrix4fv(offsetof(shaderProgram_t, modelViewProjectionMatrix), mvp);
}

void RB_T_GLSL_FillDepthBuffer(const drawSurf_t* surf) {

  const idMaterial* const shader = surf->material;

  //////////////
  // Skip cases
  //////////////

  if ( !shader->IsDrawn()) {
    return;
  }

  const srfTriangles_t* const tri = surf->geo;

  // some deforms may disable themselves by setting numIndexes = 0
  if ( !tri->numIndexes ) {
    return;
  }

  // translucent surfaces don't put anything in the depth buffer and don't
  // test against it, which makes them fail the mirror clip plane operation
  if ( shader->Coverage() == MC_TRANSLUCENT ) {
    return;
  }

  if ( !tri->ambientCache ) {
    return;
  }

  // get the expressions for conditionals / color / texcoords
  const float* const regs = surf->shaderRegisters;

  // if all stages of a material have been conditioned off, don't do anything
  int stage;
  for ( stage = 0; stage < shader->GetNumStages(); stage++ ) {
    const shaderStage_t* pStage = shader->GetStage(stage);

    // check the stage enable condition
    if ( regs[pStage->conditionRegister] != 0 ) {
      break;
    }
  }

  if ( stage == shader->GetNumStages()) {
    return;
  }

  ///////////////////////////////////////////
  // GL Shader setup for the current surface
  ///////////////////////////////////////////

  // update the clip plane if needed
  if ( backEnd.viewDef->numClipPlanes && surf->space != backEnd.currentSpace ) {
    idPlane plane;

    R_GlobalPlaneToLocal(surf->space->modelMatrix, backEnd.viewDef->clipPlanes[0], plane);
    plane[3] += 0.5;  // the notch is in the middle

    GL_Uniform4fv(offsetof(shaderProgram_t, clipPlane), plane.ToFloatPtr());
  }

  // set polygon offset if necessary
  // NB: will be restored at the end of the process
  if ( shader->TestMaterialFlag(MF_POLYGONOFFSET)) {
    qglEnable(GL_POLYGON_OFFSET_FILL);
    qglPolygonOffset(r_offsetFactor.GetFloat(), r_offsetUnits.GetFloat() * shader->GetPolygonOffset());
  }

  // Color
  // black by default
  float color[4] = { 0, 0, 0, 1 };
  // subviews will just down-modulate the color buffer by overbright
  // NB: will be restored at end of the process
  if ( shader->GetSort() == SS_SUBVIEW ) {
    GL_State(GLS_SRCBLEND_DST_COLOR | GLS_DSTBLEND_ZERO | GLS_DEPTHFUNC_LESS);
    color[0] = color[1] = color[2] = 1.0f; // NB: was 1.0 / backEnd.overBright );
  }
  GL_Uniform4fv(offsetof(shaderProgram_t, glColor), color);

  // Get vertex data
  idDrawVert* ac = (idDrawVert*) vertexCache.Position(tri->ambientCache);

  // Setup attribute pointers
  GL_VertexAttribPointer(offsetof(shaderProgram_t, attr_Vertex), 3, GL_FLOAT, false, sizeof(idDrawVert),
                         RB_DRAWVERT( ac, xyz));
  GL_VertexAttribPointer(offsetof(shaderProgram_t, attr_TexCoord), 2, GL_FLOAT, false, sizeof(idDrawVert),
                         RB_DRAWVERT( ac, st));

  bool drawSolid = false;

  if ( shader->Coverage() == MC_OPAQUE ) {
    drawSolid = true;
  }

  ////////////////////////////////
  // Perforated surfaces handling
  ////////////////////////////////

  // we may have multiple alpha tested stages
  if ( shader->Coverage() == MC_PERFORATED ) {
    // if the only alpha tested stages are condition register omitted,
    // draw a normal opaque surface
    bool didDraw = false;

    ///////////////////////
    // For each stage loop
    ///////////////////////

    // perforated surfaces may have multiple alpha tested stages
    for ( stage = 0; stage < shader->GetNumStages(); stage++ ) {
      const shaderStage_t* pStage = shader->GetStage(stage);

      //////////////
      // Skip cases
      //////////////

      if ( !pStage->hasAlphaTest ) {
        continue;
      }

      // check the stage enable condition
      if ( regs[pStage->conditionRegister] == 0 ) {
        continue;
      }

      // if we at least tried to draw an alpha tested stage,
      // we won't draw the opaque surface
      didDraw = true;

      // set the alpha modulate
      color[3] = regs[pStage->color.registers[3]];

      // skip the entire stage if alpha would be black
      if ( color[3] <= 0 ) {
        continue;
      }

      //////////////////////////
      // GL Setup for the stage
      //////////////////////////

      // the alpha test needs the program with the texture and the discard
      if ( !backEnd.viewDef->numClipPlanes ) {
        RB_GLSL_DepthFillProgram(&zfillShader, surf);
      }

      // Color
      // alpha testing
      GL_Uniform4fv(offsetof(shaderProgram_t, glColor), color);
      GL_Uniform1fv(offsetof(shaderProgram_t, alphaTest), &regs[pStage->alphaTestRegister]);

      // bind the texture
      pStage->texture.image->Bind();

      // Setup the texture matrix if needed
      // NB: will be restored to identity
      if ( pStage->texture.hasMatrix ) {
        float matrix[16];
        RB_GetShaderTextureMatrix(surf->shaderRegisters, &pStage->texture, matrix);
        GL_UniformMatrix4fv(offsetof(shaderProgram_t, textureMatrix), matrix);
      }

      ///////////
      // Draw it
      ///////////
      RB_DrawElementsWithCounters(tri);

      ////////////////////////////////////////////////////////////
      // Restore everything to an acceptable state for next stage
      ////////////////////////////////////////////////////////////

      // Restore identity matrix
      if ( pStage->texture.hasMatrix ) {
        GL_UniformMatrix4fv(offsetof(shaderProgram_t, textureMatrix), mat4_identity.ToFloatPtr());
      }
    }

    if ( !didDraw ) {
      drawSolid = true;
    }

    ///////////////////////////////////////////////////////////
    // Restore everything to an acceptable state for next step
    ///////////////////////////////////////////////////////////

    // Restore color alpha to opaque
    color[3] = 1;
    GL_Uniform4fv(offsetof(shaderProgram_t, glColor), color);

    // Restore alphatest always passing
    static const float one[1] = { 1 };
    GL_Uniform1fv(offsetof(shaderProgram_t, alphaTest), one);

    // Restore white image binding to Tex0
    globalImages->whiteImage->Bind();

    // back to the opaque program, whose colour this surface already set
    if ( !backEnd.viewDef->numClipPlanes ) {
      RB_GLSL_DepthFillProgram(&zfillOpaqueShader, surf);
    }
  }

  ////////////////////////////////////////
  // Normal surfaces case (non perforated)
  ////////////////////////////////////////

  // draw the entire surface solid
  if ( drawSolid ) {
    ///////////
    // Draw it
    ///////////
    RB_DrawElementsWithCounters(tri);
  }

  /////////////////////////////////////////////
  // Restore everything to an acceptable state
  /////////////////////////////////////////////

  // reset polygon offset
  if ( shader->TestMaterialFlag(MF_POLYGONOFFSET)) {
    qglDisable(GL_POLYGON_OFFSET_FILL);
  }

  // Restore blending
  if ( shader->GetSort() == SS_SUBVIEW ) {
    GL_State(GLS_DEPTHFUNC_LESS);
  }
}

/*
=====================
RB_GLSL_FillDepthBuffer

If we are rendering a subview with a near clip plane, use a second texture
to force the alpha test to fail when behind that clip plane
=====================
*/
void RB_GLSL_FillDepthBuffer(drawSurf_t** drawSurfs, int numDrawSurfs) {

  //////////////
  // Skip cases
  //////////////

  // if we are just doing 2D rendering, no need to fill the depth buffer
  if ( !backEnd.viewDef->viewEntitys ) {
    return;
  }

  ////////////////////////////////////////
  // GL Shader setup for the current pass
  // (ie. common to each surface)
  ////////////////////////////////////////

  // Expected client GL State at this point
  // Tex0 active
  // Vertex attribute enabled
  // Color attribute enabled
  // Shader AlphaTest is one
  // Shader Texture Matrix is Identity

  // If clip planes are enabled in the view, use he "Clip" version of zfill shader
  // and enable the second texture for mirror plane clipping if needed
  if ( backEnd.viewDef->numClipPlanes ) {
    // Use he zfillClip shader
    GL_UseProgram(&zfillClipShader);

    // Bind the Texture 1 to alphaNotchImage
    GL_SelectTexture(1);
    globalImages->alphaNotchImage->Bind();

    // Be sure to reactivate Texture 0, as it will be bound right after
    GL_SelectTexture(0);
  }
    // If no clip planes, just use the regular zfill shader
  else {
    // opaque surfaces draw without discard; an alpha-tested stage switches
    // to zfillShader for itself (RB_GLSL_DepthFillProgram)
    GL_UseProgram(&zfillOpaqueShader);
  }

  // Setup attributes arrays
  // Vertex attribute is always enabled
  // TexCoord attribute is always enabled
  // Disable Color attribute (as it is enabled by default)
  GL_DisableVertexAttribArray(ATTR_COLOR);

  // Texture 0 will be used for alpha tested surfaces. It should be already active.
  // Bind it to white image by default
  globalImages->whiteImage->Bind();

  // Decal surfaces may enable polygon offset
  // GAB Note: Looks like it is not needed, because in case of offsetted surface we will use the offset value of the surface
  // qglPolygonOffset(r_offsetFactor.GetFloat(), r_offsetUnits.GetFloat());

  // Depth func to LESS
  GL_State(GLS_DEPTHFUNC_LESS);

  // Enable stencil test if we are going to be using it for shadows.
  // If we didn't do this, it would be legal behavior to get z fighting
  // from the ambient pass and the light passes.
  qglEnable(GL_STENCIL_TEST);
  qglStencilFunc(GL_ALWAYS, 1, 255);

  //////////////////////////
  // For each surfaces loop
  //////////////////////////

  // Optimization to only change MVP matrix when needed
  backEnd.currentSpace = NULL;

  for ( int i = 0; i < numDrawSurfs; i++ ) {

    const drawSurf_t* const drawSurf = drawSurfs[i];

    ///////////////////////////////////////////
    // GL shader setup for the current surface
    ///////////////////////////////////////////

    // Change the MVP matrix if needed
    if ( drawSurf->space != backEnd.currentSpace ) {
      float mvp[16];
      RB_ComputeMVP(drawSurf, mvp);
      // We can set the uniform now as it shader is already bound
      GL_UniformMatrix4fv(offsetof(shaderProgram_t, modelViewProjectionMatrix), mvp);
    }

    // Hack Depth Range if necessary
    bool bNeedRestoreDepthRange = false;
    if (drawSurf->space->weaponDepthHack && drawSurf->space->modelDepthHack == 0.0f) {
      qglDepthRangef(0, 0.5);
      bNeedRestoreDepthRange = true;
    }

    // change the scissor if needed
    if ( r_useScissor.GetBool() && !backEnd.currentScissor.Equals(drawSurf->scissorRect)) {
      backEnd.currentScissor = drawSurf->scissorRect;
      if (( backEnd.currentScissor.x2 + 1 - backEnd.currentScissor.x1 ) < 0.0f ||
          ( backEnd.currentScissor.y2 + 1 - backEnd.currentScissor.y1 ) < 0.0f ) {
        backEnd.currentScissor = backEnd.viewDef->scissor;
      }
      qglScissor(backEnd.viewDef->viewport.x1 + backEnd.currentScissor.x1,
                 backEnd.viewDef->viewport.y1 + backEnd.currentScissor.y1,
                 backEnd.currentScissor.x2 + 1 - backEnd.currentScissor.x1,
                 backEnd.currentScissor.y2 + 1 - backEnd.currentScissor.y1);
    }

    ////////////////////
    // Do the real work
    ////////////////////
    RB_T_GLSL_FillDepthBuffer(drawSurf);

    /////////////////////////////////////////////
    // Restore everything to an acceptable state
    /////////////////////////////////////////////

    if (bNeedRestoreDepthRange) {
      qglDepthRangef(0.0f, 1.0f);
    }

    // Let's change space for next iteration
    backEnd.currentSpace = drawSurf->space;
  }

  /////////////////////////////////////////////
  // Restore everything to an acceptable state
  /////////////////////////////////////////////
  // Restore current space to NULL
  backEnd.currentSpace = NULL;

  // Restore attributes arrays
  // Vertex attribute is always enabled
  // TexCoord attribute is always enabled
  // Re-enable Color attribute (as it is enabled by default)
  GL_EnableVertexAttribArray(ATTR_COLOR);

  // the early depth, for the stages that read it (#3877): a copy into a
  // depth texture, which GLES 2 cannot make
#ifdef HAVE_OPENGLES2
  depthCopied = false;
#else
  // read in place where it can be, else copied
  const bool inPlace = RB_DepthCaptureInPlace();
  depthCopied = inPlace || RB_DepthCaptureWanted();
  if ( depthCopied && !inPlace ) {
    globalImages->currentDepthImage->CopyDepthbuffer( backEnd.viewDef->viewport.x1,
                                                      backEnd.viewDef->viewport.y1,
                                                      backEnd.viewDef->viewport.x2 - backEnd.viewDef->viewport.x1 + 1,
                                                      backEnd.viewDef->viewport.y2 - backEnd.viewDef->viewport.y1 + 1,
                                                      true, true );
    GL_SelectTexture(0);
  }
#endif
}

/*
==================
RB_GLSL_DrawStageProgram

A stage through one of the custom stage programs: the surface's
attributes, the stage's images on their units, its vertex parms, and the
view's projection and _currentRender placement.  A post-process stage
reads the scene back, so its epilogue leaves the encoding alone.
==================
*/
static void RB_GLSL_DrawStageProgram(const drawSurf_t* surf, const shaderStage_t* pStage, int programId,
                                     idImage* const* images, int numImages, const idDrawVert* ac,
                                     const float mvp[16], const idVec4& localViewOrigin) {
  shaderProgram_t* const program = &stageShaders[programId];
  const float* const regs = surf->shaderRegisters;
  const newShaderStage_t* const newStage = pStage->newStage;
  const bool tangents = programId == GLSL_STAGE_BUMPY_ENVIRONMENT;
  float parms[MAX_VERTEX_PARMS][4];
  float hp[4];
  int i;

  GL_UseProgram(program);
  GL_UniformMatrix4fv(offsetof(shaderProgram_t, modelViewProjectionMatrix), mvp);
  GL_UniformMatrix4fv(offsetof(shaderProgram_t, modelMatrix), surf->space->modelMatrix);

  GL_VertexAttribPointer(offsetof(shaderProgram_t, attr_Vertex), 3, GL_FLOAT, false, sizeof(idDrawVert),
                         RB_DRAWVERT( ac, xyz));
  GL_VertexAttribPointer(offsetof(shaderProgram_t, attr_TexCoord), 2, GL_FLOAT, false, sizeof(idDrawVert),
                         RB_DRAWVERT( ac, st));
  GL_VertexAttribPointer(offsetof(shaderProgram_t, attr_Color), 4, GL_UNSIGNED_BYTE, false, sizeof(idDrawVert),
                         RB_DRAWVERT( ac, color ));
  if ( tangents ) {
    GL_EnableVertexAttribArray(ATTR_NORMAL);
    GL_EnableVertexAttribArray(ATTR_TANGENT);
    GL_EnableVertexAttribArray(ATTR_BITANGENT);
    GL_VertexAttribPointer(offsetof(shaderProgram_t, attr_Normal), 3, GL_FLOAT, false, sizeof(idDrawVert),
                           RB_DRAWVERT( ac, normal));
    GL_VertexAttribPointer(offsetof(shaderProgram_t, attr_Tangent), 3, GL_FLOAT, false, sizeof(idDrawVert),
                           RB_DRAWVERT( ac, tangents[0]));
    GL_VertexAttribPointer(offsetof(shaderProgram_t, attr_Bitangent), 3, GL_FLOAT, false, sizeof(idDrawVert),
                           RB_DRAWVERT( ac, tangents[1]));
  }

  GL_UniformMatrix4fv(offsetof(shaderProgram_t, modelViewMatrix), surf->space->modelViewMatrix);
  GL_UniformMatrix4fv(offsetof(shaderProgram_t, projectionMatrix), backEnd.viewDef->projectionMatrix);
  GL_Uniform4fv(offsetof(shaderProgram_t, localViewOrigin), localViewOrigin.ToFloatPtr());
  if ( newStage && program->vertexParms >= 0 && newStage->numVertexParms > 0 ) {
    for ( i = 0; i < newStage->numVertexParms; i++ ) {
      parms[i][0] = regs[newStage->vertexParms[i][0]];
      parms[i][1] = regs[newStage->vertexParms[i][1]];
      parms[i][2] = regs[newStage->vertexParms[i][2]];
      parms[i][3] = regs[newStage->vertexParms[i][3]];
    }
    qglUniform4fv(program->vertexParms, newStage->numVertexParms, &parms[0][0]);
  }
  if ( program->screenParms >= 0 ) {
    const float w = (float)( backEnd.viewDef->viewport.x2 - backEnd.viewDef->viewport.x1 + 1 );
    const float h = (float)( backEnd.viewDef->viewport.y2 - backEnd.viewDef->viewport.y1 + 1 );
    float sp[4];
    sp[0] = 1.0f / w;
    sp[1] = 1.0f / h;
    sp[2] = w / globalImages->currentRenderImage->uploadWidth;
    sp[3] = h / globalImages->currentRenderImage->uploadHeight;
    GL_Uniform4fv(offsetof(shaderProgram_t, screenParms), sp);
  }
  if ( surf->material->GetSort() >= SS_POST_PROCESS ) {
    RB_GLSLEpilogueParms( true, hp );
    hp[0] = hp[2] = hp[3] = 1.0f;
  }
  else {
    RB_GLSLEpilogueParms( RB_FilterBlend( pStage->drawStateBits ), hp );
  }
  GL_Uniform4fv(offsetof(shaderProgram_t, hdrParms), hp);

  for ( i = 0; i < numImages; i++ ) {
    if ( images[i] ) {
      GL_SelectTexture(i);
      images[i]->Bind();
    }
  }
  GL_SelectTexture(0);

  GL_State(pStage->drawStateBits);
  RB_DrawElementsWithCounters(surf->geo);

  for ( i = 1; i < numImages; i++ ) {
    if ( images[i] ) {
      GL_SelectTexture(i);
      globalImages->BindNull();
    }
  }
  GL_SelectTexture(0);
  if ( tangents ) {
    GL_DisableVertexAttribArray(ATTR_NORMAL);
    GL_DisableVertexAttribArray(ATTR_TANGENT);
    GL_DisableVertexAttribArray(ATTR_BITANGENT);
  }
}

/*
==================
RB_GLSL_DrawSoftParticle

A particle stage through the softening program (#3878), with the fade the
ARB2 path gives it: over the particle's diameter for an alpha blend, its
radius for an additive one, on the channels the blend reads.
==================
*/
static void RB_GLSL_DrawSoftParticle(const drawSurf_t* surf, const shaderStage_t* pStage, const idDrawVert* ac,
                                     const float color[4]) {
  static const GLfloat zero[1] = { 0 };
  static const GLfloat one[1] = { 1 };
  static const GLfloat oneScaled[1] = { 1 / 255.0f };
  static const GLfloat negOneScaled[1] = { -1.0f / 255.0f };
  static const float white[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
  const int srcBlend = pStage->drawStateBits & GLS_SRCBLEND_BITS;
  const float radius = surf->particle_radius;
  const float fadeRange = srcBlend == GLS_SRCBLEND_SRC_ALPHA ? radius * 2.0f : radius;
  float mvp[16];
  float parms[4][4];
  float sp[4];
  float hp[4];

  GL_UseProgram(RB_LowResRedraw() && softParticleKeepShader.program ? &softParticleKeepShader : &softParticleShader);
  // the softening replaces the model depth hack; the weapon's stays
  RB_ComputeMVPHack(surf, false, mvp);
  GL_UniformMatrix4fv(offsetof(shaderProgram_t, modelViewProjectionMatrix), mvp);
  GL_VertexAttribPointer(offsetof(shaderProgram_t, attr_Vertex), 3, GL_FLOAT, false, sizeof(idDrawVert),
                         RB_DRAWVERT( ac, xyz));
  GL_VertexAttribPointer(offsetof(shaderProgram_t, attr_TexCoord), 2, GL_FLOAT, false, sizeof(idDrawVert),
                         RB_DRAWVERT( ac, st));
  GL_VertexAttribPointer(offsetof(shaderProgram_t, attr_Color), 4, GL_UNSIGNED_BYTE, false, sizeof(idDrawVert),
                         RB_DRAWVERT( ac, color ));

  if ( pStage->texture.hasMatrix ) {
    float matrix[16];
    RB_GetShaderTextureMatrix(surf->shaderRegisters, &pStage->texture, matrix);
    GL_UniformMatrix4fv(offsetof(shaderProgram_t, textureMatrix), matrix);
  } else {
    GL_UniformMatrix4fv(offsetof(shaderProgram_t, textureMatrix), mat4_identity.ToFloatPtr());
  }
  // the particle system fades through the vertex colour; a stage that
  // ignores it takes the material's colour instead
  if ( pStage->vertexColor == SVC_IGNORE ) {
    GL_Uniform4fv(offsetof(shaderProgram_t, glColor), color);
    GL_Uniform1fv(offsetof(shaderProgram_t, colorModulate), zero);
    GL_Uniform1fv(offsetof(shaderProgram_t, colorAdd), one);
  } else {
    GL_Uniform4fv(offsetof(shaderProgram_t, glColor), white);
    GL_Uniform1fv(offsetof(shaderProgram_t, colorModulate),
                  pStage->vertexColor == SVC_INVERSE_MODULATE ? negOneScaled : oneScaled);
    GL_Uniform1fv(offsetof(shaderProgram_t, colorAdd), pStage->vertexColor == SVC_INVERSE_MODULATE ? one : zero);
  }

  parms[0][0] = radius;
  parms[0][1] = 1.0f / fadeRange;
  parms[0][2] = 1.0f / radius;
  // 1 where a fragment faded to nothing may be dropped
  parms[0][3] = RB_SOFT_FADE_DROPS( pStage->drawStateBits ) ? 1.0f : 0.0f;
  // an alpha blend fades its alpha, an additive one its colour
  parms[1][0] = parms[1][1] = parms[1][2] = srcBlend == GLS_SRCBLEND_SRC_ALPHA ? 1.0f : 0.0f;
  parms[1][3] = srcBlend == GLS_SRCBLEND_SRC_ALPHA ? 0.0f : 1.0f;
  // the fragments that change nothing, dropped before their blend
  parms[3][0] = RB_StageDropWeights(surf, pStage->drawStateBits, parms[2]) ? 1.0f : 0.0f;
  parms[3][1] = parms[3][2] = parms[3][3] = 0.0f;
  qglUniform4fv(backEnd.glState.currentProgram->vertexParms, 4, &parms[0][0]);

  if ( !RB_DepthInPlace( sp ) ) {
    sp[0] = 1.0f / globalImages->currentDepthImage->uploadWidth;
    sp[1] = 1.0f / globalImages->currentDepthImage->uploadHeight;
  }
  // twice the scale while a run draws at half resolution
  sp[0] *= RB_LowResScale();
  sp[1] *= RB_LowResScale();
  sp[2] = sp[3] = 0.0f;
  GL_Uniform4fv(offsetof(shaderProgram_t, screenParms), sp);

  // the scene encoding fold alone: no gamma or clamp on a blended particle
  hp[0] = hp[1] = hp[2] = hdr_scene_encode_scale;
  hp[3] = 1.0f;
  GL_Uniform4fv(offsetof(shaderProgram_t, hdrParms), hp);

  GL_SelectTexture(1);
  if ( RB_DepthInPlace( NULL ) ) {
    RB_BindDepthInPlace();
  } else {
    globalImages->currentDepthImage->Bind();
  }
  GL_SelectTexture(0);
  pStage->texture.image->Bind();

  // the program decides the depth test, so the particle can overdraw
  GL_State(pStage->drawStateBits | GLS_DEPTHFUNC_ALWAYS);
  const bool depthBounds = RB_SoftDepthBounds(surf, pStage->drawStateBits);
  RB_DrawElementsWithCounters(surf->geo);
  if ( depthBounds ) {
    RB_SoftDepthBoundsEnd();
  }

  GL_SelectTexture(1);
  globalImages->BindNull();
  GL_SelectTexture(0);
}

/*
==================
RB_GLSL_T_RenderShaderPasses

This is also called for the generated 2D rendering
==================
*/
void RB_GLSL_T_RenderShaderPasses(const drawSurf_t* surf, const float mvp[16]) {

  // global constants
  static const GLfloat zero[1] = { 0 };
  static const GLfloat one[1] = { 1 };
  static const GLfloat oneScaled[1] = { 1 / 255.0f };
  static const GLfloat negOneScaled[1] = { -1.0f / 255.0f };

  // usefull pointers
  const idMaterial* const shader = surf->material;
  const srfTriangles_t* const tri = surf->geo;

  //////////////
  // Skip cases
  //////////////

  if ( !shader->HasAmbient()) {
    return;
  }

  if ( shader->IsPortalSky()) {
    return;
  }

  // some deforms may disable themselves by setting numIndexes = 0
  if ( !tri->numIndexes ) {
    return;
  }

  if ( !tri->ambientCache ) {
    return;
  }

  ///////////////////////////////////
  // GL shader setup for the surface
  // (ie. common to each Stage)
  ///////////////////////////////////

  // change the scissor if needed
  if ( r_useScissor.GetBool() && !backEnd.currentScissor.Equals(surf->scissorRect)) {
    backEnd.currentScissor = surf->scissorRect;
    if (( backEnd.currentScissor.x2 + 1 - backEnd.currentScissor.x1 ) < 0.0f ||
        ( backEnd.currentScissor.y2 + 1 - backEnd.currentScissor.y1 ) < 0.0f ) {
      backEnd.currentScissor = backEnd.viewDef->scissor;
    }
    qglScissor(backEnd.viewDef->viewport.x1 + backEnd.currentScissor.x1,
               backEnd.viewDef->viewport.y1 + backEnd.currentScissor.y1,
               backEnd.currentScissor.x2 + 1 - backEnd.currentScissor.x1,
               backEnd.currentScissor.y2 + 1 - backEnd.currentScissor.y1);

  }

  // set polygon offset if necessary
  // NB: must be restored at end of process
  if ( shader->TestMaterialFlag(MF_POLYGONOFFSET)) {
    qglEnable(GL_POLYGON_OFFSET_FILL);
    qglPolygonOffset(r_offsetFactor.GetFloat(), r_offsetUnits.GetFloat() * shader->GetPolygonOffset());
  }

  // set face culling appropriately
  GL_Cull(shader->GetCullType());

  // Location of vertex attributes data
  const idDrawVert* const ac = (const idDrawVert* const) vertexCache.Position(tri->ambientCache);

  // get the expressions for conditionals / color / texcoords
  const float* const regs = surf->shaderRegisters;

  // Caches to set per surface shader GL state only when necessary
  bool bMVPSet[TG_GLASSWARP-TG_EXPLICIT]; memset(bMVPSet, 0, (TG_GLASSWARP-TG_EXPLICIT)*sizeof(bool));
  bool bVASet [TG_GLASSWARP-TG_EXPLICIT]; memset(bVASet , 0, (TG_GLASSWARP-TG_EXPLICIT)*sizeof(bool));

  // precompute the local view origin (might be needed for some texgens)
  idVec4 localViewOrigin;
  R_GlobalPointToLocal(surf->space->modelMatrix, backEnd.viewDef->renderView.vieworg, localViewOrigin.ToVec3());
  localViewOrigin.w = 1.0f;

  // softened particles: flagged by the front end, with the view's depth captured (#3878)
  const bool softParticle = ( surf->dsFlags & DSF_SOFT_PARTICLE ) != 0 && surf->particle_radius > 0.0f
    && depthCopied && softParticleShader.program && !r_skipNewAmbient.GetBool();

  // the GUI correction LUT, when the surface is a GUI and the output transform asks for it
  unsigned int guiLut = 0;
  if ( shader->GetSort() == SS_GUI ) {
    if ( !HDR_GuiCorrectionActive( &guiLut ) ) {
      guiLut = 0;
    }
  }

  ///////////////////////
  // For each stage loop
  ///////////////////////
  for ( int stage = 0; stage < shader->GetNumStages(); stage++ ) {

    const shaderStage_t* const pStage = shader->GetStage(stage);

    ///////////////
    // Skip cases
    ///////////////

    // check the enable condition
    if ( regs[pStage->conditionRegister] == 0 ) {
      continue;
    }

    // skip the stages involved in lighting
    if ( pStage->lighting != SL_AMBIENT ) {
      continue;
    }

    // skip if the stage is ( GL_ZERO, GL_ONE ), which is used for some alpha masks
    if (( pStage->drawStateBits & ( GLS_SRCBLEND_BITS | GLS_DSTBLEND_BITS )) ==
        ( GLS_SRCBLEND_ZERO | GLS_DSTBLEND_ONE )) {
      continue;
    }

    // see if we are a new-style stage
    const newShaderStage_t* const newStage = pStage->newStage;

    if ( newStage ) {
      // new style stages: the ones the game data names have programs here
      if ( r_skipNewAmbient.GetBool() || newStage->glslProgram == GLSL_STAGE_NONE
          || !stageShaders[newStage->glslProgram].program ) {
        continue;
      }
      RB_GLSL_DrawStageProgram(surf, pStage, newStage->glslProgram, newStage->fragmentProgramImages,
                               newStage->numFragmentProgramImages, ac, mvp, localViewOrigin);
    }
    else if ( softParticle && ( ( pStage->drawStateBits & GLS_SRCBLEND_BITS ) == GLS_SRCBLEND_ONE
        || ( pStage->drawStateBits & GLS_SRCBLEND_BITS ) == GLS_SRCBLEND_SRC_ALPHA ) ) {
      // softened by the engine, unless the material brought its own program (above)
      const deform_t dfm = surf->material->Deform();
      const float gain = ( dfm == DFRM_PARTICLE || dfm == DFRM_PARTICLE2 )
        ? hdr_particle_gain : hdr_emissive_gain;
      float color[4];
      color[0] = regs[pStage->color.registers[0]];
      color[1] = regs[pStage->color.registers[1]];
      color[2] = regs[pStage->color.registers[2]];
      color[3] = regs[pStage->color.registers[3]];
      // an additive particle is emitted light: the emissive headroom
      if ( hdr_output_active && gain != 1.0f
          && ( pStage->drawStateBits & GLS_DSTBLEND_BITS ) == GLS_DSTBLEND_ONE ) {
        color[0] *= gain;
        color[1] *= gain;
        color[2] *= gain;
      }
      RB_GLSL_DrawSoftParticle(surf, pStage, ac, color);
    }
    else {

      // old style stages

      /////////////////////////
      // Additional skip cases
      /////////////////////////

      // precompute the color
      const float color[4] = {
        regs[pStage->color.registers[0]],
        regs[pStage->color.registers[1]],
        regs[pStage->color.registers[2]],
        regs[pStage->color.registers[3]]
      };

      // skip the entire stage if an add would be black
      if (
        ( pStage->drawStateBits & ( GLS_SRCBLEND_BITS | GLS_DSTBLEND_BITS )) == ( GLS_SRCBLEND_ONE | GLS_DSTBLEND_ONE )
        && color[0] <= 0 && color[1] <= 0 && color[2] <= 0 ) {
        continue;
      }

      // skip the entire stage if a blend would be completely transparent
      if (( pStage->drawStateBits & ( GLS_SRCBLEND_BITS | GLS_DSTBLEND_BITS )) ==
          ( GLS_SRCBLEND_SRC_ALPHA | GLS_DSTBLEND_ONE_MINUS_SRC_ALPHA )
          && color[3] <= 0 ) {
        continue;
      }

      /////////////////////////////////
      // GL shader setup for the stage
      /////////////////////////////////
      // The very first thing we need to do before going down into GL is to choose he correct GLSL shader depending on
      // the associated TexGen. Then, setup its specific uniforms/attribs, and then only we can setup the common uniforms/attribs

      if ( pStage->texture.texgen == TG_DIFFUSE_CUBE ) {
        // Not used in game, but implemented because trivial

        // This is diffuse cube mapping
        GL_UseProgram(&diffuseCubeShader);

        // Possible that normals should be transformed by a normal matrix in the shader ? I am not sure...

        // Setup texcoord array to use the normals
        GL_VertexAttribPointer(offsetof(shaderProgram_t, attr_TexCoord), 3, GL_FLOAT, false, sizeof(idDrawVert),
                               RB_DRAWVERT( ac, normal));

        // Setup the texture matrix
        if ( pStage->texture.hasMatrix ) {
          float matrix[16];
          RB_GetShaderTextureMatrix(surf->shaderRegisters, &pStage->texture, matrix);
          GL_UniformMatrix4fv(offsetof(shaderProgram_t, textureMatrix), matrix);
        }
      }
      else if ( pStage->texture.texgen == TG_SKYBOX_CUBE ) {
        // This is skybox cube mapping
        GL_UseProgram(&skyboxCubeShader);

        // Disable TexCoord attribute
        GL_DisableVertexAttribArray(ATTR_TEXCOORD);

        // Setup the local view origin uniform
        GL_Uniform4fv(offsetof(shaderProgram_t, localViewOrigin), localViewOrigin.ToFloatPtr());

        // Setup the texture matrix
        if ( pStage->texture.hasMatrix ) {
          float matrix[16];
          RB_GetShaderTextureMatrix(surf->shaderRegisters, &pStage->texture, matrix);
          GL_UniformMatrix4fv(offsetof(shaderProgram_t, textureMatrix), matrix);
        }
      }
      else if ( pStage->texture.texgen == TG_WOBBLESKY_CUBE ) {
        // This is skybox cube mapping, with special texture matrix
        GL_UseProgram(&skyboxCubeShader);

        // Disable TexCoord attribute
        GL_DisableVertexAttribArray(ATTR_TEXCOORD);

        // Setup the local view origin uniform
        GL_Uniform4fv(offsetof(shaderProgram_t, localViewOrigin), localViewOrigin.ToFloatPtr());

        // Setup the texture matrix
        // Note: here, we combine the shader texturematrix and precomputed wobblesky matrix
        if ( pStage->texture.hasMatrix ) {
          float texturematrix[16];
          RB_GetShaderTextureMatrix(surf->shaderRegisters, &pStage->texture, texturematrix);
          float finalmatrix[16];
          myGlMultMatrix(texturematrix, surf->wobbleTransform, finalmatrix);
          GL_UniformMatrix4fv(offsetof(shaderProgram_t, textureMatrix), finalmatrix);
        }
        else {
          GL_UniformMatrix4fv(offsetof(shaderProgram_t, textureMatrix), surf->wobbleTransform);
        }
      }
      else if ( pStage->texture.texgen == TG_SCREEN ) {
        // Not used in game, so not implemented
        continue;
      }
      else if ( pStage->texture.texgen == TG_SCREEN2 ) {
        // Not used in game, so not implemented
        continue;
      }
      else if ( pStage->texture.texgen == TG_GLASSWARP ) {
        // Not used in game, so not implemented. The shader code is even not present in original D3 data
        continue;
      }
      else if ( pStage->texture.texgen == TG_REFLECT_CUBE ) {
        // This is reflection cubemapping
        // with a bump map: per-pixel through the normal map, as ARB2's bumpy environment
        const shaderStage_t* const bumpStage = shader->GetBumpStage();
        if ( bumpStage && stageShaders[GLSL_STAGE_BUMPY_ENVIRONMENT].program ) {
          idImage* images[2];
          images[0] = pStage->texture.image;
          images[1] = bumpStage->texture.image;
          RB_GLSL_DrawStageProgram(surf, pStage, GLSL_STAGE_BUMPY_ENVIRONMENT, images, 2, ac, mvp, localViewOrigin);
          continue;
        }
        GL_UseProgram(&reflectionCubeShader);

        // NB: in original D3, if the surface had a bump map it would lead to the "Bumpy reflection cubemaping" shader being used.
        // This is not implemented for now, we only do standard reflection cubemaping. Visual difference is really minor.

        // Setup texcoord array to use the normals
        GL_VertexAttribPointer(offsetof(shaderProgram_t, attr_TexCoord), 3, GL_FLOAT, false, sizeof(idDrawVert),
                               RB_DRAWVERT( ac, normal));

        // Setup the modelViewMatrix, we will need it to compute the reflection
        GL_UniformMatrix4fv(offsetof(shaderProgram_t, modelViewMatrix), surf->space->modelViewMatrix);

        // Setup the texture matrix like original D3 code does: using the transpose modelViewMatrix of the view
        // NB: this is curious, not sure why this is done like this....
        float mat[16];
        R_TransposeGLMatrix(backEnd.viewDef->worldSpace.modelViewMatrix, mat);
        GL_UniformMatrix4fv(offsetof(shaderProgram_t, textureMatrix), mat);
      }
      else {  // TG_EXPLICIT
        // Otherwise, this is just regular surface shader with explicit texcoords
        /* An in-world GUI is authored in display space; under the ACES 2.0
           output transform its texel goes through the transform's inverse
           first (the LUT on unit 1), so the forward transform puts it
           back.  Only SS_GUI pays for the fetches. */
        if ( guiLut ) {
          GL_UseProgram(&diffuseMapGuiShader);
          GL_SelectTexture(1);
          qglBindTexture(GL_TEXTURE_2D, guiLut);
          backEnd.glState.tmu[1].current2DMap = -1;
          GL_SelectTexture(0);
        }
        else {
          GL_UseProgram(&diffuseMapShader);
        }

        // Setup the TexCoord pointer
        GL_VertexAttribPointer(offsetof(shaderProgram_t, attr_TexCoord), 2, GL_FLOAT, false, sizeof(idDrawVert),
                               RB_DRAWVERT( ac, st));

        // Setup the texture matrix
        if ( pStage->texture.hasMatrix ) {
          float matrix[16];
          RB_GetShaderTextureMatrix(surf->shaderRegisters, &pStage->texture, matrix);
          GL_UniformMatrix4fv(offsetof(shaderProgram_t, textureMatrix), matrix);
        }
      }

      // Now we have a shader, we can setup the uniforms and attribute pointers common to all kind of shaders
      // The specifics have already been done in the shader selection code (see above)

      // Non-stage dependent state (per drawsurf, may be done once per GL shader)
      {
        // Vertex Attributes
        if ( !bVASet[pStage->texture.texgen] ) {

          // Setup the Vertex Attrib pointer
          GL_VertexAttribPointer(offsetof(shaderProgram_t, attr_Vertex), 3, GL_FLOAT, false, sizeof(idDrawVert),
                                 RB_DRAWVERT( ac, xyz));

          // Setup the Color pointer
          GL_VertexAttribPointer(offsetof(shaderProgram_t, attr_Color), 4, GL_UNSIGNED_BYTE, false, sizeof(idDrawVert),
                                 RB_DRAWVERT( ac, color ));

          bVASet[pStage->texture.texgen] = true;
        }

        // MVP
        if ( !bMVPSet[pStage->texture.texgen] ) {
          // Setup the MVP uniform
          GL_UniformMatrix4fv(offsetof(shaderProgram_t, modelViewProjectionMatrix), mvp);
          bMVPSet[pStage->texture.texgen] = true;
        }
      }

      // Stage dependent state

      /* Emissive headroom, the same rule the ARB renderer applies in
         draw_common.cpp.  An additive stage is light the surface emits -
         the glow on a monitor, a spark, a muzzle flash - and its colour
         is capped at the material's 1.0, so it lands on paper white and
         no higher.  This renderer sets stage colour through a uniform
         rather than glColor, which is why the option did not reach it.

         Only additive stages, and alpha is left alone: identical to the
         other renderer so the two cannot drift apart. */
      float emissive[4];
      const float *stageColor = color;
      {
        const int blend = pStage->drawStateBits
            & ( GLS_SRCBLEND_BITS | GLS_DSTBLEND_BITS );
        /* particles take their own gain, as in draw_common.cpp */
        const deform_t dfm = surf->material->Deform();
        const float hdr_emissive_gain_sel =
            ( dfm == DFRM_PARTICLE || dfm == DFRM_PARTICLE2 )
            ? hdr_particle_gain : hdr_emissive_gain;
        if ( hdr_output_active && hdr_emissive_gain_sel != 1.0f
            && ( blend & GLS_DSTBLEND_BITS ) == GLS_DSTBLEND_ONE ) {
          /* color is const here, so scale a copy rather than casting it
             away - the original is used further down for the vertex
             colour modulation and must not move. */
          emissive[0] = color[0] * hdr_emissive_gain_sel;
          emissive[1] = color[1] * hdr_emissive_gain_sel;
          emissive[2] = color[2] * hdr_emissive_gain_sel;
          emissive[3] = color[3];
          stageColor = emissive;
        }
      }

      // Setup the Color uniform
      GL_Uniform4fv(offsetof(shaderProgram_t, glColor), stageColor);

      // the epilogue: a filter blend's source is a factor, so it skips the
      // fold; a reflection is scene energy whatever its blend
      if ( backEnd.glState.currentProgram->hdrParms >= 0 ) {
        float hp[4];
        RB_GLSLEpilogueParms( pStage->texture.texgen != TG_REFLECT_CUBE
                              && RB_FilterBlend( pStage->drawStateBits ), hp );
        GL_Uniform4fv(offsetof(shaderProgram_t, hdrParms), hp);
      }

      // Setup the Color modulation
      switch ( pStage->vertexColor ) {
        case SVC_MODULATE: {
          GL_Uniform1fv(offsetof(shaderProgram_t, colorModulate), oneScaled);
          GL_Uniform1fv(offsetof(shaderProgram_t, colorAdd), zero);
          break;
        }
        case SVC_INVERSE_MODULATE: {
          GL_Uniform1fv(offsetof(shaderProgram_t, colorModulate), negOneScaled);
          GL_Uniform1fv(offsetof(shaderProgram_t, colorAdd), one);
          break;
        }
        default:
        case SVC_IGNORE:
          // This is already the default values (zero, one)
          break;
      }

      // bind the texture (this will be either a dynamic texture, or a static one)
      RB_BindVariableStageImage(&pStage->texture, regs);

      // set the state
      GL_State(pStage->drawStateBits);

      // set privatePolygonOffset if necessary
      if ( pStage->privatePolygonOffset ) {
        qglEnable(GL_POLYGON_OFFSET_FILL);
        qglPolygonOffset(r_offsetFactor.GetFloat(), r_offsetUnits.GetFloat() * pStage->privatePolygonOffset);
      }

      /////////////////////
      // Draw the surface!
      /////////////////////
      RB_DrawElementsWithCounters(tri);

      /////////////////////////////////////////////
      // Restore everything to an acceptable state
      /////////////////////////////////////////////

      // Disable the other attributes array
      if ( pStage->texture.texgen == TG_DIFFUSE_CUBE ) {
        // Restore identity to the texture matrix
        if ( pStage->texture.hasMatrix) {
          GL_UniformMatrix4fv(offsetof(shaderProgram_t, textureMatrix), mat4_identity.ToFloatPtr());
        }
      }
      else if ( pStage->texture.texgen == TG_SKYBOX_CUBE ) {
        // Reenable TexCoord attribute
        GL_EnableVertexAttribArray(ATTR_TEXCOORD);

        // Restore identity to the texture matrix
        if ( pStage->texture.hasMatrix) {
          GL_UniformMatrix4fv(offsetof(shaderProgram_t, textureMatrix), mat4_identity.ToFloatPtr());
        }
      }
      else if ( pStage->texture.texgen == TG_WOBBLESKY_CUBE ) {
        // Reenable TexCoord attribute
        GL_EnableVertexAttribArray(ATTR_TEXCOORD);

        // Restore identity to the texture matrix (shall be done each time, as there is the wobblesky transform combined inside)
        GL_UniformMatrix4fv(offsetof(shaderProgram_t, textureMatrix), mat4_identity.ToFloatPtr());
      }
      else if ( pStage->texture.texgen == TG_SCREEN ) {
      }
      else if ( pStage->texture.texgen == TG_SCREEN2 ) {
      }
      else if ( pStage->texture.texgen == TG_GLASSWARP ) {
      }
      else if ( pStage->texture.texgen == TG_REFLECT_CUBE ) {
        // Restore identity to the texture matrix (shall be done each time)
        GL_UniformMatrix4fv(offsetof(shaderProgram_t, textureMatrix), mat4_identity.ToFloatPtr());
      }
      else {
        // Restore identity to the texture matrix
        if ( pStage->texture.hasMatrix) {
          GL_UniformMatrix4fv(offsetof(shaderProgram_t, textureMatrix), mat4_identity.ToFloatPtr());
        }
      }

      // unset privatePolygonOffset if necessary
      if ( pStage->privatePolygonOffset && !surf->material->TestMaterialFlag(MF_POLYGONOFFSET)) {
        qglDisable(GL_POLYGON_OFFSET_FILL);
      }
      else if ( pStage->privatePolygonOffset && surf->material->TestMaterialFlag(MF_POLYGONOFFSET)) {
        qglPolygonOffset(r_offsetFactor.GetFloat(), r_offsetUnits.GetFloat() * shader->GetPolygonOffset());
      }

      // Restore color modulation state to default values
      if ( pStage->vertexColor != SVC_IGNORE ) {
        GL_Uniform1fv(offsetof(shaderProgram_t, colorModulate), zero);
        GL_Uniform1fv(offsetof(shaderProgram_t, colorAdd), one);
      }

      // Don't touch the rest, as this will either reset by the next stage, or handled by end of this method
    }
  }

  /////////////////////////////////////////////
  // Restore everything to an acceptable state
  /////////////////////////////////////////////

  // reset polygon offset
  if ( shader->TestMaterialFlag(MF_POLYGONOFFSET)) {
    qglDisable(GL_POLYGON_OFFSET_FILL);
  }
}

/*
=====================
RB_GLSL_DrawShaderPasses

Draw non-light dependent passes
=====================
*/
static float rbAmbientMVP[16];	// the current space's, for RB_GLSL_DrawAmbientSurf

static void RB_GLSL_DrawAmbientSurf(const drawSurf_t* surf) {
  // Change the MVP matrix if needed
  if ( surf->space != backEnd.currentSpace ) {
    RB_ComputeMVP(surf, rbAmbientMVP);
    // We can't set the uniform now, as we still don't know which shader to use
  }

  // Hack Depth Range if necessary
  bool bNeedRestoreDepthRange = false;
  if (surf->space->weaponDepthHack && surf->space->modelDepthHack == 0.0f) {
    qglDepthRangef(0.0f, 0.5f);
    bNeedRestoreDepthRange = true;
  }

  ////////////////////
  // Do the real work
  ////////////////////
  RB_GLSL_T_RenderShaderPasses(surf, rbAmbientMVP);

  if (bNeedRestoreDepthRange) {
    qglDepthRangef(0.0f, 1.0f);
  }

  backEnd.currentSpace = surf->space;
}

int RB_GLSL_DrawShaderPasses(drawSurf_t** drawSurfs, int numDrawSurfs) {

  //////////////
  // Skip cases
  //////////////

  // only obey skipAmbient if we are rendering a view
  if ( backEnd.viewDef->viewEntitys && r_skipAmbient.GetBool()) {
    return numDrawSurfs;
  }

  // if we are about to draw the first surface that needs
  // the rendering in a texture, copy it over
  if ( drawSurfs[0]->material->GetSort() >= SS_POST_PROCESS ) {
    if ( r_skipPostProcess.GetBool()) {
      return 0;
    }

    // only dump if in a 3d view
    if ( backEnd.viewDef->viewEntitys ) {
      // only the part the post-process surfaces can read, where that is known
      int rect[4];
      const bool part = RB_CurrentRenderCopyRect(drawSurfs, numDrawSurfs, rect);
      globalImages->currentRenderImage->CopyFramebuffer(backEnd.viewDef->viewport.x1,
                                                        backEnd.viewDef->viewport.y1,
                                                        backEnd.viewDef->viewport.x2 - backEnd.viewDef->viewport.x1 + 1,
                                                        backEnd.viewDef->viewport.y2 - backEnd.viewDef->viewport.y1 + 1,
                                                        true, part ? rect : NULL);
    }

    backEnd.currentRenderCopied = true;
  }

  ////////////////////////////////////////
  // GL shader setup for the current pass
  // (ie. common to each surface)
  ////////////////////////////////////////

  // Texture 0 is expected to be active

  // Setup attributes arrays
  // Vertex attribute is always enabled
  // Color attribute is always enabled
  // Texcoord attribute is always enabled

  /////////////////////////
  // For each surface loop
  /////////////////////////

  backEnd.currentSpace = NULL;

  int i;
  RB_LowResReady();
  for ( i = 0; i < numDrawSurfs; i++ ) {

    //////////////
    // Skip cases
    //////////////

    if ( drawSurfs[i]->material->SuppressInSubview()) {
      continue;
    }

    if ( backEnd.viewDef->isXraySubview && drawSurfs[i]->space->entityDef ) {
      if ( drawSurfs[i]->space->entityDef->parms.xrayIndex != 2 ) {
        continue;
      }
    }

    // we need to draw the post process shaders after we have drawn the fog lights
    if ( drawSurfs[i]->material->GetSort() >= SS_POST_PROCESS
         && !backEnd.currentRenderCopied ) {
      break;
    }

    {
      const int run = RB_LowResRun(drawSurfs, i, numDrawSurfs, RB_GLSL_DrawAmbientSurf);
      if ( run > 0 ) {
        i += run - 1;
        continue;
      }
    }
    RB_GLSL_DrawAmbientSurf(drawSurfs[i]);
  }

  /////////////////////////////////////////////
  // Restore everything to an acceptable state
  /////////////////////////////////////////////

  backEnd.currentSpace = NULL;

  // Restore culling
  GL_Cull(CT_FRONT_SIDED);

  // Restore attributes arrays
  // Vertex attribute is always enabled
  // Color attribute is always enabled
  // Texcoord attribute is always enabled

  // Trashed state:
  //   Current Program
  //   Tex0 binding

  // Return the counter of drawn surfaces
  return i;
}

/*
=====================
RB_T_BlendLight

=====================
*/
static void RB_T_GLSL_BlendLight(const drawSurf_t *surf, const viewLight_t* vLight) {
  const srfTriangles_t *tri = surf->geo;

  ////////////
  // GL setup
  ////////////

  // Shader uniforms

  // Setup the fogMatrix as being the local Light Projection
  // Only do this once per space
  if (backEnd.currentSpace != surf->space) {
    idPlane lightProject[4];

    int i;
    for (i = 0; i < 4; i++) {
      R_GlobalPlaneToLocal(surf->space->modelMatrix, vLight->lightProject[i], lightProject[i]);
    }

    idMat4 fogMatrix;
    fogMatrix[0] = lightProject[0].ToVec4();
    fogMatrix[1] = lightProject[1].ToVec4();
    fogMatrix[2] = lightProject[2].ToVec4();
    fogMatrix[3] = lightProject[3].ToVec4();
    GL_UniformMatrix4fv(offsetof(shaderProgram_t, fogMatrix), fogMatrix.ToFloatPtr());
  }

  // Attributes pointers

  // This gets used for both blend lights and shadow draws
  if (tri->ambientCache) {
    idDrawVert *ac = (idDrawVert *) vertexCache.Position(tri->ambientCache);
    GL_VertexAttribPointer(offsetof(shaderProgram_t, attr_Vertex), 3, GL_FLOAT, false, sizeof(idDrawVert), RB_DRAWVERT( ac, xyz));
  } else if (tri->shadowCache) {
    shadowCache_t *sc = (shadowCache_t *) vertexCache.Position(tri->shadowCache);
    GL_VertexAttribPointer(offsetof(shaderProgram_t, attr_Vertex), 3, GL_FLOAT, false, sizeof(shadowCache_t), RB_MEMBER_AT( sc, shadowCache_t, xyz ));
  }

  ////////////////////
  // Draw the surface
  ////////////////////
  RB_DrawElementsWithCounters(tri);
}

/*
=====================
RB_GLSL BlendLight

Dual texture together the falloff and projection texture with a blend
mode to the framebuffer, instead of interacting with the surface texture
=====================
*/
void RB_GLSL_BlendLight(const drawSurf_t *drawSurfs, const drawSurf_t *drawSurfs2, const viewLight_t* vLight) {
  const idMaterial * const lightShader = vLight->lightShader;
  const float * const regs = vLight->shaderRegisters;

  //////////////
  // Skip Cases
  //////////////

  if (!drawSurfs) {
    return;
  }

  if (r_skipBlendLights.GetBool()) {
    return;
  }

  ////////////////////////////////////
  // GL setup for the current pass
  // (ie. common to all Light Stages)
  ////////////////////////////////////

  // Use blendLight shader
  GL_UseProgram(&blendLightShader);

  // Texture 1 will get the falloff texture
  GL_SelectTexture(1);
  vLight->falloffImage->Bind();

  // Texture 0 will get the projected texture
  GL_SelectTexture(0);

  ////////////////////////
  // For each Light Stage
  ////////////////////////

  int i;
  for (i = 0; i < lightShader->GetNumStages(); i++) {
    const shaderStage_t *stage = lightShader->GetStage(i);

    //////////////
    // Skip Cases
    //////////////

    if (!regs[stage->conditionRegister]) {
      continue;
    }

    ////////////////////////////////////////
    // GL setup for the current Light Stage
    // (ie. common to all surfaces)
    ////////////////////////////////////////

    // Global GL state

    // Setup the drawState
    GL_State(GLS_DEPTHMASK | stage->drawStateBits | GLS_DEPTHFUNC_EQUAL);

    // Bind the projected texture
    stage->texture.image->Bind();

    // Shader Uniforms

    // Setup the texture matrix
    if ( stage->texture.hasMatrix ) {
      float matrix[16];
      RB_GetShaderTextureMatrix(regs, &stage->texture, matrix);
      GL_UniformMatrix4fv(offsetof(shaderProgram_t, textureMatrix), matrix);
    }

    // Setup the Fog Color
    float lightColor[4];
    lightColor[0] = regs[stage->color.registers[0]];
    lightColor[1] = regs[stage->color.registers[1]];
    lightColor[2] = regs[stage->color.registers[2]];
    lightColor[3] = regs[stage->color.registers[3]];
    // an additive blend light is a glow the volume emits: the emissive headroom, as on a material stage
    if ( hdr_output_active && hdr_emissive_gain != 1.0f
    		&& ( stage->drawStateBits & GLS_DSTBLEND_BITS ) == GLS_DSTBLEND_ONE ) {
    	lightColor[0] *= hdr_emissive_gain;
    	lightColor[1] *= hdr_emissive_gain;
    	lightColor[2] *= hdr_emissive_gain;
    }
    GL_Uniform4fv(offsetof(shaderProgram_t, fogColor), lightColor);

    ////////////////////
    // Do the Real Work
    ////////////////////

    RB_GLSL_RenderDrawSurfChainWithFunction(drawSurfs, RB_T_GLSL_BlendLight, vLight);
    RB_GLSL_RenderDrawSurfChainWithFunction(drawSurfs2, RB_T_GLSL_BlendLight, vLight);

    ////////////////////
    // GL state restore
    ////////////////////

    // Restore texture matrix to identity
    if (stage->texture.hasMatrix) {
      GL_UniformMatrix4fv(offsetof(shaderProgram_t, textureMatrix), mat4_identity.ToFloatPtr());
    }
  }
}

/*
==================
RB_FogAllLights
==================
*/
void RB_GLSL_FogAllLights(void) {

  //////////////
  // Skip Cases
  //////////////

  if (r_skipFogLights.GetBool() || backEnd.viewDef->isXraySubview /* dont fog in xray mode*/ ) {
    return;
  }

  /////////////////////////////////////////////
  // GL setup for the current pass
  // (ie. common to both fog and blend lights)
  /////////////////////////////////////////////

  // Disable Stencil Test
  qglDisable(GL_STENCIL_TEST);

  // Disable TexCoord array
  // Disable Color array
  GL_DisableVertexAttribArray(ATTR_TEXCOORD);
  GL_DisableVertexAttribArray(ATTR_COLOR);

  //////////////////
  // For each Light
  //////////////////

  const viewLight_t *vLight;
  for (vLight = backEnd.viewDef->viewLights; vLight; vLight = vLight->next) {

    //////////////
    // Skip Cases
    //////////////

    // We are only interested in Fog and Blend lights
    if (!vLight->lightShader->IsFogLight() && !vLight->lightShader->IsBlendLight()) {
      continue;
    }

    ///////////////////////
    // Do the Light passes
    ///////////////////////

    if (vLight->lightShader->IsFogLight()) {
      RB_GLSL_FogPass(vLight->globalInteractions, vLight->localInteractions, vLight);
    } else if (vLight->lightShader->IsBlendLight()) {
      RB_GLSL_BlendLight(vLight->globalInteractions, vLight->localInteractions, vLight);
    }
  }

  ////////////////////
  // GL state restore
  ////////////////////

  // Re-enable TexCoord array
  // Re-enable Color array
  GL_EnableVertexAttribArray(ATTR_TEXCOORD);
  GL_EnableVertexAttribArray(ATTR_COLOR);

  // Re-enable Stencil Test
  qglEnable(GL_STENCIL_TEST);
}


/*
=================
RB_BeginGLSLShaderPasses
=================
*/
void RB_GLSL_PrepareShaders(void) {

  // No shaders set by default
  GL_UseProgram(NULL);

  // Always enable the vertex, color and texcoord attributes arrays
  GL_EnableVertexAttribArray(ATTR_VERTEX);
  GL_EnableVertexAttribArray(ATTR_COLOR);
  GL_EnableVertexAttribArray(ATTR_TEXCOORD);
  // Disable the other arrays
  GL_DisableVertexAttribArray(ATTR_NORMAL);
  GL_DisableVertexAttribArray(ATTR_TANGENT);
  GL_DisableVertexAttribArray(ATTR_BITANGENT);
}

} // namespace gles2
