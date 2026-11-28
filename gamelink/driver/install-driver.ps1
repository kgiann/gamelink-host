<#
.SYNOPSIS
  Install the GameLink pad driver and create the pad device nodes. Run elevated.

.DESCRIPTION
  1. Trusts the package's self-signed code signing certificate (LocalMachine Root and
     TrustedPublisher). The certificate is limited to code signing.
  2. Adds the driver package to the driver store.
  3. Creates the twelve pad nodes (ROOT\GAMELINKPAD\0000-0011: four each of Switch Pro, DualSense
     and Xbox) with gamelinkpadctl and leaves them
     disabled; the GameLink host enables a node while a client's controller is connected.

.PARAMETER PackageDir
  Folder with gamelinkpad.inf/.dll/.cat/.cer. Defaults to the build output.

.PARAMETER Ctl
  Path to gamelinkpadctl.exe. Defaults to the one next to the package folder.
#>
param(
  [string]$PackageDir = (Join-Path $PSScriptRoot '..\..\build\gamelinkpad'),
  [string]$Ctl = (Join-Path $PackageDir '..\gamelinkpadctl.exe')
)

$ErrorActionPreference = 'Stop'
$PackageDir = (Resolve-Path $PackageDir).Path

$cer = Join-Path $PackageDir 'gamelinkpad.cer'
foreach ($store in 'Cert:\LocalMachine\Root', 'Cert:\LocalMachine\TrustedPublisher') {
  Import-Certificate -FilePath $cer -CertStoreLocation $store | Out-Null
}
"certificate trusted"

& pnputil.exe /add-driver (Join-Path $PackageDir 'gamelinkpad.inf') /install
# 259: nothing to install; 3010: installed, a node that was in use takes the new driver when it is next enabled.
if ($LASTEXITCODE -ne 0 -and $LASTEXITCODE -ne 259 -and $LASTEXITCODE -ne 3010) { throw "pnputil /add-driver failed ($LASTEXITCODE)" }

& $Ctl install
if ($LASTEXITCODE -ne 0) { throw "gamelinkpadctl install failed ($LASTEXITCODE)" }
& $Ctl status
