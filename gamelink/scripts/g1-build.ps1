# Run g1-build.sh in MSYS2 UCRT64 while asking Windows not to idle-sleep.
# Usage: powershell -ExecutionPolicy Bypass -File g1-build.ps1 [branch] [--reconfigure]
Add-Type -Name P -Namespace W -MemberDefinition '[DllImport("kernel32.dll")] public static extern uint SetThreadExecutionState(uint f);'
# ES_CONTINUOUS | ES_SYSTEM_REQUIRED
[W.P]::SetThreadExecutionState([uint32]2147483649) | Out-Null
$env:MSYSTEM = 'UCRT64'
$env:CHERE_INVOKING = '1'
$script = (& C:\msys64\usr\bin\cygpath.exe -u (Join-Path $PSScriptRoot 'g1-build.sh'))
& C:\msys64\usr\bin\bash.exe -l $script @args
$code = $LASTEXITCODE
[W.P]::SetThreadExecutionState([uint32]2147483648) | Out-Null
exit $code
