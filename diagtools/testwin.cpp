// Simple Win32 top-level window to show DWM rounded corners / shadow.
#include <windows.h>
static LRESULT CALLBACK WndProc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    switch (m) {
    case WM_PAINT: {
        PAINTSTRUCT ps; HDC dc = BeginPaint(h, &ps);
        RECT rc; GetClientRect(h, &rc);
        HBRUSH b = CreateSolidBrush(RGB(40, 80, 160)); FillRect(dc, &rc, b); DeleteObject(b);
        SetBkMode(dc, TRANSPARENT); SetTextColor(dc, RGB(255, 255, 255));
        HFONT f = CreateFontW(36, 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
        HGDIOBJ of = SelectObject(dc, f);
        RECT tr = rc; tr.top += 60;
        DrawTextW(dc, L"Adreno 660 DWM Test Window", -1, &tr, DT_CENTER | DT_SINGLELINE);
        SelectObject(dc, of); DeleteObject(f);
        EndPaint(h, &ps);
        return 0;
    }
    case WM_TIMER: DestroyWindow(h); return 0;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(h, m, w, l);
}
int WINAPI wWinMain(HINSTANCE hi, HINSTANCE hp, PWSTR cmd, int show)
{
    UNREFERENCED_PARAMETER(hp); UNREFERENCED_PARAMETER(cmd);
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    WNDCLASSW wc = {}; wc.lpfnWndProc = WndProc; wc.hInstance = hi; wc.lpszClassName = L"OdinGpuTestWin";
    wc.hCursor = LoadCursor(NULL, IDC_ARROW); wc.hbrBackground = NULL;
    RegisterClassW(&wc);
    int sw = GetSystemMetrics(SM_CXSCREEN), sh = GetSystemMetrics(SM_CYSCREEN);
    int w = 720, h = 480;
    HWND hw = CreateWindowExW(0, wc.lpszClassName, L"Odin GPU Test - Rounded Window", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                              (sw - w) / 2, (sh - h) / 2, w, h, NULL, NULL, hi, NULL);
    if (!hw) return 1;
    ShowWindow(hw, show); UpdateWindow(hw);
    SetTimer(hw, 1, 120000, NULL);
    MSG msg; while (GetMessageW(&msg, NULL, 0, 0) > 0) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    return 0;
}
