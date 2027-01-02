# Registers three lock screen classes that are missing on this build; without them the Windows lock screen app crashes.
# Run as administrator (install-all.bat does it).
$ProgressPreference='SilentlyContinue'
Add-Type -TypeDefinition @'
using System; using System.Runtime.InteropServices;
public static class Rk {
  [StructLayout(LayoutKind.Sequential, Pack=4)] struct Tp { public int n; public long luid; public int attr; }
  [DllImport("advapi32.dll")] static extern bool OpenProcessToken(IntPtr p, int a, out IntPtr t);
  [DllImport("advapi32.dll", CharSet=CharSet.Unicode)] static extern bool LookupPrivilegeValue(string s, string n, out long l);
  [DllImport("advapi32.dll")] static extern bool AdjustTokenPrivileges(IntPtr t, bool d, ref Tp n, int l, IntPtr p, IntPtr r);
  [DllImport("kernel32.dll")] static extern IntPtr GetCurrentProcess();
  [DllImport("advapi32.dll", CharSet=CharSet.Unicode)] static extern int RegCreateKeyEx(UIntPtr root, string k, int r, string c, int opt, int sam, IntPtr sa, out IntPtr h, out int disp);
  [DllImport("advapi32.dll", CharSet=CharSet.Unicode)] static extern int RegSetValueEx(IntPtr h, string n, int r, int type, byte[] d, int len);
  [DllImport("advapi32.dll")] static extern int RegCloseKey(IntPtr h);
  public static string Add(string cls, string dll, int trust) {
    IntPtr t; OpenProcessToken(GetCurrentProcess(), 0x28, out t);
    foreach (var p in new[] {"SeRestorePrivilege", "SeBackupPrivilege"}) { Tp x = new Tp(); x.n = 1; x.attr = 2; LookupPrivilegeValue(null, p, out x.luid); AdjustTokenPrivileges(t, false, ref x, 0, IntPtr.Zero, IntPtr.Zero); }
    IntPtr h; int disp;
    int e = RegCreateKeyEx((UIntPtr)0x80000002u, @"SOFTWARE\Microsoft\WindowsRuntime\ActivatableClassId\" + cls, 0, null, 4 /* backup/restore */, 0x20106, IntPtr.Zero, out h, out disp);
    if (e != 0) return cls + " open error " + e;
    foreach (var v in new[] { Tuple.Create("ActivationType", 0), Tuple.Create("Threading", 0), Tuple.Create("TrustLevel", trust) }) RegSetValueEx(h, v.Item1, 0, 4, BitConverter.GetBytes(v.Item2), 4);
    byte[] s = System.Text.Encoding.Unicode.GetBytes(dll + "\0"); e = RegSetValueEx(h, "DllPath", 0, 1, s, s.Length); RegCloseKey(h);
    return cls + (disp == 1 ? " created " : " existed ") + e;
  }
}
'@
$dll='C:\Windows\System32\lockappbroker.dll'
if (!(Test-Path $dll)) { "no $dll"; exit 1 }
[Rk]::Add('lockframework.LockAppBroker', $dll, 1)
[Rk]::Add('lockframework.LockAppBrokerBaseTrust', $dll, 0)
[Rk]::Add('lockframework.LockCreativeBaseTrust', $dll, 0)
