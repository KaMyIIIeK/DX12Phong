param(
    [string]$AssetRoot = "C:\Users\maxim\OneDrive\Desktop\Trash\учеба\CG_Assets",
    [string]$TextureRoot = ""
)

$ErrorActionPreference = "Stop"

function Write-Ok($text)   { Write-Host "[OK]   $text" -ForegroundColor Green }
function Write-Warn($text) { Write-Host "[WARN] $text" -ForegroundColor Yellow }
function Write-Bad($text)  { Write-Host "[FAIL] $text" -ForegroundColor Red }

Write-Host ""
Write-Host "=== CG assets validation ===" -ForegroundColor Cyan
Write-Host "AssetRoot: $AssetRoot"

if (-not (Test-Path -LiteralPath $AssetRoot -PathType Container)) {
    Write-Bad "AssetRoot does not exist."
    exit 2
}
Write-Ok "AssetRoot exists."

$obj = Join-Path $AssetRoot "Sponza.obj"
$mtl = Join-Path $AssetRoot "Sponza.mtl"

if (Test-Path -LiteralPath $obj -PathType Leaf) {
    $sizeMb = [math]::Round((Get-Item -LiteralPath $obj).Length / 1MB, 1)
    Write-Ok "Sponza.obj found ($sizeMb MB)."
} else {
    Write-Bad "Sponza.obj not found."
}

if (Test-Path -LiteralPath $mtl -PathType Leaf) {
    $sizeKb = [math]::Round((Get-Item -LiteralPath $mtl).Length / 1KB, 1)
    Write-Ok "Sponza.mtl found ($sizeKb KB)."
} else {
    Write-Bad "Sponza.mtl not found."
}

if (-not (Test-Path -LiteralPath $obj -PathType Leaf) -or
    -not (Test-Path -LiteralPath $mtl -PathType Leaf)) {
    exit 3
}

# Read only the beginning of the large OBJ. We only need mtllib here.
$mtllib = $null
$reader = [System.IO.StreamReader]::new($obj)
try {
    for ($i = 0; $i -lt 200 -and -not $reader.EndOfStream; $i++) {
        $line = $reader.ReadLine()
        if ($line -match '^\s*mtllib\s+(.+?)\s*$') {
            $mtllib = $Matches[1].Trim()
            break
        }
    }
}
finally {
    $reader.Dispose()
}

if ($mtllib) {
    Write-Host "OBJ mtllib: $mtllib"
    if ([System.IO.Path]::GetFileName($mtllib) -ieq "Sponza.mtl") {
        Write-Ok "OBJ references Sponza.mtl."
    } else {
        Write-Warn "OBJ still references '$mtllib'. This is expected after simple renaming."
        Write-Host "       The renderer should fall back to the sibling Sponza.mtl; do not rewrite the 400 MB OBJ."
    }
} else {
    Write-Warn "No mtllib directive found in the first 200 OBJ lines."
}

# Parse texture references from the MTL.
$textureRefs = New-Object System.Collections.Generic.List[object]
$materialCount = 0

foreach ($line in [System.IO.File]::ReadLines($mtl)) {
    $trim = $line.Trim()
    if ($trim -match '^(?i)newmtl\s+') {
        $materialCount++
        continue
    }

    # Map commands used by Blender/Wavefront for the assignments we care about.
    if ($trim -match '^(?i)(map_Kd|map_Bump|bump|norm|map_Kn|disp|map_disp)\s+(.+)$') {
        $cmd = $Matches[1]
        $rest = $Matches[2].Trim()

        # Blender can put options before the filename. For these generated MTLs,
        # the final whitespace-delimited token is the image path.
        $tokens = $rest -split '\s+'
        if ($tokens.Count -gt 0) {
            $rawPath = $tokens[-1].Trim('"')
            $textureRefs.Add([pscustomobject]@{
                Command = $cmd
                RawPath = $rawPath
                FileName = [System.IO.Path]::GetFileName($rawPath.Replace('/', '\'))
            })
        }
    }
}

Write-Ok "MTL materials: $materialCount"
Write-Ok "Texture references in MTL: $($textureRefs.Count)"

$baseColorCount = @($textureRefs | Where-Object { $_.Command -ieq "map_Kd" }).Count
$normalCount = @($textureRefs | Where-Object {
    $_.Command -ieq "map_Bump" -or $_.Command -ieq "bump" -or
    $_.Command -ieq "norm" -or $_.Command -ieq "map_Kn"
}).Count
$dispCount = @($textureRefs | Where-Object {
    $_.Command -ieq "disp" -or $_.Command -ieq "map_disp"
}).Count

Write-Host "  BaseColor/diffuse: $baseColorCount"
Write-Host "  Normal/bump:       $normalCount"
Write-Host "  Displacement:      $dispCount"

if ([string]::IsNullOrWhiteSpace($TextureRoot)) {
    $TextureRoot = $AssetRoot
}
Write-Host "Texture search root: $TextureRoot"

if (-not (Test-Path -LiteralPath $TextureRoot -PathType Container)) {
    Write-Warn "TextureRoot does not exist. Texture resolution check skipped."
    Write-Host ""
    Write-Host "Run again with the original Intel texture directory, for example:"
    Write-Host '.\Check-CGAssets.ps1 -TextureRoot "D:\...\textures"' -ForegroundColor Cyan
    exit 4
}

# Index filenames once, so we do not recursively search for every material.
Write-Host "Indexing files under TextureRoot..." -ForegroundColor DarkGray
$fileIndex = @{}
Get-ChildItem -LiteralPath $TextureRoot -File -Recurse -ErrorAction SilentlyContinue | ForEach-Object {
    $key = $_.Name.ToLowerInvariant()
    if (-not $fileIndex.ContainsKey($key)) {
        $fileIndex[$key] = $_.FullName
    }
}

$uniqueRefs = $textureRefs | Group-Object FileName | ForEach-Object { $_.Group[0] }
$resolved = New-Object System.Collections.Generic.List[object]
$missing = New-Object System.Collections.Generic.List[object]

foreach ($ref in $uniqueRefs) {
    $name = $ref.FileName
    if ([string]::IsNullOrWhiteSpace($name)) { continue }

    $key = $name.ToLowerInvariant()
    if ($fileIndex.ContainsKey($key)) {
        $resolved.Add([pscustomobject]@{
            Command = $ref.Command
            FileName = $name
            ResolvedPath = $fileIndex[$key]
        })
    } else {
        $missing.Add($ref)
    }
}

Write-Host ""
Write-Host "=== Result ===" -ForegroundColor Cyan
Write-Ok "Resolved unique textures: $($resolved.Count)"

if ($missing.Count -eq 0) {
    Write-Ok "All texture filenames referenced by Sponza.mtl were found."
} else {
    Write-Warn "Missing unique textures: $($missing.Count)"
    $missing | Select-Object -First 30 Command, FileName | Format-Table -AutoSize
    if ($missing.Count -gt 30) {
        Write-Host "... and $($missing.Count - 30) more."
    }
}

# Report the most useful set for Lab 2.
$resolvedBase = @($resolved | Where-Object { $_.Command -ieq "map_Kd" })
Write-Host ""
Write-Host "Lab 2 BaseColor textures found: $($resolvedBase.Count)" -ForegroundColor Cyan
$resolvedBase | Select-Object -First 15 FileName, ResolvedPath | Format-Table -AutoSize
if ($resolvedBase.Count -gt 15) {
    Write-Host "... and $($resolvedBase.Count - 15) more."
}

Write-Host ""
Write-Host "Exit codes: 0 = validated; 2/3 = missing OBJ/MTL; 4 = TextureRoot missing."
if ($missing.Count -gt 0) { exit 5 }
exit 0
