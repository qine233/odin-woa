// Minimal DPI-aware GDI screen capture to a 32-bit top-down BMP (no PowerShell).
#include <windows.h>
#include <stdio.h>
int wmain(int argc, wchar_t **argv)
{
    if (argc < 2) { fwprintf(stderr, L"usage: gdi.exe out.bmp\n"); return 2; }
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    int w = GetSystemMetrics(SM_CXSCREEN), h = GetSystemMetrics(SM_CYSCREEN);
    HDC sdc = GetDC(NULL);
    HDC mdc = CreateCompatibleDC(sdc);
    BITMAPINFO bi = {};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = w; bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32; bi.bmiHeader.biCompression = BI_RGB;
    void *bits = NULL;
    HBITMAP bmp = CreateDIBSection(sdc, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
    HGDIOBJ old = SelectObject(mdc, bmp);
    BOOL ok = BitBlt(mdc, 0, 0, w, h, sdc, 0, 0, SRCCOPY | CAPTUREBLT);
    GdiFlush();
    int rc = 1;
    if (ok && bits) {
        HANDLE f = CreateFileW(argv[1], GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (f != INVALID_HANDLE_VALUE) {
            BITMAPFILEHEADER fh = {}; DWORD sz = (DWORD)w * (DWORD)h * 4;
            fh.bfType = 0x4D42; fh.bfOffBits = sizeof(fh) + sizeof(BITMAPINFOHEADER);
            fh.bfSize = fh.bfOffBits + sz;
            DWORD wr = 0;
            WriteFile(f, &fh, sizeof(fh), &wr, NULL);
            WriteFile(f, &bi.bmiHeader, sizeof(BITMAPINFOHEADER), &wr, NULL);
            WriteFile(f, bits, sz, &wr, NULL);
            CloseHandle(f);
            rc = 0;
        }
    }
    SelectObject(mdc, old); DeleteObject(bmp); DeleteDC(mdc); ReleaseDC(NULL, sdc);
    printf("gdi %dx%d ok=%d rc=%d\n", w, h, ok, rc);
    return rc;
}
