# Creates the fingerprint device ROOT\GFMATCH (it is in no ACPI table) and installs its driver. Run as administrator,
# once, after the files in C:\umi-haptics\fp are in place (see Source\Fingerprint\README.md). Then restart.
param([string]$Inf = (Join-Path $PSScriptRoot "..\..\Drivers\Fingerprint\gfmatch.inf"))
$Inf = (Resolve-Path $Inf).Path
New-Item -ItemType Directory -Force C:\umi-haptics\fp\store | Out-Null
Add-Type -TypeDefinition @"
using System; using System.Runtime.InteropServices;
public static class Dev {
 [StructLayout(LayoutKind.Sequential)] public struct SP_DEVINFO_DATA { public int cbSize; public Guid ClassGuid; public int DevInst; public IntPtr Reserved; }
 [DllImport("setupapi.dll", SetLastError=true)] static extern IntPtr SetupDiCreateDeviceInfoList(ref Guid g, IntPtr h);
 [DllImport("setupapi.dll", SetLastError=true, CharSet=CharSet.Unicode)] static extern bool SetupDiCreateDeviceInfoW(IntPtr l, string n, ref Guid g, string d, IntPtr h, int f, ref SP_DEVINFO_DATA i);
 [DllImport("setupapi.dll", SetLastError=true, CharSet=CharSet.Unicode)] static extern bool SetupDiSetDeviceRegistryPropertyW(IntPtr l, ref SP_DEVINFO_DATA i, int p, byte[] b, int n);
 [DllImport("setupapi.dll", SetLastError=true)] static extern bool SetupDiCallClassInstaller(int f, IntPtr l, ref SP_DEVINFO_DATA i);
 [DllImport("newdev.dll", SetLastError=true, CharSet=CharSet.Unicode)] static extern bool UpdateDriverForPlugAndPlayDevicesW(IntPtr w, string hw, string inf, int flags, out bool reboot);
 public static string Make(string inf) {
  Guid cls = new Guid("53D29EF7-377C-4D14-864B-EB3A85769359");
  IntPtr l = SetupDiCreateDeviceInfoList(ref cls, IntPtr.Zero);
  var d = new SP_DEVINFO_DATA(); d.cbSize = Marshal.SizeOf(d);
  if (!SetupDiCreateDeviceInfoW(l, "GFMATCH", ref cls, "Goodix fingerprint (Mi 10)", IntPtr.Zero, 1, ref d)) return "create " + Marshal.GetLastWin32Error();
  byte[] hw = System.Text.Encoding.Unicode.GetBytes("ROOT\\GFMATCH\0\0");
  if (!SetupDiSetDeviceRegistryPropertyW(l, ref d, 1, hw, hw.Length)) return "hwid " + Marshal.GetLastWin32Error();
  if (!SetupDiCallClassInstaller(0x19, l, ref d)) return "register " + Marshal.GetLastWin32Error();
  bool rb; if (!UpdateDriverForPlugAndPlayDevicesW(IntPtr.Zero, "ROOT\\GFMATCH", inf, 1, out rb)) return "update " + Marshal.GetLastWin32Error();
  return "ok reboot=" + rb;
 }
}
"@
if (Get-PnpDevice -PresentOnly | Where-Object InstanceId -like "ROOT\GFMATCH*") { pnputil /add-driver $Inf /install }
else { [Dev]::Make($Inf) }
