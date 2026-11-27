<#
.SYNOPSIS
  Remove the GameLink pad nodes, the driver package and its certificate. Run elevated.

.PARAMETER Ctl
  Path to gamelinkpadctl.exe. Defaults to the one in the build output.
#>
param(
  [string]$Ctl = (Join-Path $PSScriptRoot '..\..\build\gamelinkpadctl.exe')
)

$ErrorActionPreference = 'Stop'

if (Test-Path $Ctl) {
  & $Ctl remove
} else {
  foreach ($slot in 0..3) {
    & pnputil.exe /remove-device ('ROOT\GAMELINKPAD\{0:D4}' -f $slot) | Out-Null
  }
}

# Driver store entries whose original name is gamelinkpad.inf.
$published = @()
$current = $null
foreach ($line in (& pnputil.exe /enum-drivers)) {
  if ($line -match '^\s*Published Name:\s*(\S+)') { $current = $Matches[1] }
  if ($line -match '^\s*Original Name:\s*gamelinkpad\.inf' -and $current) { $published += $current }
}
foreach ($inf in $published) {
  & pnputil.exe /delete-driver $inf /uninstall /force
}

foreach ($store in 'Cert:\LocalMachine\Root', 'Cert:\LocalMachine\TrustedPublisher') {
  Get-ChildItem $store | Where-Object { $_.Subject -eq 'CN=GameLink Pad Driver' } | Remove-Item
}
"GameLink pad driver removed"
