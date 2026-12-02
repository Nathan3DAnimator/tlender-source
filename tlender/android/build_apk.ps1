# Tlender Mobile: compiles libtlender.so (arm64-v8a) and packs the signed APK, without Gradle or Android Studio.
#
#   powershell -ExecutionPolicy Bypass -File tlender/android/build_apk.ps1            # beta: <VERSION + 0.01>_b
#   powershell -ExecutionPolicy Bypass -File tlender/android/build_apk.ps1 -Release   # release: VERSION + 0.01 (written)
#   ... -NoBump        the same version again (VERSION untouched)
#   ... -Install       adb install -r on the connected phone/tablet afterwards
#   ... -Publish       gh release create on NathanLourencoPeixoto/tlender-mobile-releases (a beta as pre-release)
#
# android/VERSION keeps the last released Mobile version (its own line, from 0.01; the PC keeps tlender/VERSION).
# Out: dist/Tlender-Mobile-<version>-arm64.apk (+ .sha256). The signing keystore lives outside the repository:
# %USERPROFILE%\.tlender-release\tlender-mobile.keystore (made on the first run, its password in a file next to it).
param(
    [switch]$Release,
    [switch]$NoBump,
    [switch]$Install,
    [switch]$Publish,
    [string]$SignKey = (Join-Path $env:USERPROFILE ".tlender-release\release_signing.key") # the updater's signature of the APK (.sig)
)
$ErrorActionPreference = 'Stop'

$here = Split-Path -Parent $MyInvocation.MyCommand.Path      # tlender/android
$tl = Split-Path -Parent $here                                # tlender
$root = Split-Path -Parent $tl                                # the repository
$sdk = if ($env:ANDROID_HOME) { $env:ANDROID_HOME } else { Join-Path $env:LOCALAPPDATA 'Android\Sdk' }
$ndk = Get-ChildItem (Join-Path $sdk 'ndk') -Directory | Sort-Object Name -Descending | Select-Object -First 1
if (-not $ndk) { throw "NDK não encontrado em $sdk\ndk (sdkmanager ""ndk;27.2.12479018"")" }
$bt = Get-ChildItem (Join-Path $sdk 'build-tools') -Directory | Sort-Object Name -Descending | Select-Object -First 1
$platform = Get-ChildItem (Join-Path $sdk 'platforms') -Directory | Sort-Object Name -Descending | Select-Object -First 1
$androidJar = Join-Path $platform.FullName 'android.jar'
$vs = 'C:\Program Files\Microsoft Visual Studio\2022\Professional\Common7\IDE\CommonExtensions\Microsoft\CMake'
$env:PATH = "$vs\CMake\bin;$vs\Ninja;$env:PATH"
if (-not $env:JAVA_HOME) {
    $jdk = Get-ChildItem 'C:\Program Files\Microsoft' -Directory -Filter 'jdk-*' -ErrorAction SilentlyContinue | Select-Object -Last 1
    if ($jdk) { $env:JAVA_HOME = $jdk.FullName }
}
$javac = Join-Path $env:JAVA_HOME 'bin\javac.exe'
$keytool = Join-Path $env:JAVA_HOME 'bin\keytool.exe'
$vulkanSdk = if ($env:VULKAN_SDK) { $env:VULKAN_SDK } else { (Get-ChildItem 'C:\VulkanSDK' -Directory | Sort-Object Name -Descending | Select-Object -First 1).FullName }

# --- Version -------------------------------------------------------------------------------------------------------
$versionFile = Join-Path $here 'VERSION'
$last = [double]::Parse((Get-Content $versionFile -TotalCount 1).Trim(), [Globalization.CultureInfo]::InvariantCulture)
$next = if ($NoBump) { $last } else { [math]::Round($last + 0.01, 2) }
$number = $next.ToString('0.00', [Globalization.CultureInfo]::InvariantCulture)
$label = if ($Release) { $number } else { "${number}_b" }
# versionCode: grows with each version, the release after its beta: 0.01_b -> 10, 0.01 -> 11, 0.02_b -> 20
$code = [int][math]::Round($next * 1000) + $(if ($Release) { 1 } else { 0 })
Write-Host "Tlender Mobile $label (versionCode $code)"

# --- Native library ------------------------------------------------------------------------------------------------
$build = Join-Path $tl 'build-android'
cmake -G Ninja -S $tl -B $build `
    "-DCMAKE_TOOLCHAIN_FILE=$($ndk.FullName)\build\cmake\android.toolchain.cmake" `
    -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-29 -DCMAKE_BUILD_TYPE=Release `
    "-DVulkan_GLSLC_EXECUTABLE=$vulkanSdk\Bin\glslc.exe" "-DVulkan_INCLUDE_DIR=$vulkanSdk\Include" `
    "-DTLENDER_VERSION_LABEL=$label" "-DTL_DIST_CLEAN_PATHS=ON" | Out-Null
if ($LASTEXITCODE -ne 0) { throw 'cmake (configurar) falhou' }
cmake --build $build --target tlender
if ($LASTEXITCODE -ne 0) { throw 'a compilação do libtlender.so falhou' }

# --- Staging -------------------------------------------------------------------------------------------------------
$stage = Join-Path $build 'apk'
if (Test-Path $stage) { Remove-Item -Recurse -Force $stage }
$libDir = Join-Path $stage 'lib\arm64-v8a'
$assets = Join-Path $stage 'assets'
$classes = Join-Path $stage 'classes'
$res = Join-Path $stage 'res'
New-Item -ItemType Directory -Force $libDir, $assets, $classes, $res | Out-Null
$strip = Join-Path $ndk.FullName 'toolchains\llvm\prebuilt\windows-x86_64\bin\llvm-strip.exe'
& $strip --strip-unneeded -o (Join-Path $libDir 'libtlender.so') (Join-Path $build 'libtlender.so')
if ($LASTEXITCODE -ne 0) { throw 'llvm-strip falhou' }
# no path of this machine in the library (TL_DIST_CLEAN_PATHS: -ffile-prefix-map)
$soText = [Text.Encoding]::GetEncoding(28591).GetString([IO.File]::ReadAllBytes((Join-Path $libDir 'libtlender.so')))
foreach ($n in @($root, $root.Replace('\', '/'), $env:USERPROFILE, $env:USERPROFILE.Replace('\', '/'))) {
    if ($soText.IndexOf($n, [StringComparison]::OrdinalIgnoreCase) -ge 0) { throw "libtlender.so tem caminho da máquina ($n)" }
}

# the data folder (release notes, branding, color management, templates) and its list (platform_android.c extracts it)
Copy-Item -Recurse (Join-Path $tl 'data') (Join-Path $assets 'data')
Remove-Item -Force -ErrorAction SilentlyContinue (Join-Path $assets 'data\branding\icon.ico')
# the branding's sources (the art the images were made from, the PC's resource script): nothing reads them at run time
Remove-Item -Recurse -Force -ErrorAction SilentlyContinue (Join-Path $assets 'data\branding\source')
Remove-Item -Force -ErrorAction SilentlyContinue (Join-Path $assets 'data\branding\tlender.rc.in')
# the script examples are for the PC: no Python on Android
Remove-Item -Recurse -Force -ErrorAction SilentlyContinue (Join-Path $assets 'data\script_examples')
# the release notes are the Mobile's own (android/release_notes/<version>/{pt,en,es}.md), not the PC's
Remove-Item -Recurse -Force (Join-Path $assets 'data\release_notes')
Copy-Item -Recurse (Join-Path $here 'release_notes') (Join-Path $assets 'data\release_notes')
# the licenses of the libraries built into libtlender.so (MIT and BSD ask for their text to go with the copies)
$lic = Join-Path $assets 'data\licenses'
New-Item -ItemType Directory -Force $lic | Out-Null
Copy-Item (Join-Path $tl 'external\cimgui\imgui\LICENSE.txt') (Join-Path $lic 'imgui-LICENSE.txt')
Copy-Item (Join-Path $tl 'external\cimgui\LICENSE') (Join-Path $lic 'cimgui-LICENSE.txt')
Copy-Item (Join-Path $tl 'licenses\zstd-LICENSE.txt') (Join-Path $lic 'zstd-LICENSE.txt')
$list = Get-ChildItem -Recurse -File (Join-Path $assets 'data') | ForEach-Object {
    $_.FullName.Substring($assets.Length + 1).Replace('\', '/')
}
[IO.File]::WriteAllLines((Join-Path $assets 'manifest.txt'), $list)

# the launcher icon from the logo, in the densities Android asks for
Add-Type -AssemblyName System.Drawing
$logo = [Drawing.Image]::FromFile((Join-Path $tl 'data\branding\logo.png'))
foreach ($d in @(@('mdpi', 48), @('hdpi', 72), @('xhdpi', 96), @('xxhdpi', 144), @('xxxhdpi', 192))) {
    $dir = Join-Path $res "mipmap-$($d[0])"
    New-Item -ItemType Directory -Force $dir | Out-Null
    $bmp = New-Object Drawing.Bitmap $d[1], $d[1]
    $g = [Drawing.Graphics]::FromImage($bmp)
    $g.InterpolationMode = [Drawing.Drawing2D.InterpolationMode]::HighQualityBicubic
    $g.Clear([Drawing.Color]::Transparent)
    $s = [math]::Min($d[1] / $logo.Width, $d[1] / $logo.Height)
    $w = [int]($logo.Width * $s); $h = [int]($logo.Height * $s)
    $g.DrawImage($logo, [int](($d[1] - $w) / 2), [int](($d[1] - $h) / 2), $w, $h)
    $g.Dispose()
    $bmp.Save((Join-Path $dir 'ic_launcher.png'), [Drawing.Imaging.ImageFormat]::Png)
    $bmp.Dispose()
}
$logo.Dispose()

# --- Java -> dex -----------------------------------------------------------------------------------------------------
$javaFiles = @(Get-ChildItem -Recurse -Filter *.java (Join-Path $here 'java') | ForEach-Object { $_.FullName })
& $javac --release 11 -classpath $androidJar -d $classes -nowarn @javaFiles
if ($LASTEXITCODE -ne 0) { throw 'javac falhou' }
$classFiles = @(Get-ChildItem -Recurse -Filter *.class $classes | ForEach-Object { $_.FullName })
# ARCore (the virtual camera's position, tools/fetch_arcore.ps1): its Java side goes into the same dex when it is there
$arcore = Join-Path $tl 'external\arcore\bin'
$arJar = Join-Path $arcore 'arcore-classes.jar'
if (Test-Path $arJar) { $classFiles += $arJar; Write-Host 'ARCore: incluído (posição da câmera virtual)' }
else { Write-Host 'ARCore: ausente (tools/fetch_arcore.ps1); a câmera virtual fica só com a rotação' }
& (Join-Path $bt.FullName 'd8.bat') --release --min-api 29 --lib $androidJar --output $stage @classFiles
if ($LASTEXITCODE -ne 0) { throw 'd8 falhou' }

# --- Resources, manifest and assets -> APK ---------------------------------------------------------------------------
$aapt2 = Join-Path $bt.FullName 'aapt2.exe'
$resZip = Join-Path $stage 'res.zip'
& $aapt2 compile --dir $res -o $resZip
if ($LASTEXITCODE -ne 0) { throw 'aapt2 compile falhou' }
$unsigned = Join-Path $stage 'unsigned.apk'
& $aapt2 link -o $unsigned -I $androidJar --manifest (Join-Path $here 'AndroidManifest.xml') -R $resZip `
    --version-code $code --version-name $label --min-sdk-version 29 --target-sdk-version 35 --auto-add-overlay
if ($LASTEXITCODE -ne 0) { throw 'aapt2 link falhou' }

# classes.dex, the native library and the assets into the APK (the assets here, not by aapt2 -A: on Windows it writes
# their paths with backslashes and Android finds none of them)
Add-Type -AssemblyName System.IO.Compression
Add-Type -AssemblyName System.IO.Compression.FileSystem
$zip = [IO.Compression.ZipFile]::Open($unsigned, [IO.Compression.ZipArchiveMode]::Update)
Get-ChildItem -Recurse -File $assets | ForEach-Object {
    $entry = 'assets/' + $_.FullName.Substring($assets.Length + 1).Replace('\', '/')
    [void][IO.Compression.ZipFileExtensions]::CreateEntryFromFile($zip, $_.FullName, $entry,
        [IO.Compression.CompressionLevel]::Optimal)
}
[void][IO.Compression.ZipFileExtensions]::CreateEntryFromFile($zip, (Join-Path $stage 'classes.dex'), 'classes.dex',
    [IO.Compression.CompressionLevel]::Optimal)
[void][IO.Compression.ZipFileExtensions]::CreateEntryFromFile($zip, (Join-Path $libDir 'libtlender.so'),
    'lib/arm64-v8a/libtlender.so', [IO.Compression.CompressionLevel]::Optimal)
if (Test-Path $arJar) { # ARCore's C API and its JNI part (Google, ARCore Additional Terms of Service)
    foreach ($so in @('libarcore_sdk_c.so', 'libarcore_sdk_jni.so')) {
        [void][IO.Compression.ZipFileExtensions]::CreateEntryFromFile($zip, (Join-Path $arcore $so), "lib/arm64-v8a/$so",
            [IO.Compression.CompressionLevel]::Optimal)
    }
}
$zip.Dispose()

$aligned = Join-Path $stage 'aligned.apk'
& (Join-Path $bt.FullName 'zipalign.exe') -f -p 4 $unsigned $aligned
if ($LASTEXITCODE -ne 0) { throw 'zipalign falhou' }

# --- Signing ---------------------------------------------------------------------------------------------------------
$keyDir = Join-Path $env:USERPROFILE '.tlender-release'
$keystore = Join-Path $keyDir 'tlender-mobile.keystore'
$passFile = Join-Path $keyDir 'tlender-mobile.keystore.pass'
if (-not (Test-Path $keystore)) {
    New-Item -ItemType Directory -Force $keyDir | Out-Null
    $bytes = New-Object byte[] 24
    [Security.Cryptography.RandomNumberGenerator]::Create().GetBytes($bytes)
    $pass = [Convert]::ToBase64String($bytes).Replace('+', 'a').Replace('/', 'b').Replace('=', '')
    [IO.File]::WriteAllText($passFile, $pass)
    & $keytool -genkeypair -keystore $keystore -storepass $pass -keypass $pass -alias tlender -keyalg RSA -keysize 4096 `
        -validity 36500 -dname 'CN=Tlender Mobile, O=Tlender' | Out-Null
    if ($LASTEXITCODE -ne 0) { throw 'keytool falhou' }
    Write-Host "Nova chave de assinatura do Android: $keystore (guarde junto da release_signing.key)"
}
$dist = Join-Path $root 'dist'
New-Item -ItemType Directory -Force $dist | Out-Null
$apk = Join-Path $dist "Tlender-Mobile-$label-arm64.apk"
& (Join-Path $bt.FullName 'apksigner.bat') sign --ks $keystore --ks-key-alias tlender --ks-pass "file:$passFile" --out $apk $aligned
if ($LASTEXITCODE -ne 0) { throw 'apksigner falhou' }
$hash = (Get-FileHash -Algorithm SHA256 $apk).Hash.ToLower()
[IO.File]::WriteAllText("$apk.sha256", "$hash  $(Split-Path -Leaf $apk)`n")
Remove-Item -Force -ErrorAction SilentlyContinue "$apk.idsig"
# The updater installs only signed packages (src/updater.h): the same key as the PC's releases, through its tlender_updater
$signer = Join-Path $tl 'build-release\Release\tlender_updater.exe'
if (-not (Test-Path $signer)) { $signer = Join-Path $tl 'build-beta\Release\tlender_updater.exe' } # a worktree with betas only
if ($SignKey -and (Test-Path $SignKey) -and (Test-Path $signer)) {
    & $signer --sign $SignKey $apk
    if ($LASTEXITCODE -ne 0) { throw 'a assinatura do atualizador falhou' }
    Write-Host "Assinado para o atualizador: $apk.sig"
} elseif ($Publish) { throw '-Publish precisa da chave de assinatura e do tlender_updater.exe (build-release)' }
$mb = [math]::Round((Get-Item $apk).Length / 1MB, 1)
Write-Host "APK: $apk ($mb MB)"

if ($Release -and -not $NoBump) { [IO.File]::WriteAllText($versionFile, "$number`n") }

if ($Install) {
    $adb = Join-Path $sdk 'platform-tools\adb.exe'
    & $adb install -r $apk
    if ($LASTEXITCODE -ne 0) { throw 'adb install falhou (o aparelho está conectado com a depuração USB ligada?)' }
}

if ($Publish) {
    $notes = Join-Path $here "release_notes\$number\pt.md"
    $tag = "v$label"
    $ghArgs = @('release', 'create', $tag, $apk, "$apk.sha256", "$apk.sig", '-R', 'NathanLourencoPeixoto/tlender-mobile-releases',
              '-t', "Tlender Mobile $label")
    if (Test-Path $notes) { $ghArgs += @('-F', $notes) } else { $ghArgs += @('-n', "Tlender Mobile $label") }
    if (-not $Release) { $ghArgs += '--prerelease' }
    & gh @ghArgs
    if ($LASTEXITCODE -ne 0) { throw 'gh release create falhou' }
}
