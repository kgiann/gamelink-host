<#
.SYNOPSIS
  Build, catalog and sign the GameLink pad driver.

.DESCRIPTION
  Needs Visual Studio 2022 Build Tools (C++ workload) and the Windows Driver Kit 10.0.26100.
  Compiles gamelinkpad.dll as a UMDF 2 driver, writes gamelinkpad.inf from the template, creates
  the catalog with Inf2Cat and signs the catalog and DLL with a self-signed code signing
  certificate ("CN=GameLink Pad Driver", kept in CurrentUser\My and created on first use). The
  public certificate is exported next to the package as gamelinkpad.cer for install-driver.ps1.

.PARAMETER OutDir
  Output folder for the package. Defaults to <repo>\build\gamelinkpad.
#>
param(
  [string]$OutDir = (Join-Path $PSScriptRoot '..\..\build\gamelinkpad')
)

$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
$kit = 'C:\Program Files (x86)\Windows Kits\10'
$sdk = '10.0.26100.0'
$umdf = '2.15'
$subject = 'CN=GameLink Pad Driver'

$vswhere = 'C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe'
$vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vs) { throw 'Visual Studio C++ build tools not found' }

New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
$obj = Join-Path $OutDir 'obj'
New-Item -ItemType Directory -Force -Path $obj | Out-Null

$includes = @(
  "$kit\Include\wdf\umdf\$umdf",
  "$kit\Include\$sdk\um",
  "$kit\Include\$sdk\shared",
  "$kit\Include\$sdk\ucrt",
  "$kit\Include\$sdk\km",
  $repo
) | ForEach-Object { "/I`"$_`"" }

$sources = @(
  (Join-Path $repo 'gamelink\driver\gamelinkpad.cpp'),
  (Join-Path $repo 'src\gamelink\pad\pad.cpp'),
  (Join-Path $repo 'src\gamelink\pad\switch_pro.cpp'),
  (Join-Path $repo 'src\gamelink\pad\dualsense.cpp'),
  (Join-Path $repo 'src\gamelink\pad\xbox.cpp')
) | ForEach-Object { "`"$_`"" }

$umdfMinor = $umdf.Split('.')[1]
$cl = "cl /nologo /c /std:c++20 /EHsc /O2 /MT /W4 /WX- /wd4324 /wd4471 /GS /guard:cf /Qspectre- /DUNICODE /D_UNICODE /DUMDF_VERSION_MAJOR=2 /DUMDF_VERSION_MINOR=$umdfMinor /D_WIN32_WINNT=0x0A00 /DWINVER=0x0A00 /Fo`"$obj\\`" $($includes -join ' ') $($sources -join ' ')"
$link = "link /nologo /DLL /OUT:`"$OutDir\gamelinkpad.dll`" /LIBPATH:`"$kit\Lib\wdf\umdf\x64\$umdf`" /LIBPATH:`"$kit\Lib\$sdk\um\x64`" /LIBPATH:`"$kit\Lib\$sdk\ucrt\x64`" /GUARD:CF /DYNAMICBASE /NXCOMPAT `"$obj\*.obj`" WdfDriverStubUm.lib mincore.lib ntdll.lib"

# gamelinkpadctl.exe: an ordinary user-mode tool, outside the driver package.
$ctlObj = Join-Path $obj 'ctl'
New-Item -ItemType Directory -Force -Path $ctlObj | Out-Null
$ctlSources = @(
  (Join-Path $repo 'gamelink\driver\gamelinkpadctl.cpp'),
  (Join-Path $repo 'src\platform\windows\gamelink_pad_device.cpp'),
  (Join-Path $repo 'src\gamelink\pad\pad.cpp'),
  (Join-Path $repo 'src\gamelink\pad\switch_pro.cpp'),
  (Join-Path $repo 'src\gamelink\pad\dualsense.cpp'),
  (Join-Path $repo 'src\gamelink\pad\xbox.cpp')
) | ForEach-Object { "`"$_`"" }
$ctlCl = "cl /nologo /std:c++20 /EHsc /O2 /MT /W4 /DUNICODE /D_UNICODE /D_WIN32_WINNT=0x0A00 /I`"$repo`" /Fo`"$ctlObj\\`" /Fe`"$OutDir\..\gamelinkpadctl.exe`" $($ctlSources -join ' ') setupapi.lib cfgmgr32.lib hid.lib advapi32.lib"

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
$inf = (Get-Content (Join-Path $PSScriptRoot 'gamelinkpad.inx') -Raw).Replace('@DRIVER_VER@', $driverVer).Replace('@UMDF_VERSION@', "$umdf.0")
Set-Content -Path (Join-Path $OutDir 'gamelinkpad.inf') -Value $inf -Encoding ASCII

$bin = "$kit\bin\$sdk"
& "$bin\x86\Inf2Cat.exe" /driver:$OutDir /os:10_x64 /uselocaltime | Out-Host
if ($LASTEXITCODE -ne 0) { throw "Inf2Cat failed ($LASTEXITCODE)" }

$cert = Get-ChildItem Cert:\CurrentUser\My | Where-Object { $_.Subject -eq $subject -and $_.NotAfter -gt (Get-Date) } | Select-Object -First 1
if (-not $cert) {
  $cert = New-SelfSignedCertificate -Type CodeSigningCert -Subject $subject -CertStoreLocation Cert:\CurrentUser\My -NotAfter (Get-Date).AddYears(10) -KeyExportPolicy NonExportable
}
Export-Certificate -Cert $cert -FilePath (Join-Path $OutDir 'gamelinkpad.cer') | Out-Null

foreach ($file in 'gamelinkpad.dll', 'gamelinkpad.cat') {
  & "$bin\x64\signtool.exe" sign /q /fd sha256 /sha1 $cert.Thumbprint (Join-Path $OutDir $file)
  if ($LASTEXITCODE -ne 0) { throw "signtool failed on $file ($LASTEXITCODE)" }
}

Remove-Item -Recurse -Force $obj
Remove-Item -Force -ErrorAction SilentlyContinue (Join-Path $OutDir 'gamelinkpad.lib'), (Join-Path $OutDir 'gamelinkpad.exp')
"GameLink pad driver $driverVer built in $OutDir"
