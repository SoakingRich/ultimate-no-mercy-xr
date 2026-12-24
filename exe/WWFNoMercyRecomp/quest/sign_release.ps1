# Signs an app from build_apk.ps1 with your own release key, to publish it. The first time, it makes the key.
#   quest\sign_release.ps1 -Apk <built.apk> -Out <release.apk> -Key <a .keystore outside the repository>
# It asks for the key's password here (hidden as you type); the password is never written to a file. Back up the key and the password: without
# them no update can be installed over an app signed with it.
param([Parameter(Mandatory)][string]$Apk, [Parameter(Mandatory)][string]$Out, [Parameter(Mandatory)][string]$Key,
      [string]$Sdk = "$env:LOCALAPPDATA\Android\Sdk", [string]$Java = $env:JAVA_HOME)
$ErrorActionPreference = 'Stop'
$Key = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Key)
for ($d = Split-Path $Key; $d; $d = Split-Path $d) { if (Test-Path "$d\.git") { throw 'Keep the key outside the repository, so that it is never published.' } }
if (-not (Test-Path $Java)) { throw 'Set JAVA_HOME, or give -Java.' }
$bt = (Get-ChildItem "$Sdk\build-tools" | Where-Object Name -match '^\d+\.\d+\.\d+$' | Sort-Object { [version]$_.Name } | Select-Object -Last 1).FullName
$ErrorActionPreference = 'Continue'
function Ask($what) { [Runtime.InteropServices.Marshal]::PtrToStringBSTR([Runtime.InteropServices.Marshal]::SecureStringToBSTR((Read-Host $what -AsSecureString))) }
$new = -not (Test-Path $Key); $given = $env:NM_KEY_PASS      # (for the two tools below; cleared at the end)
try {
if (-not $given) {
    if ($new) {
        Write-Host 'This makes a new release key. Choose a password and keep it somewhere safe.'
        do { $a = Ask 'New password (6 characters or more)'; $ok = $a.Length -ge 6 -and $a -ceq (Ask 'The same password again'); if (-not $ok) { Write-Host 'Too short, or not the same twice. Try again.' } } until ($ok)
        $env:NM_KEY_PASS = $a
    } else { $env:NM_KEY_PASS = Ask 'The password of your release key' }
}
if ($new) {
    $null = New-Item -ItemType Directory -Force (Split-Path $Key)
    & "$Java\bin\keytool.exe" -genkeypair -keystore $Key -storetype PKCS12 -storepass:env NM_KEY_PASS -alias release -keyalg RSA -keysize 4096 -validity 10950 -dname 'CN=Ultimate No Mercy XR'
    if ($LASTEXITCODE -or -not (Test-Path $Key)) { throw 'The key was not made.' }
}
& "$Java\bin\java.exe" -jar "$bt\lib\apksigner.jar" sign --ks $Key --ks-key-alias release --ks-pass env:NM_KEY_PASS --v4-signing-enabled false --out $Out $Apk
if ($LASTEXITCODE) { throw 'It was not signed. Is the password right?' }
} finally { if (-not $given) { $env:NM_KEY_PASS = $null } }
& "$Java\bin\java.exe" -jar "$bt\lib\apksigner.jar" verify --print-certs $Out
if ($LASTEXITCODE) { throw 'The signature does not check out.' }
$sum = (Get-FileHash $Out -Algorithm SHA256).Hash.ToLower()
"$sum  $(Split-Path $Out -Leaf)`n" | Set-Content "$Out.sha256" -Encoding ascii -NoNewline
Write-Host "Signed: $Out"
Write-Host "Back up this file and its password: $Key"
