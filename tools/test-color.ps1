# Tests of the color management: Release build, ctest (CoreTests and
# ColorPipelineTests, GPU against CPU) and a real export checked with ffprobe.
# Exit code 0 only when everything passes.
#
# Usage: powershell -ExecutionPolicy Bypass -File tools\test-color.ps1
# The export opens EffeXis for a few seconds.

$ErrorActionPreference = "Stop"

$root = Split-Path -Parent $PSScriptRoot
$build = Join-Path $root "out\build\x64-Release"
$bin = Join-Path $build "bin"
$ffmpegDir = Join-Path $root "3rdparty\ffmpeg\win64\bin"
$work = Join-Path ([IO.Path]::GetTempPath()) "EffeXisColorTests"

function Stop-Test([string]$message) {
    Write-Host "FAILED: $message"
    exit 1
}

# The MSVC environment, when the shell does not have it.
if (-not (Get-Command cl.exe -ErrorAction SilentlyContinue)) {
    $vcvars = Get-ChildItem "${env:ProgramFiles(x86)}\Microsoft Visual Studio\2022\*\VC\Auxiliary\Build\vcvars64.bat",
        "$env:ProgramFiles\Microsoft Visual Studio\2022\*\VC\Auxiliary\Build\vcvars64.bat" -ErrorAction SilentlyContinue |
        Select-Object -First 1

    if (-not $vcvars) { Stop-Test "Visual Studio 2022 build tools not found" }

    cmd /c "`"$($vcvars.FullName)`" >nul 2>&1 && set" | ForEach-Object {
        if ($_ -match "^([^=]+)=(.*)$") { Set-Item -Path "Env:$($matches[1])" -Value $matches[2] }
    }
}

if (-not (Test-Path (Join-Path $build "CMakeCache.txt"))) {
    cmake -S $root -B $build -G Ninja -DCMAKE_BUILD_TYPE=Release
    if ($LASTEXITCODE -ne 0) { Stop-Test "configure" }
}

Write-Host "== Build (Release)"
cmake --build $build
if ($LASTEXITCODE -ne 0) { Stop-Test "build (is EffeXis open? close it and run again)" }

Write-Host "== ctest"
ctest --test-dir $build --output-on-failure
if ($LASTEXITCODE -ne 0) { Stop-Test "ctest" }

Write-Host "== Color pipeline, measures"
& (Join-Path $bin "QuickEditColorTests.exe")
if ($LASTEXITCODE -ne 0) { Stop-Test "color pipeline tests" }

Write-Host "== Real export"
New-Item -ItemType Directory -Force $work | Out-Null
$video = Join-Path $work "source.mp4"
$project = Join-Path $work "export.qep"
$output = Join-Path $work "export.mp4"
Remove-Item $video, $project, $output -Force -ErrorAction SilentlyContinue

& (Join-Path $ffmpegDir "ffmpeg.exe") -hide_banner -loglevel error -f lavfi -i "testsrc2=size=256x144:rate=30:duration=1" -pix_fmt yuv420p $video
if ($LASTEXITCODE -ne 0) { Stop-Test "could not make the source video" }

& (Join-Path $bin "QuickEditColorTests.exe") --export-project $video $project
if ($LASTEXITCODE -ne 0) { Stop-Test "could not write the export project" }

# EffeXis.exe is a window application: waited for, with a limit. Its settings
# folder is in the work folder, so that the user's own settings and recent
# projects are not touched.
$appData = $env:APPDATA
$env:APPDATA = Join-Path $work "appdata"

try {
    $process = Start-Process (Join-Path $bin "EffeXis.exe") -ArgumentList "`"$project`"", "--export", "`"$output`"" -PassThru

    if (-not $process.WaitForExit(120000)) {
        Stop-Process -Id $process.Id -Force
        Stop-Test "the export did not end in 120 s"
    }
}
finally {
    $env:APPDATA = $appData
}

if (-not (Test-Path $output)) { Stop-Test "the export wrote no file" }

$probe = & (Join-Path $ffmpegDir "ffprobe.exe") -v error -select_streams v:0 `
    -show_entries "stream=codec_name,width,height,color_primaries,color_transfer,color_space:format=duration" -of default=noprint_wrappers=1 $output
$values = @{}
$probe | ForEach-Object { if ($_ -match "^([^=]+)=(.*)$") { $values[$matches[1]] = $matches[2] } }
$probe | ForEach-Object { Write-Host "  $_" }

$duration = [double]::Parse($values["duration"], [Globalization.CultureInfo]::InvariantCulture)

if ([Math]::Abs($duration - 1.0) -gt 0.1) { Stop-Test "duration $duration s, expected 1 s" }
if ($values["width"] -ne "256" -or $values["height"] -ne "144") { Stop-Test "size $($values['width'])x$($values['height']), expected 256x144" }
if ($values["color_primaries"] -ne "bt2020") { Stop-Test "color_primaries $($values['color_primaries']), expected bt2020" }
if ($values["color_transfer"] -ne "smpte2084") { Stop-Test "color_transfer $($values['color_transfer']), expected smpte2084" }

Write-Host "[export] file exists, duration $duration s, color_primaries=bt2020, color_trc=smpte2084"
Write-Host "ALL COLOR TESTS PASSED"
exit 0
