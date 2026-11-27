<#
.SYNOPSIS
  Build, catalog and sign the SudoVDA virtual display driver for GameLink.

.DESCRIPTION
  Needs Visual Studio 2022 Build Tools (C++ workload) and the Windows Driver Kit 10.0.26100, like the pad driver.
  Downloads SudoMaker/SudoVDA at a pinned commit (MIT/CC0), compiles SudoVDA.dll as a UMDF 2 IddCx 1.10 driver,
  writes gamelinkvdd.inf from gamelinkvdd.inx, creates the catalog with Inf2Cat and signs the catalog and DLL with a
  self-signed code signing certificate ("CN=GameLink Display Driver", kept in CurrentUser\My and created on first
  use, private key not exportable). The public certificate is exported next to the package as gamelinkvdd.cer.
  Also builds gamelinkvddctl.exe, a tool to check the driver without a stream.

.PARAMETER OutDir
  Output folder for the package. Defaults to <repo>\build\gamelinkvdd.
#>
param(
  [string]$OutDir = (Join-Path $PSScriptRoot '..\..\build\gamelinkvdd')
)

$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
$kit = 'C:\Program Files (x86)\Windows Kits\10'
$sdk = '10.0.26100.0'
$umdf = '2.25'
$iddcx = '1.10'
$subject = 'CN=GameLink Display Driver'
$commit = 'a4b09fa2aa731a964d0cb5d139cb1e6240e4da12'

$vswhere = 'C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe'
$vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vs) { throw 'Visual Studio C++ build tools not found' }

New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
$OutDir = (Resolve-Path $OutDir).Path
$obj = Join-Path $OutDir 'obj'
New-Item -ItemType Directory -Force -Path $obj | Out-Null

# Source: the pinned SudoVDA commit, downloaded once into build\SudoVDA-<commit> (the archive's own folder name).
$srcRoot = Join-Path $repo "build\SudoVDA-$commit"
if (-not (Test-Path (Join-Path $srcRoot 'Common\Include\sudovda-ioctl.h'))) {
  $zip = Join-Path $repo "build\sudovda-$commit.zip"
  Invoke-WebRequest -UseBasicParsing -Uri "https://github.com/SudoMaker/SudoVDA/archive/$commit.zip" -OutFile $zip
  Expand-Archive -Path $zip -DestinationPath (Join-Path $repo 'build') -Force
  Remove-Item $zip
}
$driverSrc = Join-Path $srcRoot 'Virtual Display Driver (HDR)\SudoVDA'

# GameLink patch, applied to a copy: SudoVDA hands out connector slots round-robin, so every new display got another
# connector (UID256, UID257, ...) and with it another monitor instance and device ID. Taking the lowest free slot
# first gives the GameLink display the same monitor every time.
$driverCpp = Get-Content (Join-Path $driverSrc 'Driver.cpp') -Raw
$queueDecl = 'std::queue<size_t> freeConnectorSlots;'
if (-not $driverCpp.Contains($queueDecl)) { throw 'SudoVDA source changed: the connector slot patch no longer applies' }
$driverCpp = $driverCpp.Replace($queueDecl, 'std::priority_queue<size_t, std::vector<size_t>, std::greater<size_t>> freeConnectorSlots;  // GameLink: lowest free slot first')
$driverCpp = $driverCpp.Replace('freeConnectorSlots.front()', 'freeConnectorSlots.top()')
$driverCpp = "#include <functional>`r`n#include <vector>`r`n" + $driverCpp
$patchedCpp = Join-Path $obj 'Driver.cpp'
Set-Content -Path $patchedCpp -Value $driverCpp -Encoding UTF8

$includes = @(
  "$kit\Include\wdf\umdf\$umdf",
  "$kit\Include\$sdk\um\iddcx\$iddcx",
  "$kit\Include\$sdk\um",
  "$kit\Include\$sdk\shared",
  "$kit\Include\$sdk\ucrt",
  (Join-Path $srcRoot 'Common\Include'),
  $driverSrc
) | ForEach-Object { "/I`"$_`"" }

$umdfMinor = $umdf.Split('.')[1]
$iddcxMinor = $iddcx.Split('.')[1]
$defines = "/D_ATL_NO_WIN_SUPPORT /DUMDF_DRIVER /DUNICODE /D_UNICODE /D_WIN64 /D_AMD64_ /DAMD64 /DUMDF_VERSION_MAJOR=2 /DUMDF_VERSION_MINOR=$umdfMinor /DIDDCX_VERSION_MAJOR=1 /DIDDCX_VERSION_MINOR=$iddcxMinor /DIDDCX_MINIMUM_VERSION_REQUIRED=4 /D_WIN32_WINNT=0x0A00 /DWINVER=0x0A00"
$cl = "cl /nologo /c /std:c++17 /EHsc /O2 /MT /W3 /wd4100 /wd4005 /GS /guard:cf $defines /Fo`"$obj\\`" $($includes -join ' ') `"$patchedCpp`""
$link = "link /nologo /DLL /OUT:`"$OutDir\SudoVDA.dll`" /LIBPATH:`"$kit\Lib\wdf\umdf\x64\$umdf`" /LIBPATH:`"$kit\Lib\$sdk\um\x64\iddcx\$iddcx`" /LIBPATH:`"$kit\Lib\$sdk\um\x64`" /LIBPATH:`"$kit\Lib\$sdk\ucrt\x64`" /GUARD:CF /DYNAMICBASE /NXCOMPAT `"$obj\Driver.obj`" WdfDriverStubUm.lib IddCxStub.lib OneCoreUAP.lib avrt.lib ntdll.lib"

# gamelinkvddctl.exe: an ordinary user-mode tool, outside the driver package.
$ctlObj = Join-Path $obj 'ctl'
New-Item -ItemType Directory -Force -Path $ctlObj | Out-Null
$ctlSources = @(
  (Join-Path $repo 'gamelink\vdd\gamelinkvddctl.cpp'),
  (Join-Path $repo 'src\platform\windows\gamelink_vdisplay_driver.cpp')
) | ForEach-Object { "`"$_`"" }
$ctlCl = "cl /nologo /std:c++20 /EHsc /O2 /MT /W4 /DUNICODE /D_UNICODE /D_WIN32_WINNT=0x0A00 /I`"$repo`" /Fo`"$ctlObj\\`" /Fe`"$OutDir\..\gamelinkvddctl.exe`" $($ctlSources -join ' ') setupapi.lib user32.lib"

$vcvars = Join-Path $vs 'VC\Auxiliary\Build\vcvars64.bat'
$script = Join-Path $obj 'build.cmd'
Set-Content -Path $script -Encoding ASCII -Value @(
  '@echo off',
  "call `"$vcvars`" >nul || exit /b 1",
  "$cl || exit /b 1",
  "$link || exit /b 1",
  "$ctlCl || exit /b 1"
)
& cmd.exe /c $script
if ($LASTEXITCODE -ne 0) { throw "compile or link failed ($LASTEXITCODE)" }

# INF: DriverVer from the date and a monotonic build number so Windows always prefers the newest package.
$now = Get-Date
$minuteOfMonth = $now.Day * 1440 + [int][math]::Floor(($now - $now.Date).TotalMinutes)
$driverVer = '{0:MM/dd/yyyy},1.0.{1}.{2}' -f $now, $now.ToString('yyMM'), $minuteOfMonth
$inf = (Get-Content (Join-Path $PSScriptRoot 'gamelinkvdd.inx') -Raw).Replace('@DRIVER_VER@', $driverVer).Replace('@UMDF_VERSION@', "$umdf.0")
Set-Content -Path (Join-Path $OutDir 'gamelinkvdd.inf') -Value $inf -Encoding ASCII

$bin = "$kit\bin\$sdk"
& "$bin\x86\Inf2Cat.exe" /driver:$OutDir /os:10_x64 /uselocaltime | Out-Host
if ($LASTEXITCODE -ne 0) { throw "Inf2Cat failed ($LASTEXITCODE)" }

$cert = Get-ChildItem Cert:\CurrentUser\My | Where-Object { $_.Subject -eq $subject -and $_.NotAfter -gt (Get-Date) } | Select-Object -First 1
if (-not $cert) {
  $cert = New-SelfSignedCertificate -Type CodeSigningCert -Subject $subject -CertStoreLocation Cert:\CurrentUser\My -NotAfter (Get-Date).AddYears(10) -KeyExportPolicy NonExportable
}
Export-Certificate -Cert $cert -FilePath (Join-Path $OutDir 'gamelinkvdd.cer') | Out-Null

foreach ($file in 'SudoVDA.dll', 'gamelinkvdd.cat') {
  & "$bin\x64\signtool.exe" sign /q /fd sha256 /sha1 $cert.Thumbprint (Join-Path $OutDir $file)
  if ($LASTEXITCODE -ne 0) { throw "signtool failed on $file ($LASTEXITCODE)" }
}

Remove-Item -Recurse -Force $obj
Remove-Item -Force -ErrorAction SilentlyContinue (Join-Path $OutDir 'SudoVDA.lib'), (Join-Path $OutDir 'SudoVDA.exp')
"GameLink virtual display driver (SudoVDA $($commit.Substring(0, 7))) $driverVer built in $OutDir"
