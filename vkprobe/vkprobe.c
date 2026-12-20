/*
 * q2qvkprobe.exe -- minimal ARM64 Vulkan probe for odin, STAGED.
 *
 * r148: the box freezes whenever this probe runs far enough, so one run that
 * cannot tell us WHERE is useless.  The probed steps are selected by a digit on
 * the command line (0..3) and every stage writes its own file
 * C:\woa-diag\vkprobe_s<N>.txt (plus two fallback directories), created with
 * FILE_FLAG_WRITE_THROUGH and flushed after every line -- that survives a hard
 * power-off, a bugcheck and a frozen kernel.
 *
 *   0  LoadLibraryA(vulkan-1.dll) + exports + instance extensions
 *   1  + vkCreateInstance  (loader -> ICD: D3DKMT adapter enumeration)
 *   2  + vkEnumeratePhysicalDevices
 *   3  + vkGetPhysicalDeviceProperties per device + vkDestroyInstance
 *
 * If vkprobe_s2.txt exists and vkprobe_s3.txt does not, the freeze is inside the
 * per-device property query, and so on.  No CRT: plain Win32 + loader exports.
 * Build: see vkprobe/build.sh
 */

typedef void *HANDLE;
typedef unsigned int uint32_t;
typedef unsigned long long uint64_t;
typedef int VkResult;
typedef int VkBool32;
typedef unsigned long long VkFlags;
typedef void *VkInstance;
typedef void *VkPhysicalDevice;
typedef void *VkAllocationCallbacks;

#define VK_SUCCESS 0
#define VK_STRUCTURE_TYPE_APPLICATION_INFO 0
#define VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO 1
#define VK_API_VERSION_1_1 ((1u << 22) | (1u << 12) | 0u)
#define VKJSON_PATH "C:\\Windows\\System32\\q2qa660vk_arm64.json"

typedef struct VkApplicationInfo_ {
    int sType; const void *pNext;
    const char *pApplicationName; uint32_t applicationVersion;
    const char *pEngineName; uint32_t engineVersion; uint32_t apiVersion;
} VkApplicationInfo;

typedef struct VkInstanceCreateInfo_ {
    int sType; const void *pNext; uint32_t flags;
    const VkApplicationInfo *pApplicationInfo;
    uint32_t enabledLayerCount; const char *const *ppEnabledLayerNames;
    uint32_t enabledExtensionCount; const char *const *ppEnabledExtensionNames;
} VkInstanceCreateInfo;

typedef struct VkExtensionProperties_ { char extensionName[256]; uint32_t specVersion; } VkExtensionProperties;

typedef struct VkPhysicalDevicePropertiesPrefix_ {
    uint32_t apiVersion, driverVersion, vendorID, deviceID;
    int deviceType;
    char deviceName[256];
} VkPhysicalDevicePropertiesPrefix;

/* ---- r232: stage 6 = create a device, submit real GPU work, read it back ------ */
typedef struct VkQueueFamilyProperties_ {
    uint32_t queueFlags, queueCount, timestampValidBits;
    uint32_t minImageTransferGranularity[3];
} VkQueueFamilyProperties;

typedef struct VkDeviceQueueCreateInfo_ {
    int sType; const void *pNext; uint32_t flags;
    uint32_t queueFamilyIndex, queueCount; const float *pQueuePriorities;
} VkDeviceQueueCreateInfo;

typedef struct VkDeviceCreateInfo_ {
    int sType; const void *pNext; uint32_t flags;
    uint32_t queueCreateInfoCount; const VkDeviceQueueCreateInfo *pQueueCreateInfos;
    uint32_t enabledLayerCount; const char *const *ppEnabledLayerNames;
    uint32_t enabledExtensionCount; const char *const *ppEnabledExtensionNames;
    const void *pEnabledFeatures;
} VkDeviceCreateInfo;

typedef struct VkBufferCreateInfo_ {
    int sType; const void *pNext; uint32_t flags;
    uint64_t size; uint32_t usage, sharingMode;
    uint32_t queueFamilyIndexCount; const uint32_t *pQueueFamilyIndices;
} VkBufferCreateInfo;

typedef struct VkMemoryRequirements_ { uint64_t size, alignment; uint32_t memoryTypeBits; } VkMemoryRequirements;
typedef struct VkMemoryType_ { uint32_t propertyFlags, heapIndex; } VkMemoryType;
typedef struct VkMemoryHeap_ { uint64_t size; uint32_t flags; } VkMemoryHeap;
typedef struct VkPhysicalDeviceMemoryProperties_ {
    uint32_t memoryTypeCount; VkMemoryType memoryTypes[32];
    uint32_t memoryHeapCount; VkMemoryHeap memoryHeaps[16];
} VkPhysicalDeviceMemoryProperties;
typedef struct VkMemoryAllocateInfo_ { int sType; const void *pNext; uint64_t allocationSize; uint32_t memoryTypeIndex; } VkMemoryAllocateInfo;
typedef struct VkCommandPoolCreateInfo_ { int sType; const void *pNext; uint32_t flags, queueFamilyIndex; } VkCommandPoolCreateInfo;
typedef struct VkCommandBufferAllocateInfo_ { int sType; const void *pNext; void *commandPool; int level; uint32_t commandBufferCount; } VkCommandBufferAllocateInfo;
typedef struct VkCommandBufferBeginInfo_ { int sType; const void *pNext; uint32_t flags; const void *pInheritanceInfo; } VkCommandBufferBeginInfo;
typedef struct VkSubmitInfo_ {
    int sType; const void *pNext;
    uint32_t waitSemaphoreCount; const void *pWaitSemaphores; const void *pWaitDstStageMask;
    uint32_t commandBufferCount; const void *pCommandBuffers;
    uint32_t signalSemaphoreCount; const void *pSignalSemaphores;
} VkSubmitInfo;
typedef struct VkFenceCreateInfo_ { int sType; const void *pNext; uint32_t flags; } VkFenceCreateInfo;

typedef void *(__stdcall *PFN_vkGetInstanceProcAddr)(void *, const char *);
typedef void (__stdcall *PFN_vkGetPhysicalDeviceQueueFamilyProperties)(void *, uint32_t *, VkQueueFamilyProperties *);
typedef VkResult (__stdcall *PFN_vkCreateDevice)(void *, const VkDeviceCreateInfo *, const void *, void **);
typedef void (__stdcall *PFN_vkGetDeviceQueue)(void *, uint32_t, uint32_t, void **);
typedef VkResult (__stdcall *PFN_vkCreateBuffer)(void *, const VkBufferCreateInfo *, const void *, void **);
typedef void (__stdcall *PFN_vkGetBufferMemoryRequirements)(void *, void *, VkMemoryRequirements *);
typedef void (__stdcall *PFN_vkGetPhysicalDeviceMemoryProperties)(void *, VkPhysicalDeviceMemoryProperties *);
typedef VkResult (__stdcall *PFN_vkAllocateMemory)(void *, const VkMemoryAllocateInfo *, const void *, void **);
typedef VkResult (__stdcall *PFN_vkBindBufferMemory)(void *, void *, void *, uint64_t);
typedef VkResult (__stdcall *PFN_vkCreateCommandPool)(void *, const VkCommandPoolCreateInfo *, const void *, void **);
typedef VkResult (__stdcall *PFN_vkAllocateCommandBuffers)(void *, const VkCommandBufferAllocateInfo *, void **);
typedef VkResult (__stdcall *PFN_vkBeginCommandBuffer)(void *, const VkCommandBufferBeginInfo *);
typedef void (__stdcall *PFN_vkCmdFillBuffer)(void *, void *, uint64_t, uint64_t, uint32_t);
typedef VkResult (__stdcall *PFN_vkEndCommandBuffer)(void *);
typedef VkResult (__stdcall *PFN_vkCreateFence)(void *, const VkFenceCreateInfo *, const void *, void **);
typedef VkResult (__stdcall *PFN_vkQueueSubmit)(void *, uint32_t, const VkSubmitInfo *, void *);
typedef VkResult (__stdcall *PFN_vkWaitForFences)(void *, uint32_t, const void *const *, uint32_t, uint64_t);
typedef VkResult (__stdcall *PFN_vkMapMemory)(void *, void *, uint64_t, uint64_t, uint32_t, void **);
typedef void (__stdcall *PFN_vkUnmapMemory)(void *, void *);

#define VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO 2
#define VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO 3
#define VK_STRUCTURE_TYPE_SUBMIT_INFO 4
#define VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO 5
#define VK_STRUCTURE_TYPE_FENCE_CREATE_INFO 8
#define VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO 12
#define VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO 39
#define VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO 40
#define VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO 42
#define VK_QUEUE_GRAPHICS_BIT 1u
#define VK_BUFFER_USAGE_TRANSFER_SRC_BIT 1u
#define VK_BUFFER_USAGE_TRANSFER_DST_BIT 2u
#define VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT 2u
#define VK_MEMORY_PROPERTY_HOST_COHERENT_BIT 4u

typedef VkResult (__stdcall *PFN_vkCreateInstance)(const VkInstanceCreateInfo *, const VkAllocationCallbacks *, VkInstance *);
typedef VkResult (__stdcall *PFN_vkEnumerateInstanceExtensionProperties)(const char *, uint32_t *, VkExtensionProperties *);
typedef VkResult (__stdcall *PFN_vkEnumeratePhysicalDevices)(VkInstance, uint32_t *, VkPhysicalDevice *);
typedef void (__stdcall *PFN_vkGetPhysicalDeviceProperties)(VkPhysicalDevice, void *);
typedef void (__stdcall *PFN_vkDestroyInstance)(VkInstance, const VkAllocationCallbacks *);

typedef HANDLE (__stdcall *PFN_LoadLibraryA)(const char *);
typedef void *(__stdcall *PFN_GetProcAddress)(HANDLE, const char *);
typedef HANDLE (__stdcall *PFN_CreateFileW)(const unsigned short *, uint32_t, uint32_t, void *, uint32_t, uint32_t, HANDLE);
typedef int (__stdcall *PFN_WriteFile)(HANDLE, const void *, uint32_t, uint32_t *, void *);
typedef int (__stdcall *PFN_CloseHandle)(HANDLE);

__declspec(dllimport) HANDLE __stdcall GetModuleHandleA(const char *name);
__declspec(dllimport) HANDLE __stdcall LoadLibraryA(const char *name);
__declspec(dllimport) void *__stdcall GetProcAddress(HANDLE module, const char *name);
__declspec(dllimport) HANDLE __stdcall CreateFileW(const unsigned short *, uint32_t, uint32_t, void *, uint32_t, uint32_t, HANDLE);
__declspec(dllimport) int __stdcall WriteFile(HANDLE, const void *, uint32_t, uint32_t *, void *);
__declspec(dllimport) int __stdcall CloseHandle(HANDLE);
__declspec(dllimport) int __stdcall FlushFileBuffers(HANDLE);
__declspec(dllimport) unsigned int __stdcall Sleep(unsigned int);
__declspec(dllimport) char *__stdcall GetCommandLineA(void);
__declspec(dllimport) unsigned long long __stdcall GetTickCount64(void);
__declspec(dllimport) int __stdcall SetEnvironmentVariableA(const char *, const char *);
__declspec(dllimport) int __stdcall SetStdHandle(int, HANDLE);
__declspec(dllimport) uint32_t __stdcall GetEnvironmentVariableA(const char *, char *, uint32_t);
typedef int (__stdcall *PFN_ICDNEG)(uint32_t *);

#define GENERIC_WRITE 0x40000000u
#define FILE_SHARE_READ 1u
#define FILE_SHARE_WRITE 2u
#define CREATE_ALWAYS 2u
#define FILE_ATTRIBUTE_NORMAL 0x80u
#define INVALID_HANDLE_VALUE ((HANDLE)(long long)-1)

static char g_buf[4096];
static uint32_t g_len;
static int g_stage;

static void put(const char *s)
{
    while (*s && g_len < sizeof(g_buf) - 1) g_buf[g_len++] = *s++;
}

static void put_uint(uint32_t v)
{
    char tmp[16];
    int n = 0;
    if (!v) { put("0"); return; }
    while (v && n < 15) { tmp[n++] = (char)('0' + (v % 10u)); v /= 10u; }
    while (n) g_buf[g_len++] = tmp[--n];
}

static void put_hex(uint32_t v)
{
    const char *h = "0123456789abcdef";
    int i;
    put("0x");
    for (i = 28; i >= 0; i -= 4) g_buf[g_len++] = h[(v >> i) & 0xFu];
}

static void put_line(const char *k, uint32_t v)
{
    put(k); put_uint(v); put("\r\n");
}

static void zero_bytes(void *d, unsigned int n)
{
    volatile char *p = (volatile char *)d;
    while (n--) *p++ = 0;
}

/* ---- output: one file per stage, three candidate directories ---------------- */

static unsigned short g_pbuf[3][48];
static const unsigned short *g_tmpl[3] = {
    L"C:\\woa-diag\\vkprobe_s0.txt",
    L"C:\\Users\\Public\\vkprobe_s0.txt",
    L"C:\\Windows\\Temp\\vkprobe_s0.txt",
};
static int g_used_path = -1;

/* copy the template and put the stage digit where the literal 0 is */
static unsigned short *stage_path(int i)
{
    unsigned short *p = g_pbuf[i];
    const unsigned short *s = g_tmpl[i];
    int n = 0;
    while (n < 47 && s[n]) { p[n] = s[n]; n++; }
    p[n] = 0;
    n = 0;
    while (p[n]) {
        if (p[n] >= '0' && p[n] <= '9') { p[n] = (unsigned short)('0' + g_stage); break; }
        n++;
    }
    return p;
}

static int open_out(const unsigned short *p, uint32_t mode, uint32_t disp)
{
    HANDLE f = CreateFileW(p, mode, FILE_SHARE_READ | FILE_SHARE_WRITE, (void *)0,
                           disp, FILE_ATTRIBUTE_NORMAL | 0x80000000u, (HANDLE)0);
    return f == INVALID_HANDLE_VALUE ? -1 : (int)(long long)f;
}

/* FILE_FLAG_WRITE_THROUGH + FlushFileBuffers: a freeze or a hard power-off must
 * not cost us the evidence. */
static void flush_file(void)
{
    uint32_t written = 0;
    int i;
    if (g_used_path < 0) {
        for (i = 0; i < 3; i++) {
            int h = open_out(stage_path(i), GENERIC_WRITE, CREATE_ALWAYS);
            if (h >= 0) { g_used_path = i; CloseHandle((HANDLE)(long long)h); break; }
        }
        if (g_used_path < 0)
            return;
    }
    i = g_used_path;
    {
        int h = open_out(stage_path(i), GENERIC_WRITE, CREATE_ALWAYS);
        if (h >= 0) {
            HANDLE f = (HANDLE)(long long)h;
            WriteFile(f, g_buf, g_len, &written, (void *)0);
            FlushFileBuffers(f);
            CloseHandle(f);
        }
    }
}

static void put_str(const char *k, const char *v)
{
    put(k); put(v); put("\r\n");
}

static void put_hw(const char *k, void *v)
{
    put(k);
    put_hex((uint32_t)((unsigned long long)v & 0xFFFFFFFFull));
    put(" hi=");
    put_hex((uint32_t)(((unsigned long long)v >> 32) & 0xFFFFFFFFull));
    put("\r\n");
}

/* last digit of the command line: stage 0..3, default 0 */
static int parse_stage(void)
{
    char *cl = GetCommandLineA();
    int n = 0;
    /* r149: the exe path itself contains a digit (q2qvkprobe), so only the LAST
     * character of the command line counts as the stage. */
    if (!cl) return 0;
    while (cl[n]) n++;
    while (n > 0 && (cl[n - 1] == ' ' || cl[n - 1] == '\r' || cl[n - 1] == '\n' ||
                     cl[n - 1] == '\t' || cl[n - 1] == '"')) n--;
    if (n > 0 && cl[n - 1] >= '0' && cl[n - 1] <= '9') return cl[n - 1] - '0';
    return 0;
}

int main(void)
{
    HANDLE loader;
    PFN_vkCreateInstance pCreateInstance = (PFN_vkCreateInstance)0;
    PFN_vkEnumerateInstanceExtensionProperties pEnumExt = (PFN_vkEnumerateInstanceExtensionProperties)0;
    PFN_vkEnumeratePhysicalDevices pEnumPhys = (PFN_vkEnumeratePhysicalDevices)0;
    PFN_vkGetPhysicalDeviceProperties pGetProps = (PFN_vkGetPhysicalDeviceProperties)0;
    PFN_vkDestroyInstance pDestroyInstance = (PFN_vkDestroyInstance)0;
    VkApplicationInfo app;
    VkInstanceCreateInfo ici;
    VkInstance inst = (VkInstance)0;
    VkResult r;
    uint32_t count = 0, i;
    VkPhysicalDevice devs[8];
    /* r252: the ICD fills the WHOLE VkPhysicalDeviceProperties (276-byte prefix +
     * pipelineCacheUUID + limits + sparse props = ~824 bytes).  A prefix-only
     * 272-byte stack object overflowed and killed the probe inside pGetProps (r251). */
    union { VkPhysicalDevicePropertiesPrefix pfx; unsigned char raw[2048]; } props;

    g_stage = parse_stage();

    /* r158: first thing, unconditionally: write what the command line actually is to
     * a fixed short name.  r157 (service ImagePath = "...q2qvkprobe.exe 9") produced
     * no file at all, so we must be able to tell "the exe never ran" from "the stage
     * file was never created". */
    {
        uint32_t wr = 0;
        char *cl = GetCommandLineA();
        int k;
        unsigned short alive[] = L"C:\\woa-diag\\vk_alive.txt";
        int hh = open_out(alive, GENERIC_WRITE, CREATE_ALWAYS);
        if (hh < 0) {
            g_stage = -1;            /* marker: could not create C:\woa-diag file */
        } else {
            g_len = 0;
            put("cmdline=");
            for (k = 0; cl && cl[k] && k < 200; k++) {
                char c[2];
                c[0] = cl[k]; c[1] = 0;
                put(c);
            }
            put("\r\nstage=");
            put_uint((uint32_t)g_stage);
            put("\r\nuptime_ms=");
            put_uint((uint32_t)(GetTickCount64() & 0xFFFFFFFFull));
            put("\r\n");
            WriteFile((HANDLE)(long long)hh, g_buf, g_len, &wr, (void *)0);
            FlushFileBuffers((HANDLE)(long long)hh);
            CloseHandle((HANDLE)(long long)hh);
            g_len = 0;
        }
    }

    /* r154: stage 9 = one process does everything.  r148-r153 showed that every
     * extra child process cmd.exe starts (ping, the 2nd exe) never returns, so the
     * probe must not depend on the shell: it sleeps here and then walks the stages
     * itself, flushing after every line.  The tail of vkprobe_s9.txt is therefore
     * the exact last completed call. */
    /* r230: the Khronos loader reports VK_LOADER_DEBUG only to stderr, and an SCM
     * service has no stderr at all.  Point the process std handles at a real file
     * BEFORE vulkan-1.dll is loaded, so the loader's CRT inherits it and every
     * rejection line lands on disk.  (cmd.exe redirection is what took the box down
     * in r228 before it wrote a single byte.) */
    if (g_stage >= 1) {
        HANDLE hdbg = CreateFileW((const unsigned short *)L"C:\\woa-diag\\vkdbg.log",
                                  GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, (void *)0,
                                  CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL | 0x80000000u, (HANDLE)0);
        if (hdbg != INVALID_HANDLE_VALUE) {
            static const char m[] = "probe: std handles -> vkdbg.log\r\n";
            uint32_t wr = 0, len = 0;
            SetStdHandle(-11, hdbg);   /* STD_OUTPUT_HANDLE */
            SetStdHandle(-12, hdbg);   /* STD_ERROR_HANDLE  */
            while (m[len]) len++;
            WriteFile(hdbg, (const void *)m, len, &wr, (void *)0);
            FlushFileBuffers(hdbg);
        }
    }

    if (g_stage == 9) {
        put("q2qvkprobe stage9: sleeping 20000 ms\r\n");
        flush_file();
        Sleep(20000);
    }

    /* r155: stage 4 = pure self-test.  Nothing but "can this exe run, can it create
     * a file with write-through, can it see the C: tree".  r148-r154 produced no
     * file from the probe at all, so first prove the exe itself works. */
    if (g_stage == 4) {
        uint32_t wr = 0;
        int h = open_out(stage_path(0), GENERIC_WRITE, CREATE_ALWAYS);
        put("selftest start up_ms=");
        put_uint((uint32_t)(GetTickCount64() & 0xFFFFFFFFull));
        put("\r\n");
        if (h < 0) {
            put("FAIL: C:\\woa-diag not creatable\r\n");
            h = open_out(stage_path(1), GENERIC_WRITE, CREATE_ALWAYS);
            if (h < 0) {
                put("FAIL: C:\\Users\\Public not creatable\r\n");
                return 9;
            }
            g_used_path = 1;
            flush_file();
            return 10;
        }
        put("OK: file created, writing\r\n");
        WriteFile((HANDLE)(long long)h, g_buf, g_len, &wr, (void *)0);
        FlushFileBuffers((HANDLE)(long long)h);
        CloseHandle((HANDLE)(long long)h);
        g_used_path = 0;
        put("selftest done\r\n");
        flush_file();
        return 0;
    }

    put("q2qvkprobe staged build 2026-12-13 stage=");
    put_uint((uint32_t)g_stage);
    put("\r\n");
    put_line("uptime_ms=", (uint32_t)(GetTickCount64() & 0xFFFFFFFFull));
    flush_file();

    {   /* r207: r205/r206 put the Khronos key into SOFTWARE and died at ~15 s twice, so
         * stop depending on the registry.  The Khronos loader also honours
         * VK_DRIVER_FILES (and the older VK_ICD_FILENAMES); set both for ourselves
         * and read one back so the log proves the variable took effect. */
        char ebuf[260];
        uint32_t en;
        int e1;
        int e2;
        e1 = SetEnvironmentVariableA("VK_DRIVER_FILES", VKJSON_PATH);
        e2 = SetEnvironmentVariableA("VK_ICD_FILENAMES", VKJSON_PATH);
        SetEnvironmentVariableA("VK_LOADER_DEBUG", "all");
        en = GetEnvironmentVariableA("VK_DRIVER_FILES", ebuf, 260);
        put("env VK_DRIVER_FILES set=");
        put_uint((uint32_t)e1);
        put(" icdfilenames=");
        put_uint((uint32_t)e2);
        put(" readlen=");
        put_uint(en);
        if (en > 0 && en < 260) { put(" val="); put(ebuf); }
        put("\r\n");
        flush_file();
    }

    loader = LoadLibraryA("vulkan-1.dll");
    put_hw("LoadLibraryA(vulkan-1.dll) = ", (void *)loader);
    flush_file();
    if (loader == (HANDLE)0 || loader == INVALID_HANDLE_VALUE) {
        put("FAILED: no vulkan loader\r\n");
        flush_file();
        return 1;
    }

    pCreateInstance = (PFN_vkCreateInstance)GetProcAddress(loader, "vkCreateInstance");
    pEnumExt = (PFN_vkEnumerateInstanceExtensionProperties)GetProcAddress(loader, "vkEnumerateInstanceExtensionProperties");
    pEnumPhys = (PFN_vkEnumeratePhysicalDevices)GetProcAddress(loader, "vkEnumeratePhysicalDevices");
    pGetProps = (PFN_vkGetPhysicalDeviceProperties)GetProcAddress(loader, "vkGetPhysicalDeviceProperties");
    pDestroyInstance = (PFN_vkDestroyInstance)GetProcAddress(loader, "vkDestroyInstance");
    put_hw("vkCreateInstance         = ", (void *)pCreateInstance);
    put_hw("vkEnumeratePhysicalDevices = ", (void *)pEnumPhys);
    put_hw("vkGetPhysicalDeviceProperties = ", (void *)pGetProps);
    flush_file();
    if (!pCreateInstance || !pEnumPhys || !pGetProps) {
        put("FAILED: loader exports missing\r\n");
        flush_file();
        return 2;
    }

    count = 0;
    r = pEnumExt((const char *)0, &count, (VkExtensionProperties *)0);
    put("vkEnumerateInstanceExtensionProperties result=");
    put_hex((uint32_t)r);
    put(" count=");
    put_uint(count);
    put("\r\n");
    flush_file();
    if (g_stage < 1) { put("STAGE 0 END\r\n"); flush_file(); return 0; }

    app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    app.pNext = (const void *)0;
    app.pApplicationName = "q2qvkprobe";
    app.applicationVersion = 1;
    app.pEngineName = "none";
    app.engineVersion = 1;
    app.apiVersion = VK_API_VERSION_1_1;

    ici.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    ici.pNext = (const void *)0;
    ici.flags = 0;
    ici.pApplicationInfo = &app;
    ici.enabledLayerCount = 0;
    ici.ppEnabledLayerNames = (const char *const *)0;
    ici.enabledExtensionCount = 0;
    ici.ppEnabledExtensionNames = (const char *const *)0;

    if (g_stage >= 5) {   /* r205: is our manifest reachable at all?  Load the ICD DLL ourselves and
         * negotiate the loader interface version -- this separates "the loader never
         * saw the manifest" from "our ICD cannot initialise". */
        HANDLE icd;
        void *neg;
        uint32_t ver;
        int nrc;
        icd = LoadLibraryA("C:\\Windows\\System32\\q2qa660vk_arm64.dll");
        put("LoadLibraryA(ICD dll) = ");
        put_hex((uint32_t)(unsigned long long)icd);
        put("\r\n");
        flush_file();
        if (icd) {
            neg = GetProcAddress(icd, "vk_icdNegotiateLoaderICDInterfaceVersion");
            put("ICD negotiate proc = ");
            put_hex((uint32_t)(unsigned long long)neg);
            put("\r\n");
            flush_file();
            if (neg) {
                PFN_ICDNEG negfn = (PFN_ICDNEG)neg;
                ver = 5;
                nrc = negfn(&ver);
                put("ICD negotiate rc = ");
                put_hex((uint32_t)nrc);
                put(" ver = ");
                put_uint(ver);
                put("\r\n");
                flush_file();
            }
        }
    }

    put("before vkCreateInstance\r\n");
    flush_file();
    r = pCreateInstance(&ici, (const VkAllocationCallbacks *)0, &inst);
    put("vkCreateInstance result=");
    put_hex((uint32_t)r);
    put("\r\n");
    flush_file();
    if (r != VK_SUCCESS || !inst) {
        put("FAILED: vkCreateInstance\r\n");
        flush_file();
        return 3;
    }
    if (g_stage < 2) { put("STAGE 1 END\r\n"); flush_file(); return 0; }

    count = 8;
    put("before vkEnumeratePhysicalDevices\r\n");
    flush_file();
    r = pEnumPhys(inst, &count, devs);
    put("vkEnumeratePhysicalDevices result=");
    put_hex((uint32_t)r);
    put(" count=");
    put_uint(count);
    put("\r\n");
    flush_file();
    if (g_stage < 3) { put("STAGE 2 END\r\n"); flush_file(); return 0; }

    for (i = 0; i < count && i < 8; i++) {
        zero_bytes(&props, (unsigned int)sizeof(props));
        put("before vkGetPhysicalDeviceProperties ");
        put_uint(i);
        put("\r\n");
        flush_file();
        {
            unsigned long long *canary = (unsigned long long *)(void *)&props.raw[sizeof(props.raw) - 8];
            *canary = 0xA5A5A5A5A5A5A5A5ull;
        }
        pGetProps(devs[i], &props.pfx);
        put("--- device ");
        put_uint(i);
        put(" ---\r\n");
        put_str("  deviceName   = ", props.pfx.deviceName[0] ? props.pfx.deviceName : "(empty)");
        put("  apiVersion   = "); put_hex(props.pfx.apiVersion); put("\r\n");
        put("  driverVersion= "); put_hex(props.pfx.driverVersion); put("\r\n");
        put("  vendorID     = "); put_hex(props.pfx.vendorID); put("\r\n");
        put("  deviceID     = "); put_hex(props.pfx.deviceID); put("\r\n");
        put("  deviceType   = "); put_uint((uint32_t)props.pfx.deviceType); put("\r\n");
        {
            unsigned long long *canary = (unsigned long long *)(void *)&props.raw[sizeof(props.raw) - 8];
            put_str("  props-buffer = ", *canary == 0xA5A5A5A5A5A5A5A5ull ? "intact" : "OVERFLOWED");
        }
        flush_file();
    }

    if (g_stage >= 6 && count > 0) {   /* r232: prove the GPU really executes work */
        PFN_vkGetInstanceProcAddr pGIPA;
        PFN_vkGetPhysicalDeviceQueueFamilyProperties pQFP;
        PFN_vkCreateDevice pCreateDevice;
        PFN_vkGetDeviceQueue pGetQueue;
        PFN_vkCreateBuffer pCreateBuffer;
        PFN_vkGetBufferMemoryRequirements pBufReq;
        PFN_vkGetPhysicalDeviceMemoryProperties pMemProps;
        PFN_vkAllocateMemory pAlloc;
        PFN_vkBindBufferMemory pBind;
        PFN_vkCreateCommandPool pPool;
        PFN_vkAllocateCommandBuffers pAllocCmd;
        PFN_vkBeginCommandBuffer pBegin;
        PFN_vkCmdFillBuffer pFill;
        PFN_vkEndCommandBuffer pEnd;
        PFN_vkCreateFence pFence;
        PFN_vkQueueSubmit pSubmit;
        PFN_vkWaitForFences pWait;
        PFN_vkMapMemory pMap;
        PFN_vkUnmapMemory pUnmap;
        VkQueueFamilyProperties qfp[8];
        VkDeviceQueueCreateInfo qci;
        VkDeviceCreateInfo dci;
        VkBufferCreateInfo bci;
        VkMemoryRequirements req;
        VkPhysicalDeviceMemoryProperties mp;
        VkMemoryAllocateInfo mai;
        VkCommandPoolCreateInfo pci;
        VkCommandBufferAllocateInfo cai;
        VkCommandBufferBeginInfo cbi;
        VkSubmitInfo si;
        VkFenceCreateInfo fci;
        void *dev = (void *)0;
        void *queue = (void *)0;
        void *buf = (void *)0;
        void *mem = (void *)0;
        void *pool = (void *)0;
        void *cmd = (void *)0;
        void *fence = (void *)0;
        void *mapped = (void *)0;
        const void *farr[1];
        uint32_t nq = 8, fam = 0xFFFFFFFFu, i2, mtype = 0xFFFFFFFFu, bad = 0, j;
        uint64_t t0, t1;
        VkResult rc;

        put("\r\n=== STAGE 6: device + GPU submit ===\r\n"); flush_file();

        pGIPA = (PFN_vkGetInstanceProcAddr)GetProcAddress(loader, "vkGetInstanceProcAddr");
        put_hw("vkGetInstanceProcAddr = ", (void *)pGIPA); flush_file();
        if (!pGIPA) { put("FAILED: no vkGetInstanceProcAddr\r\n"); flush_file(); return 5; }

        pQFP       = (PFN_vkGetPhysicalDeviceQueueFamilyProperties)pGIPA(inst, "vkGetPhysicalDeviceQueueFamilyProperties");
        pCreateDevice = (PFN_vkCreateDevice)pGIPA(inst, "vkCreateDevice");
        pGetQueue  = (PFN_vkGetDeviceQueue)pGIPA(inst, "vkGetDeviceQueue");
        pCreateBuffer = (PFN_vkCreateBuffer)pGIPA(inst, "vkCreateBuffer");
        pBufReq    = (PFN_vkGetBufferMemoryRequirements)pGIPA(inst, "vkGetBufferMemoryRequirements");
        pMemProps  = (PFN_vkGetPhysicalDeviceMemoryProperties)pGIPA(inst, "vkGetPhysicalDeviceMemoryProperties");
        pAlloc     = (PFN_vkAllocateMemory)pGIPA(inst, "vkAllocateMemory");
        pBind      = (PFN_vkBindBufferMemory)pGIPA(inst, "vkBindBufferMemory");
        pPool      = (PFN_vkCreateCommandPool)pGIPA(inst, "vkCreateCommandPool");
        pAllocCmd  = (PFN_vkAllocateCommandBuffers)pGIPA(inst, "vkAllocateCommandBuffers");
        pBegin     = (PFN_vkBeginCommandBuffer)pGIPA(inst, "vkBeginCommandBuffer");
        pFill      = (PFN_vkCmdFillBuffer)pGIPA(inst, "vkCmdFillBuffer");
        pEnd       = (PFN_vkEndCommandBuffer)pGIPA(inst, "vkEndCommandBuffer");
        pFence     = (PFN_vkCreateFence)pGIPA(inst, "vkCreateFence");
        pSubmit    = (PFN_vkQueueSubmit)pGIPA(inst, "vkQueueSubmit");
        pWait      = (PFN_vkWaitForFences)pGIPA(inst, "vkWaitForFences");
        pMap       = (PFN_vkMapMemory)pGIPA(inst, "vkMapMemory");
        pUnmap     = (PFN_vkUnmapMemory)pGIPA(inst, "vkUnmapMemory");
        put_uint(count); put(" device(s), procs resolved\r\n"); flush_file();

        zero_bytes(qfp, (uint32_t)sizeof(qfp));
        pQFP(devs[0], &nq, qfp);
        put("queue families="); put_uint(nq); put("\r\n"); flush_file();
        for (i2 = 0; i2 < nq && i2 < 8; i2++) {
            put("  family "); put_uint(i2); put(" flags="); put_hex(qfp[i2].queueFlags);
            put(" count="); put_uint(qfp[i2].queueCount); put("\r\n");
            if (fam == 0xFFFFFFFFu && (qfp[i2].queueFlags & VK_QUEUE_GRAPHICS_BIT) && qfp[i2].queueCount)
                fam = i2;
        }
        flush_file();
        put("using family="); put_uint(fam); put("\r\n"); flush_file();
        if (fam == 0xFFFFFFFFu) { put("FAILED: no graphics queue\r\n"); flush_file(); return 6; }

        {   static const float prio[1] = { 1.0f };
        zero_bytes(&qci, (uint32_t)sizeof(qci));
        qci.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
        qci.queueFamilyIndex = fam;
        qci.queueCount = 1;
        qci.pQueuePriorities = prio;
        zero_bytes(&dci, (uint32_t)sizeof(dci));
        dci.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
        dci.queueCreateInfoCount = 1;
        dci.pQueueCreateInfos = &qci;
        rc = pCreateDevice(devs[0], &dci, (const void *)0, &dev);
        put("vkCreateDevice result="); put_hex((uint32_t)rc);
        put_hw(" dev=", dev); flush_file();
        if (rc != 0 || !dev) { put("FAILED: vkCreateDevice\r\n"); flush_file(); return 7; }
        }

        pGetQueue(dev, fam, 0, &queue);
        put_hw("vkGetDeviceQueue = ", queue); flush_file();

        zero_bytes(&bci, (uint32_t)sizeof(bci));
        bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        bci.size = 16384;
        bci.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        rc = pCreateBuffer(dev, &bci, (const void *)0, &buf);
        put("vkCreateBuffer result="); put_hex((uint32_t)rc); flush_file();
        if (rc != 0 || !buf) { put("FAILED: vkCreateBuffer\r\n"); flush_file(); return 8; }

        zero_bytes(&req, (uint32_t)sizeof(req));
        pBufReq(dev, buf, &req);
        put("mem req size="); put_hex((uint32_t)req.size);
        put(" bits="); put_hex(req.memoryTypeBits); flush_file();

        zero_bytes(&mp, (uint32_t)sizeof(mp));
        pMemProps(devs[0], &mp);
        put("mem types="); put_uint(mp.memoryTypeCount); flush_file();
        for (i2 = 0; i2 < mp.memoryTypeCount && i2 < 32; i2++) {
            uint32_t f = mp.memoryTypes[i2].propertyFlags;
            if ((req.memoryTypeBits & (1u << i2)) &&
                (f & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) && (f & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)) {
                mtype = i2; break;
            }
        }
        put("chosen host-visible coherent type="); put_uint(mtype); flush_file();
        if (mtype == 0xFFFFFFFFu) { put("FAILED: no host-visible memory\r\n"); flush_file(); return 9; }

        zero_bytes(&mai, (uint32_t)sizeof(mai));
        mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
        mai.allocationSize = req.size;
        mai.memoryTypeIndex = mtype;
        rc = pAlloc(dev, &mai, (const void *)0, &mem);
        put("vkAllocateMemory result="); put_hex((uint32_t)rc); flush_file();
        if (rc != 0 || !mem) { put("FAILED: vkAllocateMemory\r\n"); flush_file(); return 10; }
        rc = pBind(dev, buf, mem, 0);
        put("vkBindBufferMemory result="); put_hex((uint32_t)rc); flush_file();
        if (rc != 0) { put("FAILED: vkBindBufferMemory\r\n"); flush_file(); return 11; }

        zero_bytes(&pci, (uint32_t)sizeof(pci));
        pci.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
        pci.queueFamilyIndex = fam;
        rc = pPool(dev, &pci, (const void *)0, &pool);
        put("vkCreateCommandPool result="); put_hex((uint32_t)rc); flush_file();
        if (rc != 0 || !pool) { put("FAILED: vkCreateCommandPool\r\n"); flush_file(); return 12; }

        zero_bytes(&cai, (uint32_t)sizeof(cai));
        cai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        cai.commandPool = pool;
        cai.level = 0;
        cai.commandBufferCount = 1;
        rc = pAllocCmd(dev, &cai, &cmd);
        put("vkAllocateCommandBuffers result="); put_hex((uint32_t)rc); flush_file();
        if (rc != 0 || !cmd) { put("FAILED: vkAllocateCommandBuffers\r\n"); flush_file(); return 13; }

        /* poison the buffer from the CPU first, so "the fill reached memory" cannot be
         * confused with "the memory was already like that". */
        rc = pMap(dev, mem, 0, req.size, 0, &mapped);
        put("vkMapMemory result="); put_hex((uint32_t)rc); flush_file();
        if (rc == 0 && mapped) {
            volatile uint32_t *w = (volatile uint32_t *)mapped;
            for (j = 0; j < 4096; j++) w[j] = 0x11111111u;
            pUnmap(dev, mem);
            put("poisoned 16 KB with 0x11111111\r\n"); flush_file();
        }

        zero_bytes(&cbi, (uint32_t)sizeof(cbi));
        cbi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        rc = pBegin(cmd, &cbi);
        put("vkBeginCommandBuffer result="); put_hex((uint32_t)rc); flush_file();
        pFill(cmd, buf, 0, req.size, 0xCAFEBABEu);
        put("vkCmdFillBuffer 0xCAFEBABE over "); put_uint((uint32_t)req.size); put(" B\r\n"); flush_file();
        rc = pEnd(cmd);
        put("vkEndCommandBuffer result="); put_hex((uint32_t)rc); flush_file();

        zero_bytes(&fci, (uint32_t)sizeof(fci));
        fci.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
        rc = pFence(dev, &fci, (const void *)0, &fence);
        put("vkCreateFence result="); put_hex((uint32_t)rc); flush_file();
        if (rc != 0 || !fence) { put("FAILED: vkCreateFence\r\n"); flush_file(); return 14; }

        zero_bytes(&si, (uint32_t)sizeof(si));
        si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
        si.commandBufferCount = 1;
        si.pCommandBuffers = &cmd;
        t0 = GetTickCount64();
        put("before vkQueueSubmit\r\n"); flush_file();
        rc = pSubmit(queue, 1, &si, fence);
        put("vkQueueSubmit result="); put_hex((uint32_t)rc); flush_file();
        if (rc != 0) { put("FAILED: vkQueueSubmit\r\n"); flush_file(); return 15; }

        farr[0] = fence;
        rc = pWait(dev, 1, farr, 1, 10000000000ull);
        t1 = GetTickCount64();
        put("vkWaitForFences result="); put_hex((uint32_t)rc);
        put(" elapsed_ms="); put_uint((uint32_t)(t1 - t0)); put("\r\n"); flush_file();
        if (rc != 0) { put("FAILED: fence timeout\r\n"); flush_file(); return 16; }

        rc = pMap(dev, mem, 0, req.size, 0, &mapped);
        put("vkMapMemory(readback) result="); put_hex((uint32_t)rc); flush_file();
        if (rc != 0 || !mapped) { put("FAILED: readback map\r\n"); flush_file(); return 17; }
        {
            volatile uint32_t *w = (volatile uint32_t *)mapped;
            for (j = 0; j < 4096; j++) if (w[j] != 0xCAFEBABEu) bad++;
            put("first="); put_hex(w[0]); put(" last="); put_hex(w[4095]);
            put(" mismatches="); put_uint(bad); put("/4096\r\n");
        }
        pUnmap(dev, mem);
        put(bad == 0 ? "STAGE 6: GPU WORK CONFIRMED (vkCmdFillBuffer reached memory)\r\n"
                     : "STAGE 6: FILL MISMATCH\r\n");
        flush_file();
        return (bad == 0) ? 0 : 18;
    }

    pDestroyInstance(inst, (const VkAllocationCallbacks *)0);
    put("DONE count=");
    put_uint(count);
    put("\r\n");
    flush_file();
    return (count > 0) ? 0 : 4;
}
