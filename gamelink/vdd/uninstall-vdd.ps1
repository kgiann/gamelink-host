<#
.SYNOPSIS
  Remove the GameLink virtual display driver (SudoVDA): its device, driver package and certificate. Run elevated.

.DESCRIPTION
  Set gamelink_virtual_display = disabled (or stop GameLinkService) first, so the host does not try to use it.
  Other virtual display drivers (such as MTT's) are left alone.
#>
$ErrorActionPreference = 'Stop'
$hardwareId = 'Root\SudoMaker\SudoVDA'

$principal = [Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()
if (-not $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
  throw 'Run this script from an elevated PowerShell.'
}

foreach ($device in (Get-PnpDevice -ErrorAction SilentlyContinue | Where-Object { $_.HardwareID -contains $hardwareId })) {
  & pnputil.exe /remove-device $device.InstanceId
}

# Driver store entries whose original name is gamelinkvdd.inf.
$published = @()
$current = $null
foreach ($line in (& pnputil.exe /enum-drivers)) {
  if ($line -match '^\s*Published Name:\s*(\S+)') { $current = $Matches[1] }
  if ($line -match '^\s*Original Name:\s*gamelinkvdd\.inf' -and $current) { $published += $current }
}
foreach ($inf in $published) {
  & pnputil.exe /delete-driver $inf /uninstall /force
}

foreach ($store in 'Cert:\LocalMachine\Root', 'Cert:\LocalMachine\TrustedPublisher') {
  Get-ChildItem $store | Where-Object { $_.Subject -eq 'CN=GameLink Display Driver' } | Remove-Item
}
'GameLink virtual display driver removed'
