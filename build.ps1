# Builds chocobo-racing.exe and ChocoboRacingLauncher.exe with llvm-mingw (clang), and
# copies what is needed to play into a folder of its own. tools\generate.py comes first.
#
#   .\build.ps1                          toolchain found automatically
#   .\build.ps1 -Toolchain D:\llvm-mingw toolchain given explicitly
#   .\build.ps1 -OutDir D:\out           output folder (default: .\build, git-ignored)
#   .\build.ps1 -DistDir D:\game         folder to play from (default: .\dist, git-ignored)
#
# Toolchain lookup order: -Toolchain, $env:LLVM_MINGW, C:\llvm-mingw\*, PATH.
# Works with Windows PowerShell 5.1 and PowerShell 7.
param(
    [string]$Toolchain = $env:LLVM_MINGW,
    [string]$OutDir = (Join-Path $PSScriptRoot 'build'),
    [string]$DistDir = (Join-Path $PSScriptRoot 'dist')
)
$ErrorActionPreference = 'Stop'

function Find-Toolchain([string]$hint) {
    if ($hint) {
        foreach ($d in @((Join-Path $hint 'bin'), $hint)) {
            if (Test-Path (Join-Path $d 'clang++.exe')) { return $d }
        }
        throw "clang++.exe not found in '$hint'"
    }
    $installed = Get-ChildItem 'C:\llvm-mingw\*\bin\clang++.exe' -ErrorAction SilentlyContinue |
                 Sort-Object FullName -Descending | Select-Object -First 1
    if ($installed) { return $installed.DirectoryName }
    $inPath = Get-Command 'clang++.exe' -ErrorAction SilentlyContinue
    if ($inPath) { return (Split-Path $inPath.Source) }
    throw 'llvm-mingw not found: pass -Toolchain <folder> or set LLVM_MINGW'
}

$cSources = @(
    'main.c'
    'settings.c'
    'settings_file.c'
    'engine/core/core.c'
    'engine/core/memory.c'
    'engine/core/platform_win32.c'
    'engine/core/audio_win32.c'
    'engine/core/input_win32.c'
    'engine/core/timing.c'
    'engine/gpu/gpu.c'
    'engine/gpu/frame_pacer.c'
    'engine/gpu/hires.c'
    'engine/gpu/overlay.c'
    'engine/gte/gte.c'
    'engine/gte/gte_intrinsics.c'
    'engine/spu/spu.c'
    'engine/cdrom/cdrom.c'
    'engine/pad/pad.c'
    'engine/pad/sony_hid.c'
    'formats/tim.c'
    'formats/iso9660.c'
    'game/game.c'
    'runtime/ps1_runtime.c'
    'runtime/ps1_cdrom.c'
    'runtime/ps1_mdec.c'
    'runtime/ps1_gpu.c'
    'runtime/ps1_sio.c'
    'runtime/ps1_memcard.c'
    'runtime/ps1_spu.c'
    'runtime/ps1_xa.c'
    'runtime/ps1_gte.c'
    'runtime/ps1_widescreen.c'
    'runtime/ps1_fps60.c'
    'runtime/ps1_menu60.c'
    'runtime/ps1_subpixel.c'
    'runtime/ps1_draw_distance.c'
    'runtime/ps1_graphics_menu.c'
    'runtime/ps1_unlock.c'
    'runtime/ps1_racers.c'
    'runtime/ps1_speed_unit.c'
    'runtime/ps1_racers_results.c'
    'runtime/mips_interp.c'
)
$cppSources = @(
    'runtime/recompiled_out.cpp'
    'runtime/ps1_runtime_macros.cpp'
)
$launcherSources = @(
    'launcher/launcher.c'
    'launcher/theme.c'
    'launcher/disc_check.c'
)
$launcherShared = @('settings_file.o', 'iso9660.o')     # compiled for the game
$warnings = @('-Wall', '-Wextra', '-Wno-unused-parameter', '-Wno-unused-label',
              '-Wno-unused-variable', '-Wno-sign-compare')

$bin    = Find-Toolchain $Toolchain
$cc     = Join-Path $bin 'clang.exe'
$cxx    = Join-Path $bin 'clang++.exe'
$src    = Join-Path $PSScriptRoot 'src'
$objDir = Join-Path $OutDir 'obj'
$rc       = Join-Path $bin 'x86_64-w64-mingw32-windres.exe'
$exe      = Join-Path $OutDir 'chocobo-racing.exe'
$launcher = Join-Path $OutDir 'ChocoboRacingLauncher.exe'
if (-not (Test-Path (Join-Path $src 'runtime/recompiled_out.cpp'))) {
    throw 'src\runtime\recompiled_out.cpp is missing. Make it from your own disc: python tools\generate.py "<Chocobo Racing (USA).bin>"'
}
New-Item -ItemType Directory -Force -Path $objDir | Out-Null
Write-Host "Toolchain: $bin"

function Invoke-Compile([string]$compiler, [string[]]$flags, [string]$file) {
    $obj = Join-Path $objDir ([IO.Path]::GetFileNameWithoutExtension($file) + '.o')
    Write-Host "  $file"
    # PowerShell 5.1 turns warnings on stderr into terminating errors when the output
    # is redirected (NativeCommandError): only the exit code tells a failure here.
    $ErrorActionPreference = 'Continue'
    & $compiler "-I$src" @flags @warnings -c (Join-Path $src $file) -o $obj | Out-Host
    if ($LASTEXITCODE -ne 0) { throw "Compile failed: $file" }
    return $obj
}
# Icon and manifest. Run from the folder of the .rc, whose files are named relative to it.
function Invoke-Resource([string]$name) {
    $obj = Join-Path $objDir ($name + '_res.o')
    Write-Host "  res/$name.rc"
    $ErrorActionPreference = 'Continue'
    Push-Location (Join-Path $src 'res')
    try { & $rc "$name.rc" $obj | Out-Host } finally { Pop-Location }
    if ($LASTEXITCODE -ne 0) { throw "Resource compile failed: $name.rc" }
    return $obj
}
# -static: the exe needs only the DLLs that come with Windows.
function Invoke-Link([string]$compiler, [string[]]$files, [string]$target, [string[]]$options) {
    $ErrorActionPreference = 'Continue'
    & $compiler -static @files -o $target @options | Out-Host
    if ($LASTEXITCODE -ne 0) { throw "Link failed: $target" }
    Write-Host "Built: $target"
}

$objects = @()
foreach ($f in $cSources)   { $objects += Invoke-Compile $cc  @('-O2', '-std=c11')   $f }
foreach ($f in $cppSources) { $objects += Invoke-Compile $cxx @('-O1', '-std=c++17') $f }
$objects += Invoke-Resource 'game'
Invoke-Link $cxx $objects $exe @('-lglu32', '-lopengl32', '-lgdi32', '-luser32', '-lshell32', '-lwinmm', '-lhid', '-lm')

$objects = @($launcherShared | ForEach-Object { Join-Path $objDir $_ })
foreach ($f in $launcherSources) {
    $objects += Invoke-Compile $cc @('-O2', '-std=c11', '-DUNICODE', '-D_UNICODE', '-D_WIN32_WINNT=0x0A00') $f
}
$objects += Invoke-Resource 'launcher'
Invoke-Link $cc $objects $launcher @('-municode', '-mwindows', '-s', '-lcomctl32', '-lcomdlg32', '-lshell32',
                                     '-lgdiplus', '-ldwmapi', '-lbcrypt')

# Only what is needed to play. Whatever else is there (saves, settings) is not touched.
# chocobo-racing.exe contains the program of the game: this folder is not to be shared.
New-Item -ItemType Directory -Force -Path $DistDir | Out-Null
$files = @($launcher, $exe, (Join-Path $src 'launcher/README.txt'), (Join-Path $PSScriptRoot 'recomplauncher.json'))
Copy-Item $files $DistDir -Force
Write-Host "Ready to play: $DistDir (made from your disc: do not share it)"
