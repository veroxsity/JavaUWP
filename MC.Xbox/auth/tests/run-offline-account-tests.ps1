# keeps the offline account tests independent of uwp and appx
param(
    [switch]$KeepExe
)

$ErrorActionPreference = "Stop"

$root = (Resolve-Path (Join-Path $PSScriptRoot "..\..\..")).Path
. (Join-Path $root "scripts\common.ps1")

$tools = Resolve-VSTools
$sdk = Resolve-WindowsSdk
$sdkRoot = $sdk.Root
$sdkVer = $sdk.Version

$outDir = Join-Path $root "staging\build\offline_account_tests"
Ensure-Dir $outDir
$exe = Join-Path $outDir "offline_account_tests.exe"

$env:INCLUDE = "$($tools.MsvcRoot)\include;${sdkRoot}\Include\$sdkVer\ucrt;${sdkRoot}\Include\$sdkVer\shared;${sdkRoot}\Include\$sdkVer\um;${sdkRoot}\Include\$sdkVer\winrt;${sdkRoot}\Include\$sdkVer\cppwinrt"
$env:LIB = "$($tools.MsvcRoot)\lib\x64;${sdkRoot}\Lib\$sdkVer\ucrt\x64;${sdkRoot}\Lib\$sdkVer\um\x64"

Push-Location (Join-Path $root "MC.Xbox")
try {
    & $tools.ClExe auth\tests\offline_account_tests.cpp auth\offline_account.cpp common\launcher_common.cpp third_party\miniz\miniz.c `
        /std:c++17 /EHsc $CommonClFlags /Od /Zi /D_UNICODE /DUNICODE /D_WIN32_WINNT=0x0A00 /DMINIZ_NO_STDIO /DMINIZ_NO_TIME `
        /I. /Icommon /Iauth /Fo"$outDir\" /Fd"$outDir\" `
        /link /SUBSYSTEM:CONSOLE /MACHINE:X64 /OUT:"$exe" bcrypt.lib runtimeobject.lib windowsapp.lib ole32.lib
    if ($LASTEXITCODE -ne 0) { throw "compile failed" }
}
finally {
    Pop-Location
}

Write-Host ""
& $exe
$code = $LASTEXITCODE

if (-not $KeepExe) { Remove-Item $exe -Force -ErrorAction SilentlyContinue }
if ($code -ne 0) { throw "offline account tests failed" }
Write-Host "OFFLINE_ACCOUNT_TESTS_OK"
