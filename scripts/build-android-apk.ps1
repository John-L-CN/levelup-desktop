# Build the LevelUP Android APK (armeabi-v7a / 32-bit + arm64-v8a, runs on Android 5.0+ incl. Android 9).
#
# Usage:
#   pwsh -File scripts/build-android-apk.ps1                 # release APK, signed
#   pwsh -File scripts/build-android-apk.ps1 -Variant debug
#   pwsh -File scripts/build-android-apk.ps1 -SkipVcpkg      # reuse build/vcpkg-android-*
#   pwsh -File scripts/build-android-apk.ps1 -Tv             # Android TV APK (GLES2 renderer)
#
# -Tv builds the native renderer with OpenGL ES 2.0: budget Android TV boxes
# (Mali-450 / PowerVR SGX class, Android 5-9) only expose an ES2 EGL config, so
# an ES3 build dies in SDL_GL_CreateContext before the lobby appears. ES2 also
# runs on ES3-capable hardware.
#
# The build path is:
#   vcpkg (arm-neon-android) -> host libromfs-generator -> CMake/NDK -> Gradle -> apksigner
[CmdletBinding()]
param(
    [ValidateSet('release', 'debug')]
    [string]$Variant = 'release',
    [switch]$SkipVcpkg,
    [switch]$SkipSign,
    [switch]$Tv
)

$ErrorActionPreference = 'Stop'

$repo = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$androidProject = Join-Path $repo 'app\platforms\android-project'
$sdk = 'C:\Users\Administrator\AppData\Local\Android\Sdk'
$ndk = Join-Path $sdk 'ndk\28.2.13676358'
$vcpkgExe = Join-Path $repo 'extern\vcpkg\vcpkg.exe'
$vcpkgInstallRoot = Join-Path $repo 'build\vcpkg-android-api21'
$buildTools = Join-Path $sdk 'build-tools\36.0.0'

# APK 文件名里的版本号唯一来源是 CMakeLists 的 LEVELUP_VERSION（与对外发布的 git tag 对齐），
# 不要在这里手写——之前写死 0.4.13 会让产物名和实际版本对不上。
$appVersion = $null
$cmakeLists = Join-Path $repo 'CMakeLists.txt'
if (Test-Path $cmakeLists) {
    $m = Select-String -Path $cmakeLists -Pattern 'set\(LEVELUP_VERSION\s+"([^"]+)"\)' | Select-Object -First 1
    if ($m) { $appVersion = $m.Matches[0].Groups[1].Value }
}
if (-not $appVersion) { throw "无法从 $cmakeLists 读取 LEVELUP_VERSION" }

# JDK：优先已有 JAVA_HOME，其次 Android Studio 自带的 jbr，最后用 Gradle 自己下载过的那份
# （~/.gradle/jdks/*，Gradle 9 在缺 JDK 时会把 Adoptium 拉到这里）。
function Resolve-Jdk([string]$repoRoot) {
    $candidates = New-Object System.Collections.Generic.List[string]
    if ($env:JAVA_HOME) { $candidates.Add($env:JAVA_HOME) }
    $candidates.Add('C:\Program Files\Android\Android Studio\jbr')
    $gradleJdks = Join-Path $env:USERPROFILE '.gradle\jdks'
    if (Test-Path $gradleJdks) {
        Get-ChildItem $gradleJdks -Directory -ErrorAction SilentlyContinue |
            Sort-Object Name -Descending |
            ForEach-Object { $candidates.Add($_.FullName) }
    }
    foreach ($c in $candidates) {
        if ($c -and (Test-Path (Join-Path $c 'bin\java.exe'))) { return $c }
    }
    throw 'JDK not found: set JAVA_HOME, install Android Studio (jbr), or let Gradle provision one under ~/.gradle/jdks'
}
$jdk = Resolve-Jdk $repo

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

# 1.5. Idempotent borealis source patches (display scaling, Android transparent
# window + 8-bit alpha EGL config for the GLES2 TV branch). The borealis edits
# live in the submodule working tree, so apply them before every build.
$patchScript = Join-Path $repo 'scripts\patch_borealis_display_and_font.py'
$borealisLib = Join-Path $repo 'extern\borealis\library'
$python = (Get-Command python -ErrorAction SilentlyContinue).Source
if (-not $python) {
    $python = (Get-Command python3 -ErrorAction SilentlyContinue).Source
}
if ($python -and (Test-Path $patchScript) -and (Test-Path $borealisLib)) {
    Write-Host '== applying borealis source patches ==' -ForegroundColor Cyan
    & $python $patchScript $borealisLib
    if ($LASTEXITCODE -ne 0) { throw 'borealis source patch script failed' }
}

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
if ($Tv) {
    Write-Host '== TV build: OpenGL ES 2.0 renderer (ES2-only TV boxes) ==' -ForegroundColor Cyan
}
Enable-JniLinks
Push-Location $androidProject
try {
    $task = "assemble" + ($Variant.Substring(0, 1).ToUpper() + $Variant.Substring(1))
    $gradleArgs = @('--console=plain', $task)
    if ($Tv) {
        $gradleArgs += '-PlevelupAndroidGles2=ON'
    }
    & $gradle @gradleArgs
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
$flavor = if ($Tv) { 'tv' } else { 'universal' }
$outName = "LevelUP-Android-v$appVersion-$flavor-$Variant.apk"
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
