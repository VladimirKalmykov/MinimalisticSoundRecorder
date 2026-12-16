[CmdletBinding()]
param([string]$Compiler)
$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
if (!$Compiler) {
    $Compiler = Join-Path $root 'build\inno-7.1.1\ISCC.exe'
}
if (!(Test-Path -LiteralPath $Compiler -PathType Leaf)) {
    throw 'Inno Setup 7 is required. Run .\installer\get-compiler.ps1 or pass -Compiler <path to ISCC.exe>.'
}
$exe = Join-Path $root 'dist\SystemSoundRecorder.exe'
$ico = Join-Path $root 'build\app.ico'
$dest = Join-Path $root 'dist\SystemSoundRecorder-Setup-x64.exe'
if (!(Test-Path -LiteralPath $exe) -or !(Test-Path -LiteralPath $ico)) {
    throw 'Missing recorder or icon. Build the app with .\build.ps1 first.'
}

function Test-X64Executable([string]$File) {
    $reader = [IO.BinaryReader]::new([IO.File]::OpenRead($File))
    try {
        $reader.BaseStream.Position = 0x3C
        $reader.BaseStream.Position = $reader.ReadUInt32()
        if ($reader.ReadUInt32() -ne 0x4550 -or $reader.ReadUInt16() -ne 0x8664) {
            throw "Expected an x64 executable: $File"
        }
    } finally { $reader.Dispose() }
}

Test-X64Executable $exe
$hash = (Get-FileHash -LiteralPath $exe -Algorithm SHA256).Hash
$v = (Get-Item -LiteralPath $exe).VersionInfo
$release = "$($v.FileMajorPart).$($v.FileMinorPart).$($v.FileBuildPart)"
$numeric = "$release.$($v.FilePrivatePart)"
if ($numeric -eq '0.0.0.0') { throw 'Missing application version' }
if ($v.FilePrivatePart) { $release = $numeric }

# Use the high-DPI icon produced alongside the EXE for the wizard header.
Add-Type -AssemblyName System.Drawing
$icon = [System.Drawing.Icon]::new($ico,256,256)
try {
    $bitmap = $icon.ToBitmap()
    try {
        $bitmap.Save((Join-Path $root 'build\setup-mark.png'),[System.Drawing.Imaging.ImageFormat]::Png)
    } finally { $bitmap.Dispose() }
} finally { $icon.Dispose() }

& $Compiler "/DReleaseVersion=$release" "/DNumericVersion=$numeric" (Join-Path $root 'installer\recorder.iss')
if ($LASTEXITCODE -ne 0) { throw "Inno Setup failed with exit code $LASTEXITCODE" }
Test-X64Executable $dest
if ((Get-FileHash -LiteralPath $exe -Algorithm SHA256).Hash -ne $hash) { throw 'Portable EXE changed during packaging' }
Get-Item -LiteralPath $dest | Select-Object FullName,Length
Get-FileHash -LiteralPath $dest -Algorithm SHA256 | Select-Object -ExpandProperty Hash
