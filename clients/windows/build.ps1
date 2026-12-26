[CmdletBinding()]
param(
  [switch]$Workspace,
  [string]$CMake,
  [string]$Iscc,
  [string]$WebView2Installer,
  [string]$GameStage,
  [string]$ArtifactDirectory,
  [switch]$AllowDirty
)

$ErrorActionPreference = 'Stop'
$Repo = (Resolve-Path -LiteralPath (Join-Path $PSScriptRoot '../..')).Path
$Output = Join-Path $Repo 'out/windows'
$Build = Join-Path $Output 'build'
if (!$ArtifactDirectory) { $ArtifactDirectory = $Output }
if ($GameStage) {
  if ($Workspace) { throw '-GameStage is for installers only.' }
  $GameStage = (Resolve-Path -LiteralPath $GameStage).Path
  $Build = Join-Path (Split-Path -Parent $GameStage) 'windows-build'
}
$SdkVersion = '1.0.3650.58'
$SdkHash = '911A472128C82AC8BAA0C486C23342CC9DD6E7DC50D754E676726642CA065C60'
$SdkPackage = "microsoft.web.webview2.$SdkVersion.nupkg"
$SdkArchive = Join-Path $Output $SdkPackage
$Sdk = Join-Path $Output "webview2-$SdkVersion"

function Invoke-Checked([string]$Program, [string[]]$Arguments) {
  & $Program @Arguments
  if ($LASTEXITCODE -ne 0) { throw "$Program exited with $LASTEXITCODE" }
}

if (!$CMake) {
  $Command = Get-Command cmake.exe -ErrorAction SilentlyContinue
  if ($Command) {
    $CMake = $Command.Source
  } else {
    $VsWhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio/Installer/vswhere.exe'
    if (Test-Path -LiteralPath $VsWhere) {
      $Find = @('-latest', '-products', '*', '-requires', 'Microsoft.VisualStudio.Component.VC.Tools.x86.x64',
        '-find', 'Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin/cmake.exe')
      $CMake = & $VsWhere @Find | Select-Object -First 1
    }
  }
}
if (!$CMake) { throw 'Install Visual Studio with Desktop development with C++, or pass the path to cmake.exe with -CMake.' }

New-Item -ItemType Directory -Force $Output, $Build | Out-Null
if (!$Workspace) {
  if (!$Iscc) {
    $Iscc = (Get-Command ISCC.exe -ErrorAction SilentlyContinue).Source
    if (!$Iscc) {
      $Iscc = @(
        "${env:ProgramFiles(x86)}/Inno Setup 6/ISCC.exe"
        "$env:LOCALAPPDATA/Programs/Inno Setup 6/ISCC.exe"
      ) | Where-Object { Test-Path -LiteralPath $_ -PathType Leaf } | Select-Object -First 1
    }
  }
  if (!$Iscc) { throw 'Install Inno Setup 6.4 or newer, or pass the path to ISCC.exe with -Iscc.' }
  $Iscc = (Resolve-Path -LiteralPath $Iscc).Path
  if (!$WebView2Installer) {
    $ToolFolder = Join-Path $Output 'tools'
    New-Item -ItemType Directory -Force $ToolFolder | Out-Null
    $WebView2Installer = Join-Path $ToolFolder 'WebView2Runtime.exe'
    if (!(Test-Path -LiteralPath $WebView2Installer -PathType Leaf)) {
      $Download = "$WebView2Installer.part.exe"
      Invoke-Checked 'curl.exe' @('-fLsS', '--retry', '2', '-o', $Download,
        'https://go.microsoft.com/fwlink/?linkid=2124701')
      $Signature = Get-AuthenticodeSignature -LiteralPath $Download
      if ($Signature.Status -ne 'Valid' -or $Signature.SignerCertificate.Subject -notmatch '^CN=Microsoft Corporation,') {
        throw "The WebView2 offline installer is missing a valid Microsoft signature: $Download"
      }
      Move-Item -LiteralPath $Download -Destination $WebView2Installer
    }
  }
  $WebView2Installer = (Resolve-Path -LiteralPath $WebView2Installer).Path
  $Signature = Get-AuthenticodeSignature -LiteralPath $WebView2Installer
  if ($Signature.Status -ne 'Valid' -or $Signature.SignerCertificate.Subject -notmatch '^CN=Microsoft Corporation,') {
    throw "The WebView2 offline installer is missing a valid Microsoft signature: $WebView2Installer"
  }
}

if (!(Test-Path -LiteralPath $SdkArchive -PathType Leaf)) {
  $Download = "$SdkArchive.part"
  Invoke-Checked 'curl.exe' @('-fLsS', '--retry', '2', '-o', $Download,
    "https://api.nuget.org/v3-flatcontainer/microsoft.web.webview2/$SdkVersion/$SdkPackage")
  if ((Get-FileHash -LiteralPath $Download).Hash -ne $SdkHash) { throw "WebView2 SDK checksum mismatch: $Download" }
  Move-Item -LiteralPath $Download -Destination $SdkArchive
}
if ((Get-FileHash -LiteralPath $SdkArchive).Hash -ne $SdkHash) { throw "WebView2 SDK checksum mismatch: $SdkArchive" }
if (!(Test-Path -LiteralPath "$Sdk/build/native/x64/WebView2LoaderStatic.lib" -PathType Leaf)) {
  New-Item -ItemType Directory -Force $Sdk | Out-Null
  Invoke-Checked 'tar.exe' @('-xf', $SdkArchive, '-C', $Sdk, 'build/native', 'LICENSE.txt', 'NOTICE.txt')
}

Push-Location $Repo
try {
  Invoke-Checked 'node.exe' @("$PSScriptRoot/strings.mjs", "$Build/strings.h")
  Invoke-Checked $CMake @('-S', $PSScriptRoot, '-B', $Build, '-A', 'x64', "-DWEBVIEW2_SDK=$Sdk")
  Invoke-Checked $CMake @('--build', $Build, '--config', 'Release', '--parallel')

  $Id = [guid]::NewGuid().ToString('N').Substring(0, 8)
  $Client = Join-Path $Output $(if ($Workspace) { "workspace-$Id" } else { "installer-$Id" })
  if ($GameStage) { $Client = Join-Path (Split-Path -Parent $GameStage) "installer-$Id" }
  New-Item -ItemType Directory $Client | Out-Null
  $App = Join-Path $Client 'app'
  if ($Workspace) {
    New-Item -ItemType Junction -Path $App -Target $Repo | Out-Null
    $NodeFolder = Join-Path $Client 'node'
    New-Item -ItemType Directory $NodeFolder | Out-Null
    Copy-Item -LiteralPath (Get-Command node.exe).Source -Destination (Join-Path $NodeFolder 'node.exe')
  } elseif ($GameStage) {
    $App = $GameStage
    Invoke-Checked 'node.exe' @("$PSScriptRoot/stage-client.mjs", $Client, '--prepared')
  } else {
    $Arguments = @("$PSScriptRoot/stage-client.mjs", $Client)
    if ($AllowDirty) { $Arguments += '--allow-dirty' }
    Invoke-Checked 'node.exe' $Arguments
  }
  Invoke-Checked 'node.exe' @("$PSScriptRoot/../index-assets.mjs", $App, "$Client/online-assets.tsv")
  Copy-Item -LiteralPath "$PSScriptRoot/stronghold-local.mjs", "$Repo/LICENSE", "$Repo/NOTICE.md",
    "$Repo/THIRD-PARTY-NOTICES.md", "$Repo/docs/WINDOWS-CLIENT.md" -Destination $Client
  Copy-Item -LiteralPath "$Sdk/LICENSE.txt" -Destination "$Client/LICENSE-WebView2.txt"
  Copy-Item -LiteralPath "$Sdk/NOTICE.txt" -Destination "$Client/NOTICE-WebView2.txt"
  Copy-Item -LiteralPath "$Build/Release/StrongholdProtocol.exe" -Destination $Client
  if ($Workspace) {
    Write-Host "Windows client: $Client/StrongholdProtocol.exe"
  } else {
    $Version = (Get-Content -LiteralPath "$App/package.json" -Raw | ConvertFrom-Json).version
    $Name = "Stronghold-Protocol-v$Version-windows-x64-setup"
    New-Item -ItemType Directory -Path $ArtifactDirectory -Force | Out-Null
    $Arguments = @('/Qp', "/DStageDir=$Client", "/DAppVersion=$Version",
      "/DWebView2Installer=$WebView2Installer", "/O$ArtifactDirectory", "/F$Name")
    if ($GameStage) { $Arguments += "/DGameDir=$GameStage" }
    Invoke-Checked $Iscc ($Arguments + "$PSScriptRoot/installer.iss")
    Write-Host "Windows installer: $ArtifactDirectory/$Name.exe"
  }
} finally {
  Pop-Location
}
