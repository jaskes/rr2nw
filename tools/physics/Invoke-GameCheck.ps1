param(
    [Parameter(Mandatory)] [string] $Game,
    [Parameter(Mandatory)] [string[]] $GameArguments,
    [string] $StandardInput,
    [ref] $ExitCode
)

$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $false
$executable = (Resolve-Path -LiteralPath $Game).ProviderPath
$created = $false
# Holding the named handle also covers the gap between checking and launching.
$gate = [System.Threading.Mutex]::new($false, 'Local\RR2NW.GameplayCheck', [ref] $created)
try {
    if (-not $created) { throw 'Another RR2NW gameplay check is running.' }
    $session = (Get-Process -Id $PID).SessionId
    $name = [IO.Path]::GetFileNameWithoutExtension($executable)
    $clientNames = @($name, 'rr2nw', 'rr2nw_retail_unit_movement_admission') | Select-Object -Unique
    $clients = Get-Process -Name $clientNames -ErrorAction SilentlyContinue |
        Where-Object { $_.SessionId -eq $session }
    if ($clients) { throw "Game already running (PID $($clients.Id -join ', '))." }

    # A pipeline waits for a native GUI executable in both Windows PowerShell and pwsh.
    if ($PSBoundParameters.ContainsKey('StandardInput')) {
        $StandardInput | & $executable @GameArguments | Write-Output
    } else {
        & $executable @GameArguments | Write-Output
    }
    if ($PSBoundParameters.ContainsKey('ExitCode')) {
        $ExitCode.Value = $LASTEXITCODE
    } elseif ($LASTEXITCODE -ne 0) {
        throw "Game exited with code $LASTEXITCODE."
    }
} finally {
    $gate.Dispose()
}
