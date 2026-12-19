param(
    [ValidateSet('check', 'update')]
    [string]$Action = 'check',
    [string]$Version
)

$ErrorActionPreference = 'Stop'
$arguments = @($Action.ToLowerInvariant())
if ($Version) { $arguments += @('--version', $Version) }
& python "$PSScriptRoot/upstream.py" @arguments
exit $LASTEXITCODE
