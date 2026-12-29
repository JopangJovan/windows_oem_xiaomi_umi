// umd32.exe [dll]: which graphics driver file Windows gives to a 32-bit program, and whether that file (or the given one) loads.
#include <windows.h>
#include <d3dkmthk.h>

static void pr(const char *f, ...)
{
    char b[900];
    DWORD w;
    va_list a;
    __builtin_va_start(a, f);
    int n = wvsprintfA(b, f, a);
    __builtin_va_end(a);
    WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), b, n, &w, 0);
}

static void load(const WCHAR *path)
{
    SetLastError(0);
    HMODULE m = LoadLibraryExW(path, 0, LOAD_WITH_ALTERED_SEARCH_PATH);
    DWORD e = GetLastError();
    pr("  load %S: %s, error %u, OpenAdapter10_2 %s\r\n", path, m ? "OK" : "FAILED", m ? 0 : e,
       m && GetProcAddress(m, "OpenAdapter10_2") ? "found" : "missing");
}

void start(void)
{
    static D3DKMT_ADAPTERINFO list[16];
    static D3DKMT_UMDFILENAMEINFO name;
    HMODULE g = LoadLibraryA("gdi32.dll");
    NTSTATUS(APIENTRY * enumerate)(D3DKMT_ENUMADAPTERS2 *) = (void *)GetProcAddress(g, "D3DKMTEnumAdapters2");
    NTSTATUS(APIENTRY * query)(const D3DKMT_QUERYADAPTERINFO *) = (void *)GetProcAddress(g, "D3DKMTQueryAdapterInfo");
    D3DKMT_ENUMADAPTERS2 e = {16, list};
    pr("adapters: status %08x, count %u\r\n", enumerate(&e), e.NumAdapters);
    for (UINT i = 0; i < e.NumAdapters; i++)
        for (int v = 0; v < 4; v++) {
            name.Version = v;
            name.UmdFileName[0] = 0;
            D3DKMT_QUERYADAPTERINFO q = {list[i].hAdapter, KMTQAITYPE_UMDRIVERNAME, &name, sizeof name};
            NTSTATUS s = query(&q);
            pr("adapter %u version %d: status %08x, %S\r\n", i, v, s, name.UmdFileName);
            if (!s && v == 2 && name.UmdFileName[0] != '<')
                load(name.UmdFileName);
        }
    int argc;
    WCHAR **argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    for (int i = 1; i < argc; i++)
        load(argv[i]);
    ExitProcess(0);
}
