#Requires -Version 7.0
[CmdletBinding()]
param(
    [string]$BuildDirectory = 'build/cmake',
    [string]$ReleaseDirectory = 'build/release',
    [string]$UiTemplateArchive,
    [string]$SdkArchive,
    [switch]$Force
)
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$packager = Join-Path $PSScriptRoot '../tools/package-abi-release.py'
$packagerArguments = @(
    $packager, "--build-directory=$BuildDirectory", "--release-directory=$ReleaseDirectory"
)
if ($PSBoundParameters.ContainsKey('UiTemplateArchive')) {
    $packagerArguments += "--ui-template-archive=$UiTemplateArchive"
}
if ($PSBoundParameters.ContainsKey('SdkArchive')) {
    $packagerArguments += "--sdk-archive=$SdkArchive"
}
if ($Force) { $packagerArguments += '--force' }
& python @packagerArguments
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
