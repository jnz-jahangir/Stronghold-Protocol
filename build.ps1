#Requires -Version 7.0
[CmdletBinding()]
param(
  [string]$Version,
  [ValidateRange(1, 2100000000)]
  [int]$AndroidVersionCode,
  [string]$Sdk,
  [string]$Ndk,
  [string]$Jdk,
  [string]$CMake,
  [string]$Iscc,
  [string]$WebView2Installer,
  [switch]$AllowDirty
)

$ErrorActionPreference = 'Stop'
$Repo = $PSScriptRoot
if (!$Version) {
  $Version = (Get-Content -LiteralPath "$Repo/package.json" -Raw | ConvertFrom-Json).version
}
if ($Version -cnotmatch '\A(0|[1-9][0-9]{0,2})\.(0|[1-9][0-9]{0,2})\.(0|[1-9][0-9]{0,2})\z') {
  throw 'Specify a release version as major.minor.patch (each from 0 through 999).'
}
if (!$AndroidVersionCode) {
  $AndroidVersionCode = [int]$Matches[1] * 1000000 + [int]$Matches[2] * 1000 + [int]$Matches[3] + 1
}
foreach ($Name in @('SP_ANDROID_KEYSTORE', 'SP_ANDROID_KEY_ALIAS', 'SP_ANDROID_STORE_PASSWORD')) {
  if (![Environment]::GetEnvironmentVariable($Name)) { throw "Set $Name to configure Android release signing." }
}
if (!(Test-Path -LiteralPath $env:SP_ANDROID_KEYSTORE -PathType Leaf)) { throw 'SP_ANDROID_KEYSTORE must point to a keystore file.' }

if (!$Ndk) {
  $CachedNdk = Join-Path $Repo 'out/android/toolchain/android-ndk-r28c'
  if (Test-Path -LiteralPath (Join-Path $CachedNdk 'toolchains/llvm/prebuilt/windows-x86_64/bin/clang++.exe') -PathType Leaf) {
    $Ndk = $CachedNdk
  }
}
if (!$Iscc) {
  $CachedIscc = Join-Path $Repo 'out/windows/tools/inno/ISCC.exe'
  if (Test-Path -LiteralPath $CachedIscc -PathType Leaf) { $Iscc = $CachedIscc }
}
if (!$WebView2Installer) {
  $CachedWebView2 = Join-Path $Repo 'out/windows/tools/WebView2Runtime.exe'
  if (Test-Path -LiteralPath $CachedWebView2 -PathType Leaf) { $WebView2Installer = $CachedWebView2 }
}

$Node = (Get-Command node.exe -CommandType Application).Source
$Package = Join-Path $Repo 'tools/package-release.mjs'
$Output = Join-Path $Repo 'out/release'
$Result = Join-Path $Output "v$Version"
if (Test-Path -LiteralPath $Result) { throw "Release already exists: $Result" }
$Work = [IO.Path]::GetFullPath((Join-Path $Output ('.build-' + [guid]::NewGuid())))
$Stage = Join-Path $Work 'Stronghold-Protocol'
$Artifacts = Join-Path $Work 'artifacts'
$Name = "Stronghold-Protocol-v$Version"
$Jobs = @()

$BuildClient = {
  param($Script, $Parameters)
  $ErrorActionPreference = 'Stop'
  & $Script @Parameters
}

try {
  New-Item -ItemType Directory -Path $Artifacts -Force | Out-Null
  $StageArguments = @($Package, 'stage', $Work, $Version)
  if ($AllowDirty) { $StageArguments += '--allow-dirty' }
  & $Node @StageArguments
  if ($LASTEXITCODE -ne 0) { throw 'Failed to stage the shared game files.' }

  $Android = @{ Release = $true; GameStage = $Stage; VersionCode = $AndroidVersionCode; ArtifactDirectory = $Artifacts }
  if ($Sdk) { $Android.Sdk = $Sdk }
  if ($Ndk) { $Android.Ndk = $Ndk }
  if ($Jdk) { $Android.Jdk = $Jdk }
  $Windows = @{ GameStage = $Stage; ArtifactDirectory = $Artifacts }
  if ($CMake) { $Windows.CMake = $CMake }
  if ($Iscc) { $Windows.Iscc = $Iscc }
  if ($WebView2Installer) { $Windows.WebView2Installer = $WebView2Installer }

  $ThisDirectory = (Get-Location).ProviderPath
  $Jobs += Start-Job -Name Android -WorkingDirectory $ThisDirectory -ScriptBlock $BuildClient `
    -ArgumentList "$Repo/clients/android/build.ps1", $Android
  $Jobs += Start-Job -Name Windows -WorkingDirectory $ThisDirectory -ScriptBlock $BuildClient `
    -ArgumentList "$Repo/clients/windows/build.ps1", $Windows
  $Jobs += Start-Job -Name Server -WorkingDirectory $ThisDirectory -ScriptBlock {
    param($Node, $Package, $Work, $Zip)
    $ErrorActionPreference = 'Stop'
    & $Node $Package server $Work $Zip
    if ($LASTEXITCODE -ne 0) { throw 'Failed to package or smoke-test the server.' }
  } -ArgumentList $Node, $Package, $Work, (Join-Path $Artifacts "$Name-server.zip")

  Receive-Job -Job $Jobs -Wait -ErrorAction Continue
  $Failed = $Jobs | Where-Object State -ne 'Completed'
  if ($Failed) { throw "Release build failed: $($Failed.Name -join ', ')" }
  foreach ($File in @("$Name-android-arm64-release.apk", "$Name-windows-x64-setup.exe", "$Name-server.zip")) {
    if (!(Test-Path -LiteralPath (Join-Path $Artifacts $File) -PathType Leaf)) { throw "Missing release artifact: $File" }
  }
  [IO.Directory]::Move($Artifacts, $Result)
  Get-ChildItem -LiteralPath $Result -File | Select-Object -ExpandProperty FullName
} finally {
  if ($Jobs) { Remove-Job -Job $Jobs -Force }
  $WorkPrefix = [IO.Path]::GetFullPath($Output) + [IO.Path]::DirectorySeparatorChar + '.build-'
  if ($Work.StartsWith($WorkPrefix, [StringComparison]::OrdinalIgnoreCase) -and (Test-Path -LiteralPath $Work)) {
    Remove-Item -LiteralPath $Work -Recurse -Force
  }
}
