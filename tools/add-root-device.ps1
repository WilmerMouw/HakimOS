# Creates the software device ROOT\MTTVDD and binds the (already installed) driver package to it,
# like "devcon install". Needs administrator rights. Usage: add-root-device.ps1 <path to MttVDD.inf> [hardware id]
param([string]$Inf, [string]$HwId = "ROOT\MTTVDD")
$ErrorActionPreference = "Stop"
Add-Type -TypeDefinition @"
using System;
using System.Runtime.InteropServices;
public static class Dev {
  [StructLayout(LayoutKind.Sequential)] public struct SP_DEVINFO_DATA { public int cbSize; public Guid ClassGuid; public int DevInst; public IntPtr Reserved; }
  [DllImport("setupapi.dll", SetLastError=true)] public static extern IntPtr SetupDiCreateDeviceInfoList(ref Guid g, IntPtr h);
  [DllImport("setupapi.dll", CharSet=CharSet.Unicode, SetLastError=true)] public static extern bool SetupDiCreateDeviceInfoW(IntPtr l, string name, ref Guid g, string desc, IntPtr h, int flags, ref SP_DEVINFO_DATA d);
  [DllImport("setupapi.dll", CharSet=CharSet.Unicode, SetLastError=true)] public static extern bool SetupDiSetDeviceRegistryPropertyW(IntPtr l, ref SP_DEVINFO_DATA d, int prop, byte[] buf, int size);
  [DllImport("setupapi.dll", SetLastError=true)] public static extern bool SetupDiCallClassInstaller(int fn, IntPtr l, ref SP_DEVINFO_DATA d);
  [DllImport("setupapi.dll")] public static extern bool SetupDiDestroyDeviceInfoList(IntPtr l);
  [DllImport("newdev.dll", CharSet=CharSet.Unicode, SetLastError=true)] public static extern bool UpdateDriverForPlugAndPlayDevicesW(IntPtr w, string hw, string inf, int flags, out bool reboot);
}
"@
$cls = [Guid]"4d36e968-e325-11ce-bfc1-08002be10318"   # Display
$list = [Dev]::SetupDiCreateDeviceInfoList([ref]$cls, [IntPtr]::Zero)
$d = New-Object Dev+SP_DEVINFO_DATA
$d.cbSize = [Runtime.InteropServices.Marshal]::SizeOf($d)
if (-not [Dev]::SetupDiCreateDeviceInfoW($list, "Display", [ref]$cls, "Virtual Display Driver", [IntPtr]::Zero, 1, [ref]$d)) { throw "CreateDeviceInfo: $([Runtime.InteropServices.Marshal]::GetLastWin32Error())" }
$hw = [Text.Encoding]::Unicode.GetBytes("$HwId`0`0")
if (-not [Dev]::SetupDiSetDeviceRegistryPropertyW($list, [ref]$d, 1, $hw, $hw.Length)) { throw "SetHardwareId: $([Runtime.InteropServices.Marshal]::GetLastWin32Error())" }
if (-not [Dev]::SetupDiCallClassInstaller(0x19, $list, [ref]$d)) { throw "RegisterDevice: $([Runtime.InteropServices.Marshal]::GetLastWin32Error())" }
[Dev]::SetupDiDestroyDeviceInfoList($list) | Out-Null
$reboot = $false
if (-not [Dev]::UpdateDriverForPlugAndPlayDevicesW([IntPtr]::Zero, $HwId, (Resolve-Path $Inf).Path, 1, [ref]$reboot)) { throw "UpdateDriver: $([Runtime.InteropServices.Marshal]::GetLastWin32Error())" }
"OK reboot=$reboot"
