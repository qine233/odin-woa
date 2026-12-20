#include <windows.h>
#include <stdio.h>
#include <string.h>

int main() {
    setvbuf(stdout, NULL, _IONBF, 0);
    HANDLE h = CreateFileA("\\\\.\\QCOM_PEPDriver", GENERIC_READ | GENERIC_WRITE,
                           FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        printf("open fail err=%lu\n", (unsigned long)GetLastError());
        return 1;
    }
    static char buf[65536];
    DWORD ret = 0;
    ZeroMemory(buf, sizeof(buf));
    BOOL ok = DeviceIoControl(h, 0x80002000u, NULL, 0, buf, sizeof(buf) - 1, &ret, NULL);
    printf("peplog ioctl ok=%d err=%lu ret=%lu\n", ok ? 1 : 0, (unsigned long)GetLastError(), (unsigned long)ret);
    if (ret > 0 && ret < sizeof(buf)) {
        buf[ret] = 0;
        fwrite(buf, 1, ret, stdout);
        printf("\n");
    }
    CloseHandle(h);
    return 0;
}
