# Builds BloodClip on Windows into dist\.
#   build.ps1                 engine, app and icon        build.ps1 -SkipEngine    reuse the built bloodcap.dll
#   build.ps1 -Package        also the zip and installer  build.ps1 -PackageOnly   zip what is already in dist, no compilers needed
# Exit codes: 0 done, 1 build failed, 2 a tool is missing, 3 a needed file is missing.
param([switch]$SkipEngine, [switch]$Package, [switch]$PackageOnly)
$ErrorActionPreference = 'Stop'; Set-Location -LiteralPath $PSScriptRoot
function Stop-With($code, $text) { Write-Host "BloodClip build: $text"; exit $code }
function Need($name, $why) { if (-not (Get-Command $name -ErrorAction SilentlyContinue)) { Stop-With 2 "'$name' was not found on PATH. $why" } }
function Run { $c, $a = $args; & $c @a; if ($LASTEXITCODE) { Stop-With 1 "$c failed with exit code $LASTEXITCODE" } }
function Newer($out, $in) { (Test-Path -LiteralPath $out) -and -not (Get-ChildItem $in | Where-Object { $_.LastWriteTime -gt (Get-Item -LiteralPath $out).LastWriteTime }) }
$app = 'dist\BloodClip'; $payload = 'BloodClip.exe', 'bloodcap.dll', 'assets\logo.rgba', 'README.md', 'LICENSES.txt', 'assets\sounds\saved.wav', 'assets\sounds\failed.wav', 'assets\sounds\started.wav', 'assets\sounds\paused.wav', 'assets\sounds\mic.wav'
function Zip { foreach ($f in $payload) { if (-not (Test-Path -LiteralPath "$app\$f")) { Stop-With 3 "$app\$f is missing. Run build.ps1 first." } }; Remove-Item -Force dist\BloodClip-portable.zip -ErrorAction SilentlyContinue; Compress-Archive -Path $app -DestinationPath dist\BloodClip-portable.zip; Write-Host 'Packed dist\BloodClip-portable.zip' }
if ($PackageOnly) { Zip; exit 0 }

Need blood 'Install Blood 0.0.28 from https://blood-lang.org and open a new terminal.'
$v = "$(& blood --version)"; if ($v -notmatch '0\.0\.28') { Write-Warning "This project is pinned to Blood 0.0.28, found: $v" }
if (-not $SkipEngine) { foreach ($t in 'g++', 'windres') { Need $t 'Install MinGW-w64 (g++ 13 or newer), or use -SkipEngine with a prebuilt bloodcap.dll.' } }
New-Item -ItemType Directory -Force build, "$app\assets\sounds", app\native | Out-Null
$libs = '-ld3d11 -ldxgi -lmfplat -lmfreadwrite -lmfuuid -lmf -lole32 -loleaut32 -luuid -lruntimeobject -lwinmm -lavrt -lgdiplus -lgdi32 -lcomctl32 -ldwmapi -lpdh -lpsapi -lshell32 -lshlwapi -ladvapi32 -lstrmiids -lsapi -lpropsys -lksuser -luser32 -lshcore'.Split(' ')
$flags = '-std=c++17 -O2 -D_WIN32_WINNT=0x0A00 -DWINVER=0x0A00 -DNTDDI_VERSION=0x0A00000C -DUNICODE -D_UNICODE'.Split(' ')
if (-not $SkipEngine) {
    # Only sources newer than their object are compiled again; a header change rebuilds everything.
    Push-Location engine; if (-not (Newer '..\build\res.o' 'res.rc')) { Run windres res.rc -O coff -o ..\build\res.o }
    $obj = foreach ($f in 'capture', 'audio', 'save', 'shell', 'feedback', 'voice', 'library', 'player', 'api') { $o = "..\build\$f.o"; if (-not (Newer $o @("$f.cpp", '*.h'))) { Run g++ @flags -I. -c "$f.cpp" -o $o | Out-Host }; $o }
    Run g++ -shared -static -s -o ..\build\bloodcap.dll @obj ..\build\res.o '-Wl,--out-implib,..\build\bloodcap.lib' @libs; Pop-Location
    Copy-Item build\bloodcap.lib app\native\; Copy-Item build\bloodcap.dll "$app\"
}
if (-not (Test-Path "$app\bloodcap.dll")) { Stop-With 3 "$app\bloodcap.dll is missing. Run without -SkipEngine once." }
Run blood build bloodclip.main -o "$app\BloodClip.exe"
Copy-Item assets\logo.rgba "$app\assets\"; Copy-Item assets\sounds\*.wav "$app\assets\sounds\"; Copy-Item README.md, LICENSES.txt "$app\"
if (Get-Command g++ -ErrorAction SilentlyContinue) {
    Run gcc -O2 -static -s -o build\seticon.exe tools\seticon.c; Run build\seticon.exe "$app\BloodClip.exe" assets\bloodclip.ico
    if ($Package) {
        $f = '-std=c++17 -O2 -static -s -mwindows -municode -D_WIN32_WINNT=0x0A00'.Split(' '); $l = '-lole32 -luuid -lshell32 -lcomctl32'.Split(' ')
        Push-Location tools; Run windres uninstaller.rc -O coff -o ..\build\uninstaller.o; Pop-Location; Run g++ @f -o build\Uninstall.exe tools\installer.cpp build\uninstaller.o @l
        Push-Location tools; Run windres installer.rc -O coff -o ..\build\installer.o; Pop-Location; Run g++ @f -o dist\BloodClip-Setup.exe tools\installer.cpp build\installer.o @l
    }
} elseif ($Package) { Stop-With 2 "'g++' was not found on PATH. The installer needs MinGW-w64." }
if ($Package) { Zip }
Write-Host "Done: $app\BloodClip.exe"
