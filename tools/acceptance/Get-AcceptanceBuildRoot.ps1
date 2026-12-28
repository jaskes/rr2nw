# Keep the optional Win32 control separate from the native game.
$arch = $env:RR2NW_ACCEPTANCE_ARCH
if (!$arch) { $arch = 'x64' }
if ($arch -notin 'x64', 'x86') { throw "Invalid RR2NW_ACCEPTANCE_ARCH value $arch" }
$root = (Resolve-Path -LiteralPath "$PSScriptRoot/../..").ProviderPath
Join-Path $root "build\windows-msvc-$arch"
