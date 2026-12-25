/*
 * gl_absent: the OpenGL names of a core that links no OpenGL.
 *
 * A core built with HAVE_OPENGL=0 offers the Metal renderer and no other.
 * It still carries the engine's GL code, which no renderer of such a
 * build runs: a native renderer calls no GL (R_NativeRenderer), and the
 * GL renderers are not in its Renderer option.  That code names the
 * functions every OpenGL library exports, and with no library linked
 * something has to answer to the names.  These do, and do nothing.  The
 * rest of GL the core reaches through pointers it looks up in a context,
 * which is never made.
 *
 * Compiled only for HAVE_OPENGL=0 (neo/Makefile.common), where it is the
 * one thing that stands between the core and the OpenGL framework.  The
 * types are GL's own sizes, spelled out so that no GL header is read.
 *
 * C89.
 */
#ifdef BOOM3_NO_OPENGL

#include <stddef.h>

typedef unsigned int  absent_enum;
typedef unsigned int  absent_uint;
typedef int           absent_int;
typedef unsigned char absent_boolean;

void glBindTexture(absent_enum target, absent_uint texture) { (void)target; (void)texture; }
void glBlendFunc(absent_enum s, absent_enum d) { (void)s; (void)d; }
void glClear(absent_uint mask) { (void)mask; }
void glClearColor(float r, float g, float b, float a) { (void)r; (void)g; (void)b; (void)a; }
void glClearDepth(double depth) { (void)depth; }
void glClearDepthf(float depth) { (void)depth; }
void glClearStencil(absent_int s) { (void)s; }
void glColorMask(absent_boolean r, absent_boolean g, absent_boolean b, absent_boolean a)
{ (void)r; (void)g; (void)b; (void)a; }
void glCullFace(absent_enum mode) { (void)mode; }
void glDeleteTextures(absent_int n, const absent_uint *textures) { (void)n; (void)textures; }
void glDepthFunc(absent_enum func) { (void)func; }
void glDepthMask(absent_boolean flag) { (void)flag; }
void glDepthRange(double n, double f) { (void)n; (void)f; }
void glDepthRangef(float n, float f) { (void)n; (void)f; }
void glDisable(absent_enum cap) { (void)cap; }
void glDrawArrays(absent_enum mode, absent_int first, absent_int count) { (void)mode; (void)first; (void)count; }
void glDrawElements(absent_enum mode, absent_int count, absent_enum type, const void *indices)
{ (void)mode; (void)count; (void)type; (void)indices; }
void glEnable(absent_enum cap) { (void)cap; }
void glFinish(void) { }
void glFlush(void) { }
void glFrontFace(absent_enum mode) { (void)mode; }
void glGenTextures(absent_int n, absent_uint *textures)
{
   absent_int i;
   for (i = 0; i < n; i++)
      textures[i] = 0;
}
absent_enum glGetError(void) { return 0; }
void glGetIntegerv(absent_enum pname, absent_int *params) { (void)pname; (void)params; }
const unsigned char *glGetString(absent_enum name) { (void)name; return NULL; }
absent_boolean glIsEnabled(absent_enum cap) { (void)cap; return 0; }
void glLineWidth(float width) { (void)width; }
void glPixelStorei(absent_enum pname, absent_int param) { (void)pname; (void)param; }
void glPolygonMode(absent_enum face, absent_enum mode) { (void)face; (void)mode; }
void glPolygonOffset(float factor, float units) { (void)factor; (void)units; }
void glReadPixels(absent_int x, absent_int y, absent_int w, absent_int h, absent_enum format,
      absent_enum type, void *pixels)
{ (void)x; (void)y; (void)w; (void)h; (void)format; (void)type; (void)pixels; }
void glScissor(absent_int x, absent_int y, absent_int w, absent_int h) { (void)x; (void)y; (void)w; (void)h; }
void glStencilFunc(absent_enum func, absent_int ref, absent_uint mask) { (void)func; (void)ref; (void)mask; }
void glStencilMask(absent_uint mask) { (void)mask; }
void glStencilOp(absent_enum fail, absent_enum zfail, absent_enum zpass) { (void)fail; (void)zfail; (void)zpass; }
void glTexImage2D(absent_enum target, absent_int level, absent_int internal, absent_int w, absent_int h,
      absent_int border, absent_enum format, absent_enum type, const void *pixels)
{ (void)target; (void)level; (void)internal; (void)w; (void)h; (void)border; (void)format; (void)type; (void)pixels; }
void glTexParameterf(absent_enum target, absent_enum pname, float param) { (void)target; (void)pname; (void)param; }
void glTexParameteri(absent_enum target, absent_enum pname, absent_int param)
{ (void)target; (void)pname; (void)param; }
void glTexSubImage2D(absent_enum target, absent_int level, absent_int x, absent_int y, absent_int w,
      absent_int h, absent_enum format, absent_enum type, const void *pixels)
{ (void)target; (void)level; (void)x; (void)y; (void)w; (void)h; (void)format; (void)type; (void)pixels; }
void glViewport(absent_int x, absent_int y, absent_int w, absent_int h) { (void)x; (void)y; (void)w; (void)h; }

/* The GLES builds (iOS, tvOS) name most of GLES 2 this way.  Nothing
 * calls these either, so they are given no arguments to ignore.  The list
 * is what a GLES 2 build of the core left undefined with no library
 * (nm -u) when this was written; a name the engine comes to use after
 * that is an undefined symbol at the link of such a build, and goes here. */
#define GL_ABSENT(name) void name(void) { }
GL_ABSENT(glActiveTexture) GL_ABSENT(glAttachShader) GL_ABSENT(glBindAttribLocation)
GL_ABSENT(glBindBuffer) GL_ABSENT(glBindFramebuffer) GL_ABSENT(glBindRenderbuffer)
GL_ABSENT(glBindVertexArray) GL_ABSENT(glBlendColor) GL_ABSENT(glBlendEquation)
GL_ABSENT(glBlendEquationSeparate) GL_ABSENT(glBlendFuncSeparate) GL_ABSENT(glBufferData)
GL_ABSENT(glBufferSubData) GL_ABSENT(glCheckFramebufferStatus) GL_ABSENT(glCompileShader)
GL_ABSENT(glCompressedTexImage2D) GL_ABSENT(glCopyTexImage2D) GL_ABSENT(glCopyTexSubImage2D)
GL_ABSENT(glCreateProgram) GL_ABSENT(glCreateShader) GL_ABSENT(glDeleteBuffers)
GL_ABSENT(glDeleteFramebuffers) GL_ABSENT(glDeleteProgram) GL_ABSENT(glDeleteRenderbuffers)
GL_ABSENT(glDeleteShader) GL_ABSENT(glDetachShader) GL_ABSENT(glDisableVertexAttribArray)
GL_ABSENT(glEnableVertexAttribArray) GL_ABSENT(glFramebufferRenderbuffer)
GL_ABSENT(glFramebufferTexture2D) GL_ABSENT(glGenBuffers) GL_ABSENT(glGenFramebuffers)
GL_ABSENT(glGenRenderbuffers) GL_ABSENT(glGenVertexArrays) GL_ABSENT(glGenerateMipmap)
GL_ABSENT(glGetActiveUniform) GL_ABSENT(glGetAttribLocation) GL_ABSENT(glGetFloatv)
GL_ABSENT(glGetFramebufferAttachmentParameteriv) GL_ABSENT(glGetProgramInfoLog)
GL_ABSENT(glGetProgramiv) GL_ABSENT(glGetShaderInfoLog) GL_ABSENT(glGetShaderiv)
GL_ABSENT(glGetUniformLocation) GL_ABSENT(glIsProgram) GL_ABSENT(glLinkProgram)
GL_ABSENT(glRenderbufferStorage) GL_ABSENT(glShaderSource) GL_ABSENT(glStencilOpSeparate)
GL_ABSENT(glUniform1f) GL_ABSENT(glUniform1fv) GL_ABSENT(glUniform1i) GL_ABSENT(glUniform1iv)
GL_ABSENT(glUniform2f) GL_ABSENT(glUniform2fv) GL_ABSENT(glUniform2i) GL_ABSENT(glUniform2iv)
GL_ABSENT(glUniform3f) GL_ABSENT(glUniform3fv) GL_ABSENT(glUniform4f) GL_ABSENT(glUniform4fv)
GL_ABSENT(glUniform4i) GL_ABSENT(glUniformMatrix3fv) GL_ABSENT(glUniformMatrix4fv)
GL_ABSENT(glUseProgram) GL_ABSENT(glValidateProgram) GL_ABSENT(glVertexAttrib4f)
GL_ABSENT(glVertexAttrib4fv) GL_ABSENT(glVertexAttribPointer)
#undef GL_ABSENT

#else
/* a translation unit has to declare something */
typedef int gl_absent_unused;
#endif
