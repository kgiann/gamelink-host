<#
.SYNOPSIS
  Install the GameLink virtual display driver (SudoVDA) in one step. Run elevated.

.DESCRIPTION
  Builds the package with build-vdd.ps1 if it is not built yet, shows what will change and asks to continue, then:
  1. Trusts the package's self-signed code signing certificate "CN=GameLink Display Driver" in LocalMachine Root and
     TrustedPublisher. The certificate is limited to code signing.
  2. Adds the driver package to the driver store (pnputil /add-driver).
  3. Creates the driver's root device node (hardware ID Root\SudoMaker\SudoVDA) and installs the driver on it.
  The driver adds no display by itself: the GameLink host adds one while a client streams, when
  gamelink_virtual_display = enabled. Other virtual display drivers (such as MTT's) are left alone.

.PARAMETER PackageDir
  Folder with gamelinkvdd.inf/.cat/.cer and SudoVDA.dll. Defaults to the build output.

.PARAMETER Yes
  Do not ask for confirmation.
#>
param(
  [string]$PackageDir = (Join-Path $PSScriptRoot '..\..\build\gamelinkvdd'),
  [switch]$Yes
)

$ErrorActionPreference = 'Stop'
$hardwareId = 'Root\SudoMaker\SudoVDA'

$principal = [Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()
if (-not $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
  throw 'Run this script from an elevated PowerShell.'
}

if (-not (Test-Path (Join-Path $PackageDir 'gamelinkvdd.inf'))) {
  & (Join-Path $PSScriptRoot 'build-vdd.ps1') -OutDir $PackageDir
}
$PackageDir = (Resolve-Path $PackageDir).Path
$cer = Join-Path $PackageDir 'gamelinkvdd.cer'
$inf = Join-Path $PackageDir 'gamelinkvdd.inf'
$thumbprint = (New-Object Security.Cryptography.X509Certificates.X509Certificate2 $cer).Thumbprint

Write-Host @"
This installs the GameLink virtual display driver (SudoVDA, user-mode):
  - trusts certificate CN=GameLink Display Driver ($thumbprint)
    in LocalMachine\Root and LocalMachine\TrustedPublisher (code signing only)
  - adds $inf to the driver store
  - creates the device "GameLink Virtual Display Adapter (SudoVDA)" ($hardwareId)
Undo it with gamelink\vdd\uninstall-vdd.ps1.
"@
if (-not $Yes) {
  $answer = Read-Host 'Continue? [y/N]'
  if ($answer -notmatch '^(y|yes)$') { Write-Host 'Nothing changed.'; return }
}

foreach ($store in 'Cert:\LocalMachine\Root', 'Cert:\LocalMachine\TrustedPublisher') {
  Import-Certificate -FilePath $cer -CertStoreLocation $store | Out-Null
}
'certificate trusted'

# /install also moves an existing device (an update) to the new package.
& pnputil.exe /add-driver $inf /install
$addResult = $LASTEXITCODE
# 259: nothing newer to install. 3010: installed, but a running driver host still has the old DLL loaded.
if ($addResult -ne 0 -and $addResult -ne 259 -and $addResult -ne 3010) { throw "pnputil /add-driver failed ($addResult)" }

Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class GameLinkVddSetup {
  [StructLayout(LayoutKind.Sequential)]
  struct SP_DEVINFO_DATA { public int cbSize; public Guid ClassGuid; public int DevInst; public IntPtr Reserved; }
  [DllImport("setupapi.dll", SetLastError = true)]
  static extern IntPtr SetupDiCreateDeviceInfoList(ref Guid classGuid, IntPtr hwnd);
  [DllImport("setupapi.dll", SetLastError = true, CharSet = CharSet.Unicode)]
  static extern bool SetupDiCreateDeviceInfoW(IntPtr set, string name, ref Guid classGuid, string description, IntPtr hwnd, int flags, ref SP_DEVINFO_DATA data);
  [DllImport("setupapi.dll", SetLastError = true, CharSet = CharSet.Unicode)]
  static extern bool SetupDiSetDeviceRegistryPropertyW(IntPtr set, ref SP_DEVINFO_DATA data, int property, byte[] buffer, int size);
  [DllImport("setupapi.dll", SetLastError = true)]
  static extern bool SetupDiCallClassInstaller(int function, IntPtr set, ref SP_DEVINFO_DATA data);
  [DllImport("setupapi.dll", SetLastError = true)]
  static extern bool SetupDiDestroyDeviceInfoList(IntPtr set);
  [DllImport("newdev.dll", SetLastError = true, CharSet = CharSet.Unicode)]
  static extern bool UpdateDriverForPlugAndPlayDevicesW(IntPtr hwnd, string hardwareId, string infPath, int flags, out bool reboot);

  // Create a root-enumerated Display-class node with the hardware ID, then install the INF on it.
  public static bool Install(string hardwareId, string infPath) {
    Guid display = new Guid("4d36e968-e325-11ce-bfc1-08002be10318");
    IntPtr set = SetupDiCreateDeviceInfoList(ref display, IntPtr.Zero);
    if (set == new IntPtr(-1)) throw new System.ComponentModel.Win32Exception();
    try {
      SP_DEVINFO_DATA data = new SP_DEVINFO_DATA();
      data.cbSize = Marshal.SizeOf(data);
      if (!SetupDiCreateDeviceInfoW(set, "Display", ref display, null, IntPtr.Zero, 1 /* DICD_GENERATE_ID */, ref data))
        throw new System.ComponentModel.Win32Exception();
      byte[] ids = System.Text.Encoding.Unicode.GetBytes(hardwareId + "\0\0");
      if (!SetupDiSetDeviceRegistryPropertyW(set, ref data, 1 /* SPDRP_HARDWAREID */, ids, ids.Length))
        throw new System.ComponentModel.Win32Exception();
      if (!SetupDiCallClassInstaller(0x19 /* DIF_REGISTERDEVICE */, set, ref data))
        throw new System.ComponentModel.Win32Exception();
    } finally {
      SetupDiDestroyDeviceInfoList(set);
    }
    bool reboot;
    if (!UpdateDriverForPlugAndPlayDevicesW(IntPtr.Zero, hardwareId, infPath, 1 /* INSTALLFLAG_FORCE */, out reboot))
      throw new System.ComponentModel.Win32Exception();
    return reboot;
  }
}
'@

$existing = Get-PnpDevice -PresentOnly -ErrorAction SilentlyContinue | Where-Object { $_.HardwareID -contains $hardwareId }
if ($existing) {
  if ($addResult -eq 3010) {
    'device updated; Windows needs a reboot to load the new driver (until then the old one keeps working)'
  } else {
    'device already present, updated to the new package'
  }
} else {
  if ([GameLinkVddSetup]::Install($hardwareId, $inf)) { 'a reboot is needed to finish the install' }
  'device created'
}

Get-PnpDevice -PresentOnly | Where-Object { $_.HardwareID -contains $hardwareId } | Format-Table -AutoSize Status, FriendlyName, InstanceId
$ctl = Join-Path $PackageDir '..\gamelinkvddctl.exe'
if (Test-Path $ctl) { & $ctl status }
'Now set gamelink_virtual_display = enabled in gamelink.conf and restart GameLinkService.'
