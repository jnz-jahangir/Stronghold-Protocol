param(
  [string]$GameZip,
  [string]$ContentApk,
  [switch]$IncludeLocalContent = $true,
  [switch]$Release,
  [string]$GameStage,
  [ValidateRange(1, 2100000000)]
  [int]$VersionCode,
  [string]$ArtifactDirectory,
  [string]$Sdk = $(if ($env:ANDROID_HOME) { $env:ANDROID_HOME } else { "$env:LOCALAPPDATA/Android/Sdk" }),
  [string]$Ndk,
  [string]$Jdk = $(if ($env:JAVA_HOME) { $env:JAVA_HOME } else { "$env:ProgramFiles/Android/Android Studio/jbr" }),
  [string]$BuildToolsVersion = '36.0.0',
  [string]$Platform = 'android-37.0'
)

$ErrorActionPreference = 'Stop'
$Repo = (Resolve-Path (Join-Path $PSScriptRoot '../..')).Path
$App = Join-Path $PSScriptRoot 'app'
$Output = Join-Path $Repo 'out/android'
if (!$ArtifactDirectory) { $ArtifactDirectory = $Output }
$Tools = Join-Path $Sdk "build-tools/$BuildToolsVersion"
$AndroidJar = Join-Path $Sdk "platforms/$Platform/android.jar"
$RuntimeTag = '24.22.1-0'
$RuntimeZipName = "nodejs-mobile-android-lite-$RuntimeTag.zip"
$RuntimeZipHash = '87AC319660B9DBFF1C3A878D5DEC2E15560A42F04D7660C8DDAF87C24627AC82'
$RuntimeRelease = "https://github.com/fogtape/nodejs-mobile/releases/download/v$RuntimeTag"
$Runtime = Join-Path $Output 'runtime'
$RuntimeZip = Join-Path $Runtime $RuntimeZipName
$RuntimeLib = Join-Path $Runtime "$RuntimeTag/bin/arm64-v8a/libnode.so"
$RuntimeLicense = Join-Path $Runtime "node-LICENSE-$RuntimeTag.txt"

if ($Release) {
  if (!$GameStage -or !$VersionCode -or $GameZip -or $ContentApk -or !$IncludeLocalContent) {
    throw 'Release builds require -GameStage and -VersionCode. Use the repository build.ps1 to prepare a full game stage.'
  }
  $GameStage = (Resolve-Path -LiteralPath $GameStage).Path
  $Version = (Get-Content -LiteralPath "$GameStage/package.json" -Raw | ConvertFrom-Json).version
  if ($Version -cnotmatch '\A(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\z') { throw 'Invalid release version in the game stage.' }
  $Key = (Resolve-Path -LiteralPath $env:SP_ANDROID_KEYSTORE).Path
  if (!$env:SP_ANDROID_KEY_ALIAS -or !$env:SP_ANDROID_STORE_PASSWORD) {
    throw 'Set SP_ANDROID_KEY_ALIAS and SP_ANDROID_STORE_PASSWORD for release signing.'
  }
} elseif ($GameStage -or $VersionCode) {
  throw '-GameStage and -VersionCode require -Release.'
}

if (!$Ndk) {
  if ($env:ANDROID_NDK_HOME) {
    $Ndk = $env:ANDROID_NDK_HOME
  } else {
    $Ndk = Join-Path $Sdk 'ndk/28.2.13676358'
  }
}
$Toolchain = Join-Path $Ndk 'toolchains/llvm/prebuilt/windows-x86_64'
foreach ($Path in @("$Tools/aapt2.exe", "$Tools/d8.bat", "$Tools/zipalign.exe", "$Tools/apksigner.bat",
    "$Jdk/bin/javac.exe", $AndroidJar, "$Toolchain/bin/clang++.exe")) {
  if (!(Test-Path -LiteralPath $Path -PathType Leaf)) { throw "Missing build tool: $Path" }
}

function Invoke-Checked([string]$Program, [string[]]$Arguments) {
  & $Program @Arguments
  if ($LASTEXITCODE -ne 0) { throw "$Program exited with $LASTEXITCODE" }
}

function Remove-TemporaryDirectory([string]$Directory, [string]$Parent) {
  $resolved = [IO.Path]::GetFullPath($Directory)
  $prefix = [IO.Path]::GetFullPath($Parent).TrimEnd([char[]]@('/', '\')) + [IO.Path]::DirectorySeparatorChar
  if (!$resolved.StartsWith($prefix, [StringComparison]::OrdinalIgnoreCase)) { throw "Invalid temporary path: $resolved" }
  if (Test-Path -LiteralPath $resolved) { Remove-Item -LiteralPath $resolved -Recurse -Force }
}

function Add-DirectoryContents([string]$Source, [string]$Destination) {
  if (!(Test-Path -LiteralPath $Source -PathType Container)) { return }
  New-Item -ItemType Directory -Force $Destination | Out-Null
  Get-ChildItem -LiteralPath $Source -Force | ForEach-Object {
    Copy-Item -LiteralPath $_.FullName -Destination (Join-Path $Destination $_.Name) -Recurse -Force
  }
}

New-Item -ItemType Directory -Force $Runtime | Out-Null
if (!(Test-Path -LiteralPath $RuntimeZip -PathType Leaf)) {
  Invoke-Checked 'curl.exe' @('-fLsS', '--retry', '2', '-o', "$RuntimeZip.part", "$RuntimeRelease/$RuntimeZipName")
  Move-Item -LiteralPath "$RuntimeZip.part" -Destination $RuntimeZip
}
if ((Get-FileHash -LiteralPath $RuntimeZip).Hash -ne $RuntimeZipHash) {
  throw "Node.js runtime checksum mismatch: $RuntimeZip"
}
if (!(Test-Path -LiteralPath $RuntimeLib -PathType Leaf)) {
  $RuntimeFiles = Join-Path $Runtime $RuntimeTag
  New-Item -ItemType Directory -Force $RuntimeFiles | Out-Null
  Invoke-Checked 'tar.exe' @('-xf', $RuntimeZip, '-C', $RuntimeFiles, 'bin/arm64-v8a/libnode.so')
}
if (!(Test-Path -LiteralPath $RuntimeLicense -PathType Leaf)) {
  $Download = "$RuntimeLicense.$PID.part"
  try {
    Invoke-Checked 'curl.exe' @('-fLsS', '--retry', '2', '-o', $Download,
      "https://raw.githubusercontent.com/fogtape/nodejs-mobile/v$RuntimeTag/LICENSE")
    Move-Item -LiteralPath $Download -Destination $RuntimeLicense -Force
  } finally {
    if (Test-Path -LiteralPath $Download) { Remove-Item -LiteralPath $Download }
  }
}

Add-Type -AssemblyName System.IO.Compression.FileSystem
function Write-GameArchives([string]$Source, [string]$Destination, [string]$Prefix = '') {
  $Archive = $null
  $Part = 0
  $PartBytes = 0L
  try {
    foreach ($File in Get-ChildItem -LiteralPath $Source -File -Recurse -Force) {
      if ($null -eq $Archive -or $PartBytes + $File.Length -gt 512MB) {
        if ($Archive) { $Archive.Dispose() }
        $Name = if ($Part -eq 0) { 'game.zip' } else { 'game-{0:D4}.zip' -f $Part }
        $Archive = [IO.Compression.ZipFile]::Open((Join-Path $Destination $Name), [IO.Compression.ZipArchiveMode]::Create)
        $Part++
        $PartBytes = 0L
      }
      $Relative = [IO.Path]::GetRelativePath($Source, $File.FullName).Replace('\', '/')
      [IO.Compression.ZipFileExtensions]::CreateEntryFromFile($Archive, $File.FullName, $Prefix + $Relative,
        [IO.Compression.CompressionLevel]::Optimal) | Out-Null
      $PartBytes += $File.Length
    }
  } finally {
    if ($Archive) { $Archive.Dispose() }
  }
}

$Work = Join-Path $Output ([guid]::NewGuid().ToString())
$TempRoot = [IO.Path]::GetTempPath()
$ReleaseWork = Join-Path $TempRoot ('stronghold-android-' + [guid]::NewGuid())
$GameBuild = Join-Path $TempRoot ('stronghold-android-game-' + [guid]::NewGuid())
$PreviousJavaHome = $env:JAVA_HOME
$env:JAVA_HOME = $Jdk
try {
  $Dirs = @("$Work/classes", "$Work/dex", "$Work/assets")
  New-Item -ItemType Directory -Force $Dirs | Out-Null
  if ($Release) {
    Write-GameArchives $GameStage "$Work/assets" 'Stronghold-Protocol/'
  } elseif ($ContentApk) {
    if ($GameZip -or !$IncludeLocalContent) { throw 'Use -ContentApk on its own to reuse an Android game package.' }
    $PayloadApk = [IO.Compression.ZipFile]::OpenRead((Resolve-Path -LiteralPath $ContentApk).Path)
    try {
      if (!$PayloadApk.GetEntry('assets/game.zip')) { throw 'The APK has no Android game package.' }
      foreach ($Entry in $PayloadApk.Entries) {
        if ($Entry.FullName -match '^assets/game(?:-[0-9]+)?\.zip$') {
          [IO.Compression.ZipFileExtensions]::ExtractToFile($Entry, (Join-Path "$Work/assets" $Entry.Name))
        }
      }
    } finally {
      $PayloadApk.Dispose()
    }
    New-Item -ItemType Directory -Force $GameBuild | Out-Null
    foreach ($Part in Get-ChildItem -LiteralPath "$Work/assets" -Filter 'game*.zip' -File) {
      Invoke-Checked 'tar.exe' @('-xf', $Part.FullName, '-C', $GameBuild)
    }
  } elseif (!$GameZip) {
    Push-Location $Repo
    try {
      Invoke-Checked 'node' @('tools/package.mjs', '--lite', '--out', $ReleaseWork)
    } finally {
      Pop-Location
    }
    $GameZip = (Get-ChildItem -LiteralPath $ReleaseWork -Filter '*-lite.zip').FullName
  }
  if (!$Release -and !$ContentApk) {
    $GameZip = (Resolve-Path -LiteralPath $GameZip).Path
    $GameArchive = [IO.Compression.ZipFile]::OpenRead($GameZip)
    try {
      if (!$GameArchive.GetEntry('Stronghold-Protocol/server/index.js') -or
          ($GameArchive.Entries | Where-Object { $_.FullName -like 'Stronghold-Protocol/public/assets/*' -or
              $_.FullName -like 'Stronghold-Protocol/public/fonts/*' })) {
        throw 'Pass the lite ZIP created by tools/package.mjs.'
      }
    } finally {
      $GameArchive.Dispose()
    }
    if ($IncludeLocalContent) {
      New-Item -ItemType Directory -Force $GameBuild | Out-Null
      [IO.Compression.ZipFile]::ExtractToDirectory($GameZip, $GameBuild)
      $GameRoot = Join-Path $GameBuild 'Stronghold-Protocol'
      if (!(Test-Path -LiteralPath $GameRoot -PathType Container)) { throw 'The game ZIP has no Stronghold-Protocol root.' }
      Add-DirectoryContents (Join-Path $Repo 'public/assets') (Join-Path $GameRoot 'public/assets')
      Add-DirectoryContents (Join-Path $Repo 'public/fonts') (Join-Path $GameRoot 'public/fonts')
      foreach ($Relative in @('data/local-assets.json', 'data/local-fx.json')) {
        $Source = Join-Path $Repo $Relative
        if (Test-Path -LiteralPath $Source -PathType Leaf) {
          Copy-Item -LiteralPath $Source -Destination (Join-Path $GameRoot $Relative) -Force
        }
      }
      $PluginRoot = Join-Path $GameRoot 'plugins'
      New-Item -ItemType Directory -Force $PluginRoot | Out-Null
      Get-ChildItem -LiteralPath (Join-Path $Repo 'plugins') -Directory -Force |
        Where-Object { !$_.Name.StartsWith('.') -and $_.Name -ne '_template' } |
        ForEach-Object { Copy-Item -LiteralPath $_.FullName -Destination (Join-Path $PluginRoot $_.Name) -Recurse -Force }
      Write-GameArchives $GameBuild "$Work/assets"
    } else {
      Copy-Item -LiteralPath $GameZip -Destination "$Work/assets/game.zip"
    }
  }
  if ($IncludeLocalContent) {
    $GameRoot = if ($Release) { $GameStage } else { Join-Path $GameBuild 'Stronghold-Protocol' }
    Invoke-Checked 'node' @("$PSScriptRoot/../index-assets.mjs", $GameRoot, "$Work/assets/online-assets.tsv")
  }
  Copy-Item -LiteralPath "$App/stronghold-android.mjs" -Destination "$Work/assets/stronghold-android.mjs"
  $GameArchives = Get-ChildItem -LiteralPath "$Work/assets" -Filter 'game*.zip' -File | Sort-Object Name
  $GameHash = (($GameArchives | Get-FileHash).Hash -join '')
  $BootHash = (Get-FileHash -LiteralPath "$App/stronghold-android.mjs").Hash
  $Hasher = [Security.Cryptography.SHA256]::Create()
  try {
    $Id = $Hasher.ComputeHash([Text.Encoding]::ASCII.GetBytes($GameHash + $BootHash))
    [IO.File]::WriteAllText("$Work/assets/game.id", [BitConverter]::ToString($Id).Replace('-', '').ToLowerInvariant())
  } finally {
    $Hasher.Dispose()
  }
  Copy-Item -LiteralPath $RuntimeLicense -Destination "$Work/assets/node-LICENSE.txt"

  Copy-Item -LiteralPath "$App/res" -Destination "$Work/res" -Recurse
  New-Item -ItemType Directory "$Work/res/drawable-nodpi" | Out-Null
  Copy-Item -LiteralPath "$Repo/public/icons/app-192.png" -Destination "$Work/res/drawable-nodpi/app_icon.png"
  Invoke-Checked "$Tools/aapt2.exe" @('compile', '--dir', "$Work/res", '-o', "$Work/resources.zip")
  $LinkFlags = if ($Release) { @('--replace-version', '--version-name', $Version, '--version-code', "$VersionCode") } else { @('--debug-mode') }
  Invoke-Checked "$Tools/aapt2.exe" (@('link', '-o', "$Work/raw.apk", '-I', $AndroidJar,
    '--manifest', "$App/AndroidManifest.xml", '--java', $Work, '-A', "$Work/assets", '-0', 'zip') +
    $LinkFlags + "$Work/resources.zip")
  $Sources = (Get-ChildItem -LiteralPath "$App/src", "$Work/io" -Filter '*.java' -Recurse).FullName
  Invoke-Checked "$Jdk/bin/javac.exe" (@('--release', '11', '-encoding', 'UTF-8',
    '-classpath', $AndroidJar, '-d', "$Work/classes") + $Sources)
  $Classes = (Get-ChildItem -LiteralPath "$Work/classes" -Filter '*.class' -Recurse).FullName
  Invoke-Checked "$Tools/d8.bat" (@('--lib', $AndroidJar, '--min-api', '28', '--output', "$Work/dex") + $Classes)

  $CxxRuntime = "$Toolchain/sysroot/usr/lib/aarch64-linux-android/libc++_shared.so"
  Invoke-Checked "$Toolchain/bin/clang++.exe" @('--target=aarch64-linux-android28', '-std=c++17',
    '-O2', '-shared', '-Wl,-z,max-page-size=16384', '-Wl,--no-undefined', "$App/bridge.cpp",
    $RuntimeLib, '-llog', '-o', "$Work/libstronghold.so")

  $Apk = [IO.Compression.ZipFile]::Open("$Work/raw.apk", [IO.Compression.ZipArchiveMode]::Update)
  try {
    $Entries = [ordered]@{
      'classes.dex' = "$Work/dex/classes.dex"
      'lib/arm64-v8a/libstronghold.so' = "$Work/libstronghold.so"
      'lib/arm64-v8a/libnode.so' = $RuntimeLib
      'lib/arm64-v8a/libc++_shared.so' = $CxxRuntime
    }
    foreach ($Entry in $Entries.GetEnumerator()) {
      [IO.Compression.ZipFileExtensions]::CreateEntryFromFile($Apk, $Entry.Value, $Entry.Key,
          [IO.Compression.CompressionLevel]::NoCompression) | Out-Null
    }
  } finally {
    $Apk.Dispose()
  }
  Invoke-Checked "$Tools/zipalign.exe" @('-P', '16', '-f', '4', "$Work/raw.apk", "$Work/aligned.apk")
  if ($Release) {
    $KeyPassword = if ($env:SP_ANDROID_KEY_PASSWORD) { 'env:SP_ANDROID_KEY_PASSWORD' } else { 'env:SP_ANDROID_STORE_PASSWORD' }
    $Signing = @('--ks', $Key, '--ks-key-alias', $env:SP_ANDROID_KEY_ALIAS,
      '--ks-pass', 'env:SP_ANDROID_STORE_PASSWORD', '--key-pass', $KeyPassword)
    $Name = "Stronghold-Protocol-v$Version-android-arm64-release.apk"
  } else {
    $Key = Join-Path $Output 'debug.keystore'
    if (!(Test-Path -LiteralPath $Key)) {
      Invoke-Checked "$Jdk/bin/keytool.exe" @('-genkeypair', '-keystore', $Key, '-storepass', 'android',
        '-keypass', 'android', '-alias', 'androiddebugkey', '-keyalg', 'RSA', '-keysize', '2048',
        '-validity', '10000', '-dname', 'CN=Android Debug,O=Android,C=US')
    }
    $Signing = @('--ks', $Key, '--ks-pass', 'pass:android')
    $Name = 'stronghold-android-debug.apk'
  }
  New-Item -ItemType Directory -Path $ArtifactDirectory -Force | Out-Null
  $Result = Join-Path $ArtifactDirectory $Name
  Invoke-Checked "$Tools/apksigner.bat" (@('sign') + $Signing + @(
    '--min-sdk-version', '28', '--out', "$Work/signed.apk", "$Work/aligned.apk"))
  Invoke-Checked "$Tools/apksigner.bat" @('verify', "$Work/signed.apk")
  Invoke-Checked "$Tools/zipalign.exe" @('-c', '-P', '16', '4', "$Work/signed.apk")
  Move-Item -LiteralPath "$Work/signed.apk" -Destination $Result -Force
  Write-Output $Result
} finally {
  $env:JAVA_HOME = $PreviousJavaHome
  Remove-TemporaryDirectory $Work $Output
  Remove-TemporaryDirectory $ReleaseWork $TempRoot
  Remove-TemporaryDirectory $GameBuild $TempRoot
}
