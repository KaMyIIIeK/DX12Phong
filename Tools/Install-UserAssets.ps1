param(
    [string]$AssetRoot = "C:\Users\maxim\OneDrive\Desktop\Trash\учеба\CG_Assets",
    [string]$ProjectRoot = ""
)

$ErrorActionPreference = "Stop"

function Write-Ok($s)   { Write-Host "[OK]   $s" -ForegroundColor Green }
function Write-Warn($s) { Write-Host "[WARN] $s" -ForegroundColor Yellow }
function Write-Bad($s)  { Write-Host "[FAIL] $s" -ForegroundColor Red }

if ([string]::IsNullOrWhiteSpace($ProjectRoot)) {
    $ProjectRoot = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
}

$lab3 = Join-Path $ProjectRoot "Lab4\Models\Lab3"
$lab4 = Join-Path $ProjectRoot "Lab4\Models\Lab4"
New-Item -ItemType Directory -Force -Path $lab3, $lab4 | Out-Null

$roots = New-Object System.Collections.Generic.List[string]
foreach ($r in @($AssetRoot, "$env:USERPROFILE\Downloads", "$env:USERPROFILE\Desktop", "$env:USERPROFILE\OneDrive\Desktop")) {
    if (-not [string]::IsNullOrWhiteSpace($r) -and (Test-Path -LiteralPath $r -PathType Container)) {
        if (-not $roots.Contains($r)) { $roots.Add($r) }
    }
}

function Find-FirstFile([string[]]$patterns) {
    foreach ($root in $roots) {
        foreach ($pattern in $patterns) {
            $top = Get-ChildItem -LiteralPath $root -File -Filter $pattern -ErrorAction SilentlyContinue | Select-Object -First 1
            if ($top) { return $top.FullName }
        }
    }
    foreach ($root in $roots) {
        foreach ($pattern in $patterns) {
            $deep = Get-ChildItem -LiteralPath $root -File -Recurse -Filter $pattern -ErrorAction SilentlyContinue | Select-Object -First 1
            if ($deep) { return $deep.FullName }
        }
    }
    return $null
}

function Copy-Canonical([string]$label, [string[]]$patterns, [string]$destination, [bool]$required = $true) {
    $src = Find-FirstFile $patterns
    if (-not $src) {
        if ($required) { Write-Bad "$label not found. Patterns: $($patterns -join ', ')" }
        else { Write-Warn "$label not found (optional)." }
        return $false
    }
    Copy-Item -LiteralPath $src -Destination $destination -Force
    Write-Ok "$label <- $src"
    return $true
}

Write-Host ""
Write-Host "=== Install user models for CG Labs v4 ===" -ForegroundColor Cyan
Write-Host "ProjectRoot: $ProjectRoot"
Write-Host "Search roots:"
$roots | ForEach-Object { Write-Host "  $_" }
Write-Host ""

$ok = $true
$ok = (Copy-Canonical "CavePlatform OBJ" @("CavePlatform1_Obj.obj", "CavePlatform1_Obj(1).obj", "CavePlatform1_Obj*.obj") (Join-Path $lab3 "CavePlatform1_Obj.obj") $true) -and $ok
Copy-Canonical "CavePlatform MTL" @("CavePlatform1_Obj.mtl", "CavePlatform1_Obj(1).mtl", "CavePlatform1_Obj*.mtl") (Join-Path $lab3 "CavePlatform1_Obj.mtl") $false | Out-Null

# Textures are already bundled in the archive, but replace them with originals if found locally.
Copy-Canonical "Cave BaseColor" @("CavePlatform1_Base_BaseColor.png", "CavePlatform1_Base_BaseColor(1).png") (Join-Path $lab3 "CavePlatform1_Base_BaseColor.png") $false | Out-Null
Copy-Canonical "Cave Normal" @("CavePlatform1_Base_Normal.png", "CavePlatform1_Base_Normal(2).png", "CavePlatform1_Base_Normal(3).png") (Join-Path $lab3 "CavePlatform1_Base_Normal.png") $false | Out-Null
Copy-Canonical "Cave Height" @("CavePlatform1_Base_Height.png", "CavePlatform1_Base_Height(1).png") (Join-Path $lab3 "CavePlatform1_Base_Height.png") $false | Out-Null

$ok = (Copy-Canonical "Cottage OBJ" @("Cottage_FREE.obj", "Cottage_FREE(1).obj", "Cottage_FREE*.obj") (Join-Path $lab4 "Cottage_FREE.obj") $true) -and $ok
Copy-Canonical "Cottage MTL" @("Cottage_FREE.mtl", "Cottage_FREE(1).mtl", "Cottage_FREE*.mtl") (Join-Path $lab4 "Cottage_FREE.mtl") $false | Out-Null

Write-Host ""
if ($ok) {
    Write-Ok "Required user OBJ models are installed."
    Write-Host "You can now open Lab4.sln, Rebuild Solution, and run with F5." -ForegroundColor Cyan
    exit 0
}

Write-Bad "One or more required OBJ models were not found."
Write-Host "Put the missing downloaded files into $AssetRoot and run this script again." -ForegroundColor Yellow
exit 2
