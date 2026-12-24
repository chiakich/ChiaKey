# Builds chiakey-commit.exe and installs a V2 lexicon package for it.
#
#   powershell -ExecutionPolicy Bypass -File Scripts\build-chiakey-commit.ps1 [-Package DIR]
#
# Needs CMake and the Visual Studio C++ build tools. Without -Package it
# downloads the latest signed release; -Package installs a local dev build
# (an unpacked folder whose manifest says version "dev").
param(
  [string]$Package = "",
  [string]$Out = ""
)
# Not "Stop": Windows PowerShell 5.1 turns a native tool's stderr into an error
# when output is redirected, and CMake and the package tool both write there.
$ErrorActionPreference = "Continue"
$repo = Split-Path -Parent $PSScriptRoot
if (-not $Out) { $Out = Join-Path $repo "build\chiakey-commit" }
$build = Join-Path $Out "cmake"
$root = Join-Path $Out "LexiconV2"
$scratch = Join-Path $Out "scratch"
$resources = Join-Path $repo "ChiaKey-Source"

cmake -S (Join-Path $resources "Frameworks\ChiaKeyCore") -B $build -DBUILD_TESTING=ON -DCHIAKEY_ENGINE_TESTS=OFF -DCMAKE_BUILD_TYPE=Release
if ($LASTEXITCODE) { exit $LASTEXITCODE }
cmake --build $build --config Release --target chiakey_commit chiakey_lexicon_package_tool
if ($LASTEXITCODE) { exit $LASTEXITCODE }

# Release\ under Visual Studio generators, the build folder itself under Ninja
function Find-Built([string]$name) {
  $found = Get-ChildItem -Path $build -Recurse -Filter $name -File |
    Where-Object { $_.FullName -notmatch "\\CMakeFiles\\" } |
    Sort-Object LastWriteTime -Descending | Select-Object -First 1
  if (-not $found) { Write-Error "$name was not built"; exit 1 }
  return $found.FullName
}
$tool = Find-Built "chiakey_lexicon_package_tool.exe"
$exe = Find-Built "chiakey-commit.exe"
New-Item -ItemType Directory -Force -Path $root, $scratch | Out-Null
if ($Package) {
  & $tool install-dev --root $root --from $Package --resources $resources --scratch $scratch
} else {
  & $tool update --root $root --resources $resources --scratch $scratch
}
# update: 3 means nothing newer is due, which is fine when one is installed
if ($LASTEXITCODE -ne 0 -and $LASTEXITCODE -ne 3) { exit $LASTEXITCODE }
& $tool status --root $root
if ($LASTEXITCODE) { exit $LASTEXITCODE }

Write-Host ""
Write-Host "Run (one row per stdin line, an empty folder for --writable):"
Write-Host "  `"$exe`" --resources `"$resources`" --package-root `"$root`" --writable <empty folder>"
