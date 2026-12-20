/* vkprobe.c - ARM64 lavapipe probe, talks to the ICD directly (no Vulkan loader):
 *   LoadLibraryW(vulkan_lvp.dll) -> vk_icdGetInstanceProcAddr
 *   -> vkCreateInstance -> enumerate devices -> props -> create device + queue.
 * Freestanding (no CRT); writes C:\mesa\vk-probe.txt.
 */

typedef unsigned int       u32;
typedef unsigned long long u64;
typedef unsigned short     u16;
typedef unsigned char      u8;
typedef void              *HANDLE;

__declspec(dllimport) void *__stdcall LoadLibraryW(const u16 *p);
__declspec(dllimport) void *__stdcall GetProcAddress(void *h, const char *n);
__declspec(dllimport) u32   __stdcall GetModuleFileNameW(void *h, u16 *buf, u32 n);
__declspec(dllimport) HANDLE __stdcall CreateFileA(const char *p, u32 acc, u32 share,
                                                   void *sa, u32 disp, u32 flags, HANDLE t);
__declspec(dllimport) int   __stdcall WriteFile(HANDLE h, const void *b, u32 n, u32 *w, void *ov);
__declspec(dllimport) int   __stdcall CloseHandle(HANDLE h);
__declspec(dllimport) u32   __stdcall GetLastError(void);
__declspec(dllimport) void  __stdcall ExitProcess(u32 code);

void *memcpy(void *d, const void *s, u64 n) { u8 *p = d; const u8 *q = s; while (n--) *p++ = *q++; return d; }
void *memset(void *d, int c, u64 n) { u8 *p = d; while (n--) *p++ = (u8)c; return d; }

/* ---------------- Vulkan ABI subset ---------------- */
typedef void *VkInstance, *VkPhysicalDevice, *VkDevice, *VkQueue;
typedef int   VkResult;
typedef u32   VkFlags;

#define VK_SUCCESS 0
#define VK_STRUCTURE_TYPE_APPLICATION_INFO 0
#define VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO 1
#define VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO 2
#define VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO 3
#define VK_QUEUE_GRAPHICS_BIT 0x00000001

typedef struct {
    u32 sType; const void *pNext;
    const char *pApplicationName; u32 applicationVersion;
    const char *pEngineName;      u32 engineVersion;
    u32 apiVersion;
} VkApplicationInfo;

typedef struct {
    u32 sType; const void *pNext; VkFlags flags;
    const VkApplicationInfo *pApplicationInfo;
    u32 enabledLayerCount;       const char *const *ppEnabledLayerNames;
    u32 enabledExtensionCount;   const char *const *ppEnabledExtensionNames;
} VkInstanceCreateInfo;

typedef struct {
    u32 sType; const void *pNext; VkFlags flags;
    u32 queueFamilyIndex; u32 queueCount; const float *pQueuePriorities;
} VkDeviceQueueCreateInfo;

typedef struct {
    u32 sType; const void *pNext; VkFlags flags;
    u32 queueCreateInfoCount;      const VkDeviceQueueCreateInfo *pQueueCreateInfos;
    u32 enabledLayerCount;         const char *const *ppEnabledLayerNames;
    u32 enabledExtensionCount;     const char *const *ppEnabledExtensionNames;
    const void *pEnabledFeatures;
} VkDeviceCreateInfo;

/* only the header of VkPhysicalDeviceProperties is parsed; buffer is oversized */
typedef struct { char raw[4096]; } PropsBuf;
typedef struct { u32 queueFlags, queueCount, tsValid; u32 gx, gy, gz; } QueueFamilyProps;
typedef struct { char raw[1024]; } MemBuf;

typedef void *(__stdcall *PFN_gipa)(void *inst, const char *name);
typedef VkResult (__stdcall *PFN_vkEnumerateInstanceVersion)(u32 *);
typedef VkResult (__stdcall *PFN_vkCreateInstance)(const VkInstanceCreateInfo *, const void *, VkInstance *);
typedef VkResult (__stdcall *PFN_vkEnumeratePhysicalDevices)(VkInstance, u32 *, VkPhysicalDevice *);
typedef void (__stdcall *PFN_vkGetPhysicalDeviceProperties)(VkPhysicalDevice, void *);
typedef void (__stdcall *PFN_vkGetPhysicalDeviceQueueFamilyProperties)(VkPhysicalDevice, u32 *, QueueFamilyProps *);
typedef void (__stdcall *PFN_vkGetPhysicalDeviceMemoryProperties)(VkPhysicalDevice, void *);
typedef VkResult (__stdcall *PFN_vkCreateDevice)(VkPhysicalDevice, const VkDeviceCreateInfo *, const void *, VkDevice *);
typedef void (__stdcall *PFN_vkGetDeviceQueue)(VkDevice, u32, u32, VkQueue *);
typedef VkResult (__stdcall *PFN_vkDeviceWaitIdle)(VkDevice);
typedef void (__stdcall *PFN_vkDestroyDevice)(VkDevice, const void *);
typedef void (__stdcall *PFN_vkDestroyInstance)(VkInstance, const void *);

/* ---------------- log ---------------- */
static char  lbuf[8192];
static PropsBuf gpb;   /* keep big buffers off the stack (no __chkstk in freestanding) */
static MemBuf   gmb;
static char *lp = lbuf;
static void flush(void);
static void sa(const char *s) { while (*s) *lp++ = *s++; }
static void sh(u64 v)
{
    static const char hx[] = "0123456789abcdef";
    char t[20]; int i = 0;
    if (!v) { *lp++ = '0'; return; }
    while (v) { t[i++] = hx[v & 15]; v >>= 4; }
    while (i) *lp++ = t[--i];
}
static void su(u64 v)
{
    char t[24]; int i = 0;
    if (!v) { *lp++ = '0'; return; }
    while (v) { t[i++] = (char)('0' + (v % 10)); v /= 10; }
    while (i) *lp++ = t[--i];
}
static void sd(long v) { if (v < 0) { *lp++ = '-'; su((u64)(-v)); } else su((u64)v); }
static void sname(const char *k, const char *v) { sa(k); sa(": "); sa(v ? v : "(null)"); sa("\r\n"); }
static void skv(const char *k, u64 v) { sa(k); sa(": "); su(v); sa("\r\n"); }

static void flush(void)
{
    static const char *const paths[] = { "C:\\mesa\\vk-probe.txt", "C:\\Users\\Public\\woa-diag\\vk.txt" };
    for (u32 i = 0; i < 2; i++) {
        HANDLE h = CreateFileA(paths[i], 4 /*append*/, 3, 0, 4 /*open_always*/, 0x80, 0);
        if (h == (HANDLE)-1) continue;
        u32 w = 0;
        WriteFile(h, lbuf, (u32)(lp - lbuf), &w, 0);
        CloseHandle(h);
        break;
    }
    lp = lbuf;
}

/* version packing: Vulkan uses major<<22 | minor<<12 | patch */
static void sver(const char *k, u32 v)
{
    sa(k); sa(": ");
    su(v >> 22); sa("."); su((v >> 12) & 0x3ff); sa("."); su(v & 0xfff);
    sa("  (raw 0x"); sh(v); sa(")\r\n");
}

static u16 wdir[512];
static u32 wlen(void) { u32 n = 0; while (wdir[n]) n++; return n; }
static void wcat(const char *s) { u32 n = wlen(); while (*s) wdir[n++] = (u16)(u8)*s++; wdir[n] = 0; }

void main(void)
{
    sa("===== lavapipe vkprobe =====\r\n");
    u32 n = GetModuleFileNameW(0, wdir, 500);
    while (n && wdir[n] != '\\') n--;
    wdir[n] = 0;
    sa("dir: "); for (u32 i = 0; wdir[i]; i++) *lp++ = (char)wdir[i]; sa("\r\n");

    u32 base = wlen();
    wcat("\\vulkan_lvp.dll");
    void *hdll = LoadLibraryW(wdir);
    wdir[base] = 0;
    sa("vulkan_lvp.dll: "); sa(hdll ? "loaded" : "LOAD FAILED"); sa("\r\n");
    if (!hdll) { sa("  GetLastError: 0x"); sh(GetLastError()); sa("\r\n"); flush(); ExitProcess(2); }
    flush();

    PFN_gipa gipa = (PFN_gipa)GetProcAddress(hdll, "vk_icdGetInstanceProcAddr");
    if (!gipa) gipa = (PFN_gipa)GetProcAddress(hdll, "vk_icdGetInstanceProcAddrLUNARG");
    sa("vk_icdGetInstanceProcAddr: 0x"); sh((u64)gipa); sa("\r\n");
    flush();
    if (!gipa) { sa("no ICD entry point\r\n"); flush(); ExitProcess(3); }

    PFN_vkEnumerateInstanceVersion eiv =
        (PFN_vkEnumerateInstanceVersion)gipa(0, "vkEnumerateInstanceVersion");
    u32 inst_ver = 0;
    if (eiv) { eiv(&inst_ver); sver("instance apiVersion", inst_ver); }
    else sa("vkEnumerateInstanceVersion: absent (pre-1.1)\r\n");

    PFN_vkCreateInstance createInstance = (PFN_vkCreateInstance)gipa(0, "vkCreateInstance");
    if (!createInstance) { sa("no vkCreateInstance\r\n"); flush(); ExitProcess(4); }

    VkApplicationInfo ai;
    memset(&ai, 0, sizeof ai);
    ai.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    ai.pApplicationName = "odin-vkprobe";
    ai.applicationVersion = 1;
    ai.pEngineName = "none";
    ai.engineVersion = 1;
    ai.apiVersion = inst_ver ? inst_ver : (1u << 22);

    VkInstanceCreateInfo ci;
    memset(&ci, 0, sizeof ci);
    ci.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    ci.pApplicationInfo = &ai;

    VkInstance inst = 0;
    VkResult rc = createInstance(&ci, 0, &inst);
    sa("vkCreateInstance: "); sd(rc); sa("  inst=0x"); sh((u64)inst); sa("\r\n");
    flush();
    if (rc != VK_SUCCESS || !inst) ExitProcess(5);

    PFN_vkEnumeratePhysicalDevices            enumDevs =
        (PFN_vkEnumeratePhysicalDevices)gipa(inst, "vkEnumeratePhysicalDevices");
    PFN_vkGetPhysicalDeviceProperties         getProps =
        (PFN_vkGetPhysicalDeviceProperties)gipa(inst, "vkGetPhysicalDeviceProperties");
    PFN_vkGetPhysicalDeviceQueueFamilyProperties getQf =
        (PFN_vkGetPhysicalDeviceQueueFamilyProperties)gipa(inst, "vkGetPhysicalDeviceQueueFamilyProperties");
    PFN_vkGetPhysicalDeviceMemoryProperties   getMem =
        (PFN_vkGetPhysicalDeviceMemoryProperties)gipa(inst, "vkGetPhysicalDeviceMemoryProperties");
    PFN_vkCreateDevice                        createDevice =
        (PFN_vkCreateDevice)gipa(inst, "vkCreateDevice");
    PFN_vkDestroyInstance                     destroyInstance =
        (PFN_vkDestroyInstance)gipa(inst, "vkDestroyInstance");

    u32 cnt = 0;
    rc = enumDevs(inst, &cnt, 0);
    skv("vkEnumeratePhysicalDevices rc", (u64)(u32)rc);
    skv("physical devices", cnt);
    flush();
    if (rc != VK_SUCCESS || cnt < 1) { if (destroyInstance) destroyInstance(inst, 0); ExitProcess(6); }
    if (cnt > 4) cnt = 4;

    VkPhysicalDevice devs[4];
    rc = enumDevs(inst, &cnt, devs);
    skv("enumerate rc", (u64)(u32)rc);

    VkPhysicalDevice pd = devs[0];
    sa("pd[0] = 0x"); sh((u64)pd); sa("\r\n");

    memset(&gpb, 0, sizeof gpb);
    getProps(pd, &gpb.raw[0]);
    const u32 *p32 = (const u32 *)&gpb.raw[0];
    sver("apiVersion", p32[0]);
    sver("driverVersion", p32[1]);
    sa("vendorID: 0x"); sh(p32[2]); sa("\r\ndeviceID: 0x"); sh(p32[3]);
    sa("\r\ndeviceType: "); su(p32[4]); sa("   (2=discrete 4=cpu)\r\n");
    sname("deviceName", (const char *)&gpb.raw[20]);
    flush();

    u32 qn = 0;
    getQf(pd, &qn, 0);
    skv("queue families", qn);
    QueueFamilyProps qf[8]; memset(qf, 0, sizeof qf);
    if (qn > 8) qn = 8;
    getQf(pd, &qn, qf);

    int chosen = -1;
    for (u32 i = 0; i < qn; i++) {
        sa("  qf["); su(i); sa("] flags=0x"); sh(qf[i].queueFlags);
        sa(" count="); su(qf[i].queueCount); sa("\r\n");
        if (chosen < 0 && (qf[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) && qf[i].queueCount > 0)
            chosen = (int)i;
    }
    flush();

    memset(&gmb, 0, sizeof gmb);
    getMem(pd, &gmb.raw[0]);
    u32 typeCount = *(const u32 *)&gmb.raw[0];
    u32 heapCount = *(const u32 *)&gmb.raw[4 + 8 * 32];
    u64 total = 0;
    for (u32 i = 0; i < heapCount && i < 16; i++)
        total += *(const u64 *)&gmb.raw[4 + 8 * 32 + 4 + 16 * i];
    skv("memory types", typeCount);
    skv("memory heaps", heapCount);
    sa("total heap bytes: "); su(total); sa("  ("); su(total >> 20); sa(" MiB)\r\n");
    flush();

    if (chosen < 0) { sa("no graphics queue family\r\n"); flush(); ExitProcess(7); }
    skv("chosen queue family", (u64)chosen);

    float prio = 1.0f;
    VkDeviceQueueCreateInfo qci;
    memset(&qci, 0, sizeof qci);
    qci.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
    qci.queueFamilyIndex = (u32)chosen;
    qci.queueCount = 1;
    qci.pQueuePriorities = &prio;

    VkDeviceCreateInfo dci;
    memset(&dci, 0, sizeof dci);
    dci.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
    dci.queueCreateInfoCount = 1;
    dci.pQueueCreateInfos = &qci;

    VkDevice dv = 0;
    rc = createDevice(pd, &dci, 0, &dv);
    sa("vkCreateDevice: "); sd(rc); sa("  dev=0x"); sh((u64)dv); sa("\r\n");
    flush();
    if (rc != VK_SUCCESS || !dv) { if (destroyInstance) destroyInstance(inst, 0); ExitProcess(8); }

    PFN_vkGetDeviceQueue   getQueue   = (PFN_vkGetDeviceQueue)gipa(inst, "vkGetDeviceQueue");
    PFN_vkDeviceWaitIdle   waitIdle   = (PFN_vkDeviceWaitIdle)gipa(inst, "vkDeviceWaitIdle");
    PFN_vkDestroyDevice    destroyDev = (PFN_vkDestroyDevice)gipa(inst, "vkDestroyDevice");
    VkQueue q = 0;
    if (getQueue) { getQueue(dv, (u32)chosen, 0, &q); sa("vkGetDeviceQueue: 0x"); sh((u64)q); sa("\r\n"); }
    if (waitIdle) skv("vkDeviceWaitIdle", (u64)(u32)waitIdle(dv));
    if (destroyDev) destroyDev(dv, 0);
    if (destroyInstance) destroyInstance(inst, 0);

    sa("===== done (Vulkan usable) =====\r\n");
    flush();
    ExitProcess(0);
}
