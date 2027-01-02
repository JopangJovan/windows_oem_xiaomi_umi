/* gflight: the press light of the under-display sensor (panel pixels 539,1906). Started by gfbio while a capture waits.
 * Invisible until the sensor is pressed; then a white disc at full brightness, put back on release. The disc takes the
 * touch itself, so nothing underneath is clicked. Command line: "<stop event name> <parent process id>". */
#include <windows.h>
#define CX 539
#define CY 1906
#define R  115
static HANDLE Stop, Parent, Press;
static int Lit; static ULONGLONG LitAt;
static HWND Kick; static int Ticks;    /* full screen, click-through, all but invisible: shown and hidden on the sign-in
                                         desktop, which after a wake is not drawn until something changes */
static int Released;                    /* finger reported up, light still held for the sensor */
#define MIN_LIT 1500
/* the panel's brightness: IOCTL_VIDEO_QUERY / SET_DISPLAY_BRIGHTNESS = {policy, AC percent, DC percent} */
static int Brightness(DWORD code, UCHAR *b)
{
    HANDLE h = CreateFileW(L"\\\\.\\LCD", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return 0;
    DWORD n; BOOL ok = code == 0x230498 ? DeviceIoControl(h, code, NULL, 0, b, 3, &n, NULL) : DeviceIoControl(h, code, b, 3, NULL, 0, &n, NULL);
    CloseHandle(h);
    return ok;
}
static void Note(const char *what, int v)
{
    if (GetFileAttributesW(L"C:\\umi-haptics\\fp\\debug") == INVALID_FILE_ATTRIBUTES) return; /* logs only when this file exists */
    HANDLE h = CreateFileW(L"C:\\umi-haptics\\fp\\gflight.log", FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_ALWAYS, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return;
    SYSTEMTIME t; GetLocalTime(&t); char s[100]; DWORD k;
    int n = wsprintfA(s, "%02u:%02u:%02u.%03u %u %s %d\r\n", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds, GetCurrentProcessId(), what, v);
    WriteFile(h, s, n, &k, NULL); CloseHandle(h);
}
/* The brightness from before lives in a file too: a helper that is killed while lit leaves it for the next one. An
 * existing file is never overwritten, so the full brightness is not taken for the user's own. */
#define SAVED L"C:\\umi-haptics\\fp\\gflight.bright"
static void SaveBrightness(void)
{
    UCHAR b[3]; DWORD k;
    if (GetFileAttributesW(SAVED) != INVALID_FILE_ATTRIBUTES || !Brightness(0x230498, b)) return;
    HANDLE h = CreateFileW(SAVED, GENERIC_WRITE, 0, NULL, CREATE_NEW, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return;
    WriteFile(h, b, 3, &k, NULL); CloseHandle(h);
}
static void RestoreBrightness(void)
{
    UCHAR b[3] = {0}; DWORD k = 0;
    HANDLE h = CreateFileW(SAVED, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return;
    ReadFile(h, b, 3, &k, NULL); CloseHandle(h);
    if (k == 3 && (b[1] || b[2])) { UCHAR set[3] = {3, b[1], b[2]}; if (!Brightness(0x23049C, set)) return; }
    DeleteFileW(SAVED);
}
static void Light(HWND w, int on)
{
    if (on == Lit) return;
    Note("light", on);
    Lit = on;
    if (Press) { if (on) SetEvent(Press); else ResetEvent(Press); } /* the adapter captures only while lit */
    SetLayeredWindowAttributes(w, 0, on ? 255 : 1, LWA_ALPHA);     /* 1 = not visible, but still takes touches */
    if (on) {
        UCHAR full[3] = {3, 100, 100};
        LitAt = GetTickCount64();
        SaveBrightness();
        Brightness(0x23049C, full);
    } else RestoreBrightness();
}
static LRESULT CALLBACK Proc(HWND w, UINT m, WPARAM a, LPARAM b)
{
    switch (m) {
    case WM_POINTERDOWN: Note("press", 1); Released = 0; Light(w, 1); LitAt = GetTickCount64(); return 0;
    case 0xFFFF: Light(w, 1); return 0;
    case WM_POINTERUP: case WM_POINTERCAPTURECHANGED:
        Note("up", (int)(GetTickCount64() - LitAt));
        if (GetTickCount64() - LitAt >= MIN_LIT) Light(w, 0); else Released = 1;
        return 0;
    case WM_POINTERUPDATE: return 0;
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    case WM_POINTERACTIVATE: return PA_NOACTIVATE;
    case 0x02CC /* WM_TABLET_QUERYSYSTEMGESTURESTATUS */: return 0x00000001 | 0x00000008 | 0x00000010 | 0x00010000;
    case WM_TIMER: {
        if (Kick && ++Ticks % 8 == 0) ShowWindow(Kick, IsWindowVisible(Kick) ? SW_HIDE : SW_SHOWNOACTIVATE);
        if (Lit && GetTickCount64() - LitAt > 15000) Light(w, 0);
        if (Released && GetTickCount64() - LitAt >= MIN_LIT) { Released = 0; Light(w, 0); }
        WCHAR now[64] = {0}, mine[64] = {0}; DWORD n;
        HDESK in = OpenInputDesktop(0, FALSE, GENERIC_ALL), cur = GetThreadDesktop(GetCurrentThreadId());
        if (in) { GetUserObjectInformationW(in, UOI_NAME, now, sizeof now, &n); CloseDesktop(in); }
        GetUserObjectInformationW(cur, UOI_NAME, mine, sizeof mine, &n);
        if (WaitForSingleObject(Stop, 0) == WAIT_OBJECT_0 || (Parent && WaitForSingleObject(Parent, 0) == WAIT_OBJECT_0) || (now[0] && lstrcmpW(now, mine))) {
            Light(w, 0); PostQuitMessage(0);
        } else SetWindowPos(w, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        return 0; }
    }
    return DefWindowProcW(w, m, a, b);
}
static DWORD WINAPI Show(LPVOID p)
{
    UNREFERENCED_PARAMETER(p);
    HDESK in = OpenInputDesktop(0, FALSE, GENERIC_ALL);
    if (!in || !SetThreadDesktop(in)) { Sleep(300); return 0; }
    WNDCLASSW c = {0}; c.lpfnWndProc = Proc; c.hInstance = GetModuleHandleW(NULL); c.hbrBackground = GetStockObject(WHITE_BRUSH); c.lpszClassName = L"gflight";
    RegisterClassW(&c);
    HWND w = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_LAYERED, L"gflight", L"", WS_POPUP,
                             CX - R, CY - R, 2 * R, 2 * R, NULL, NULL, c.hInstance, NULL);
    if (!w) { Sleep(300); return 0; }
    SetWindowRgn(w, CreateEllipticRgn(0, 0, 2 * R, 2 * R), FALSE);
    SetLayeredWindowAttributes(w, 0, 1, LWA_ALPHA);
    { BOOL off = FALSE; for (int f = 1; f <= 11; f++) SetWindowFeedbackSetting(w, (FEEDBACK_TYPE)f, 0, sizeof off, &off); }
    ShowWindow(w, SW_SHOWNOACTIVATE); UpdateWindow(w);
    { WCHAR d[64] = {0}; DWORD n; GetUserObjectInformationW(in, UOI_NAME, d, sizeof d, &n); Note(d[0] == L'W' ? "shown on Winlogon" : "shown on Default", 1); }
    {
        WCHAR d[64] = {0}; DWORD n; GetUserObjectInformationW(in, UOI_NAME, d, sizeof d, &n);
        if (d[0] == L'W') {
            WNDCLASSW k = {0}; k.lpfnWndProc = DefWindowProcW; k.hInstance = c.hInstance; k.hbrBackground = GetStockObject(BLACK_BRUSH);
            k.lpszClassName = L"gfkick"; RegisterClassW(&k);
            Kick = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_LAYERED | WS_EX_TRANSPARENT, L"gfkick", L"", WS_POPUP,
                                   0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN), NULL, NULL, c.hInstance, NULL);
            if (Kick) SetLayeredWindowAttributes(Kick, 0, 1, LWA_ALPHA);
        }
    }
    SetTimer(w, 1, 100, NULL);
    MSG m; while (GetMessageW(&m, NULL, 0, 0) > 0) { TranslateMessage(&m); DispatchMessageW(&m); }
    Light(w, 0);
    if (Kick) { DestroyWindow(Kick); Kick = NULL; UnregisterClassW(L"gfkick", c.hInstance); }
    DestroyWindow(w); UnregisterClassW(L"gflight", c.hInstance);
    return 0;
}
void Entry(void)
{
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    WCHAR *s = GetCommandLineW();
    if (*s == L'"') { s++; while (*s && *s != L'"') s++; if (*s) s++; } else while (*s && *s != L' ') s++;
    while (*s == L' ') s++;
    WCHAR name[64]; int n = 0; while (*s && *s != L' ' && n < 63) name[n++] = *s++; name[n] = 0;
    while (*s == L' ') s++;
    DWORD pid = 0; while (*s >= L'0' && *s <= L'9') pid = pid * 10 + (*s++ - L'0');
    Stop = OpenEventW(SYNCHRONIZE, FALSE, name);
    if (!Stop) ExitProcess(1);
    WCHAR press[80]; wsprintfW(press, L"%s-press", name);
    Press = OpenEventW(EVENT_MODIFY_STATE, FALSE, press);
    Parent = pid ? OpenProcess(SYNCHRONIZE, FALSE, pid) : NULL;
    RestoreBrightness();
    while (WaitForSingleObject(Stop, 0) != WAIT_OBJECT_0 && !(Parent && WaitForSingleObject(Parent, 0) == WAIT_OBJECT_0)) {
        HANDLE t = CreateThread(NULL, 0, Show, NULL, 0, NULL); if (!t) break; WaitForSingleObject(t, INFINITE); CloseHandle(t);
    }
    ExitProcess(0);
}
