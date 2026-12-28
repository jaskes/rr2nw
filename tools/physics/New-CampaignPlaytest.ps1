# Build a local playtest from the owner's retail data. Do not ship the generated files.
param(
    [Parameter(Mandatory)] [string] $DataRoot,
    [Parameter(Mandatory)] [string] $Destination,
    [string] $Game = "$PSScriptRoot/../../build/windows-msvc-x64/RelWithDebInfo/rr2nw.exe",
    [string] $Navigation
)

$ErrorActionPreference = 'Stop'
$source = (Resolve-Path -LiteralPath $Game).ProviderPath
$data = (Resolve-Path -LiteralPath $DataRoot).ProviderPath
$python = (Get-Command python -CommandType Application | Select-Object -First 1).Source
if (-not $python) { throw 'Python is required to build the placement pack.' }
if (-not (Test-Path -LiteralPath $source -PathType Leaf)) { throw "Expected a game executable at $source" }
if (-not (Test-Path -LiteralPath (Join-Path $data 'Level.02N') -PathType Container)) {
    throw "Expected the retail data root at $data"
}

# Exclusive creation keeps retries and test saves away from an existing installation.
$destinationPath = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Destination)
if (Test-Path -LiteralPath $destinationPath) { throw "Destination $destinationPath already exists." }
$root = (New-Item -ItemType Directory -Path $destinationPath).FullName
$exe = Join-Path $root 'rr2nw.exe'
Copy-Item -LiteralPath $source -Destination $exe
$pack = Join-Path $root 'placement'
$navArgs = @()
if ($Navigation) { $navArgs = @('--navigation', (Resolve-Path -LiteralPath $Navigation).ProviderPath) }
& $python -B "$PSScriptRoot/build_campaign_placement_pack.py" $data $pack @navArgs
if ($LASTEXITCODE -ne 0) { throw 'Could not build the campaign placement pack.' }
$manifest = Get-Content -LiteralPath (Join-Path $pack 'mod.json') -Encoding UTF8 -Raw | ConvertFrom-Json
$slots = Join-Path $root 'saves-s02'

function Invoke-CampaignStep([string] $Step, [string] $Project, [string[]] $Options, [string] $Expected) {
    $log = (New-Item -ItemType Directory -Path (Join-Path $root "checks/$Step")).FullName
    $gameArgs = @(
        '--new-movement', '--data-dir', $data, '--mod-dir', $pack,
        '--start-level', 'Level.02N', '--skip-level-briefing',
        '--mission-center', 'Magician.Recruit.0', '--mission-project', $Project,
        '--save-dir', $slots, '--settings-file', (Join-Path $log 'settings.ini'),
        '--diagnostics-dir', $log
    ) + $Options
    & "$PSScriptRoot/Invoke-GameCheck.ps1" -Game $exe -GameArguments $gameArgs *> (Join-Path $log 'console.log')
    $startup = Get-Content -LiteralPath (Join-Path $log 'rr2nw-startup.log') -Encoding UTF8
    foreach ($line in @('graph_output=offscreen', 'runtime_shutdown=clean', 'new_movement=1',
                         "mod_version=$($manifest.version)", $Expected)) {
        if ($startup -cnotcontains $line) { throw "$Step missing $line. See $log" }
    }
}

Push-Location -LiteralPath $root
try {
    # These checks supply the completion conditions. They do not play the two missions.
    Invoke-CampaignStep 'A13' 'ProjectA13' @('--mission-no-reward-result-smoke', '--save-slot', '1') `
        'mission_no_reward_project=ProjectA13/ProjectA19'
    Invoke-CampaignStep 'A19' 'ProjectA19' @('--mission-no-reward-result-smoke', '--load-slot', '1', '--save-slot', '2') `
        'mission_no_reward_project=ProjectA19/ProjectS02'
    Invoke-CampaignStep 'fresh' 'ProjectA19' @('--mission-no-reward-fresh-smoke', '--load-slot', '2',
        '--mission-next-project', 'ProjectS02') 'mission_no_reward_fresh_identity=Magician.Recruit.0/ProjectA19/ProjectS02'
} finally {
    Pop-Location
}
foreach ($slot in 'Slot0.rr2save', 'Slot1.rr2save') {
    if ((Get-Item -LiteralPath (Join-Path $slots $slot)).Length -eq 0) { throw "Empty campaign save $slot" }
}

$shell = New-Object -ComObject WScript.Shell
$common = '--new-movement --prefer-qhd --data-dir "' + $data + '" --mod-dir "placement" --settings-file "settings.ini"'
$campaign = $common + ' --save-dir "saves"'
$profiles = [ordered]@{
    'кампания' = $campaign
    'кампания 640x480' = $campaign.Replace('--prefer-qhd ', '').Replace('"settings.ini"', '"settings-software.ini"')
    'S02 после A19' = $common + ' --start-level Level.02N --load-slot 2 --save-dir "saves-s02"'
}
foreach ($level in '01D','01N','02D','02N','03N','04D','05D','06N','07N') {
    $profiles["карта $level"] = $campaign + " --start-level Level.$level"
}
& $python -B "$PSScriptRoot/build_campaign_placement_pack.py" $data (Join-Path $root 'bridge') --bridge-view @navArgs
if ($LASTEXITCODE -ne 0) { throw 'Could not build the 02N bridge view.' }
$profiles['повозки у моста'] = $common.Replace('"placement"', '"bridge"') +
    ' --start-level Level.02N --skip-level-briefing --save-dir "saves-bridge"'
foreach ($name in $profiles.Keys) {
    $path = Join-Path $root "Играть — $name.lnk"
    $link = $shell.CreateShortcut($path)
    $link.TargetPath = $exe
    $link.WorkingDirectory = $root
    $link.Arguments = $profiles[$name]
    $link.Save()
    $saved = $shell.CreateShortcut($path)
    if ($saved.TargetPath -ne $exe -or $saved.WorkingDirectory -ne $root -or $saved.Arguments -cne $profiles[$name]) {
        throw "Shortcut verification failed for $path"
    }
}
Write-Output "Local playtest ready at $root"
