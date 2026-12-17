param(
    [Parameter(Mandatory)] [string] $DataRoot,
    [Parameter(Mandatory)] [string] $PlacementPack,
    [uint32[]] $Seed = @(2711, 7439),
    [string] $Lab = "$PSScriptRoot/../../build/windows-msvc-x86/src/movement_lab/RelWithDebInfo/rr2nw_retail_unit_movement_admission.exe",
    [ValidateRange(1, 1000)] [uint32[]] $ReferenceRadius = @(32, 64),
    [switch] $RoutesOnly,
    [string] $OutputDirectory = "$PSScriptRoot/../../build/physics-admission/fleet-$([guid]::NewGuid())"
)

$ErrorActionPreference = 'Stop'
$exe = (Resolve-Path -LiteralPath $Lab).ProviderPath
$data = (Resolve-Path -LiteralPath $DataRoot).ProviderPath
$pack = (Resolve-Path -LiteralPath $PlacementPack).ProviderPath
$results = New-Item -ItemType Directory -Path $OutputDirectory

function Test-Course([string] $level, [string] $name, [string[]] $options) {
    $log = Join-Path $results.FullName "$level-$name.log"
    # Preserve diagnostics from failed courses and continue with the other profiles.
    $code = 0
    $arguments = @((Join-Path $data "Level.$level")) + $options
    & "$PSScriptRoot/Invoke-GameCheck.ps1" -Game $exe -GameArguments $arguments -ExitCode ([ref]$code) *> $log
    Write-Host "$level $name exit=$code  $log"
    return $code
}

$failed = 0
foreach ($level in '01D','01N','02D','02N','03N','04D','05D','06N','07N') {
    if ($RoutesOnly) {
        foreach ($value in $Seed) {
            $failed += [int]((Test-Course $level "routes-$value" @("--fleet-routes=$value", '--mod-dir', $pack)) -ne 0)
        }
        continue
    }
    foreach ($radius in $ReferenceRadius) {
        $name = if ($radius -eq 32) { 'reference' } else { "reference-$radius" }
        $failed += [int]((Test-Course $level $name @("--fleet-reference=$radius", '--mod-dir', $pack)) -ne 0)
    }
    foreach ($value in $Seed) {
        $failed += [int]((Test-Course $level "survey-$value" @("--fleet-mobility=$value", '--mod-dir', $pack)) -ne 0)
    }
}
if (-not $RoutesOnly) {
    $failed += [int]((Test-Course '05D' 'shore' @('--mount-shore', '--mod-dir', $pack)) -ne 0)
    $failed += [int]((Test-Course '01N' 'rail' @('--guideway-course', '--mod-dir', $pack)) -ne 0)
}
if ($failed) { throw "$failed fleet checks require review. Logs in $($results.FullName)" }
