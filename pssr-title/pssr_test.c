/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PSSR on the console without a game: RADV with libScePsml, one mode a process, everything logged beside the title. */
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#include <immintrin.h>
#include <math.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "radv_ps5_pssr.h"
#include "pw_psml_ps5.h"
#include "pw_data_mount.h"
#include <dirent.h>
#include <fcntl.h>
#include <signal.h>
#include <ucontext.h>

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vk_icdGetInstanceProcAddr(VkInstance, const char *);
VKAPI_ATTR void VKAPI_CALL radv_ps5_CmdSetCheckpoint(VkCommandBuffer, const void *);
int sceAgcInit(uintptr_t, uint32_t);
int sceKernelDebugOutText(int, const char *);
int sceSystemServiceLoadExec(const char *, char *const[]);
int64_t sceKernelGetDirectMemorySize(void);
int sceKernelAllocateDirectMemory(int64_t, int64_t, size_t, size_t, int, int64_t *);
int sceKernelReleaseDirectMemory(int64_t, size_t);

#define LOG_PATH "/app0/pssr-test.txt"
enum { MODES = 4 };
static FILE *out;
static int mode, fails, passed;
static const char *volatile step = "start";
static volatile time_t step_at;

static void say(const char *f, ...)
{
   char line[900], text[1000];
   va_list a;
   va_start(a, f);
   vsnprintf(line, sizeof line, f, a);
   va_end(a);
   struct timespec t;
   clock_gettime(CLOCK_MONOTONIC, &t);
   snprintf(text, sizeof text, "[m%d %ld.%03ld] %s\n", mode, (long)t.tv_sec, t.tv_nsec / 1000000, line);
   sceKernelDebugOutText(0, text);
   if (out) { fputs(text, out); fflush(out); fsync(fileno(out)); }
}
static void psml_log(const char *l) { say("title: %s", l); }
static void at(const char *s) { step = s; step_at = time(NULL); say("step %s", s); }
static void write_number(const char *p, int n) { FILE *f = fopen(p, "w"); if (f) { fprintf(f, "%d\n", n); fflush(f); fsync(fileno(f)); fclose(f); } }
static int read_number(const char *p) { int n = 0; FILE *f = fopen(p, "r"); if (f) { if (fscanf(f, "%d", &n) != 1) n = 0; fclose(f); } return n; }

static void next_mode(void)
{
   if (mode + 1 >= MODES) {
      unlink("/app0/pssr-next.txt");
      say("PSSRTEST done");
      /* A title that ends its own process is reported as a crash. */
      sceSystemServiceLoadExec("exit", NULL);
      sleep(20);
      _exit(0);
   }
   char *const arguments[] = {NULL};
   say("next mode: LoadExec 0x%08x", (unsigned)sceSystemServiceLoadExec("/app0/eboot.bin", arguments));
   sleep(10);
   _exit(0);
}
static void *watchdog(void *x)
{
   (void)x;
   for (;;) {
      sleep(1);
      if (step_at && time(NULL) - step_at > 40) { say("TIMEOUT in step %s", step); step_at = 0; next_mode(); }
   }
   return NULL;
}

/* ---- libScePsml, directly */
struct requirement { uint64_t bytes, alignment, count; };
struct block { uint64_t offset, bytes; };
struct shared_param { uint32_t profile, flags; const struct block *blocks; uint64_t count; uint16_t w, h; uint32_t zero[9]; };
struct context_param { uint64_t zero0; void *shared; const struct block *blocks; uint64_t count; const char *name; uint16_t w, h; uint32_t zero[9]; };
static void *const *psml(void) { const char *t = getenv("PW_PSML_LIBRARY"); return t ? (void *const *)(uintptr_t)strtoull(t, NULL, 16) : NULL; }
static void agc(const char *what, uintptr_t a, uint32_t b) { say("sceAgcInit(%s): 0x%08x", what, (unsigned)sceAgcInit(a, b)); }
/* Shared resources and a context made here, over memory types and ways to name a block, when the driver's own fail. */
static void direct_create(void)
{
   static const int types[] = {0, 1, 3, 10, 12, 11};
   for (unsigned t = 0; t < 6; t++) {
      struct requirement r = {0};
      struct shared_param s = {.w = 3840, .h = 2160};
      int e = ((int (*)(void *, const void *))psml()[1])(&r, &s);
      if (e || !r.count || r.count > 4096) { say("direct: need 0x%08x count %llu", (unsigned)e, (unsigned long long)r.count); return; }
      int64_t base = -1;
      e = sceKernelAllocateDirectMemory(0, sceKernelGetDirectMemorySize(), r.bytes * r.count, r.alignment, types[t], &base);
      say("direct: type %d, %llu blocks: allocate 0x%08x at %llx", types[t], (unsigned long long)r.count, (unsigned)e, (long long)base);
      if (e) continue;
      struct block *b = calloc(r.count, sizeof *b);
      for (uint64_t i = 0; i < r.count; i++) b[i] = (struct block){(uint64_t)base + i * r.bytes, r.bytes};
      s.blocks = b; s.count = r.count;
      void *shared = NULL;
      at("direct shared");
      e = ((int (*)(void **, const void *))psml()[2])(&shared, &s);
      say("direct: type %d CreateSharedResources 0x%08x %p", types[t], (unsigned)e, shared);
      if (e) { sceKernelReleaseDirectMemory(base, r.bytes * r.count); free(b); continue; }
      struct context_param c = {.shared = shared, .name = "test", .w = 1920, .h = 1080};
      struct requirement n = {0};
      e = ((int (*)(void *, const void *))psml()[3])(&n, &c);
      say("direct: context need 0x%08x  %llx %llx %llu", (unsigned)e, (unsigned long long)n.bytes, (unsigned long long)n.alignment, (unsigned long long)n.count);
      return;
   }
}

/* ---- between the driver and the library: what the library is told, and which variants of it the library takes */
struct dispatch_param {
   const uint32_t *image[6]; /* output, colour, motion, depth, exposure, particle mask */
   float pre_exposure;
   uint32_t x, y, w, h;
   float jitter[2], motion_scale[2], motion_offset[2], depth_range[2];
   uint8_t reset, reserved, encoding, particle_bits;
   uint32_t flags;
   float sharpness;
   uint32_t more[15];
};
_Static_assert(offsetof(struct dispatch_param, sharpness) == 0x6c, "libScePsml's layout");
struct space { uint32_t *words; uint32_t count; };
static void *const *real;
static void *table[8];
enum { ADOPT = 1, RISKY = 2 };
struct variant { const char *name; int how; };
static const struct variant variants[] = {
   {"as sent", ADOPT}, {"depth range 0, 0", ADOPT}, {"depth range 0.1, 1000", ADOPT}, {"depth range 1000, 0.1", ADOPT}, {"depth range 1, 0", ADOPT},
   {"motion scale 1", ADOPT}, {"motion scale -1", ADOPT}, {"motion scale 0", 0}, {"motion scale 1 / size", 0}, {"motion scale 2", 0},
   {"jitter 0", 0}, {"jitter small", 0}, {"no reset", 0}, {"reset", 0}, {"flags 0", ADOPT}, {"flags 2", ADOPT}, {"flags 3", ADOPT}, {"flags 5", 0}, {"flags 1", 0},
   {"no exposure image", ADOPT}, {"no exposure image, auto", ADOPT}, {"sharpness 0.5", ADOPT}, {"sharpness 1", ADOPT}, {"encoding 1", 0}, {"encoding 2", 0},
   {"particle bits 1", 0}, {"pre-exposure 0.5", 0}, {"render size = output", 0}, {"render 640x360", 0}, {"render 2/3 output", 0}, {"render height 536", 0},
   {"words 256-byte aligned space + 1", 0}, {"twice the space", 0},
   {"images uncompressed", 0}, {"output tile 27", 0}, {"output tile 1", 0}, {"all tile 27", 0}, {"output as sampled", 0}, {"output 11_11_10", 0}, {"colour 11_11_10", 0},
   {"motion as colour's format", 0}, {"exposure RGBA32F", 0}, {"as GTA VI sends", ADOPT},
   {"no motion", RISKY}, {"no depth", RISKY}, {"only output and colour", RISKY}};
enum { VARIANTS = sizeof variants / sizeof *variants };
static uint32_t odd[6][8]; /* changed descriptors */
static uint32_t room[0x2100] __attribute__((aligned(256)));
static int adopted[2] = {-1, -1};
static uint32_t OW, OH;
static uint64_t skipped;

static uint32_t *own(struct dispatch_param *p, int k)
{
   if (!p->image[k]) return NULL;
   if (p->image[k] != odd[k]) { memcpy(odd[k], p->image[k], 32); p->image[k] = odd[k]; }
   return odd[k];
}
static void tile(struct dispatch_param *p, int k, uint32_t mode_bits) { uint32_t *d = own(p, k); if (d) { d[3] = (d[3] & ~(31u << 20)) | mode_bits << 20; d[6] = d[7] = 0; } }
static void format(struct dispatch_param *p, int k, uint32_t f) { uint32_t *d = own(p, k); if (d) d[1] = (d[1] & ~(511u << 20)) | f << 20; }
static uint32_t format_of(const uint32_t *d) { return d ? d[1] >> 20 & 511 : 0; }
static void vary(int v, struct dispatch_param *p, struct space *s)
{
   const char *const n = variants[v].name;
#define IS(t) (!strcmp(n, t))
   if (IS("depth range 0, 0")) p->depth_range[0] = p->depth_range[1] = 0;
   if (IS("depth range 0.1, 1000")) { p->depth_range[0] = 0.1f; p->depth_range[1] = 1000; }
   if (IS("depth range 1000, 0.1")) { p->depth_range[0] = 1000; p->depth_range[1] = 0.1f; }
   if (IS("depth range 1, 0")) { p->depth_range[0] = 1; p->depth_range[1] = 0; }
   if (IS("motion scale 1")) p->motion_scale[0] = p->motion_scale[1] = 1;
   if (IS("motion scale -1")) p->motion_scale[0] = p->motion_scale[1] = -1;
   if (IS("motion scale 0")) p->motion_scale[0] = p->motion_scale[1] = 0;
   if (IS("motion scale 2")) p->motion_scale[0] = p->motion_scale[1] = 2;
   if (IS("motion scale 1 / size")) { p->motion_scale[0] = 1.0f / (float)p->w; p->motion_scale[1] = 1.0f / (float)p->h; }
   if (IS("jitter 0")) p->jitter[0] = p->jitter[1] = 0;
   if (IS("jitter small")) p->jitter[0] = p->jitter[1] = 0.001f;
   if (IS("no reset")) p->reset = 0;
   if (IS("reset")) p->reset = 1;
   if (!strncmp(n, "flags ", 6)) p->flags = (uint32_t)atoi(n + 6);
   if (!strncmp(n, "no exposure image", 17)) p->image[4] = NULL;
   if (IS("no exposure image, auto")) p->flags |= 2;
   if (IS("sharpness 0.5")) p->sharpness = 0.5f;
   if (IS("sharpness 1")) p->sharpness = 1;
   if (IS("encoding 1")) p->encoding = 1;
   if (IS("encoding 2")) p->encoding = 2;
   if (IS("particle bits 1")) p->particle_bits = 1;
   if (IS("pre-exposure 0.5")) p->pre_exposure = 0.5f;
   if (IS("render size = output")) { p->w = OW; p->h = OH; }
   if (IS("render 640x360")) { p->w = 640; p->h = 360; }
   if (IS("render 2/3 output")) { p->w = OW * 2 / 3; p->h = OH * 2 / 3; }
   if (IS("render height 536")) p->h = 536;
   if (IS("words 256-byte aligned space + 1")) { s->words = room + 1; }
   if (IS("twice the space")) s->count = 0x1000;
   if (IS("images uncompressed")) for (int k = 0; k < 5; k++) { uint32_t *d = own(p, k); if (d) d[6] = d[7] = 0; }
   if (IS("output tile 27")) tile(p, 0, 27);
   if (IS("output tile 1")) tile(p, 0, 1);
   if (IS("all tile 27")) for (int k = 0; k < 5; k++) tile(p, k, 27);
   if (IS("output as sampled") && p->image[1]) { uint32_t *d = own(p, 0); d[3] = (d[3] & 0xfff00000u) | (p->image[1][3] & 0xfffffu); d[6] = p->image[1][6]; d[7] = 0; }
   if (IS("output 11_11_10")) format(p, 0, 36);
   if (IS("colour 11_11_10")) format(p, 1, 36);
   if (IS("motion as colour's format")) format(p, 2, format_of(p->image[1]));
   if (IS("exposure RGBA32F")) format(p, 4, 77);
   if (IS("as GTA VI sends")) { p->motion_scale[0] = p->motion_scale[1] = 1; p->depth_range[0] = 0.1f; p->depth_range[1] = 1000; p->flags = 1; p->image[5] = NULL; p->sharpness = 0; }
   if (IS("no motion") || IS("only output and colour")) p->image[2] = NULL;
   if (IS("no depth") || IS("only output and colour")) p->image[3] = NULL;
   if (IS("only output and colour")) p->image[4] = NULL;
#undef IS
}
static int send(void *c, const struct space *s, const struct dispatch_param *p) { return ((int (*)(void *, const struct space *, const struct dispatch_param *))real[7])(c, s, p); }
static int try(void *c, const struct dispatch_param *p, int a, int b, uint32_t *first)
{
   struct dispatch_param q = *p;
   struct space s = {room, 0x800};
   room[0] = 0;
   vary(a, &q, &s);
   if (b >= 0) vary(b, &q, &s);
   const int r = send(c, &s, &q);
   if (first) *first = s.words[0];
   return r;
}
static int wrap_size(void *c, uint32_t *words)
{
   static int said;
   const int r = ((int (*)(void *, uint32_t *))real[6])(c, words);
   if (r || said++ < 2) say("library: dispatch size 0x%08x, %u words", (unsigned)r, *words);
   return r;
}
static int wrap_dispatch(void *c, const struct space *s, const struct dispatch_param *p)
{
   static int said, swept;
   struct dispatch_param q = *p;
   struct space t = *s;
   if (said++ == 0 || (OW == 3840 && said < 1000 && (said = 1000))) {
      say("library: context %p first words %016llx %016llx", c, (unsigned long long)((uint64_t *)c)[0], (unsigned long long)((uint64_t *)c)[1]);
      static const char *const names[6] = {"output", "colour", "motion", "depth", "exposure", "mask"};
      for (int k = 0; k < 6; k++) if (p->image[k]) { const uint32_t *d = p->image[k]; say("library: %s %08x %08x %08x %08x %08x %08x %08x %08x", names[k], d[0], d[1], d[2], d[3], d[4], d[5], d[6], d[7]); }
      const uint32_t *w = (const uint32_t *)p;
      say("library: from 0x30: %08x %08x %08x %08x %08x %08x %08x %08x %08x %08x %08x %08x %08x %08x %08x %08x, space %p %u", w[12], w[13], w[14], w[15], w[16], w[17], w[18], w[19], w[20], w[21], w[22], w[23], w[24], w[25], w[26], w[27], (void *)s->words, s->count);
   }
   for (int k = 0; k < 2; k++) if (adopted[k] >= 0) vary(adopted[k], &q, &t);
   int r = send(c, &t, &q);
   if (r == 0 || swept == 2) return r;
   swept++;
   at("sweep");
   int good = -1;
   for (int v = 0; v < VARIANTS; v++) {
      if (skipped >> v & 1) { say("VARIANT %-34s skipped, it crashed", variants[v].name); continue; }
      if (variants[v].how & RISKY) write_number("/app0/pssr-at.txt", v + 1);
      uint32_t first = 0;
      const int e = try(c, p, v, -1, &first);
      if (variants[v].how & RISKY) unlink("/app0/pssr-at.txt");
      say("VARIANT %-34s 0x%08x first word %08x", variants[v].name, (unsigned)e, first);
      if (e == 0 && good < 0 && (variants[v].how & ADOPT)) good = v;
   }
   if (good >= 0) { adopted[0] = good; adopted[1] = -1; }
   else {
      at("sweep of pairs");
      int found = 0, codes[8] = {0}, count[8] = {0};
      for (int a = 1; a < VARIANTS; a++)
         for (int b = a + 1; b < VARIANTS; b++) {
            if ((variants[a].how | variants[b].how) & RISKY) continue;
            const int e = try(c, p, a, b, NULL);
            for (int k = 0; k < 8; k++) if (codes[k] == e || !count[k]) { codes[k] = e; count[k]++; break; }
            if (e) continue;
            if (found++ < 40) say("PAIR %s + %s: taken", variants[a].name, variants[b].name);
            if (good < 0 && (variants[a].how & variants[b].how & ADOPT)) { good = a; adopted[0] = a; adopted[1] = b; }
         }
      for (int k = 0; k < 8 && count[k]; k++) say("pairs: 0x%08x %d times", (unsigned)codes[k], count[k]);
   }
   if (good < 0) { say("SWEEP: nothing usable was taken"); return r; }
   say("ADOPTED %s%s%s", variants[adopted[0]].name, adopted[1] >= 0 ? " + " : "", adopted[1] >= 0 ? variants[adopted[1]].name : "");
   q = *p; t = *s;
   for (int k = 0; k < 2; k++) if (adopted[k] >= 0) vary(adopted[k], &q, &t);
   return send(c, &t, &q);
}
static void put_between(void)
{
   real = psml();
   memcpy(table, real, sizeof table);
   table[6] = (void *)(uintptr_t)wrap_size;
   table[7] = (void *)(uintptr_t)wrap_dispatch;
   char text[32];
   snprintf(text, sizeof text, "%llx", (unsigned long long)(uintptr_t)table);
   setenv("PW_PSML_LIBRARY", text, 1);
   const int v = read_number("/app0/pssr-at.txt");
   if (v > 0) { FILE *f = fopen("/app0/pssr-skip.txt", "a"); if (f) { fprintf(f, "%d\n", v); fclose(f); } unlink("/app0/pssr-at.txt"); }
   FILE *f = fopen("/app0/pssr-skip.txt", "r");
   int n;
   if (f) { while (fscanf(f, "%d", &n) == 1) if (n > 0 && n <= 64) skipped |= UINT64_C(1) << (n - 1); fclose(f); }
}

/* ---- Vulkan */
static VkInstance inst;
static VkPhysicalDevice pd;
static VkDevice dev;
static VkQueue queue;
static VkCommandPool pool;
static VkCommandBuffer cb;
static VkFence fence;
static VkPhysicalDeviceMemoryProperties mem;
static PFN_vkGetDeviceProcAddr gdpa;
#define DEV(X) X(vkCreateImage) X(vkGetImageMemoryRequirements) X(vkAllocateMemory) X(vkBindImageMemory) X(vkCreateBuffer) \
   X(vkGetBufferMemoryRequirements) X(vkBindBufferMemory) X(vkMapMemory) X(vkCreateCommandPool) X(vkAllocateCommandBuffers) \
   X(vkBeginCommandBuffer) X(vkEndCommandBuffer) X(vkResetCommandBuffer) X(vkGetDeviceQueue) X(vkQueueSubmit) X(vkCreateFence) \
   X(vkWaitForFences) X(vkResetFences) X(vkCmdPipelineBarrier) X(vkCmdCopyBufferToImage) X(vkCmdCopyImageToBuffer) X(vkCmdClearColorImage)
#define DECL(n) static PFN_##n n;
DEV(DECL)

static bool vulkan_open(void)
{
   at("vulkan open");
   PFN_vkCreateInstance create = (PFN_vkCreateInstance)vk_icdGetInstanceProcAddr(NULL, "vkCreateInstance");
   VkApplicationInfo app = {VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = VK_API_VERSION_1_3};
   VkInstanceCreateInfo ici = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app};
   int e = create(&ici, NULL, &inst);
   if (e) { say("vkCreateInstance %d", e); return false; }
#define INST(n) PFN_##n n = (PFN_##n)vk_icdGetInstanceProcAddr(inst, #n)
   INST(vkEnumeratePhysicalDevices); INST(vkCreateDevice); INST(vkGetPhysicalDeviceMemoryProperties); INST(vkGetPhysicalDeviceProperties);
   gdpa = (PFN_vkGetDeviceProcAddr)vk_icdGetInstanceProcAddr(inst, "vkGetDeviceProcAddr");
   uint32_t n = 1;
   e = vkEnumeratePhysicalDevices(inst, &n, &pd);
   if (e < 0 || !n) { say("no Vulkan device (%d, %u)", e, n); return false; }
   VkPhysicalDeviceProperties props;
   vkGetPhysicalDeviceProperties(pd, &props);
   vkGetPhysicalDeviceMemoryProperties(pd, &mem);
   const float one = 1;
   VkDeviceQueueCreateInfo q = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1, .pQueuePriorities = &one};
   VkDeviceCreateInfo dci = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .queueCreateInfoCount = 1, .pQueueCreateInfos = &q};
   e = vkCreateDevice(pd, &dci, NULL, &dev);
   say("device %s: vkCreateDevice %d", props.deviceName, e);
   if (e) return false;
#define LOAD(n) n = (PFN_##n)gdpa(dev, #n); if (!n) { say("no " #n); return false; }
   DEV(LOAD)
   vkGetDeviceQueue(dev, 0, 0, &queue);
   VkCommandPoolCreateInfo pci = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT};
   vkCreateCommandPool(dev, &pci, NULL, &pool);
   VkCommandBufferAllocateInfo cai = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = pool, .commandBufferCount = 1};
   vkAllocateCommandBuffers(dev, &cai, &cb);
   VkFenceCreateInfo fci = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
   vkCreateFence(dev, &fci, NULL, &fence);
   return true;
}
static uint32_t memory_type(uint32_t bits, VkMemoryPropertyFlags want)
{
   for (uint32_t i = 0; i < mem.memoryTypeCount; i++)
      if ((bits >> i & 1) && (mem.memoryTypes[i].propertyFlags & want) == want) return i;
   return (uint32_t)__builtin_ctz(bits);
}
struct image { VkImage image; uint32_t w, h; VkFormat format; VkImageAspectFlags aspect; uint32_t texel; VkBuffer buffer; void *data; };
static struct image image(VkFormat f, uint32_t w, uint32_t h, uint32_t texel, VkImageUsageFlags usage, VkImageAspectFlags aspect)
{
   struct image i = {.w = w, .h = h, .format = f, .aspect = aspect, .texel = texel};
   VkImageCreateInfo ci = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = f, .extent = {w, h, 1}, .mipLevels = 1, .arrayLayers = 1, .samples = 1,
      .usage = usage | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT};
   int e = vkCreateImage(dev, &ci, NULL, &i.image);
   VkMemoryRequirements r; vkGetImageMemoryRequirements(dev, i.image, &r);
   VkDeviceMemory m;
   VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = r.size, .memoryTypeIndex = memory_type(r.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)};
   e |= vkAllocateMemory(dev, &ai, NULL, &m); e |= vkBindImageMemory(dev, i.image, m, 0);
   VkBufferCreateInfo bi = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = (VkDeviceSize)w * h * texel, .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT};
   e |= vkCreateBuffer(dev, &bi, NULL, &i.buffer);
   vkGetBufferMemoryRequirements(dev, i.buffer, &r);
   ai.allocationSize = r.size;
   ai.memoryTypeIndex = memory_type(r.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT);
   e |= vkAllocateMemory(dev, &ai, NULL, &m); e |= vkBindBufferMemory(dev, i.buffer, m, 0); e |= vkMapMemory(dev, m, 0, VK_WHOLE_SIZE, 0, &i.data);
   if (e) { say("image %ux%u format %d: %d", w, h, f, e); fails++; }
   memset(i.data, 0, (size_t)w * h * texel);
   return i;
}
static void barrier(VkImageLayout from, const struct image *i, unsigned n)
{
   VkImageMemoryBarrier b[8];
   for (unsigned k = 0; k < n; k++)
      b[k] = (VkImageMemoryBarrier){VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT, .dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT,
         .oldLayout = from, .newLayout = VK_IMAGE_LAYOUT_GENERAL, .image = i[k].image, .subresourceRange = {i[k].aspect, 0, 1, 0, 1}};
   vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, NULL, 0, NULL, n, b);
}
static void begin(void) { VkCommandBufferBeginInfo b = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO}; vkResetCommandBuffer(cb, 0); vkBeginCommandBuffer(cb, &b); }
static double now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }
static bool finish(double *ms)
{
   int e = vkEndCommandBuffer(cb);
   VkSubmitInfo si = {VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cb};
   const double t = now_ms();
   if (!e) e = vkQueueSubmit(queue, 1, &si, fence);
   const int s = e;
   if (!e) e = vkWaitForFences(dev, 1, &fence, VK_TRUE, UINT64_C(8000000000));
   if (ms) *ms = now_ms() - t;
   if (e) { say("GPU: submit %d wait %d", s, e); fails++; return false; }
   vkResetFences(dev, 1, &fence);
   return true;
}
static void copy(const struct image *i, bool up)
{
   VkBufferImageCopy r = {.imageSubresource = {i->aspect, 0, 0, 1}, .imageExtent = {i->w, i->h, 1}};
   if (up) vkCmdCopyBufferToImage(cb, i->buffer, i->image, VK_IMAGE_LAYOUT_GENERAL, 1, &r);
   else vkCmdCopyImageToBuffer(cb, i->image, VK_IMAGE_LAYOUT_GENERAL, i->buffer, 1, &r);
}

/* ---- the picture test */
static struct image img[5]; /* output, colour, motion, depth, exposure */
static struct radv_ps5_pssr_call call;
static uint32_t RW, RH;
static struct radv_ps5_pssr_image named(const struct image *i) { return (struct radv_ps5_pssr_image){(uint64_t)(uintptr_t)i->image, i->format, i->aspect}; }

/* Detail finer than a rendered pixel, in output pixels. */
static float scene(float x, float y)
{
   const float dx = x - 0.5f * (float)OW, dy = y - 0.5f * (float)OH;
   const float zone = 0.5f + 0.5f * sinf((dx * dx + dy * dy) * (2.2f / (float)OH));
   const float bars = sinf(x * 1.9f + 0.3f * y) > 0 ? 0.85f : 0.15f;
   const int cell = ((int)floorf(x / 160) + (int)floorf(y / 160)) & 1;
   return 0.05f + 0.9f * (cell ? zone : 0.5f * bars + 0.25f);
}
static void half4(uint16_t *p, float r, float g, float b, float a) { _mm_storel_epi64((__m128i *)p, _mm_cvtps_ph(_mm_setr_ps(r, g, b, a), 0)); }
static float half1(uint16_t h) { return _mm_cvtss_f32(_mm_cvtph_ps(_mm_cvtsi32_si128(h))); }
static float halton(int i, int b) { float f = 1, r = 0; while (i > 0) { f /= (float)b; r += f * (float)(i % b); i /= b; } return r; }

struct result { double psnr, mean, truth; int status; };
struct setup { const char *name; float js[2], ms[2], units; /* 0: render pixels, scale 1; 1: 0..1, scale the size; 2: 0..1, scale 1 */
   float pan[2]; uint32_t flags; int exposure; int frames;
   float near_plane, far_plane; /* 0: 0.1 and 1000 */
   float gain, exposed;         /* the picture's brightness and the exposure image's value; 0: 1 */
   bool smooth;                 /* a picture without detail finer than a rendered pixel */
   int held;                    /* the vectors hold the jitter: 1 and say nothing, 2 and say so as the FSR library does, 3 the other way round, 4 as 2 in 0..1 */ };
static float smooth_scene(float x, float y) { return 0.5f + 0.3f * sinf(x * 0.021f) + 0.15f * sinf(y * 0.017f + x * 0.004f); }

static struct result sequence(const struct setup *s, bool save)
{
   struct result r = {0};
   const float up = (float)OW / (float)RW, gain = s->gain > 0 ? s->gain : 1;
#define PICTURE(x, y) (gain * (s->smooth ? smooth_scene(x, y) : scene(x, y)))
   float last[2] = {0, 0};
   at(s->name);
   for (int f = 0; f < s->frames; f++) {
      const float sx = halton(f % 32 + 1, 2) - 0.5f, sy = halton(f % 32 + 1, 3) - 0.5f; /* where in its pixel the sample is */
      const float ox = s->pan[0] * (float)f, oy = s->pan[1] * (float)f;                 /* the picture has moved by this, rendered pixels */
      uint16_t *c = img[1].data, *m = img[2].data;
      const float mx = -s->pan[0] * s->ms[0] / (s->units != 0 ? (float)RW : 1), my = -s->pan[1] * s->ms[1] / (s->units != 0 ? (float)RH : 1);
      const float jx = sx * s->js[0], jy = sy * s->js[1]; /* the camera's jitter, as a game gives it to FSR */
      const float hx = s->held && f ? last[0] - jx : 0, hy = s->held && f ? last[1] - jy : 0;
      last[0] = jx; last[1] = jy;
      uint16_t mv[4]; half4(mv, mx + hx / (s->units != 0 ? (float)RW : 1), my + hy / (s->units != 0 ? (float)RH : 1), 0, 0);
      for (uint32_t y = 0; y < RH; y++)
         for (uint32_t x = 0; x < RW; x++) {
            const float v = PICTURE(((float)x + 0.5f + sx - ox) * up, ((float)y + 0.5f + sy - oy) * up);
            half4(c + 4 * (y * RW + x), v, v, v, 1);
            memcpy(m + 2 * (y * RW + x), mv, 4);
         }
      float *d = img[3].data; if (f == 0) for (uint32_t k = 0; k < RW * RH; k++) d[k] = 0.5f;
      *(float *)img[4].data = s->exposed > 0 ? s->exposed : s->exposure == 2 ? 2.0f : 1.0f;
      begin();
      if (f == 0) barrier(VK_IMAGE_LAYOUT_UNDEFINED, img, 5);
      for (int k = 1; k < 5; k++) copy(&img[k], true);
      if (f == 0) { VkClearColorValue cc = {{7, 7, 7, 7}}; VkImageSubresourceRange g = {1, 0, 1, 0, 1}; vkCmdClearColorImage(cb, img[0].image, VK_IMAGE_LAYOUT_GENERAL, &cc, 1, &g); }
      barrier(VK_IMAGE_LAYOUT_GENERAL, img, 5);
      call.op = RADV_PS5_PSSR_OP_DISPATCH; call.result = -1;
      call.output = named(&img[0]); call.color = named(&img[1]); call.motion = named(&img[2]); call.depth = named(&img[3]);
      call.exposure = s->exposure ? named(&img[4]) : (struct radv_ps5_pssr_image){0};
      call.output_width = OW; call.output_height = OH; call.render_width = RW; call.render_height = RH;
      call.jitter[0] = sx * s->js[0]; call.jitter[1] = sy * s->js[1];
      call.motion_scale[0] = s->units == 1 ? (float)RW : 1; call.motion_scale[1] = s->units == 1 ? (float)RH : 1;
      const float told = s->held == 2 ? -1 : s->held == 3 ? 1 : s->held == 4 ? -1 : 0;
      call.motion_offset[0] = told * hx / (s->held == 4 ? (float)RW : 1); call.motion_offset[1] = told * hy / (s->held == 4 ? (float)RH : 1);
      call.near_plane = s->near_plane > 0 ? s->near_plane : 0.1f; call.far_plane = s->far_plane > 0 ? s->far_plane : 1000;
      call.pre_exposure = 1; call.flags = s->flags | (f == 0 ? RADV_PS5_PSSR_RESET : 0);
      radv_ps5_CmdSetCheckpoint(cb, &call);
      r.status = call.result;
      barrier(VK_IMAGE_LAYOUT_GENERAL, img, 1);
      if (f + 1 == s->frames) copy(&img[0], false);
      if (r.status) { say("%s: dispatch 0x%08x", s->name, (unsigned)r.status); finish(NULL); fails++; return r; }
      double ms;
      if (!finish(&ms)) { r.status = -1; return r; }
      if (f == 0) say("%s: first dispatch done, %.2f ms", s->name, ms);
   }
   const uint16_t *o = img[0].data;
   const float ox = s->pan[0] * (float)(s->frames - 1), oy = s->pan[1] * (float)(s->frames - 1);
   double e = 0; uint64_t n = 0, untouched = 0, bad = 0;
   float lo = 1e9f, hi = -1e9f;
   for (uint32_t y = OH / 8; y < OH * 7 / 8; y++)
      for (uint32_t x = OW / 8; x < OW * 7 / 8; x++) {
         const float v = half1(o[4 * (y * OW + x)]), t = PICTURE((float)x + 0.5f - ox * up, (float)y + 0.5f - oy * up) / gain, v1 = v / gain;
         if (!isfinite(v)) { bad++; continue; }
         if (v == 7.0f) untouched++;
         if (v < lo) lo = v;
         if (v > hi) hi = v;
         e += (double)(v1 - t) * (v1 - t); r.mean += v1; r.truth += t; n++;
      }
   if (n) { r.mean /= (double)n; r.truth /= (double)n; r.psnr = 10 * log10((double)n / (e + 1e-12)); }
   say("RESULT %-28s psnr %6.2f mean %.4f (picture %.4f) range %.3f..%.3f untouched %llu bad %llu alpha %.2f", s->name, r.psnr, r.mean, r.truth, lo, hi,
       (unsigned long long)untouched, (unsigned long long)bad, half1(o[4 * (OH / 2 * OW + OW / 2) + 3]));
   if (save) {
      for (int k = 0; k < 2; k++) {
         FILE *p = fopen(k ? "/app0/pssr-input.pgm" : "/app0/pssr-output.pgm", "wb");
         if (!p) continue;
         const uint32_t w = k ? RW : OW, h = k ? RH : OH; const uint16_t *q = img[k].data;
         fprintf(p, "P5\n%u %u\n255\n", w, h);
         uint8_t *line = malloc(w);
         for (uint32_t y = 0; y < h; y++) { for (uint32_t x = 0; x < w; x++) { float v = half1(q[4 * (y * w + x)]); line[x] = (uint8_t)(v <= 0 || !isfinite(v) ? 0 : v >= 1 ? 255 : v * 255); } fwrite(line, 1, w, p); }
         free(line); fclose(p);
      }
   }
   return r;
}
static bool make(uint32_t rw, uint32_t rh, uint32_t ow, uint32_t oh)
{
   RW = rw; RH = rh; OW = ow; OH = oh;
   at("context");
   begin();
   if (call.context) { call.op = RADV_PS5_PSSR_OP_DESTROY; call.result = -1; radv_ps5_CmdSetCheckpoint(cb, &call); if (call.result) say("destroy: 0x%08x", (unsigned)call.result); }
   call.op = RADV_PS5_PSSR_OP_CREATE; call.output_width = ow; call.output_height = oh; call.result = -1; call.context = 0;
   radv_ps5_CmdSetCheckpoint(cb, &call);
   vkEndCommandBuffer(cb);
   say("create %ux%u: 0x%08x", ow, oh, (unsigned)call.result);
   if (call.result) { fails++; return false; }
   at("images");
   img[0] = image(VK_FORMAT_R16G16B16A16_SFLOAT, ow, oh, 8, VK_IMAGE_USAGE_STORAGE_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
   img[1] = image(VK_FORMAT_R16G16B16A16_SFLOAT, rw, rh, 8, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
   img[2] = image(VK_FORMAT_R16G16_SFLOAT, rw, rh, 4, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
   img[3] = image(VK_FORMAT_D32_SFLOAT, rw, rh, 4, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, VK_IMAGE_ASPECT_DEPTH_BIT);
   img[4] = image(VK_FORMAT_R32_SFLOAT, 1, 1, 4, 0, VK_IMAGE_ASPECT_COLOR_BIT);
   return true;
}
static bool full_test(void)
{
   call = (struct radv_ps5_pssr_call){.magic = RADV_PS5_PSSR_MAGIC, .version = RADV_PS5_PSSR_VERSION, .size = sizeof call, .result = -1};
   at("query");
   begin(); radv_ps5_CmdSetCheckpoint(cb, &call); vkEndCommandBuffer(cb);
   say("query: 0x%08x", (unsigned)call.result);
   if (call.result) { fails++; return false; }
   if (true) { /* the full test is known */
      if (!make(1920, 1080, 3840, 2160)) return false;
      const struct setup s = {"4K first", {1, 1}, {1, 1}, 1, {0, 0}, RADV_PS5_PSSR_REVERSE_DEPTH, 1, 2};
      return sequence(&s, true).status == 0;
   }
   if (!make(960, 540, 1920, 1080)) { direct_create(); return false; }
   const uint32_t R = RADV_PS5_PSSR_REVERSE_DEPTH, A = RADV_PS5_PSSR_AUTO_EXPOSURE;
   float jx = 1, jy = 1; double best = -1e9;
   static const float signs[4][2] = {{1, 1}, {-1, -1}, {1, -1}, {-1, 1}};
   static const char *const jn[4] = {"still, jitter +x +y", "still, jitter -x -y", "still, jitter +x -y", "still, jitter -x +y"};
   for (int i = 0; i < (passed ? 1 : 4); i++) {
      const struct setup s = {jn[i], {signs[i][0], signs[i][1]}, {1, 1}, 1, {0, 0}, R, 1, 24};
      const struct result r = sequence(&s, i == 0);
      if (r.status) return false;
      if (r.psnr > best) { best = r.psnr; jx = signs[i][0]; jy = signs[i][1]; }
   }
   say("BEST jitter = sample offset * (%+.0f, %+.0f)", jx, jy);
   const struct setup still[] = {
      {"still, best, saved", {jx, jy}, {1, 1}, 1, {0, 0}, R, 1, 32}, {"still, one frame", {jx, jy}, {1, 1}, 1, {0, 0}, R, 1, 1},
      {"still, jitter not told", {0, 0}, {1, 1}, 1, {0, 0}, R, 1, 24}, {"still, depth not reversed", {jx, jy}, {1, 1}, 1, {0, 0}, 0, 1, 24},
      {"still, auto exposure", {jx, jy}, {1, 1}, 1, {0, 0}, R | A, 0, 24}, {"still, auto and image", {jx, jy}, {1, 1}, 1, {0, 0}, R | A, 1, 24},
      {"still, exposure 2", {jx, jy}, {1, 1}, 1, {0, 0}, R, 2, 24}};
   for (unsigned i = 0; i < sizeof still / sizeof *still; i++) if (sequence(&still[i], i == 0).status) return false;
   float mx = 1, my = 1; best = -1e9;
   static const char *const mn[4] = {"pan, motion to previous", "pan, motion from previous", "pan, x to, y from", "pan, x from, y to"};
   for (int i = 0; i < 4; i++) {
      const struct setup s = {mn[i], {jx, jy}, {signs[i][0], signs[i][1]}, 1, {3.3f, 2.2f}, R, 1, 24};
      const struct result r = sequence(&s, false);
      if (r.status) return false;
      if (r.psnr > best) { best = r.psnr; mx = signs[i][0]; my = signs[i][1]; }
   }
   say("BEST motion = to previous * (%+.0f, %+.0f)", mx, my);
   const struct setup pan[] = {{"pan, pixels, scale 1", {jx, jy}, {mx, my}, 0, {3.3f, 2.2f}, R, 1, 24}, {"pan, 0..1, scale 1", {jx, jy}, {mx, my}, 2, {3.3f, 2.2f}, R, 1, 24}};
   for (unsigned i = 0; i < 2; i++) if (sequence(&pan[i], false).status) return false;
#define BASE {jx, jy}, {mx, my}, 1
   const struct setup more[] = {
      {"planes 10, 1e7", BASE, {0, 0}, R, 1, 24, 10, 1e7f}, {"planes 0.01, 1e4", BASE, {0, 0}, R, 1, 24, 0.01f, 1e4f}, {"planes 0.001, 1000", BASE, {0, 0}, R, 1, 24, 0.001f, 1000}, {"planes 10, 3e38", BASE, {0, 0}, R, 1, 24, 10, 3e38f},
      {"smooth", BASE, {0, 0}, R, 1, 24, .smooth = true}, {"smooth, pan", BASE, {3.3f, 2.2f}, R, 1, 24, .smooth = true},
      {"smooth, 20 bright, exposure 0.05", BASE, {0, 0}, R, 1, 24, .smooth = true, .gain = 20, .exposed = 0.05f}, {"smooth, 20 bright, exposure 1", BASE, {0, 0}, R, 1, 24, .smooth = true, .gain = 20},
      {"smooth, 20 bright, auto", BASE, {0, 0}, R | A, 0, 24, .smooth = true, .gain = 20}, {"smooth, 0.02 bright, exposure 50", BASE, {0, 0}, R, 1, 24, .smooth = true, .gain = 0.02f, .exposed = 50},
      {"20 bright, exposure 0.05", BASE, {0, 0}, R, 1, 24, .gain = 20, .exposed = 0.05f}, {"20 bright, exposure 1", BASE, {0, 0}, R, 1, 24, .gain = 20},
      {"held jitter, not told", BASE, {0, 0}, R, 1, 24, .held = 1}, {"held jitter, as the library", BASE, {0, 0}, R, 1, 24, .held = 2}, {"held jitter, other sign", BASE, {0, 0}, R, 1, 24, .held = 3}, {"held jitter, 0..1", BASE, {0, 0}, R, 1, 24, .held = 4}};
   for (unsigned i = 0; i < sizeof more / sizeof *more; i++) if (sequence(&more[i], false).status) say("(not taken)");
   static const struct { const char *name; uint32_t w, h; } sizes[] = {{"native", 1920, 1080}, {"quality", 1280, 720}, {"balanced", 1129, 635}, {"ultra performance", 640, 360}};
   for (unsigned i = 0; i < 4; i++) {
      if (!make(sizes[i].w, sizes[i].h, 1920, 1080)) return false;
      const struct setup s = {sizes[i].name, BASE, {0, 0}, R, 1, 24};
      if (sequence(&s, false).status) say("(not taken)");
   }
   double none = 0, with = 0;
   static const struct { const char *name; uint32_t w, h; } large[] = {{"4K native", 3840, 2160}, {"4K quality", 2560, 1440}, {"4K performance", 1920, 1080}};
   for (unsigned i = 0; i < 3; i++) {
      if (!make(large[i].w, large[i].h, 3840, 2160)) return false;
      const struct setup big = {large[i].name, BASE, {0, 0}, R, 1, 2};
      if (sequence(&big, false).status) { say("(not taken)"); continue; }
      at("timing"); none = with = 0;
      for (int k = 0; k < 20; k++) {
         double ms;
         begin(); barrier(VK_IMAGE_LAYOUT_GENERAL, img, 5); if (!finish(&ms)) return false; none += ms;
         begin(); call.flags = R; call.result = -1; radv_ps5_CmdSetCheckpoint(cb, &call); barrier(VK_IMAGE_LAYOUT_GENERAL, img, 1); if (!finish(&ms)) return false; with += ms;
      }
      say("TIMING %s: %.2f ms a frame with PSSR, %.2f ms without", large[i].name, with / 20, none / 20);
   }
   say("FULL TEST PASSED");
   return true;
}

/* What the library may open: its own path in the sandbox, and the console's. */
static void look(const char *when)
{
   static const char *const paths[] = {"/app0", "/data", "/system/common/psml_package", "/system/common/lib", "/mnt/sandbox/FAKE78990_000/app0"};
   for (unsigned i = 0; i < sizeof paths / sizeof *paths; i++) say("%s: %s %s", when, paths[i], access(paths[i], F_OK) ? "no" : "yes");
   DIR *d = opendir("/");
   if (!d) { say("%s: / not listed", when); return; }
   for (struct dirent *e; (e = readdir(d));) {
      char p[400];
      snprintf(p, sizeof p, "/%s/common/psml_package", e->d_name);
      if (!access(p, F_OK)) say("%s: %s yes", when, p);
   }
   closedir(d);
}
static void crashed(int s, siginfo_t *i, void *c)
{
   const uint64_t pc = *(uint64_t *)((char *)c + 64 + 160);
   say("CRASH pc %llx, functions[0] + %llx", (unsigned long long)pc, (unsigned long long)(pc - (uint64_t)(uintptr_t)pw_psml_ps5_functions()[0]));
   say("CRASH signal %d at address %p in step %s, functions[0] %p, functions[7] %p", s, i->si_addr, step, psml() ? psml()[0] : NULL, psml() ? psml()[7] : NULL);
   say("MODE %d CRASHED", mode);
   next_mode();
}
char *sceKernelGetFsSandboxRandomWord(void);
static const void *library_table[9];
int sceKernelDlsym(int32_t, const char *, void **);
int sceKernelGetModuleInfo(int32_t, void *);
int sceKernelMprotect(const void *, size_t, int);
int sceSysmoduleGetModuleHandleInternal(uint32_t, int32_t *);
/* libScePsml's own segments, and in them the slots that hold a function it imports. */
static struct segment { uint8_t *at; uint32_t bytes, protection; } segments[4];
static uint32_t segment_count;
static bool find_segments(void)
{
   int32_t handle = -1;
   if (sceSysmoduleGetModuleHandleInternal(0x137, &handle) || handle < 0) sceSysmoduleGetModuleHandleInternal(0x80000137u, &handle);
   uint8_t info[0x160] = {0};
   *(uint64_t *)info = sizeof info;
   const int e = sceKernelGetModuleInfo(handle, info);
   memcpy(&segment_count, info + 0x148, 4);
   say("module %d info 0x%08x, name %.40s, %u segments", (int)handle, (unsigned)e, (char *)info + 8, segment_count);
   if (e || segment_count > 4) { segment_count = 0; return false; }
   memcpy(segments, info + 0x108, 16 * segment_count);
   for (uint32_t i = 0; i < segment_count; i++) say("segment %u: %p, %x bytes, protection %x", i, (void *)segments[i].at, segments[i].bytes, segments[i].protection);
   return true;
}
static unsigned find_slots(const void *function, void ***slots, unsigned most)
{
   unsigned n = 0;
   for (uint32_t i = 0; i < segment_count; i++) {
      if (!(segments[i].protection & 1)) continue;
      for (uint32_t o = 0; o + 8 <= segments[i].bytes; o += 8)
         if (*(void **)(segments[i].at + o) == function && n < most) slots[n++] = (void **)(segments[i].at + o);
   }
   return n;
}
static bool put_slot(void **slot, void *value)
{
   uint32_t protection = 0;
   for (uint32_t i = 0; i < segment_count; i++)
      if ((uint8_t *)slot >= segments[i].at && (uint8_t *)slot < segments[i].at + segments[i].bytes) protection = segments[i].protection;
   if (!(protection & 2)) {
      const int e = sceKernelMprotect((void *)((uintptr_t)slot & ~(uintptr_t)0x3fff), 0x4000, 3);
      say("slot %p protection %x, mprotect 0x%08x", (void *)slot, protection, (unsigned)e);
      if (e) return false;
   }
   *slot = value;
   return *slot == value;
}
static void *imported[64];
enum { WORD, OPEN, OPEN_, SCE_OPEN, STAT, SCE_STAT, FOPEN, SCE_THREAD, THREAD, REST };
extern char import_0[] __asm__("sceKernelGetFsSandboxRandomWord");
extern char import_1[] __asm__("open");
extern char import_2[] __asm__("_open");
extern char import_3[] __asm__("sceKernelOpen");
extern char import_4[] __asm__("stat");
extern char import_5[] __asm__("sceKernelStat");
extern char import_7[] __asm__("scePthreadCreate");
extern char import_8[] __asm__("pthread_create");
extern char import_9[] __asm__("sceKernelRead");
extern char import_10[] __asm__("read");
extern char import_11[] __asm__("_read");
extern char import_12[] __asm__("sceKernelFstat");
extern char import_13[] __asm__("fstat");
extern char import_14[] __asm__("sceKernelPread");
extern char import_15[] __asm__("pread");
extern char import_16[] __asm__("sceKernelMmap");
extern char import_17[] __asm__("mmap");
extern char import_18[] __asm__("sceKernelClose");
extern char import_19[] __asm__("close");
extern char import_20[] __asm__("sceKernelLseek");
extern char import_21[] __asm__("lseek");
extern char import_22[] __asm__("sceKernelAioInitializeImpl");
extern char import_23[] __asm__("sceKernelAioSubmitReadCommands");
extern char import_24[] __asm__("sceKernelMapNamedDirectMemory");
extern char import_25[] __asm__("sceKernelMapDirectMemory");
extern char import_26[] __asm__("sceKernelMapDirectMemory2");
extern char import_27[] __asm__("sceKernelMapFlexibleMemory");
extern char import_28[] __asm__("sceKernelMapNamedFlexibleMemory");
extern char import_29[] __asm__("sceKernelBatchMap");
extern char import_30[] __asm__("sceKernelBatchMap2");
extern char import_31[] __asm__("sceKernelReserveVirtualRange");
extern char import_32[] __asm__("sceKernelGetdents");
extern char import_33[] __asm__("sceKernelLoadStartModule");
extern char import_34[] __asm__("sceKernelUsleep");
extern char import_35[] __asm__("sceKernelDlsym");
extern char import_36[] __asm__("sceKernelIsNeoMode");
extern char import_37[] __asm__("sceKernelGetProcessType");
extern char import_38[] __asm__("sceKernelGetCompiledSdkVersion");
extern char import_39[] __asm__("sceKernelDebugOutText");
extern char import_40[] __asm__("sceKernelMunmap");
extern char import_41[] __asm__("munmap");
extern char import_42[] __asm__("access");
extern char import_43[] __asm__("scePthreadMutexLock");
static const char *const names[] = {"sceKernelGetFsSandboxRandomWord", "open", "_open", "sceKernelOpen", "stat", "sceKernelStat", "fopen", "scePthreadCreate", "pthread_create", "sceKernelRead", "read", "_read", "sceKernelFstat", "fstat", "sceKernelPread", "pread", "sceKernelMmap", "mmap", "sceKernelClose", "close", "sceKernelLseek", "lseek", "sceKernelAioInitializeImpl", "sceKernelAioSubmitReadCommands", "sceKernelMapNamedDirectMemory", "sceKernelMapDirectMemory", "sceKernelMapDirectMemory2", "sceKernelMapFlexibleMemory", "sceKernelMapNamedFlexibleMemory", "sceKernelBatchMap", "sceKernelBatchMap2", "sceKernelReserveVirtualRange", "sceKernelGetdents", "sceKernelLoadStartModule", "sceKernelUsleep", "sceKernelDlsym", "sceKernelIsNeoMode", "sceKernelGetProcessType", "sceKernelGetCompiledSdkVersion", "sceKernelDebugOutText", "sceKernelMunmap", "munmap", "access", "scePthreadMutexLock"};
static char *const addresses[] = {import_0, import_1, import_2, import_3, import_4, import_5, NULL, import_7, import_8, import_9, import_10, import_11, import_12, import_13, import_14, import_15, import_16, import_17, import_18, import_19, import_20, import_21, import_22, import_23, import_24, import_25, import_26, import_27, import_28, import_29, import_30, import_31, import_32, import_33, import_34, import_35, import_36, import_37, import_38, import_39, import_40, import_41, import_42, import_43};
enum { NAMES = sizeof names / sizeof *names };
static char another[64];
static unsigned asked;
static char *other_word(void) { asked++; return another; }
static char *told_word(void) { char *w = ((char *(*)(void))imported[WORD])(); say("HOOK word: %s from %p", w, __builtin_return_address(0)); return w; }
#define HOOK(id, label) static int hook_##id(const char *p, int f, int m) { const int e = ((int (*)(const char *, int, int))imported[id])(p, f, m); say("HOOK " label " %s: 0x%x", p, (unsigned)e); return e; }
HOOK(OPEN, "open") HOOK(OPEN_, "_open") HOOK(SCE_OPEN, "sceKernelOpen")
#define HOOK2(id, label) static int hook_##id(const char *p, void *q) { const int e = ((int (*)(const char *, void *))imported[id])(p, q); say("HOOK " label " %s: 0x%x", p, (unsigned)e); return e; }
HOOK2(STAT, "stat") HOOK2(SCE_STAT, "sceKernelStat")
static void *hook_FOPEN(const char *p, const char *m) { void *f = ((void *(*)(const char *, const char *))imported[FOPEN])(p, m); say("HOOK fopen %s: %p", p, f); return f; }
static int hook_SCE_THREAD(void *t, void *a, void *f, void *x, const char *n) { const int e = ((int (*)(void *, void *, void *, void *, const char *))imported[SCE_THREAD])(t, a, f, x, n); say("HOOK scePthreadCreate %s: 0x%x", n ? n : "-", (unsigned)e); return e; }
static int hook_THREAD(void *t, void *a, void *f, void *x) { const int e = ((int (*)(void *, void *, void *, void *))imported[THREAD])(t, a, f, x); say("HOOK pthread_create: %d", e); return e; }
static void *const hooks[] = {(void *)told_word, (void *)hook_OPEN, (void *)hook_OPEN_, (void *)hook_SCE_OPEN, (void *)hook_STAT, (void *)hook_SCE_STAT, (void *)hook_FOPEN, (void *)hook_SCE_THREAD, (void *)hook_THREAD};
/* Which of the names the library imports; with put, the first of them get a function that says what it is asked. */
static void imports(const char *when, bool put)
{
   for (unsigned n = 0; n < NAMES; n++) {
      imported[n] = addresses[n];
      void **slots[8];
      const unsigned found = imported[n] ? find_slots(imported[n], slots, 8) : 0;
      say("%s: %s %p in %u slots%s", when, names[n], imported[n], found, found ? "" : " (none)");
      for (unsigned i = 0; i < found; i++) {
         say("   slot %p", (void *)slots[i]);
         if (put && n < REST && !put_slot(slots[i], hooks[n])) say("   NOT CHANGED");
      }
   }
}
/* Every pointer out of the module in its read-only data after relocation. */
static void outside(void)
{
   char line[700]; size_t used = 0; unsigned n = 0;
   const uint8_t *const from = segments[0].at, *const to = segments[segment_count - 1].at + segments[segment_count - 1].bytes;
   for (uint32_t i = 2; i < segment_count; i++) for (uint32_t o = 0; o + 8 <= segments[i].bytes && n < 600; o += 8) {
      const uint8_t *const p = *(uint8_t **)(segments[i].at + o);
      if (p < (uint8_t *)0x800000000 || p >= (uint8_t *)0x900000000 || (p >= from && p < to)) continue;
      used += (size_t)snprintf(line + used, sizeof line - used, " %u+%x:%llx", i, o, (unsigned long long)(uintptr_t)p);
      if (++n % 20 == 0) { say("outside%s", line); used = 0; }
   }
   if (used) say("outside%s", line);
}
/* The library with another answer to its question for the sandbox word. False: it could not be changed. */
static bool other_answer(const char *word)
{
   snprintf(another, sizeof another, "%s", word);
   imported[WORD] = addresses[WORD];
   asked = 0;
   void **slots[8];
   const unsigned n = find_slots(imported[WORD], slots, 8);
   bool all = imported[WORD] && n > 0 && n < 8;
   for (unsigned i = 0; i < n; i++) all &= put_slot(slots[i], (void *)other_word);
   say("word %s in %u slots: %s", word, n, all ? "changed" : "NOT CHANGED");
   return all;
}
int main(void)
{
   mode = read_number("/app0/pssr-next.txt");
   if (mode < 0 || mode >= MODES) mode = 0;
   out = fopen(LOG_PATH, mode ? "a" : "w");
   write_number("/app0/pssr-next.txt", mode + 1);
   /* All in one file, in the order it was written: the library says on stdout when it loads its network. */
   if (freopen(LOG_PATH, "a", stdout)) setvbuf(stdout, NULL, _IOLBF, 0);
   if (freopen(LOG_PATH, "a", stderr)) setvbuf(stderr, NULL, _IOLBF, 0);
   static const char *const titles[MODES] = {"what the library asks for", "no network folder", "another path to it", "nothing changed"};
   say("PSSRTEST mode %d: %s", mode, titles[mode]);
   step_at = time(NULL);
   pthread_t w; pthread_create(&w, NULL, watchdog, NULL);
   struct sigaction sa = {.sa_sigaction = crashed, .sa_flags = SA_SIGINFO};
   sigaction(SIGSEGV, &sa, NULL); sigaction(SIGBUS, &sa, NULL); sigaction(SIGILL, &sa, NULL);
   at("library");
   pw_psml_ps5_preload("/app0/sce_sys/param.json", psml_log);
   at("load");
   if (!pw_psml_ps5_load("/app0/sce_module", psml_log)) { say("MODE %d FAILED: no functions", mode); next_mode(); }
   if (mode == 0) look("sandbox");
   at("segments");
   if (!find_segments()) { say("MODE %d FAILED: no segments", mode); next_mode(); }
   char *const own = sceKernelGetFsSandboxRandomWord();
   char other[64];
   snprintf(other, sizeof other, mode == 1 ? "nowhere" : "./%s", own);
   at("imports");
   if (mode == 0) imports("before", true);
   else if (mode < 3 && !other_answer(other)) { say("MODE %d FAILED: word NOT CHANGED", mode); next_mode(); }
   at("start");
   pw_psml_ps5_start(psml_log);
   if (mode == 1 || mode == 2) { say("the library asked for the word %u times", asked); if (!asked) { say("MODE %d FAILED: word NOT CHANGED, never asked", mode); next_mode(); } }
   if (mode == 0) { at("imports after"); outside(); imports("after", false); }
   if (!psml()) { say("MODE %d FAILED: not started", mode); next_mode(); }
   at("agc");
   agc("8", 8, 0);
   const bool ok = vulkan_open() && full_test();
   say("MODE %d %s, %d failures", mode, ok ? "PASSED" : "FAILED", fails);
   next_mode();
}
