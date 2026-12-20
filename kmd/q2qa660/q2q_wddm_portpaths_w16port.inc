/* SPDX-License-Identifier: GPL-2.0-only
 * wddm136port (2026-11-27): the three file locations of the miniport are no longer fixed at build time.
 *
 * ONE logical variable: portability. Nothing else changes; with no value under the service's Parameters key every path below is
 * the wddm135 build-time string, byte for byte (the defaults are the macros of q2q_gmu_cold_trial.h).
 *
 * Values, all REG_SZ under HKLM\SYSTEM\CurrentControlSet\Services\Q2qA660Pnp\Parameters, written by the driver package INF:
 *   JournalFolder    folder of entry.jsonl. Must start with \SystemRoot\ (usable before drive letters exist, and inside the
 *                    Windows directory: the same two properties the wddm135 prefix test \??\C:\Windows\ guaranteed).
 *   PayloadFolder    folder of a660_zap.elf and approval.bin. Must start with \??\ or \SystemRoot\. The firmware path is also the
 *                    string handed to qcpil (IOCTL 0x9c41241c); only the \??\<drive>:\ form is device-proven there.
 *   PilProviderPath  full path of qcpil.sys. Must start with \??\ or \SystemRoot\.
 * A value that is absent, of another type, empty, too long, without the required prefix or with a ".." component is IGNORED and
 * the build-time default stays. No value can weaken a check: the size and SHA-256 of the provider, the firmware and the approval
 * token, and the loaded-code test of qcpil, are unchanged and run on whatever path is used.
 *
 * Provider fallback: when no PilProviderPath is given and the build-time path does not exist (STATUS_OBJECT_NAME_NOT_FOUND or
 * STATUS_OBJECT_PATH_NOT_FOUND from the open, nothing else), the ImagePath of the qcpil service (Services\qcPILC) is tried once.
 * On the phone of 2026-11-27 the build-time path exists, so the fallback never runs there.
 */
#ifndef Q2Q_PORT_PARAMS_KEY
#define Q2Q_PORT_PARAMS_KEY L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\Q2qA660Pnp\\Parameters"
#endif
#define Q2Q_PORT_PIL_SERVICE_KEY L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\qcPILC"
#define Q2Q_PORT_JOURNAL_FROM_REGISTRY  0x1u
#define Q2Q_PORT_PAYLOAD_FROM_REGISTRY  0x2u
#define Q2Q_PORT_PROVIDER_FROM_REGISTRY 0x4u
#define Q2Q_PORT_PROVIDER_FROM_SERVICE  0x8u

static WCHAR Q2qPortJournal[300] = Q2Q_WDDM_JOURNAL;
static WCHAR Q2qPortProvider[300] = Q2Q_PIL_PROVIDER_NT;
static WCHAR Q2qPortFirmware[260] = Q2Q_PIL_FIRMWARE_NT;      /* 260 = Q2Q_PIL_LOAD.Path */
static WCHAR Q2qPortApproval[260] = Q2Q_PIL_APPROVAL_NT;
static WCHAR Q2qPortScratch[300], Q2qPortScratch2[300];
static ULONG Q2qPortFlags;
static BOOLEAN Q2qPortLoaded, Q2qPortProviderRetried;

static BOOLEAN q2q_port_prefix(const WCHAR *text, const WCHAR *prefix)
{
    for (; *prefix; ++text, ++prefix) {
        WCHAR a = *text, b = *prefix;
        if (a >= L'a' && a <= L'z') a = (WCHAR)(a - L'a' + L'A');
        if (b >= L'a' && b <= L'z') b = (WCHAR)(b - L'a' + L'A');
        if (a != b) return FALSE;
    }
    return TRUE;
}

/* TRUE when text is a plain path: no ".." component, no empty component, no trailing backslash. */
static BOOLEAN q2q_port_plain(const WCHAR *text)
{
    SIZE_T i, n = wcslen(text);
    if (n < 4 || text[n - 1] == L'\\') return FALSE;
    for (i = 0; i + 1 < n; ++i) {
        if (text[i] == L'.' && text[i + 1] == L'.') return FALSE;
        if (i > 3 && text[i] == L'\\' && text[i + 1] == L'\\') return FALSE;
    }
    return TRUE;
}

/* One REG_SZ / REG_EXPAND_SZ value into out (always NUL terminated). FALSE = absent, wrong type, empty or too long. */
static BOOLEAN q2q_port_read_sz(PCWSTR key_path, PCWSTR value_name, WCHAR *out, SIZE_T out_cch)
{
    static UCHAR buffer[sizeof(KEY_VALUE_PARTIAL_INFORMATION) + 600];
    PKEY_VALUE_PARTIAL_INFORMATION info = (PKEY_VALUE_PARTIAL_INFORMATION)buffer;
    UNICODE_STRING path, name;
    OBJECT_ATTRIBUTES attributes;
    HANDLE key = NULL;
    ULONG got = 0, cch;
    NTSTATUS status;
    if (KeGetCurrentIrql() != PASSIVE_LEVEL) return FALSE;
    RtlInitUnicodeString(&path, key_path);
    InitializeObjectAttributes(&attributes, &path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (!NT_SUCCESS(ZwOpenKey(&key, KEY_QUERY_VALUE, &attributes))) return FALSE;
    RtlInitUnicodeString(&name, value_name);
    status = ZwQueryValueKey(key, &name, KeyValuePartialInformation, info, sizeof(buffer), &got);
    ZwClose(key);
    if (!NT_SUCCESS(status) || (info->Type != REG_SZ && info->Type != REG_EXPAND_SZ)) return FALSE;
    cch = info->DataLength / sizeof(WCHAR);
    while (cch && ((const WCHAR *)info->Data)[cch - 1] == L'\0') --cch;
    if (!cch || cch + 1 > out_cch) return FALSE;
    RtlCopyMemory(out, info->Data, cch * sizeof(WCHAR));
    out[cch] = L'\0';
    for (got = 0; got < cch; ++got) if (out[got] == L'\0') return FALSE;   /* embedded NUL */
    return TRUE;
}

static VOID q2q_port_load(VOID)
{
    if (Q2qPortLoaded || KeGetCurrentIrql() != PASSIVE_LEVEL) return;
    Q2qPortLoaded = TRUE;
    if (q2q_port_read_sz(Q2Q_PORT_PARAMS_KEY, L"JournalFolder", Q2qPortScratch, ARRAYSIZE(Q2qPortScratch)) &&
        q2q_port_prefix(Q2qPortScratch, L"\\SystemRoot\\") && q2q_port_plain(Q2qPortScratch) &&
        NT_SUCCESS(RtlStringCchPrintfW(Q2qPortScratch2, ARRAYSIZE(Q2qPortScratch2), L"%ws\\entry.jsonl", Q2qPortScratch)) &&
        NT_SUCCESS(RtlStringCchCopyW(Q2qPortJournal, ARRAYSIZE(Q2qPortJournal), Q2qPortScratch2)))
        Q2qPortFlags |= Q2Q_PORT_JOURNAL_FROM_REGISTRY;
    if (q2q_port_read_sz(Q2Q_PORT_PARAMS_KEY, L"PayloadFolder", Q2qPortScratch, ARRAYSIZE(Q2qPortScratch)) &&
        (q2q_port_prefix(Q2qPortScratch, L"\\??\\") || q2q_port_prefix(Q2qPortScratch, L"\\SystemRoot\\")) &&
        q2q_port_plain(Q2qPortScratch) &&
        NT_SUCCESS(RtlStringCchPrintfW(Q2qPortScratch2, ARRAYSIZE(Q2qPortApproval), L"%ws\\approval.bin", Q2qPortScratch))) {
        /* both names must fit before either default is replaced */
        static WCHAR firmware[260];
        if (NT_SUCCESS(RtlStringCchPrintfW(firmware, ARRAYSIZE(firmware), L"%ws\\a660_zap.elf", Q2qPortScratch))) {
            RtlCopyMemory(Q2qPortFirmware, firmware, sizeof(firmware));
            RtlCopyMemory(Q2qPortApproval, Q2qPortScratch2, sizeof(Q2qPortApproval));
            Q2qPortFlags |= Q2Q_PORT_PAYLOAD_FROM_REGISTRY;
        }
    }
    if (q2q_port_read_sz(Q2Q_PORT_PARAMS_KEY, L"PilProviderPath", Q2qPortScratch, ARRAYSIZE(Q2qPortScratch)) &&
        (q2q_port_prefix(Q2qPortScratch, L"\\??\\") || q2q_port_prefix(Q2qPortScratch, L"\\SystemRoot\\")) &&
        q2q_port_plain(Q2qPortScratch) &&
        NT_SUCCESS(RtlStringCchCopyW(Q2qPortProvider, ARRAYSIZE(Q2qPortProvider), Q2qPortScratch)))
        Q2qPortFlags |= Q2Q_PORT_PROVIDER_FROM_REGISTRY;
}

static const WCHAR *q2q_port_journal(VOID) { q2q_port_load(); return Q2qPortJournal; }
static const WCHAR *q2q_port_provider(VOID) { q2q_port_load(); return Q2qPortProvider; }
static const WCHAR *q2q_port_firmware(VOID) { q2q_port_load(); return Q2qPortFirmware; }
static const WCHAR *q2q_port_approval(VOID) { q2q_port_load(); return Q2qPortApproval; }
static ULONG q2q_port_bytes(const WCHAR *text) { return (ULONG)((wcslen(text) + 1) * sizeof(WCHAR)); }

/* TRUE once: the build-time provider path does not exist and the qcpil service names another file. */
static BOOLEAN q2q_port_provider_retry(NTSTATUS open_status)
{
    if ((Q2qPortFlags & Q2Q_PORT_PROVIDER_FROM_REGISTRY) || Q2qPortProviderRetried) return FALSE;
    if (open_status != STATUS_OBJECT_NAME_NOT_FOUND && open_status != STATUS_OBJECT_PATH_NOT_FOUND) return FALSE;
    Q2qPortProviderRetried = TRUE;
    if (!q2q_port_read_sz(Q2Q_PORT_PIL_SERVICE_KEY, L"ImagePath", Q2qPortScratch, ARRAYSIZE(Q2qPortScratch))) return FALSE;
    if (!q2q_port_plain(Q2qPortScratch)) return FALSE;
    if (q2q_port_prefix(Q2qPortScratch, L"\\SystemRoot\\") || q2q_port_prefix(Q2qPortScratch, L"\\??\\")) {
        if (!NT_SUCCESS(RtlStringCchCopyW(Q2qPortScratch2, ARRAYSIZE(Q2qPortScratch2), Q2qPortScratch))) return FALSE;
    } else if (q2q_port_prefix(Q2qPortScratch, L"System32\\")) {
        if (!NT_SUCCESS(RtlStringCchPrintfW(Q2qPortScratch2, ARRAYSIZE(Q2qPortScratch2), L"\\SystemRoot\\%ws", Q2qPortScratch))) return FALSE;
    } else return FALSE;
    RtlCopyMemory(Q2qPortProvider, Q2qPortScratch2, sizeof(Q2qPortProvider));
    Q2qPortFlags |= Q2Q_PORT_PROVIDER_FROM_SERVICE;
    return TRUE;
}
