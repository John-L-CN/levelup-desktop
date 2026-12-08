# Build the LevelUP Android APK (armeabi-v7a / 32-bit, runs on Android 5.0+ incl. Android 9).
#
# Usage:
#   pwsh -File scripts/build-android-apk.ps1                 # release APK, signed
#   pwsh -File scripts/build-android-apk.ps1 -Variant debug
#   pwsh -File scripts/build-android-apk.ps1 -SkipVcpkg      # reuse build/vcpkg-android-arm
#
# The build path is:
#   vcpkg (arm-neon-android) -> host libromfs-generator -> CMake/NDK -> Gradle -> apksigner
[CmdletBinding()]
param(
    [ValidateSet('release', 'debug')]
    [string]$Variant = 'release',
    [switch]$SkipVcpkg,
    [switch]$SkipSign
)

$ErrorActionPreference = 'Stop'

$repo = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$androidProject = Join-Path $repo 'app\platforms\android-project'
$sdk = 'C:\Users\Administrator\AppData\Local\Android\Sdk'
$ndk = Join-Path $sdk 'ndk\28.2.13676358'
$jdk = 'C:\Program Files\Android\Android Studio\jbr'
$vcpkgExe = Join-Path $repo 'extern\vcpkg\vcpkg.exe'
$vcpkgInstallRoot = Join-Path $repo 'build\vcpkg-android-api21'
$buildTools = Join-Path $sdk 'build-tools\36.0.0'
$appVersion = '0.4.13'

$env:JAVA_HOME = $jdk
$env:ANDROID_HOME = $sdk
$env:ANDROID_SDK_ROOT = $sdk
$env:ANDROID_NDK_HOME = $ndk
$env:ANDROID_NDK = $ndk

# Propagate any existing proxy environment to child vcpkg/gradle processes cleanly.
foreach ($pair in @(
    @('HTTP_PROXY', 'http_proxy'),
    @('HTTPS_PROXY', 'https_proxy')
)) {
    $upper = [Environment]::GetEnvironmentVariable($pair[0])
    $lower = [Environment]::GetEnvironmentVariable($pair[1])
    $val = if ($upper) { $upper } else { $lower }
    if ($val) {
        Set-Item "Env:$($pair[0])" $val
        Set-Item "Env:$($pair[1])" $val
    }
}

# Gradle 9.x is not on PATH; use the local distribution if present.
$gradle = (Get-Command gradle -ErrorAction SilentlyContinue).Source
if (-not $gradle) {
    $gradle = Get-ChildItem "$env:USERPROFILE\.gradle\wrapper\dists\gradle-*\*\gradle-*\bin\gradle.bat" -ErrorAction SilentlyContinue |
        Sort-Object FullName -Descending | Select-Object -First 1 -ExpandProperty FullName
}
if (-not $gradle) { throw 'Gradle not found: install it or run .\gradlew.bat once' }

Write-Host "== LevelUP Android build ($Variant) ==" -ForegroundColor Cyan
Write-Host "repo:   $repo"
Write-Host "gradle: $gradle"
Write-Host "ndk:    $ndk"

# 1. host libromfs-generator (resources are embedded into libMoonlight.so)
$generator = Join-Path $repo 'libromfs-generator'
if (-not (Test-Path $generator)) {
    Write-Host '== building libromfs-generator (host) ==' -ForegroundColor Cyan
    $generatorSrc = Join-Path $repo 'extern\borealis\library\lib\extern\libromfs\generator'
    $generatorBuild = Join-Path $repo 'build\libromfs-generator-host'
    & cmake -S $generatorSrc -B $generatorBuild -G 'Visual Studio 18 2026' -A x64 | Out-Host
    if ($LASTEXITCODE -ne 0) { throw 'cmake configure failed for libromfs-generator' }
    & cmake --build $generatorBuild --config Release | Out-Host
    if ($LASTEXITCODE -ne 0) { throw 'cmake build failed for libromfs-generator' }
    Copy-Item (Join-Path $generatorBuild 'Release\libromfs-generator.exe') $generator -Force
    Copy-Item (Join-Path $generatorBuild 'Release\libromfs-generator.exe') ($generator + '.exe') -Force
}
Write-Host "libromfs-generator: $generator"

# 2. vcpkg dependencies, one install root per ABI (32-bit + 64-bit)
if (-not $SkipVcpkg) {
    $tripletRoots = @(
        @{ Triplet = 'arm-neon-android'; Root = $vcpkgInstallRoot },
        @{ Triplet = 'arm64-android';    Root = (Join-Path $repo 'build\vcpkg-android-arm64-api21') }
    )
    Push-Location $repo
    try {
        foreach ($entry in $tripletRoots) {
            Write-Host "== vcpkg install ($($entry.Triplet)) ==" -ForegroundColor Cyan
            & $vcpkgExe install --triplet $entry.Triplet --host-triplet x64-windows `
                --x-manifest-root (Join-Path $androidProject 'app\jni') `
                --x-install-root $entry.Root `
                --overlay-triplets (Join-Path $repo 'extern\cmake\vcpkg-triplets') `
                --overlay-ports (Join-Path $repo 'extern\cmake\vcpkg-overlays')
            if ($LASTEXITCODE -ne 0) { throw "vcpkg install failed for $($entry.Triplet)" }
        }
    }
    finally {
        Pop-Location
    }
}
else {
    $verChecks = @(
        (Join-Path $vcpkgInstallRoot 'arm-neon-android\share\LibDataChannel\LibDataChannelConfigVersion.cmake'),
        (Join-Path $repo 'build\vcpkg-android-arm64-api21\arm64-android\share\LibDataChannel\LibDataChannelConfigVersion.cmake')
    )
    foreach ($verFile in $verChecks) {
        if (-not (Test-Path $verFile)) {
            throw "Missing LibDataChannel version file '$verFile'. Run scripts/build-android-apk.ps1 without -SkipVcpkg."
        }
        $verText = Get-Content -Raw $verFile
        if ($verText -notmatch 'set\(PACKAGE_VERSION\s+"([^"]+)"\)') {
            throw "Unable to parse LibDataChannel PACKAGE_VERSION from '$verFile'. Run scripts/build-android-apk.ps1 without -SkipVcpkg."
        }
        $pkgVer = [version]($Matches[1] -replace '[^0-9.].*$', '')
        if ($pkgVer -lt [version]'0.24.0') {
            throw "Stale LibDataChannel $pkgVer in '$verFile' (< 0.24.0). Run scripts/build-android-apk.ps1 without -SkipVcpkg."
        }
    }
}

# 3. Gradle build (CMake + NDK happen inside)
#
# app/jni/moonlight and app/jni/SDL are checked in as posix-style symlink stubs.
# Windows cannot resolve those, so swap in junctions for the duration of the build
# and put the stub files back afterwards (keeps the working tree clean).
$jniDir = Join-Path $androidProject 'app\jni'
$linkTargets = [ordered]@{
    'moonlight' = $repo
    'SDL'       = Join-Path $repo 'extern\borealis\library\lib\extern\SDL3'
}
$stubCache = @{}

function Enable-JniLinks {
    foreach ($name in $linkTargets.Keys) {
        $path = Join-Path $jniDir $name
        $item = Get-Item $path -Force -ErrorAction SilentlyContinue
        if ($item -and $item.LinkType) {
            if ($item.LinkType -eq 'Junction') { continue }
            [IO.Directory]::Delete($path, $false) | Out-Null
        }
        elseif ($item) {
            $stubCache[$name] = Get-Content -Raw $path
            Remove-Item $path -Force
        }
        New-Item -ItemType Junction -Path $path -Target $linkTargets[$name] | Out-Null
    }
}

function Restore-JniStubs {
    foreach ($name in $stubCache.Keys) {
        $path = Join-Path $jniDir $name
        $item = Get-Item $path -Force -ErrorAction SilentlyContinue
        if ($item -and $item.LinkType) { [IO.Directory]::Delete($path, $false) | Out-Null }
        [IO.File]::WriteAllText($path, $stubCache[$name])
    }
}

Write-Host "== gradle assemble$($Variant.Substring(0,1).ToUpper() + $Variant.Substring(1)) ==" -ForegroundColor Cyan
Enable-JniLinks
Push-Location $androidProject
try {
    $task = "assemble" + ($Variant.Substring(0, 1).ToUpper() + $Variant.Substring(1))
    & $gradle --console=plain $task
    if ($LASTEXITCODE -ne 0) { throw "gradle $task failed" }
}
finally {
    Pop-Location
    Restore-JniStubs
}

# 4. collect + sign
$apkDir = Join-Path $androidProject "app\build\outputs\apk\$Variant"
$built = Get-ChildItem $apkDir -Filter *.apk -ErrorAction SilentlyContinue |
    Sort-Object LastWriteTime -Descending | Select-Object -First 1
if (-not $built) { throw "no APK produced in $apkDir" }

$dist = Join-Path $repo 'dist-android'
New-Item -ItemType Directory -Force $dist | Out-Null
$outName = "LevelUP-Android-v$appVersion-universal-$Variant.apk"
$outApk = Join-Path $dist $outName

if ($SkipSign -or $Variant -eq 'debug') {
    Copy-Item $built.FullName $outApk -Force
}
else {
    $apksigner = Join-Path $buildTools 'apksigner.bat'
    $keystore = Join-Path $env:USERPROFILE '.android\debug.keystore'
    if (-not (Test-Path $keystore)) {
        Write-Host '== generating signing keystore ==' -ForegroundColor Cyan
        & (Join-Path $jdk 'bin\keytool.exe') -genkeypair -v -keystore $keystore `
            -storepass android -alias androiddebugkey -keypass android `
            -keyalg RSA -keysize 2048 -validity 10000 `
            -dname 'CN=Android Debug,O=Android,C=US'
        if ($LASTEXITCODE -ne 0) { throw 'keytool failed' }
    }
    & $apksigner sign --ks $keystore --ks-pass pass:android `
        --ks-key-alias androiddebugkey --key-pass pass:android `
        --out $outApk $built.FullName
    if ($LASTEXITCODE -ne 0) { throw 'apksigner sign failed' }
}

& (Join-Path $buildTools 'aapt2.exe') dump badging $outApk | Select-String 'package:|sdkVersion|targetSdkVersion|native-code' | ForEach-Object { $_.Line }
& (Join-Path $buildTools 'apksigner.bat') verify --print-certs $outApk | Select-Object -First 4

Write-Host "APK: $outApk" -ForegroundColor Green
