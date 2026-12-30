# Runs the tests on Windows.
#   test.ps1            logic tests, then the engine and interface tests (they open windows and need a signed-in desktop)
#   test.ps1 -LogicOnly Blood checks and unit tests only       test.ps1 -Prebuilt  engine and interface tests that are already in build\test
# The whole-display section covers the main screen for a minute. It runs only from a copy of engine_extra.exe with "full" in its name.
# Exit codes: 0 all passed, 1 a check or build failed, 2 a tool is missing, 3 a needed file is missing, otherwise the number of failed checks plus 10.
param([switch]$LogicOnly, [switch]$Prebuilt)
$ErrorActionPreference = 'Stop'; Set-Location -LiteralPath $PSScriptRoot; $t = 'build\test'
function Need($name, $why) { if (-not (Get-Command $name -ErrorAction SilentlyContinue)) { Write-Host "BloodClip tests: '$name' was not found on PATH. $why"; exit 2 } }
if (-not $Prebuilt) {
    Need blood 'Install Blood 0.0.28 from https://blood-lang.org, or use -Prebuilt.'
    foreach ($s in 'check', 'lint', 'test') { blood $s app; if ($LASTEXITCODE -and $s -ne 'lint') { exit 1 } }
    if ($LogicOnly) { exit 0 }
    Need g++ 'Install MinGW-w64, or use -Prebuilt.'
    New-Item -ItemType Directory -Force "$t\app", "$t\setup" | Out-Null
    $f = '-std=c++17 -O2 -static -s -mwindows -D_WIN32_WINNT=0x0A00 -DWINVER=0x0A00'.Split(' '); $l = '-ld3d11 -ldxgi -lwinmm -lpsapi -lgdi32 -lgdiplus -ldwmapi -lole32 -luuid -loleaut32 -lpdh -lshell32 -ladvapi32'.Split(' ')
    g++ @f -o "$t\engine_test.exe" tests\engine_test.cpp app\native\bloodcap.lib @l; if ($LASTEXITCODE) { exit 1 }; Copy-Item "$t\engine_test.exe" "$t\engine_extra.exe"
    g++ @f -o "$t\ui_test.exe" tests\ui_test.cpp @l; if ($LASTEXITCODE) { exit 1 }
    Copy-Item dist\BloodClip\bloodcap.dll $t; Copy-Item -Recurse -Force dist\BloodClip\assets $t; Copy-Item -Recurse -Force dist\BloodClip\* "$t\app"; if (Test-Path dist\BloodClip-Setup.exe) { Copy-Item dist\BloodClip-Setup.exe "$t\setup" }
}
$bad = 0; foreach ($x in 'engine_test', 'engine_extra', 'ui_test') {
    if (-not (Test-Path "$t\$x.exe")) { Write-Host "BloodClip tests: $t\$x.exe is missing. Run test.ps1 without -Prebuilt."; exit 3 }
    $p = Start-Process -FilePath "$t\$x.exe" -Wait -PassThru; $bad += $p.ExitCode }
Get-Content "$t\out\report.txt", "$t\out\report-extra.txt", "$t\out\report-ui.txt"; if ($bad) { exit $bad + 10 }; exit 0
