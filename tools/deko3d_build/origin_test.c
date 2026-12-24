/*
 * origin_test: the deko3d backend draws the same way up, and the same way
 * round, whichever corner the frontend's device has its origin in.
 *
 * deko3d_state.c is run as it ships against stand-ins that keep what it
 * binds.  What becomes of a triangle is then worked out as deko3d does
 * (its dk_device.h): with the origin at the upper left the viewport is
 * turned over for clip space's Y up; with the lower left it is not, and
 * the winding is taken the other way round.  Built once for each origin,
 * the Switch's and with __SWITCH2__ the Switch 2's; check.sh runs both.
 */
#include <stdio.h>

#include "renderer/deko3d/deko3d_state.c"

dko_state_t dko;

static DkRasterizerState raster;
static DkViewportSwizzle swizzle =
{
   DkSwizzle_PositiveX, DkSwizzle_PositiveY, DkSwizzle_PositiveZ, DkSwizzle_PositiveW
};

void dkCmdBufSetViewportSwizzles(DkCmdBuf c, uint32_t id, DkViewportSwizzle const *s, uint32_t n)
{
   (void)c;
   if (!id && n)
      swizzle = *s;
}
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

static const int lower_left = DKO_ORIGIN_LOWER_LEFT;

/* the way rows go, down the image's memory, as clip space's Y goes up */
static int rows(void)
{
   int y = swizzle.y == DkSwizzle_NegativeY ? -1 : 1;
   return lower_left ? y : -y;
}

/* whether a triangle that goes round to the left in clip space, Y up, is
 * drawn */
static int drawn(int cull)
{
   vkb_draw_t d;
   int left, front;
   memset(&d, 0, sizeof(d));
   d.cull = (unsigned char)cull;
   if (!deko3d_state_apply(&d, 0))
      return -1;
   left = rows() < 0;          /* as it is seen with the top row first */
   if (lower_left)
      left = !left;
   front = left == (raster.frontFace == DkFrontFace_CCW);
   return !(raster.cullMode & (front ? DkFace_Front : DkFace_Back));
}

int main(void)
{
   static const DkShader shader;
   int failed = 0;

   dko_program_shaders[0][0] = &shader;
   dko_program_shaders[0][1] = &shader;
   deko3d_state_reset();
   if (rows() >= 0)
   {
      printf("FAILED  the first row is not the top one\n");
      failed = 1;
   }
   /* the arrangement of the Direct3D backends: see dko_stencil_ops */
   if (drawn(VKB_CULL_NONE) != 1 || drawn(VKB_CULL_BACK) != 0 || drawn(VKB_CULL_FRONT) != 1)
   {
      printf("FAILED  the wrong side of a triangle is drawn\n");
      failed = 1;
   }
   printf("origin at the %s left: %s\n", lower_left ? "lower" : "upper", failed ? "FAILED" : "ok");
   return failed;
}
