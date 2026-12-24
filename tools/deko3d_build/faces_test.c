/*
 * faces_test: the deko3d backend draws the top row first, and the right
 * side of a triangle.
 *
 * deko3d_state.c is run as it ships against stand-ins that keep what it
 * binds.  What becomes of a triangle is then worked out as deko3d does
 * (its dk_device.h) with the origin at the upper left, which is where
 * libretro_deko3d.h has it: the viewport is turned over for clip space's
 * Y up.
 */
#include <stdio.h>

#include "renderer/deko3d/deko3d_state.c"

dko_state_t dko;

static DkRasterizerState raster;
void dkCmdBufBindRasterizerState(DkCmdBuf c, DkRasterizerState const *s) { (void)c; raster = *s; }

void dkCmdBufBindShaders(DkCmdBuf c, uint32_t m, DkShader const *const *s, uint32_t n) { (void)c; (void)m; (void)s; (void)n; }
void dkCmdBufBindVtxAttribState(DkCmdBuf c, DkVtxAttribState const *s, uint32_t n) { (void)c; (void)s; (void)n; }
void dkCmdBufBindVtxBufferState(DkCmdBuf c, DkVtxBufferState const *s, uint32_t n) { (void)c; (void)s; (void)n; }
void dkCmdBufBindColorState(DkCmdBuf c, DkColorState const *s) { (void)c; (void)s; }
void dkCmdBufBindColorWriteState(DkCmdBuf c, DkColorWriteState const *s) { (void)c; (void)s; }
void dkCmdBufBindBlendStates(DkCmdBuf c, uint32_t id, DkBlendState const *s, uint32_t n) { (void)c; (void)id; (void)s; (void)n; }
void dkCmdBufBindDepthStencilState(DkCmdBuf c, DkDepthStencilState const *s) { (void)c; (void)s; }
void dkCmdBufSetDepthBias(DkCmdBuf c, float a, float b, float s) { (void)c; (void)a; (void)b; (void)s; }
void dkCmdBufSetDepthBounds(DkCmdBuf c, bool e, float n, float f) { (void)c; (void)e; (void)n; (void)f; }
void dkCmdBufSetStencil(DkCmdBuf c, DkFace f, uint8_t m, uint8_t r, uint8_t fm) { (void)c; (void)f; (void)m; (void)r; (void)fm; }
void dkShaderInitialize(DkShader *s, DkShaderMaker const *m) { (void)s; (void)m; }
bool dkShaderIsValid(DkShader const *s) { (void)s; return true; }
DkMemBlock deko3d_memory(unsigned n, unsigned f, unsigned char **map, DkGpuAddr *a) { (void)n; (void)f; (void)map; (void)a; return NULL; }
void deko3d_memory_free(DkMemBlock b) { (void)b; }

/* whether a triangle that goes round to the left in clip space, Y up, is
 * drawn */
static int drawn(int cull)
{
   vkb_draw_t d;
   int front;
   memset(&d, 0, sizeof(d));
   d.cull = (unsigned char)cull;
   if (!deko3d_state_apply(&d, 0))
      return -1;
   front = raster.frontFace == DkFrontFace_CCW;
   return !(raster.cullMode & (front ? DkFace_Front : DkFace_Back));
}

int main(void)
{
   static const DkShader shader;
   int failed = 0;

   dko_program_shaders[0][0] = &shader;
   dko_program_shaders[0][1] = &shader;
   deko3d_state_reset();
   /* the arrangement of the Direct3D backends: see dko_stencil_ops */
   if (drawn(VKB_CULL_NONE) != 1 || drawn(VKB_CULL_BACK) != 0 || drawn(VKB_CULL_FRONT) != 1)
   {
      printf("FAILED  the wrong side of a triangle is drawn\n");
      failed = 1;
   }
   printf("the sides of a triangle: %s\n", failed ? "FAILED" : "ok");
   return failed;
}
