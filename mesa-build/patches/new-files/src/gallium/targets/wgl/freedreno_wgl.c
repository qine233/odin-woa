/*
 * TopazGpu: freedreno screen + D3D11 shared-texture import for the WGL/OpenGL
 * frontend (libgallium_wgl).  Mirrors src/gallium/targets/d3d10umd/d3d10_gdi.c
 * (screen creation over the TopazGpu escape protocol) and
 * TopazWddmOpen() (import of a topazgpu_alloc BO by its GEM name).
 */
#include <windows.h>
#include <stdio.h>
#include <stdarg.h>

#include "gdikmt/gdikmt.h"
#include "util/u_debug.h"
#include "util/u_memory.h"
#include "util/u_inlines.h"
#include "util/format/u_formats.h"
#include "xf86drm.h"
#include "util/xmlconfig.h"
#include "util/driconf.h"
#include "pipe/p_screen.h"
#include "pipe/p_state.h"
#include "renderonly/renderonly.h"
#include "compiler/glsl_types.h"
#include "target-helpers/inline_debug_helper.h"
#include "frontend/winsys_handle.h"
#include "topazgpu_escape.h"

struct pipe_screen *fd_screen_create(int fd, const struct pipe_screen_config *config, struct renderonly *ro);

/* fd_wddm.c (freedreno DRM shim) logs through this symbol */
void
TopazWddmLogf(const char *fmt, ...)
{
   va_list ap;
   va_start(ap, fmt);
   vfprintf(stderr, fmt, ap);
   va_end(ap);
   fflush(stderr);
}

static void
fdwgl_log(const char *fmt, ...)
{
   va_list ap;
   fputs("[freedreno_wgl] ", stderr);
   va_start(ap, fmt);
   vfprintf(stderr, fmt, ap);
   va_end(ap);
   fflush(stderr);
}

/* freedreno reads driconf options in fd_screen_create(): give it its defaults */
static const driOptionDescription fd_driconf[] = {
#include "freedreno/driinfo_freedreno.h"
};
static driOptionCache fd_options;
static struct pipe_screen_config fd_config;

/* renderonly.c needs libdrm and is not built on Windows; freedreno only calls these when
 * screen->ro != NULL, and we always pass NULL. */
void
renderonly_scanout_destroy(struct renderonly_scanout *scanout, struct renderonly *ro)
{
}

struct renderonly_scanout *
renderonly_create_gpu_import_for_resource(struct pipe_resource *rsc, struct renderonly *ro,
                                          struct winsys_handle *out_handle)
{
   return NULL;
}

static struct gdikmt_device *g_wgl_gdikmt;
static int g_wgl_fd = -1;

/* TopazGpu: DRM ioctls of freedreno travel as escapes through the D3D device callbacks */
static int
wgl_fd_escape(void *ctx, void *data, unsigned size)
{
   struct gdikmt_device *device = (struct gdikmt_device *)ctx;
   return device->escape(device, data, size) >= 0 ? 0 : -1;
}

struct pipe_screen *
wgl_freedreno_screen_create(HDC hDC)
{
   struct gdikmt_device *dev;
   struct pipe_screen *screen;
   int fd;

   if (g_wgl_gdikmt) {
      fdwgl_log("screen already created (gdikmt %p fd %d)\n", (void *)g_wgl_gdikmt, g_wgl_fd);
      return NULL;
   }

   dev = gdikmt_create_from_hdc(hDC);
   if (!dev) {
      fdwgl_log("gdikmt_create_from_hdc(%p) failed\n", (void *)hDC);
      return NULL;
   }
   fdwgl_log("gdikmt device %p created from hdc %p\n", (void *)dev, (void *)hDC);

   /* freedreno/NIR need the GLSL type cache; on Linux the GL frontend creates it */
   glsl_type_singleton_init_or_ref();

   fd = fd_wddm_open(wgl_fd_escape, dev);
   if (fd < 0) {
      fdwgl_log("fd_wddm_open failed (%d)\n", fd);
      dev->destroy(dev);
      return NULL;
   }

   if (!fd_config.options) {
      driParseOptionInfo(&fd_options, fd_driconf, ARRAY_SIZE(fd_driconf));
      fd_config.options = &fd_options;
      fd_config.options_info = &fd_options;
   }

   screen = fd_screen_create(fd, &fd_config, NULL);
   if (!screen) {
      fdwgl_log("fd_screen_create(fd=%d) failed\n", fd);
      return NULL;
   }

   g_wgl_gdikmt = dev;
   g_wgl_fd = fd;
   fdwgl_log("freedreno screen %p created (fd=%d) name=%s\n", (void *)screen, fd,
             screen->get_name ? screen->get_name(screen) : "?");

   return debug_screen_wrap(screen);
}

static enum pipe_format
topaz_pipe_format(unsigned d3d)
{
   switch (d3d) {
   case 22:
      return PIPE_FORMAT_B8G8R8X8_UNORM;
   case 32:
      return PIPE_FORMAT_R8G8B8A8_UNORM;
   default:
      return PIPE_FORMAT_B8G8R8A8_UNORM;
   }
}

/* Import a D3D11 shared texture (backed by a topazgpu_alloc BO) into freedreno.
 * handle is the value from IDXGIResource::GetSharedHandle() (a global share handle). */
struct pipe_resource *
wgl_freedreno_resource_from_shared_handle(struct pipe_screen *screen, HANDLE handle)
{
   struct gdikmt_openallocation oa;
   D3DDDI_OPENALLOCATIONINFO *info = NULL;
   struct pipe_resource *res = NULL;
   struct pipe_resource templ;
   struct winsys_handle wh;
   const struct topazgpu_alloc *a;
   NTSTATUS st;
   bool opened = false;

   if (!g_wgl_gdikmt)
      return NULL;

   memset(&oa, 0, sizeof(oa));
   oa.hGlobalHandle = (D3DKMT_HANDLE)(uintptr_t)handle;

   st = g_wgl_gdikmt->queryAllocation(g_wgl_gdikmt, &oa);
   if (!NT_SUCCESS(st) || oa.NumAllocations < 1 || oa.TotalBufferSize == 0) {
      fdwgl_log("queryAllocation(share=%p) failed st=%08lx num=%u resPriv=%u total=%u runtime=%u\n",
                (void *)handle, (unsigned long)st, oa.NumAllocations,
                oa.PrivateDriverDataSize, oa.TotalBufferSize, oa.PrivateRuntimeSize);
      return NULL;
   }

   info = (D3DDDI_OPENALLOCATIONINFO *)calloc(oa.NumAllocations, sizeof(*info));
   oa.pOpenAllocation = info;
   oa.pPrivateDriverData = calloc(1, oa.PrivateDriverDataSize ? oa.PrivateDriverDataSize : 1);
   oa.pTotalBuffer = calloc(1, oa.TotalBufferSize);
   if (!info || !oa.pPrivateDriverData || !oa.pTotalBuffer) {
      fdwgl_log("out of memory for openAllocation\n");
      goto out;
   }

   st = g_wgl_gdikmt->openAllocation(g_wgl_gdikmt, &oa);
   if (!NT_SUCCESS(st)) {
      fdwgl_log("openAllocation(share=%p) failed st=%08lx\n", (void *)handle, (unsigned long)st);
      goto out;
   }
   opened = true;

   a = (const struct topazgpu_alloc *)info[0].pPrivateDriverData;
   if (!a || info[0].PrivateDriverDataSize < sizeof(*a) ||
       a->magic != TOPAZGPU_ALLOC_MAGIC || a->bo == 0) {
      fdwgl_log("openAllocation[0] has no topazgpu BO: ptr=%p size=%u magic=%08x bo=%u kind=%u\n",
                (const void *)a, info[0].PrivateDriverDataSize,
                a ? a->magic : 0, a ? a->bo : 0, a ? a->kind : 0);
      goto out;
   }

   fdwgl_log("shared %p -> alloc %ux%u d3dfmt=%u pitch=%u bo=%u off=%u size=%u kind=%u flags=%x\n",
             (void *)handle, a->width, a->height, a->format, a->pitch, a->bo,
             a->bo_offset, a->size, a->kind, a->flags);

   memset(&templ, 0, sizeof(templ));
   templ.target = PIPE_TEXTURE_2D;
   templ.format = topaz_pipe_format(a->format);
   templ.width0 = a->width;
   templ.height0 = a->height;
   templ.depth0 = 1;
   templ.array_size = 1;
   templ.last_level = 0;
   templ.bind = PIPE_BIND_SAMPLER_VIEW | PIPE_BIND_RENDER_TARGET |
                PIPE_BIND_LINEAR | PIPE_BIND_SHARED;

   memset(&wh, 0, sizeof(wh));
   wh.type = WINSYS_HANDLE_TYPE_SHARED;
   wh.handle = (HANDLE)(uintptr_t)a->bo;
   wh.stride = a->pitch;
   wh.offset = a->bo_offset;

   res = screen->resource_from_handle(screen, &templ, &wh, 0);
   if (!res) {
      fdwgl_log("resource_from_handle(bo=%u stride=%u fmt=%s %ux%u) failed\n",
                a->bo, a->pitch, util_format_name(templ.format), a->width, a->height);
   } else {
      fdwgl_log("imported bo=%u -> pipe_resource %p\n", a->bo, (void *)res);
   }

out:
   if (opened && info && info[0].hAllocation)
      g_wgl_gdikmt->destroyAllocation(g_wgl_gdikmt, NULL, info[0].hAllocation);
   free(info);
   free(oa.pPrivateDriverData);
   free(oa.pTotalBuffer);
   return res;
}
