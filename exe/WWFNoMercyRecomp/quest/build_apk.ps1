# [xr] The Quest 3 app from the arm64 build (docs/BUILDING-XR.md): no Gradle, only the Android SDK's own tools.
#   quest\build_apk.ps1 -Build <the CMake build folder> -GameFiles <an unpacked release of Ultimate No Mercy> -Out <x.apk>
# -GameFiles: the folder with firstrun\, defaults\, assets\ ... from the release zip (it holds no game data).
# The app holds no ROM. Like the Windows release, it does hold the game's code translated by N64Recomp.
# -Ndk, -OpenXrSdk: where the licences of the C++ runtime and the OpenXR loader are read from. It is signed with a debug key; sign_release.ps1 signs one to publish.
param([Parameter(Mandatory)][string]$Build, [Parameter(Mandatory)][string]$GameFiles, [Parameter(Mandatory)][string]$Out,
      [string]$Sdk = "$env:LOCALAPPDATA\Android\Sdk", [string]$Ndk = "28.2.13676358", [string]$Java = $env:JAVA_HOME, [string]$OpenXrSdk)
$ErrorActionPreference = 'Stop'
$here = $PSScriptRoot
$bt = (Get-ChildItem "$Sdk\build-tools" | Where-Object Name -match '^\d+\.\d+\.\d+$' | Sort-Object { [version]$_.Name } | Select-Object -Last 1).FullName
$jar = (Get-ChildItem "$Sdk\platforms" | Where-Object Name -match '^android-\d+$' | Sort-Object { [int]($_.Name -replace '\D') } | Select-Object -Last 1).FullName + '\android.jar'
$llvm = "$Sdk\ndk\$Ndk\toolchains\llvm\prebuilt\windows-x86_64"
function Step($what, [scriptblock]$run) { $ErrorActionPreference = 'Continue'; & $run; if ($LASTEXITCODE) { throw "$what failed ($LASTEXITCODE)" } }
$w = "$Build\apk"
if (Test-Path $w) { Remove-Item -Recurse -Force $w }
$null = New-Item -ItemType Directory -Force "$w\lib\arm64-v8a", "$w\assets\game", "$w\classes", "$w\dex"
$libs = @("$Build\libNoMercyRecompiled.so", "$llvm\sysroot\usr\lib\aarch64-linux-android\libc++_shared.so")
$libs += (Get-ChildItem $Build -Recurse -Include libSDL2.so, libopenxr_loader.so | Where-Object FullName -notlike "$w*" | Sort-Object Name -Unique).FullName
foreach ($l in $libs) { Step "strip $l" { & "$llvm\bin\llvm-strip.exe" --strip-unneeded $l -o "$w\lib\arm64-v8a\$(Split-Path $l -Leaf)" } }
foreach ($d in 'assets', 'defaults', 'firstrun', 'mods', 'arenas', 'stories', 'texturepacks', 'wrestlers') { if (Test-Path "$GameFiles\$d") { Copy-Item -Recurse "$GameFiles\$d" "$w\assets\game\$d" } }
$null = New-Item -ItemType Directory "$w\assets\game\roms"
Set-Content "$w\assets\game\roms\README.txt" 'Your own WWF No Mercy (USA) (Rev 1) ROM goes here.' -Encoding ascii
Set-Content "$w\assets\game\portable.txt" 'settings and saves are kept here' -Encoding ascii
# The licences: the GPL (COPYING), the libraries' own, and what the original's release ships for the code both hold
$null = New-Item -ItemType Directory "$w\assets\game\licenses"
$lic = @("$GameFiles\COPYING") + (Get-ChildItem $GameFiles -File -Filter '*_LICENSE.txt').FullName
if (-not $OpenXrSdk) { $OpenXrSdk = ((Get-Content "$Build\CMakeCache.txt" | Where-Object { $_ -match '^ARCADE_OPENXR_SDK:' }) -replace '^[^=]*=', '') }
foreach ($l in $lic) { Copy-Item $l "$w\assets\game\licenses\" }
Copy-Item "$OpenXrSdk\LICENSES\Apache-2.0.txt" "$w\assets\game\licenses\OpenXR-loader_LICENSE.txt"
Copy-Item "$Sdk\ndk\$Ndk\NOTICE.toolchain" "$w\assets\game\licenses\Android-NDK_libcxx_NOTICE.txt"
Copy-Item "$here\SOURCE.txt" "$w\assets\game\licenses\SOURCE.txt"
foreach ($f in 'gamecontrollerdb.txt', 'recompcontrollerdb.txt') { Copy-Item "$GameFiles\$f" "$w\assets\game\$f" }
$roms = Get-ChildItem "$w\assets" -Recurse -File | Where-Object { $_.Extension -in '.z64', '.n64', '.v64', '.rvz', '.xdelta' }
if ($roms) { throw "a ROM is among the app's files: $($roms.Name -join ', ')" }
Step 'aapt2 compile' { & "$bt\aapt2.exe" compile --dir "$here\res" -o "$w\res.zip" }
Step 'aapt2 link' { & "$bt\aapt2.exe" link -o "$w\u.apk" -I $jar --manifest "$here\AndroidManifest.xml" --min-sdk-version 29 --target-sdk-version 32 "$w\res.zip" }
# (jar, not aapt2's -A: that one writes the folders' names with backslashes on Windows, and Android doesn't find them)
Step 'adding the files' { & "$Java\bin\jar.exe" --update --file "$w\u.apk" --no-manifest -C $w assets }
Step 'javac' { & "$Java\bin\javac.exe" -nowarn --release 11 -classpath $jar -d "$w\classes" (Get-ChildItem "$here\java" -Recurse -Filter *.java).FullName }
Step 'd8' { & "$Java\bin\java.exe" -cp "$bt\lib\d8.jar" com.android.tools.r8.D8 --release --min-api 29 --lib $jar --output "$w\dex" (Get-ChildItem "$w\classes" -Recurse -Filter *.class).FullName }
Push-Location $w
try { Copy-Item dex\classes.dex .; Step 'adding the code' { & "$bt\aapt.exe" add u.apk classes.dex (Get-ChildItem lib\arm64-v8a | ForEach-Object { "lib/arm64-v8a/$($_.Name)" }) | Out-Null } } finally { Pop-Location }
Step 'zipalign' { & "$bt\zipalign.exe" -f -p 4 "$w\u.apk" "$w\a.apk" }
$key = "$Build\quest-debug.keystore"
if (-not (Test-Path $key)) { Step 'a debug key' { & "$Java\bin\keytool.exe" -genkeypair -keystore $key -storepass android -keypass android -alias debug -keyalg RSA -keysize 2048 -validity 10000 -dname 'CN=Android Debug' } }
Step 'signing' { & "$Java\bin\java.exe" -jar "$bt\lib\apksigner.jar" sign --ks $key --ks-pass pass:android --key-pass pass:android --out $Out "$w\a.apk" }
Get-Item $Out | Select-Object Name, Length
