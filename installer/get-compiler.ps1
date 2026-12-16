# Optional bootstrap. Extract the official portable compiler only inside build\.
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$build = Join-Path $root 'build'
New-Item -ItemType Directory -Path $build -Force | Out-Null
$out = Join-Path $build 'inno-7.1.1'
$setup = Join-Path $build 'innosetup-7.1.1-x64.exe'
if (Test-Path -LiteralPath (Join-Path $out 'ISCC.exe')) {
    Write-Output "Compiler already available in $out"
    return
}
if (Test-Path -LiteralPath $out) { throw "Refusing to extract over an existing folder: $out" }
if (!(Test-Path -LiteralPath $setup)) {
    $uri = 'https://github.com/jrsoftware/issrc/releases/download/is-7_1_1/innosetup-7.1.1-x64.exe'
    Invoke-WebRequest -UseBasicParsing -Uri $uri -OutFile $setup -TimeoutSec 120
}
$hash = '8A5A6711C3766A6E5FB74F280BA0E3551E719CE94538D901FDBD1F8F9920B3F0'
if ((Get-FileHash -LiteralPath $setup -Algorithm SHA256).Hash -ne $hash) { throw 'Compiler download checksum mismatch' }
$sig = Get-AuthenticodeSignature -LiteralPath $setup
if ($sig.Status -ne 'Valid' -or $sig.SignerCertificate.Subject -notlike 'CN=Pyrsys B.V.,*') { throw 'Unexpected Inno Setup signature' }
$argsSetup = @('/PORTABLE=1','/CURRENTUSER','/VERYSILENT','/SUPPRESSMSGBOXES','/SP-',
    '/NORESTART','/NOCLOSEAPPLICATIONS','/NORESTARTAPPLICATIONS','/NOICONS','/TASKS=""',"/DIR=""$out""")
$p = Start-Process -FilePath $setup -ArgumentList $argsSetup -WindowStyle Hidden -PassThru -Wait
if ($p.ExitCode -ne 0 -or !(Test-Path -LiteralPath (Join-Path $out 'ISCC.exe'))) {
    throw "Portable compiler extraction failed ($($p.ExitCode))"
}
Write-Output "Portable compiler ready in $out"
