param(
    [string]$Version = ""
)

$ErrorActionPreference = "Stop"
$root = $PSScriptRoot
$stage = Join-Path $root "release\staging"

if (-not $Version) {
    if ($env:GITHUB_REF_TYPE -eq "tag" -and $env:GITHUB_REF_NAME) {
        $Version = $env:GITHUB_REF_NAME
    } else {
        $prevEap = $ErrorActionPreference
        $ErrorActionPreference = "Continue"
        $Version = (& git -C $root describe --tags --abbrev=0 2>$null | Select-Object -First 1)
        $ErrorActionPreference = $prevEap
        if ($LASTEXITCODE -ne 0) { $Version = "" }
    }
}

$zipName = if ($Version) { "HLCC-$Version-win32.zip" } else { "HLCC-win32.zip" }
$zipPath = Join-Path $root "release\$zipName"

if (!(Test-Path (Join-Path $root "version.dll"))) {
    throw "version.dll not found. Run src\build.bat first."
}

if (Test-Path $stage) { Remove-Item -Recurse -Force $stage }
if (Test-Path $zipPath) { Remove-Item -Force $zipPath }

New-Item -ItemType Directory -Force -Path $stage, "$stage\hlcc", "$stage\hlcc\valve", "$stage\hlcc\gearbox", "$stage\hlcc\bshift" | Out-Null

Copy-Item -Force (Join-Path $root "version.dll"), (Join-Path $root "README.md"), (Join-Path $root "LICENSE") $stage
Copy-Item -Force (Join-Path $root "subtitles.ini") "$stage\hlcc"
Copy-Item -Force (Join-Path $root "valve\subtitles_ru.tsv"), (Join-Path $root "valve\subtitles_en.tsv"), (Join-Path $root "valve\titles_ru.tsv") "$stage\hlcc\valve"
Copy-Item -Force (Join-Path $root "gearbox\subtitles_ru.tsv"), (Join-Path $root "gearbox\subtitles_en.tsv"), (Join-Path $root "gearbox\titles_ru.tsv") "$stage\hlcc\gearbox"
Copy-Item -Force (Join-Path $root "bshift\subtitles_ru.tsv"), (Join-Path $root "bshift\subtitles_en.tsv"), (Join-Path $root "bshift\titles_ru.tsv") "$stage\hlcc\bshift"

Compress-Archive -Path "$stage\*" -DestinationPath $zipPath -CompressionLevel Optimal
Remove-Item -Recurse -Force $stage

Get-Item $zipPath | Select-Object FullName, Length
