/* gfbio: Windows Biometric Framework adapters (sensor, engine, storage) for the Goodix reader of the Mi 10.
 * Matching is done by the trusted app through the gfmatch driver; the engine only maps the finger id to a Windows account. */
#include <windows.h>
#include <sddl.h>
#include <winbio_types.h>
#include <winbio_err.h>
#include <winbio_adapter.h>

#define IOCTL_GF_OPEN    CTL_CODE(FILE_DEVICE_UNKNOWN, 0x800, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_GF_ATTEMPT CTL_CODE(FILE_DEVICE_UNKNOWN, 0x801, METHOD_BUFFERED, FILE_ANY_ACCESS)
typedef struct { ULONG Status, Matched, FingerId, Quality, Flags, Reserved[3]; } GF_RESULT;

/* {4f7f7c52-2d40-4f0e-9a0c-6b0c1f3b7a01} etc.: adapter ids */
static const GUID SensorId  = {0x4f7f7c52, 0x2d40, 0x4f0e, {0x9a, 0x0c, 0x6b, 0x0c, 0x1f, 0x3b, 0x7a, 0x01}};
static const GUID EngineId  = {0x4f7f7c52, 0x2d40, 0x4f0e, {0x9a, 0x0c, 0x6b, 0x0c, 0x1f, 0x3b, 0x7a, 0x02}};
static const GUID StorageId = {0x4f7f7c52, 0x2d40, 0x4f0e, {0x9a, 0x0c, 0x6b, 0x0c, 0x1f, 0x3b, 0x7a, 0x03}};

#define MAP_FILE L"C:\\umi-haptics\\fp\\hello-map.txt"   /* lines: 0x<fingerid> <SID string> */


static void Log(const char *m);
static void LogF(const char *f, ULONG a, ULONG b) { char s[160]; SYSTEMTIME t; GetLocalTime(&t); int n = wsprintfA(s, "%02u:%02u:%02u ", t.wHour, t.wMinute, t.wSecond); wsprintfA(s + n, f, a, b); Log(s); }
static void Log(const char *m)
{
    if (GetFileAttributesW(L"C:\\umi-haptics\\fp\\debug") == INVALID_FILE_ATTRIBUTES) return; /* logs only when this file exists */
    HANDLE f = CreateFileW(L"C:\\umi-haptics\\fp\\gfbio.log", FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_ALWAYS, 0, NULL);
    if (f != INVALID_HANDLE_VALUE) { DWORD n; WriteFile(f, m, lstrlenA(m), &n, NULL); WriteFile(f, "\r\n", 2, &n, NULL); CloseHandle(f); }
}
/* ---------------- shared state ---------------- */
typedef struct {
    HANDLE Thread; OVERLAPPED Ov; volatile LONG Cancel; volatile LONG Done;
    GF_RESULT Res; HRESULT Hr; ULONG FingerId;
} SENSOR_CTX;
static ULONG LastFinger;            /* finger id of the latest capture, consumed by the engine */

/* The sensor reads by the screen's own light: put a white disc over it (gflight.exe in the signed-in session). */
static HANDLE LightProc, LightStop, Press; /* Press: set by the helper while the disc is lit */
/* asked to stop, so that it puts the brightness back; killed only if it does not answer */
static void LightOff(void)
{
    if (LightStop) SetEvent(LightStop);
    if (LightProc) { if (WaitForSingleObject(LightProc, 1500) != WAIT_OBJECT_0) TerminateProcess(LightProc, 0); CloseHandle(LightProc); LightProc = NULL; }
    if (LightStop) { CloseHandle(LightStop); LightStop = NULL; }
    if (Press) { CloseHandle(Press); Press = NULL; }
}
static void LightOn(void)
{
    LightOff();
    static LONG count; WCHAR name[64];
    wsprintfW(name, L"Global\\gflight-%u-%u", GetCurrentProcessId(), InterlockedIncrement(&count));
    LightStop = CreateEventW(NULL, TRUE, FALSE, name);
    if (!LightStop) return;
    WCHAR press[80]; wsprintfW(press, L"%s-press", name);
    Press = CreateEventW(NULL, TRUE, FALSE, press);
    DWORD sid = WTSGetActiveConsoleSessionId();
    HANDLE mine = NULL, tok = NULL;
    if (sid == 0xFFFFFFFF || !OpenProcessToken(GetCurrentProcess(), TOKEN_ALL_ACCESS, &mine)) return;
    if (DuplicateTokenEx(mine, MAXIMUM_ALLOWED, NULL, SecurityImpersonation, TokenPrimary, &tok) && SetTokenInformation(tok, TokenSessionId, &sid, sizeof sid)) {
        STARTUPINFOW si = {0}; PROCESS_INFORMATION pi = {0}; si.cb = sizeof si; si.lpDesktop = L"winsta0\\default";
        WCHAR cmd[200]; wsprintfW(cmd, L"C:\\Windows\\System32\\WinBioPlugIns\\gflight.exe %s %u", name, GetCurrentProcessId());
        if (CreateProcessAsUserW(tok, NULL, cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) { LightProc = pi.hProcess; CloseHandle(pi.hThread); }
        else LogF("light: start failed %u", GetLastError(), 0);
    } else LogF("light: no token %u", GetLastError(), 0);
    if (tok) CloseHandle(tok);
    CloseHandle(mine);
}

/* ---------------- sensor ---------------- */
static DWORD WINAPI CaptureThread(LPVOID p)
{
    PWINBIO_PIPELINE pl = p; SENSOR_CTX *c = (SENSOR_CTX *)pl->SensorContext;
    DWORD r; HRESULT hr = WINBIO_E_CAPTURE_ABORTED; ULONG id = 0;
    int seen = 0;
    while (!c->Cancel) {
        /* Capturing without a pause keeps a processor core busy for as long as the sign-in screen waits (that drained
         * the battery), and reads nothing while the disc is dark: wait for the press. Without the helper, try slowly. */
        if (Press && LightProc && WaitForSingleObject(LightProc, 0) == WAIT_TIMEOUT) {
            if (WaitForSingleObject(Press, 100) != WAIT_OBJECT_0) { seen = 0; continue; }
        } else Sleep(500);
        GF_RESULT res; OVERLAPPED ov = {0}; ov.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
        BOOL ok = DeviceIoControl(pl->SensorHandle, IOCTL_GF_ATTEMPT, NULL, 0, &res, sizeof res, &r, &ov);
        if (!ok && GetLastError() == ERROR_IO_PENDING) ok = GetOverlappedResult(pl->SensorHandle, &ov, &r, TRUE);
        CloseHandle(ov.hEvent);
        if (!ok) { hr = HRESULT_FROM_WIN32(GetLastError()); break; }
        if (res.Status || res.Quality >= 30) LogF("attempt status %u quality %u", res.Status, res.Quality);
        if (res.Status == 0 && res.Matched) { id = res.FingerId; hr = S_OK; break; }
        if (res.Status == 0 && res.Quality >= 45) { if (++seen >= 4) { hr = WINBIO_E_NO_MATCH; break; } } else seen = 0;
        if (res.Status) Sleep(200);
    }
    LightOff(); c->FingerId = id; c->Hr = hr; LogF("capture done: hr %x finger %x", (ULONG)hr, id);
    c->Ov.Internal = 0; c->Ov.InternalHigh = sizeof(ULONG);
    InterlockedExchange(&c->Done, 1);
    SetEvent(c->Ov.hEvent);
    return 0;
}
static HRESULT WINAPI SAttach(PWINBIO_PIPELINE p)
{
    Log("SensorAttach");
    SENSOR_CTX *c = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *c);
    if (!c) return E_OUTOFMEMORY;
    c->Ov.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    p->SensorContext = (PWINIBIO_SENSOR_CONTEXT)c;
    DWORD r; DeviceIoControl(p->SensorHandle, IOCTL_GF_OPEN, NULL, 0, NULL, 0, &r, NULL);
    return S_OK;
}
static HRESULT WINAPI SDetach(PWINBIO_PIPELINE p)
{
    SENSOR_CTX *c = (SENSOR_CTX *)p->SensorContext;
    if (c) { CloseHandle(c->Ov.hEvent); HeapFree(GetProcessHeap(), 0, c); p->SensorContext = NULL; }
    return S_OK;
}
static HRESULT WINAPI SClear(PWINBIO_PIPELINE p) { UNREFERENCED_PARAMETER(p); return S_OK; }
static HRESULT WINAPI SQueryStatus(PWINBIO_PIPELINE p, PWINBIO_SENSOR_STATUS s) { UNREFERENCED_PARAMETER(p); *s = WINBIO_SENSOR_READY; return S_OK; }
static HRESULT WINAPI SReset(PWINBIO_PIPELINE p) { UNREFERENCED_PARAMETER(p); return S_OK; }
static HRESULT WINAPI SSetMode(PWINBIO_PIPELINE p, WINBIO_SENSOR_MODE m) { UNREFERENCED_PARAMETER(p); UNREFERENCED_PARAMETER(m); return S_OK; }
static HRESULT WINAPI SSetInd(PWINBIO_PIPELINE p, WINBIO_INDICATOR_STATUS s) { UNREFERENCED_PARAMETER(p); UNREFERENCED_PARAMETER(s); return S_OK; }
static HRESULT WINAPI SGetInd(PWINBIO_PIPELINE p, PWINBIO_INDICATOR_STATUS s) { UNREFERENCED_PARAMETER(p); *s = WINBIO_INDICATOR_OFF; return S_OK; }
static HRESULT WINAPI SStart(PWINBIO_PIPELINE p, WINBIO_BIR_PURPOSE purpose, LPOVERLAPPED *ov)
{
    LogF("StartCapture purpose %u", purpose, 0);
    SENSOR_CTX *c = (SENSOR_CTX *)p->SensorContext;
    if (c->Thread) { WaitForSingleObject(c->Thread, INFINITE); CloseHandle(c->Thread); c->Thread = NULL; }
    c->Cancel = 0; c->Done = 0; c->Hr = E_PENDING; c->FingerId = 0; ResetEvent(c->Ov.hEvent);
    LightOn();
    c->Thread = CreateThread(NULL, 0, CaptureThread, p, 0, NULL);
    if (!c->Thread) return HRESULT_FROM_WIN32(GetLastError());
    *ov = &c->Ov;
    return S_OK;
}
static HRESULT WINAPI SFinish(PWINBIO_PIPELINE p, PWINBIO_REJECT_DETAIL reject)
{
    SENSOR_CTX *c = (SENSOR_CTX *)p->SensorContext;
    *reject = 0;
    if (c->Thread) { WaitForSingleObject(c->Thread, INFINITE); CloseHandle(c->Thread); c->Thread = NULL; }
    if (c->Hr == S_OK) { LastFinger = c->FingerId; return S_OK; }
    LastFinger = 0;
    if (c->Hr == WINBIO_E_NO_MATCH) { *reject = WINBIO_FP_POOR_QUALITY; return WINBIO_E_BAD_CAPTURE; }
    return c->Hr;
}
/* The sample handed on is a small BIR holding the finger id; the engine reads it back. */
static HRESULT WINAPI SExport(PWINBIO_PIPELINE p, PWINBIO_BIR *buf, PSIZE_T size)
{
    UNREFERENCED_PARAMETER(p);
    SIZE_T total = sizeof(WINBIO_BIR) + sizeof(ULONG);
    PWINBIO_BIR b = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, total);
    if (!b) return E_OUTOFMEMORY;
    b->StandardDataBlock.Offset = sizeof(WINBIO_BIR); b->StandardDataBlock.Size = sizeof(ULONG);
    *(ULONG *)((PUCHAR)b + sizeof(WINBIO_BIR)) = LastFinger;
    *buf = b; *size = total;
    return S_OK;
}
static HRESULT WINAPI SCancel(PWINBIO_PIPELINE p) { SENSOR_CTX *c = (SENSOR_CTX *)p->SensorContext; if (c) { c->Cancel = 1; } return S_OK; }
static HRESULT WINAPI SPush(PWINBIO_PIPELINE p, WINBIO_BIR_PURPOSE pu, WINBIO_BIR_DATA_FLAGS f, PWINBIO_REJECT_DETAIL r)
{
    UNREFERENCED_PARAMETER(pu); UNREFERENCED_PARAMETER(f); *r = 0;
    PWINBIO_BIR b; SIZE_T n;
    HRESULT hr = SExport(p, &b, &n);
    if (FAILED(hr)) return hr;
    hr = p->EngineInterface->AcceptSampleData(p, b, n, pu, r);
    HeapFree(GetProcessHeap(), 0, b);
    return hr;
}
static HRESULT WINAPI SControl(PWINBIO_PIPELINE p, ULONG cc, PUCHAR sb, SIZE_T ss, PUCHAR rb, SIZE_T rs, PSIZE_T rd, PULONG op)
{ UNREFERENCED_PARAMETER(p); UNREFERENCED_PARAMETER(cc); UNREFERENCED_PARAMETER(sb); UNREFERENCED_PARAMETER(ss); UNREFERENCED_PARAMETER(rb); UNREFERENCED_PARAMETER(rs); *rd = 0; *op = 0; return WINBIO_E_INVALID_CONTROL_CODE; }
static HRESULT WINAPI SPower(PWINBIO_PIPELINE p, ULONG e) { UNREFERENCED_PARAMETER(p); UNREFERENCED_PARAMETER(e); return S_OK; }
static HRESULT WINAPI SPipe(PWINBIO_PIPELINE p) { UNREFERENCED_PARAMETER(p); return S_OK; }
static HRESULT WINAPI SExtInfo(PWINBIO_PIPELINE p, PWINBIO_EXTENDED_SENSOR_INFO i, SIZE_T n)
{ UNREFERENCED_PARAMETER(p); if (n < sizeof *i) return E_INVALIDARG; ZeroMemory(i, n); i->GenericSensorCapabilities = WINBIO_CAPABILITY_SENSOR; i->Factor = WINBIO_TYPE_FINGERPRINT; Log("sensor QueryExtendedInfo"); return S_OK; }

static HRESULT WINAPI Stub0(void) { LogF("unimplemented slot %u of table %u", 0, 0); return E_NOTIMPL; }
static HRESULT WINAPI Stub1(void) { LogF("unimplemented slot %u of table %u", 1, 0); return E_NOTIMPL; }
static HRESULT WINAPI Stub2(void) { LogF("unimplemented slot %u of table %u", 2, 0); return E_NOTIMPL; }
static HRESULT WINAPI Stub3(void) { LogF("unimplemented slot %u of table %u", 3, 0); return E_NOTIMPL; }
static HRESULT WINAPI Stub4(void) { LogF("unimplemented slot %u of table %u", 4, 0); return E_NOTIMPL; }
static HRESULT WINAPI Stub5(void) { LogF("unimplemented slot %u of table %u", 5, 0); return E_NOTIMPL; }
static HRESULT WINAPI Stub6(void) { LogF("unimplemented slot %u of table %u", 6, 0); return E_NOTIMPL; }
static HRESULT WINAPI Stub7(void) { LogF("unimplemented slot %u of table %u", 7, 0); return E_NOTIMPL; }
static HRESULT WINAPI Stub8(void) { LogF("unimplemented slot %u of table %u", 8, 0); return E_NOTIMPL; }
static HRESULT WINAPI Stub9(void) { LogF("unimplemented slot %u of table %u", 9, 0); return E_NOTIMPL; }
static HRESULT WINAPI Stub10(void) { LogF("unimplemented slot %u of table %u", 10, 0); return E_NOTIMPL; }
static HRESULT WINAPI Stub11(void) { LogF("unimplemented slot %u of table %u", 11, 0); return E_NOTIMPL; }
static HRESULT WINAPI Stub12(void) { LogF("unimplemented slot %u of table %u", 12, 0); return E_NOTIMPL; }
static HRESULT WINAPI Stub13(void) { LogF("unimplemented slot %u of table %u", 13, 0); return E_NOTIMPL; }
static HRESULT WINAPI Stub14(void) { LogF("unimplemented slot %u of table %u", 14, 0); return E_NOTIMPL; }
static HRESULT WINAPI Stub15(void) { LogF("unimplemented slot %u of table %u", 15, 0); return E_NOTIMPL; }
static HRESULT WINAPI Stub16(void) { LogF("unimplemented slot %u of table %u", 16, 0); return E_NOTIMPL; }
static HRESULT WINAPI Stub17(void) { LogF("unimplemented slot %u of table %u", 17, 0); return E_NOTIMPL; }
static HRESULT WINAPI Stub18(void) { LogF("unimplemented slot %u of table %u", 18, 0); return E_NOTIMPL; }
static HRESULT WINAPI Stub19(void) { LogF("unimplemented slot %u of table %u", 19, 0); return E_NOTIMPL; }
static HRESULT WINAPI Stub20(void) { LogF("unimplemented slot %u of table %u", 20, 0); return E_NOTIMPL; }
static HRESULT WINAPI Stub21(void) { LogF("unimplemented slot %u of table %u", 21, 0); return E_NOTIMPL; }
static HRESULT WINAPI Stub22(void) { LogF("unimplemented slot %u of table %u", 22, 0); return E_NOTIMPL; }
static HRESULT WINAPI Stub23(void) { LogF("unimplemented slot %u of table %u", 23, 0); return E_NOTIMPL; }
static HRESULT WINAPI Stub24(void) { LogF("unimplemented slot %u of table %u", 24, 0); return E_NOTIMPL; }
static HRESULT WINAPI Stub25(void) { LogF("unimplemented slot %u of table %u", 25, 0); return E_NOTIMPL; }
static HRESULT WINAPI Stub26(void) { LogF("unimplemented slot %u of table %u", 26, 0); return E_NOTIMPL; }
static HRESULT WINAPI Stub27(void) { LogF("unimplemented slot %u of table %u", 27, 0); return E_NOTIMPL; }
static HRESULT WINAPI Stub28(void) { LogF("unimplemented slot %u of table %u", 28, 0); return E_NOTIMPL; }
static HRESULT WINAPI Stub29(void) { LogF("unimplemented slot %u of table %u", 29, 0); return E_NOTIMPL; }
static HRESULT WINAPI Stub30(void) { LogF("unimplemented slot %u of table %u", 30, 0); return E_NOTIMPL; }
static HRESULT WINAPI Stub31(void) { LogF("unimplemented slot %u of table %u", 31, 0); return E_NOTIMPL; }
static HRESULT WINAPI Stub32(void) { LogF("unimplemented slot %u of table %u", 32, 0); return E_NOTIMPL; }
static HRESULT WINAPI Stub33(void) { LogF("unimplemented slot %u of table %u", 33, 0); return E_NOTIMPL; }
static HRESULT WINAPI Stub34(void) { LogF("unimplemented slot %u of table %u", 34, 0); return E_NOTIMPL; }
static HRESULT WINAPI Stub35(void) { LogF("unimplemented slot %u of table %u", 35, 0); return E_NOTIMPL; }
static HRESULT WINAPI Stub36(void) { LogF("unimplemented slot %u of table %u", 36, 0); return E_NOTIMPL; }
static HRESULT WINAPI Stub37(void) { LogF("unimplemented slot %u of table %u", 37, 0); return E_NOTIMPL; }
static HRESULT WINAPI Stub38(void) { LogF("unimplemented slot %u of table %u", 38, 0); return E_NOTIMPL; }
static HRESULT WINAPI Stub39(void) { LogF("unimplemented slot %u of table %u", 39, 0); return E_NOTIMPL; }
static HRESULT WINAPI Stub40(void) { LogF("unimplemented slot %u of table %u", 40, 0); return E_NOTIMPL; }
static HRESULT WINAPI Stub41(void) { LogF("unimplemented slot %u of table %u", 41, 0); return E_NOTIMPL; }
static HRESULT WINAPI Stub42(void) { LogF("unimplemented slot %u of table %u", 42, 0); return E_NOTIMPL; }
static HRESULT WINAPI Stub43(void) { LogF("unimplemented slot %u of table %u", 43, 0); return E_NOTIMPL; }
static HRESULT WINAPI Stub44(void) { LogF("unimplemented slot %u of table %u", 44, 0); return E_NOTIMPL; }
static HRESULT WINAPI Stub45(void) { LogF("unimplemented slot %u of table %u", 45, 0); return E_NOTIMPL; }
static HRESULT WINAPI Stub46(void) { LogF("unimplemented slot %u of table %u", 46, 0); return E_NOTIMPL; }
static HRESULT WINAPI Stub47(void) { LogF("unimplemented slot %u of table %u", 47, 0); return E_NOTIMPL; }
static void *Stubs[48] = {(void *)Stub0,(void *)Stub1,(void *)Stub2,(void *)Stub3,(void *)Stub4,(void *)Stub5,(void *)Stub6,(void *)Stub7,(void *)Stub8,(void *)Stub9,(void *)Stub10,(void *)Stub11,(void *)Stub12,(void *)Stub13,(void *)Stub14,(void *)Stub15,(void *)Stub16,(void *)Stub17,(void *)Stub18,(void *)Stub19,(void *)Stub20,(void *)Stub21,(void *)Stub22,(void *)Stub23,(void *)Stub24,(void *)Stub25,(void *)Stub26,(void *)Stub27,(void *)Stub28,(void *)Stub29,(void *)Stub30,(void *)Stub31,(void *)Stub32,(void *)Stub33,(void *)Stub34,(void *)Stub35,(void *)Stub36,(void *)Stub37,(void *)Stub38,(void *)Stub39,(void *)Stub40,(void *)Stub41,(void *)Stub42,(void *)Stub43,(void *)Stub44,(void *)Stub45,(void *)Stub46,(void *)Stub47};

static WINBIO_SENSOR_INTERFACE SensorIf = {
    WINBIO_SENSOR_INTERFACE_VERSION_3, WINBIO_ADAPTER_TYPE_SENSOR, sizeof(WINBIO_SENSOR_INTERFACE), {0},
};
HRESULT WINAPI WbioQuerySensorInterface(PWINBIO_SENSOR_INTERFACE *out)
{
    Log("QuerySensorInterface");
    { void **v = (void **)&SensorIf.Attach; SIZE_T cnt = ((PUCHAR)&SensorIf + sizeof SensorIf - (PUCHAR)v) / sizeof(void *); for (SIZE_T k = 0; k < cnt; k++) v[k] = Stubs[k < 48 ? k : 47]; }
    SensorIf.AdapterId = SensorId;
    SensorIf.Attach = SAttach; SensorIf.Detach = SDetach; SensorIf.ClearContext = SClear;
    SensorIf.QueryStatus = SQueryStatus; SensorIf.Reset = SReset; SensorIf.SetMode = SSetMode;
    SensorIf.SetIndicatorStatus = SSetInd; SensorIf.GetIndicatorStatus = SGetInd;
    SensorIf.StartCapture = SStart; SensorIf.FinishCapture = SFinish; SensorIf.ExportSensorData = SExport;
    SensorIf.Cancel = SCancel; SensorIf.PushDataToEngine = SPush;
    SensorIf.ControlUnit = SControl; SensorIf.ControlUnitPrivileged = SControl;
    SensorIf.NotifyPowerChange = SPower;
    SensorIf.PipelineInit = SPipe; SensorIf.PipelineCleanup = SPipe; SensorIf.Activate = SPipe; SensorIf.Deactivate = SPipe;
    SensorIf.QueryExtendedInfo = SExtInfo;
    *out = &SensorIf;
    return S_OK;
}

/* ---------------- account mapping (shared by engine and storage) ---------------- */
#define MAXMAP 8
static struct { ULONG Finger; WINBIO_IDENTITY Id; UCHAR Sub; } Map[MAXMAP];
static int MapCount;
static int HexVal(const char *s, ULONG *v) { *v = 0; int n = 0; if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) s += 2; for (; (*s >= '0' && *s <= '9') || (*s >= 'a' && *s <= 'f') || (*s >= 'A' && *s <= 'F'); s++, n++) *v = *v * 16 + (*s <= '9' ? *s - '0' : (*s | 0x20) - 'a' + 10); return n; }
static void LoadMap(void)
{
    MapCount = 0;
    HANDLE f = CreateFileW(MAP_FILE, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return;
    char buf[2048]; DWORD n = 0; ReadFile(f, buf, sizeof buf - 1, &n, NULL); CloseHandle(f); buf[n] = 0;
    for (char *p = buf; *p && MapCount < MAXMAP;) {
        char *e = p; while (*e && *e != '\n') e++;
        char save = *e; *e = 0;
        char *sp = p; while (*sp && *sp != ' ') sp++;
        if (*sp) {
            *sp++ = 0; while (*sp == ' ') sp++;
            UCHAR sf = WINBIO_ANSI_381_POS_RH_INDEX_FINGER; { char *q = sp; while (*q && *q != ' ' && *q != '\r') q++; if (*q == ' ') { *q++ = 0; ULONG v = 0; for (; *q >= '0' && *q <= '9'; q++) v = v * 10 + (*q - '0'); if (v) sf = (UCHAR)v; } }
            char *te = sp + lstrlenA(sp); while (te > sp && (te[-1] == '\r' || te[-1] == ' ')) *--te = 0;
            ULONG fid; WCHAR w[200]; PSID sid = NULL;
            if (HexVal(p, &fid) && MultiByteToWideChar(CP_ACP, 0, sp, -1, w, 200) && ConvertStringSidToSidW(w, &sid)) {
                DWORD len = GetLengthSid(sid);
                if (len <= SECURITY_MAX_SID_SIZE) {
                    Map[MapCount].Finger = fid; Map[MapCount].Sub = sf; Map[MapCount].Id.Type = WINBIO_ID_TYPE_SID;
                    Map[MapCount].Id.Value.AccountSid.Size = len; CopyMemory(Map[MapCount].Id.Value.AccountSid.Data, sid, len);
                    MapCount++;
                }
                LocalFree(sid);
            }
        }
        *e = save; p = *e ? e + 1 : e;
    }
}

static void SaveMap(void)
{
    HANDLE f = CreateFileW(MAP_FILE, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return;
    for (int i = 0; i < MapCount; i++) {
        LPSTR sid = NULL; char line[300]; DWORD n;
        if (!ConvertSidToStringSidA((PSID)Map[i].Id.Value.AccountSid.Data, &sid)) continue;
        int len = wsprintfA(line, "0x%x %s %u\r\n", Map[i].Finger, sid, Map[i].Sub);
        WriteFile(f, line, len, &n, NULL); LocalFree(sid);
    }
    FlushFileBuffers(f); CloseHandle(f);
}
static int SameId(const WINBIO_IDENTITY *a, const WINBIO_IDENTITY *b)
{ return a->Type == WINBIO_ID_TYPE_SID && b->Type == WINBIO_ID_TYPE_SID && a->Value.AccountSid.Size == b->Value.AccountSid.Size && !memcmp(a->Value.AccountSid.Data, b->Value.AccountSid.Data, a->Value.AccountSid.Size); }

/* ---------------- engine ---------------- */
static ULONG EngFinger;
static HRESULT WINAPI Ok(void) { return S_OK; }
static HRESULT WINAPI NotImpl(void) { return E_NOTIMPL; }
static HRESULT WINAPI EAttach(PWINBIO_PIPELINE p) { Log("EngineAttach"); UNREFERENCED_PARAMETER(p); LoadMap(); return S_OK; }
static HRESULT WINAPI EPrefFormat(PWINBIO_PIPELINE p, PWINBIO_REGISTERED_FORMAT sf, PWINBIO_UUID vf)
{ UNREFERENCED_PARAMETER(p); sf->Owner = 0; sf->Type = 0; ZeroMemory(vf, sizeof *vf); vf->Data1 = 0x6a3f1b02; return S_OK; }
static HRESULT WINAPI EIndexSize(PWINBIO_PIPELINE p, PSIZE_T n) { UNREFERENCED_PARAMETER(p); *n = 1; return S_OK; }
static HRESULT WINAPI EHashAlg(PWINBIO_PIPELINE p, PSIZE_T n, PSIZE_T sz, PUCHAR *b) { UNREFERENCED_PARAMETER(p); *n = 0; *sz = 0; *b = NULL; return S_OK; }
static HRESULT WINAPI EHint(PWINBIO_PIPELINE p, PSIZE_T h) { UNREFERENCED_PARAMETER(p); *h = 1; return S_OK; }
static HRESULT WINAPI EAccept(PWINBIO_PIPELINE p, PWINBIO_BIR b, SIZE_T n, WINBIO_BIR_PURPOSE pu, PWINBIO_REJECT_DETAIL r)
{
    UNREFERENCED_PARAMETER(p); *r = 0;
    if (n < sizeof(WINBIO_BIR) + sizeof(ULONG)) return WINBIO_E_BAD_CAPTURE;
    EngFinger = *(ULONG *)((PUCHAR)b + b->StandardDataBlock.Offset); LogF("AcceptSample finger %x purpose %u", EngFinger, pu);
    return EngFinger ? S_OK : WINBIO_E_NO_MATCH;
}
static HRESULT WINAPI EIdentify(PWINBIO_PIPELINE p, PWINBIO_IDENTITY id, PWINBIO_BIOMETRIC_SUBTYPE sub, PUCHAR *payload, PSIZE_T psz)
{
    UNREFERENCED_PARAMETER(p);
    *payload = NULL; *psz = 0; *sub = 0;
    LoadMap();
    for (int i = 0; i < MapCount; i++) if (Map[i].Finger == EngFinger && EngFinger) { *id = Map[i].Id; *sub = Map[i].Sub; LogF("identify: known finger %x", EngFinger, 0); return S_OK; }
    LogF("identify: finger %x has no record (%u records)", EngFinger, MapCount);
    return WINBIO_E_UNKNOWN_ID;
}
/* Enrolment: the trusted app already holds the templates (registered on Android). Enrolling here means touching one
 * of those fingers a few times; Windows then records which account and finger position it belongs to. */
#define ENROL_TOUCHES 3
static ULONG EnrolFinger; static int EnrolCount;
static HRESULT WINAPI ECreateEnrol(PWINBIO_PIPELINE p) { UNREFERENCED_PARAMETER(p); EnrolFinger = 0; EnrolCount = 0; Log("CreateEnrollment"); return S_OK; }
static HRESULT WINAPI EUpdateEnrol(PWINBIO_PIPELINE p, PWINBIO_REJECT_DETAIL r)
{
    UNREFERENCED_PARAMETER(p); *r = 0;
    if (!EngFinger || (EnrolCount && EngFinger != EnrolFinger)) { LogF("UpdateEnrollment rejected finger %x", EngFinger, 0); *r = WINBIO_FP_POOR_QUALITY; return WINBIO_E_BAD_CAPTURE; }
    EnrolFinger = EngFinger; EnrolCount++; LogF("UpdateEnrollment touch %u finger %x", EnrolCount, EnrolFinger);
    return EnrolCount < ENROL_TOUCHES ? WINBIO_I_MORE_DATA : S_OK;
}
static HRESULT WINAPI EEnrolStatus(PWINBIO_PIPELINE p, PWINBIO_REJECT_DETAIL r) { UNREFERENCED_PARAMETER(p); *r = 0; return EnrolCount < ENROL_TOUCHES ? WINBIO_I_MORE_DATA : S_OK; }
static HRESULT WINAPI EDuplicate(PWINBIO_PIPELINE p, PWINBIO_IDENTITY id, PWINBIO_BIOMETRIC_SUBTYPE sub, PBOOLEAN dup)
{
    UNREFERENCED_PARAMETER(p); *dup = FALSE; LoadMap(); LogF("CheckForDuplicate %x", EnrolFinger, 0);
    for (int i = 0; i < MapCount; i++) if (Map[i].Finger == EnrolFinger) { *id = Map[i].Id; *sub = Map[i].Sub; *dup = TRUE; }
    return S_OK;
}
static HRESULT WINAPI ECommit(PWINBIO_PIPELINE p, PWINBIO_IDENTITY id, WINBIO_BIOMETRIC_SUBTYPE sub, PUCHAR payload, SIZE_T psz)
{
    Log("CommitEnrollment");
    if (EnrolCount < ENROL_TOUCHES) return WINBIO_E_INVALID_OPERATION;
    ULONG fid = EnrolFinger, index = 0;
    WINBIO_STORAGE_RECORD r; ZeroMemory(&r, sizeof r);
    r.Identity = id; r.SubFactor = sub; r.IndexVector = &index; r.IndexElementCount = 1;
    r.TemplateBlob = (PUCHAR)&fid; r.TemplateBlobSize = sizeof fid; r.PayloadBlob = payload; r.PayloadBlobSize = psz;
    EnrolFinger = 0; EnrolCount = 0;
    return p->StorageInterface->AddRecord(p, &r);
}
static HRESULT WINAPI EDiscard(PWINBIO_PIPELINE p) { UNREFERENCED_PARAMETER(p); EnrolFinger = 0; EnrolCount = 0; return S_OK; }
static HRESULT WINAPI EVerify(PWINBIO_PIPELINE p, PWINBIO_IDENTITY id, WINBIO_BIOMETRIC_SUBTYPE want, PBOOLEAN match, PUCHAR *payload, PSIZE_T psz, PWINBIO_REJECT_DETAIL r)
{
    UNREFERENCED_PARAMETER(p); *match = FALSE; *payload = NULL; *psz = 0; *r = 0; LoadMap();
    for (int i = 0; i < MapCount; i++)
        if (EngFinger && Map[i].Finger == EngFinger && SameId(&Map[i].Id, id) && (want == WINBIO_SUBTYPE_ANY || want == Map[i].Sub)) { *match = TRUE; return S_OK; }
    return WINBIO_E_NO_MATCH;
}
static HRESULT WINAPI EExtInfo(PWINBIO_PIPELINE p, PWINBIO_EXTENDED_ENGINE_INFO i, SIZE_T n)
{ UNREFERENCED_PARAMETER(p); if (n < sizeof *i) return E_INVALIDARG; ZeroMemory(i, n); i->GenericEngineCapabilities = WINBIO_CAPABILITY_MATCHING; i->Factor = WINBIO_TYPE_FINGERPRINT;
  i->Specific.Fingerprint.EnrollmentRequirements.GeneralSamples = ENROL_TOUCHES; Log("engine QueryExtendedInfo"); return S_OK; }
static HRESULT WINAPI EExtEnrol(PWINBIO_PIPELINE p, PWINBIO_EXTENDED_ENROLLMENT_STATUS e, SIZE_T n)
{
  UNREFERENCED_PARAMETER(p); if (n < sizeof *e) return E_INVALIDARG; ZeroMemory(e, n);
  e->TemplateStatus = EnrolCount < ENROL_TOUCHES ? WINBIO_I_MORE_DATA : S_OK; e->PercentComplete = (ULONG)EnrolCount * 100 / ENROL_TOUCHES;
  e->Factor = WINBIO_TYPE_FINGERPRINT; e->SubFactor = WINBIO_SUBTYPE_NO_INFORMATION;
  e->Specific.Fingerprint.GeneralSamples = (ULONG)(ENROL_TOUCHES - EnrolCount); LogF("QueryExtendedEnrollmentStatus %u percent", e->PercentComplete, 0); return S_OK; }
static WINBIO_ENGINE_INTERFACE EngineIf = { WINBIO_ENGINE_INTERFACE_VERSION_3, WINBIO_ADAPTER_TYPE_ENGINE, sizeof(WINBIO_ENGINE_INTERFACE), {0} };
HRESULT WINAPI WbioQueryEngineInterface(PWINBIO_ENGINE_INTERFACE *out)
{
    Log("QueryEngineInterface");
    void **v = (void **)&EngineIf.Attach; SIZE_T cnt = ((PUCHAR)&EngineIf + sizeof EngineIf - (PUCHAR)v) / sizeof(void *);
    for (SIZE_T k = 0; k < cnt; k++) v[k] = Stubs[k < 48 ? k : 47];
    EngineIf.AdapterId = EngineId;
    EngineIf.Attach = EAttach; EngineIf.Detach = (void *)Ok; EngineIf.ClearContext = (void *)Ok;
    EngineIf.QueryPreferredFormat = EPrefFormat; EngineIf.QueryIndexVectorSize = EIndexSize;
    EngineIf.QueryHashAlgorithms = EHashAlg; EngineIf.SetHashAlgorithm = (void *)Ok; EngineIf.QuerySampleHint = EHint;
    EngineIf.AcceptSampleData = EAccept; EngineIf.IdentifyFeatureSet = EIdentify; EngineIf.VerifyFeatureSet = EVerify;
    EngineIf.CreateEnrollment = ECreateEnrol; EngineIf.UpdateEnrollment = EUpdateEnrol; EngineIf.GetEnrollmentStatus = EEnrolStatus;
    EngineIf.CheckForDuplicate = EDuplicate; EngineIf.CommitEnrollment = ECommit; EngineIf.DiscardEnrollment = EDiscard;
    EngineIf.ControlUnit = (void *)NotImpl; EngineIf.ControlUnitPrivileged = (void *)NotImpl;
    EngineIf.NotifyPowerChange = (void *)Ok; EngineIf.PipelineInit = (void *)Ok; EngineIf.PipelineCleanup = (void *)Ok;
    EngineIf.Activate = (void *)Ok; EngineIf.Deactivate = (void *)Ok; EngineIf.QueryExtendedInfo = EExtInfo;
    EngineIf.RefreshCache = (void *)Ok; EngineIf.QueryExtendedEnrollmentStatus = EExtEnrol; EngineIf.SetAccountPolicy = (void *)Ok;
    *out = &EngineIf;
    return S_OK;
}

/* ---------------- storage ---------------- */
static int Cursor, ResultCount, Result[MAXMAP];
static ULONG RecFinger; static ULONG RecIndex;
static HRESULT WINAPI TOpen(PWINBIO_PIPELINE p, PWINBIO_UUID d, LPCWSTR f, LPCWSTR c) { Log("StorageOpen"); UNREFERENCED_PARAMETER(p); UNREFERENCED_PARAMETER(d); UNREFERENCED_PARAMETER(f); UNREFERENCED_PARAMETER(c); LoadMap(); ResultCount = 0; return S_OK; }
static HRESULT WINAPI TFormat(PWINBIO_PIPELINE p, PWINBIO_UUID f, PWINBIO_VERSION v) { UNREFERENCED_PARAMETER(p); ZeroMemory(f, sizeof *f); f->Data1 = 0x6a3f1b02; v->MajorVersion = 1; v->MinorVersion = 0; return S_OK; }
static HRESULT WINAPI TSize(PWINBIO_PIPELINE p, PSIZE_T a, PSIZE_T t) { UNREFERENCED_PARAMETER(p); *a = 64; *t = 64; return S_OK; }
static int SubMatches(WINBIO_BIOMETRIC_SUBTYPE want, UCHAR have) { return want == WINBIO_SUBTYPE_ANY || want == WINBIO_SUBTYPE_NO_INFORMATION || want == have; }
/* A query leaves a result set that GetRecordCount / FirstRecord / NextRecord / GetCurrentRecord walk. */
static HRESULT WINAPI TBySubject(PWINBIO_PIPELINE p, PWINBIO_IDENTITY id, WINBIO_BIOMETRIC_SUBTYPE sf)
{
    UNREFERENCED_PARAMETER(p); LoadMap(); ResultCount = 0; Cursor = 0;
    for (int i = 0; i < MapCount; i++)
        if ((id->Type == WINBIO_ID_TYPE_WILDCARD || SameId(&Map[i].Id, id)) && SubMatches(sf, Map[i].Sub)) Result[ResultCount++] = i;
    LogF("QueryBySubject sub %u: %u found", sf, ResultCount);
    return ResultCount ? S_OK : WINBIO_E_DATABASE_NO_RESULTS;
}
static HRESULT WINAPI TByContent(PWINBIO_PIPELINE p, WINBIO_BIOMETRIC_SUBTYPE sf, ULONG *v, SIZE_T n)
{
    UNREFERENCED_PARAMETER(p); UNREFERENCED_PARAMETER(v); UNREFERENCED_PARAMETER(n); LoadMap(); ResultCount = 0; Cursor = 0;
    for (int i = 0; i < MapCount; i++) if (SubMatches(sf, Map[i].Sub)) Result[ResultCount++] = i;
    LogF("QueryByContent sub %u: %u found", sf, ResultCount);
    return ResultCount ? S_OK : WINBIO_E_DATABASE_NO_RESULTS;
}
static HRESULT WINAPI TCount(PWINBIO_PIPELINE p, PSIZE_T n) { UNREFERENCED_PARAMETER(p); *n = (SIZE_T)ResultCount; return S_OK; }
static HRESULT WINAPI TFirst(PWINBIO_PIPELINE p) { UNREFERENCED_PARAMETER(p); Cursor = 0; return ResultCount ? S_OK : WINBIO_E_DATABASE_NO_RESULTS; }
static HRESULT WINAPI TNext(PWINBIO_PIPELINE p) { UNREFERENCED_PARAMETER(p); return ++Cursor < ResultCount ? S_OK : WINBIO_E_DATABASE_NO_MORE_RECORDS; }
static HRESULT WINAPI TCurrent(PWINBIO_PIPELINE p, PWINBIO_STORAGE_RECORD r)
{
    UNREFERENCED_PARAMETER(p);
    if (Cursor >= ResultCount) return WINBIO_E_DATABASE_NO_MORE_RECORDS;
    int i = Result[Cursor];
    RecFinger = Map[i].Finger; RecIndex = 0;
    ZeroMemory(r, sizeof *r);
    r->Identity = &Map[i].Id; r->SubFactor = Map[i].Sub;
    r->IndexVector = &RecIndex; r->IndexElementCount = 1;
    r->TemplateBlob = (PUCHAR)&RecFinger; r->TemplateBlobSize = sizeof RecFinger;
    return S_OK;
}
static HRESULT WINAPI TAdd(PWINBIO_PIPELINE p, PWINBIO_STORAGE_RECORD r)
{
    UNREFERENCED_PARAMETER(p);
    if (!r->Identity || r->Identity->Type != WINBIO_ID_TYPE_SID || r->TemplateBlobSize < sizeof(ULONG)) return E_INVALIDARG;
    LoadMap();
    if (MapCount >= MAXMAP) return WINBIO_E_DATABASE_FULL;
    Map[MapCount].Finger = *(ULONG *)r->TemplateBlob; Map[MapCount].Id = *r->Identity; Map[MapCount].Sub = r->SubFactor; MapCount++;
    SaveMap(); LogF("AddRecord: %u records", MapCount, 0);
    return S_OK;
}
static HRESULT WINAPI TDelete(PWINBIO_PIPELINE p, PWINBIO_IDENTITY id, WINBIO_BIOMETRIC_SUBTYPE want)
{
    UNREFERENCED_PARAMETER(p); LoadMap(); int kept = 0, before = MapCount; LogF("DeleteRecord subfactor %u of %u", want, MapCount);
    for (int i = 0; i < MapCount; i++)
        if (!(SameId(&Map[i].Id, id) && (want == WINBIO_SUBTYPE_ANY || want == Map[i].Sub))) Map[kept++] = Map[i];
    MapCount = kept; SaveMap();
    return kept < before ? S_OK : WINBIO_E_DATABASE_NO_SUCH_RECORD;
}
static HRESULT WINAPI TExt(PWINBIO_PIPELINE p, PWINBIO_EXTENDED_STORAGE_INFO i, SIZE_T n)
{ UNREFERENCED_PARAMETER(p); if (n < sizeof *i) return E_INVALIDARG; ZeroMemory(i, n); return S_OK; }
static WINBIO_STORAGE_INTERFACE StorageIf = { WINBIO_STORAGE_INTERFACE_VERSION_3, WINBIO_ADAPTER_TYPE_STORAGE, sizeof(WINBIO_STORAGE_INTERFACE), {0} };
HRESULT WINAPI WbioQueryStorageInterface(PWINBIO_STORAGE_INTERFACE *out)
{
    Log("QueryStorageInterface");
    void **v = (void **)&StorageIf.Attach; SIZE_T cnt = ((PUCHAR)&StorageIf + sizeof StorageIf - (PUCHAR)v) / sizeof(void *);
    for (SIZE_T k = 0; k < cnt; k++) v[k] = Stubs[k < 48 ? k : 47];
    StorageIf.AdapterId = StorageId;
    StorageIf.Attach = (void *)Ok; StorageIf.Detach = (void *)Ok; StorageIf.ClearContext = (void *)Ok;
    StorageIf.CreateDatabase = (void *)Ok; StorageIf.OpenDatabase = TOpen; StorageIf.CloseDatabase = (void *)Ok;
    StorageIf.GetDataFormat = TFormat; StorageIf.GetDatabaseSize = TSize;
    StorageIf.AddRecord = TAdd; StorageIf.DeleteRecord = TDelete; StorageIf.QueryBySubject = TBySubject; StorageIf.QueryByContent = TByContent;
    StorageIf.GetRecordCount = TCount; StorageIf.FirstRecord = TFirst; StorageIf.NextRecord = TNext; StorageIf.GetCurrentRecord = TCurrent;
    StorageIf.ControlUnit = (void *)NotImpl; StorageIf.ControlUnitPrivileged = (void *)NotImpl;
    StorageIf.NotifyPowerChange = (void *)Ok; StorageIf.PipelineInit = (void *)Ok; StorageIf.PipelineCleanup = (void *)Ok;
    StorageIf.Activate = (void *)Ok; StorageIf.Deactivate = (void *)Ok; StorageIf.QueryExtendedInfo = TExt;
    *out = &StorageIf;
    return S_OK;
}
void *memset(void *d, int c, size_t n) { unsigned char *p = d; while (n--) *p++ = (unsigned char)c; return d; }
void *memcpy(void *d, const void *s, size_t n) { unsigned char *p = d; const unsigned char *q = s; while (n--) *p++ = *q++; return d; }
int memcmp(const void *a, const void *b, size_t n) { const unsigned char *p = a, *q = b; for (; n; n--, p++, q++) if (*p != *q) return *p - *q; return 0; }
