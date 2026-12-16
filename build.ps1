[CmdletBinding()]
param([switch]$Tests)
$ErrorActionPreference = 'Stop'
Set-Location -LiteralPath $PSScriptRoot
$finder = Join-Path ([Environment]::GetFolderPath('ProgramFilesX86')) 'Microsoft Visual Studio\Installer\vswhere.exe'
$vs = & $finder -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (!$vs) { throw 'Install Visual Studio Build Tools with Desktop development with C++.' }
$vc = Join-Path $vs 'VC\Auxiliary\Build\vcvars64.bat'
foreach ($line in (& $env:ComSpec /d /c "call ""$vc"" >nul && set")) {
    if ($line -match '^([^=]+)=(.*)$') { [Environment]::SetEnvironmentVariable($Matches[1],$Matches[2], 'Process') }
}
New-Item -ItemType Directory -Force -Path 'build','dist' | Out-Null
$opts = @('/nologo','/std:c++17','/utf-8','/EHsc','/W4','/permissive-','/MT','/O2',
          '/Gy','/DUNICODE','/D_UNICODE','/DNOMINMAX','/D_WIN32_WINNT=0x0A00','/Isrc')
$libs = @('user32.lib','gdi32.lib','shell32.lib','ole32.lib','uuid.lib','advapi32.lib','winmm.lib',
          'propsys.lib','comctl32.lib','d2d1.lib','dwrite.lib','windowscodecs.lib','shlwapi.lib','ksuser.lib','comdlg32.lib')
if ($Tests) {
    & cl.exe @opts 'tests\audio.cpp' '/Fo:build\audio.obj' '/Fe:build\audio-test.exe' /link @libs
    if ($LASTEXITCODE) { throw 'Audio test build failed' }
    & .\build\audio-test.exe
    if ($LASTEXITCODE) { throw 'Audio tests failed' }
    foreach ($fixture in @('build\synthetic.wav','build\sparse-rf64.wav')) {
        if (Test-Path -LiteralPath $fixture) {
            try {
                if (Get-Command ffprobe.exe -ErrorAction SilentlyContinue) {
                    $expected = if ($fixture -like '*rf64*') { '28800.000000' } else { '3.000000' }
                    $data = & ffprobe.exe -v error -show_entries stream=duration,sample_rate,channels,codec_name -of json $fixture | ConvertFrom-Json
                    $stream = $data.streams[0]
                    if ($stream.duration -ne $expected -or $stream.sample_rate -ne '48000' -or $stream.channels -ne 2 -or $stream.codec_name -ne 'pcm_s16le') { throw "Invalid $fixture" }
                    Write-Output "PASS ffprobe $fixture, stereo PCM 48 kHz, $expected s"
                }
            } finally {
                Remove-Item -LiteralPath $fixture
            }
        }
    }
}
& cl.exe @opts 'tools\icon.cpp' '/Fo:build\icon.obj' '/Fe:build\icon.exe' /link @libs
if ($LASTEXITCODE) { throw 'Icon build failed' }
& .\build\icon.exe
if ($LASTEXITCODE) { throw 'Icon creation failed' }
if (Test-Path -LiteralPath 'src\main.cpp') {
    & rc.exe /nologo /fo build\app.res src\app.rc
    if ($LASTEXITCODE) { throw 'Resource build failed' }
    & cl.exe @opts 'src\main.cpp' '/Fo:build\main.obj' '/Fe:dist\SystemSoundRecorder.exe' /link 'build\app.res' @libs /SUBSYSTEM:WINDOWS /OPT:REF /OPT:ICF /MANIFEST:NO
    if ($LASTEXITCODE) { throw 'Build failed' }
    if ($Tests) {
        & cl.exe @opts 'tests\ui.cpp' '/Fo:build\ui.obj' '/Fe:build\ui-test.exe' /link 'build\app.res' @libs /MANIFEST:NO
        if ($LASTEXITCODE) { throw 'UI test build failed' }
        & .\build\ui-test.exe
        if ($LASTEXITCODE) { throw 'UI tests failed' }
        & cl.exe @opts 'tests\session.cpp' '/Fo:build\session.obj' '/Fe:build\session-test.exe' /link 'build\app.res' @libs /MANIFEST:NO
        if ($LASTEXITCODE) { throw 'Session test build failed' }
    }
}
