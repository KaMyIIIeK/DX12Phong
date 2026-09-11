param(
    [string]$SourceRoot = "C:\Users\maxim\OneDrive\Desktop\Trash\учеба\CG_Assets",
    [string]$ProjectRoot = (Join-Path $PSScriptRoot "..\Lab4")
)

$ErrorActionPreference = "Stop"
$source = (Resolve-Path $SourceRoot).Path
$dst = Join-Path $ProjectRoot "ExternalAssets\Sponza"
$texDst = Join-Path $dst "textures"
New-Item -ItemType Directory -Force -Path $texDst | Out-Null

$obj = Join-Path $source "Sponza.obj"
$mtl = Join-Path $source "Sponza.mtl"
if (!(Test-Path $obj)) { throw "Sponza.obj not found: $obj" }
if (!(Test-Path $mtl)) { throw "Sponza.mtl not found: $mtl" }

Write-Host "Copying Sponza.obj (~400 MB)..."
Copy-Item $obj (Join-Path $dst "Sponza.obj") -Force
Copy-Item $mtl (Join-Path $dst "Sponza.mtl") -Force

# HW2 uses BaseColor only. Keep original resolution; do not copy Normal/Roughness/Metalness.
$names = New-Object System.Collections.Generic.HashSet[string] ([System.StringComparer]::OrdinalIgnoreCase)
Get-Content $mtl | ForEach-Object {
    $line = $_.Trim()
    if ($line -match '^(?i)map_Kd\s+(.+)$') {
        $raw = $Matches[1].Trim()
        $file = [System.IO.Path]::GetFileName($raw.Replace('/', '\'))
        [void]$names.Add($file)
    }
}

$all = Get-ChildItem $source -Recurse -File
$index = @{}
foreach ($f in $all) { if (!$index.ContainsKey($f.Name)) { $index[$f.Name] = $f.FullName } }
$missing = @()
foreach ($name in $names) {
    if ($index.ContainsKey($name)) {
        Copy-Item $index[$name] (Join-Path $texDst $name) -Force
    } else {
        $missing += $name
    }
}

Write-Host "Copied BaseColor textures: $($names.Count - $missing.Count) / $($names.Count)"
if ($missing.Count) {
    Write-Warning ("Missing: " + ($missing -join ', '))
    exit 2
}
Write-Host "Portable Sponza prepared at: $dst"
