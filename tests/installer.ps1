[CmdletBinding()]
param([switch]$Isolated)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$installer = (Resolve-Path -LiteralPath (Join-Path $root 'dist\SystemSoundRecorder-Setup-x64.exe')).Path
$portable = (Resolve-Path -LiteralPath (Join-Path $root 'dist\SystemSoundRecorder.exe')).Path
$hash = (Get-FileHash -LiteralPath $portable -Algorithm SHA256).Hash
$appName = 'System Sound Recorder'
$appId = '{7412D805-E4B5-40C6-AE6A-9F46EA44CD8E}_is1'
$branch = "Microsoft\Windows\CurrentVersion\Uninstall\$appId"
$key = "HKCU:\Software\$branch"
$settings = 'HKCU:\Software\SystemSoundRecorder'
$defaultApp = Join-Path ([Environment]::GetFolderPath('LocalApplicationData')) "Programs\$appName"
$menu = [Environment]::GetFolderPath('Programs')
$tag = 'SSR-Test-' + [guid]::NewGuid().ToString('N')
$testRoot = Join-Path $root "build\$tag"
$appDir = Join-Path $testRoot 'Install Test'
$shortcutDir = if ($Isolated) { Join-Path $menu $tag } else { Join-Path $menu $appName }
$link = Join-Path $shortcutDir "$appName.lnk"
$installed = Join-Path $appDir 'SystemSoundRecorder.exe'
$uninstall = Join-Path $appDir 'unins000.exe'
$control = Join-Path $appDir 'test-recording.wav'
$startup = Join-Path ([Environment]::GetFolderPath('Startup')) "$appName.lnk"
if ($Isolated) {
    $branch = "Microsoft\Windows\CurrentVersion\Uninstall\$($tag)_is1"
    $key = "HKCU:\Software\$branch"
}

function Assert-InstallerCheck([bool]$Ok, [string]$Message) {
    if (!$Ok) { throw $Message }
}
function Test-ExistingRecorder {
    if ($Isolated) { return }
    if (Get-Process -Name SystemSoundRecorder -ErrorAction SilentlyContinue) { throw 'Recorder running. No process will be closed.' }
    $mutex = $null
    if ([Threading.Mutex]::TryOpenExisting('Local\SystemSoundRecorder.Singleton.1',[ref]$mutex)) {
        $mutex.Dispose()
        throw 'An existing recorder is active.'
    }
}
function Invoke-SetupCheck([string]$Program,[string]$LogName,[string[]]$Options=@()) {
    $log = Join-Path $testRoot "$LogName.log"
    $params = @('/SP-','/VERYSILENT','/SUPPRESSMSGBOXES','/NORESTART',"/LOG=""$log""") + $Options
    $p = Start-Process -FilePath $Program -ArgumentList $params -WindowStyle Hidden -Wait -PassThru
    Assert-InstallerCheck ($p.ExitCode -eq 0) "$LogName failed with exit code $($p.ExitCode). Log $log"
}
function Get-RecorderPreferences {
    if (!(Test-Path -LiteralPath $settings)) { return '<absent>' }
    $values = Get-ItemProperty -LiteralPath $settings
    return ($values | Select-Object Output,Input | ConvertTo-Json -Compress)
}

Test-ExistingRecorder
foreach ($prefix in @('HKCU:\Software','HKLM:\Software','HKCU:\Software\WOW6432Node','HKLM:\Software\WOW6432Node')) {
    if (Test-Path -LiteralPath "$prefix\$branch") { throw "Existing installation under $prefix. No changes made." }
}
foreach ($item in @($defaultApp,(Join-Path $menu $appName),$shortcutDir,$testRoot,$startup)) {
    if (Test-Path -LiteralPath $item) { throw "Pre-existing path, refusing to overwrite: $item" }
}
$original = Get-RecorderPreferences
New-Item -ItemType Directory -Path $testRoot | Out-Null
Write-Output "Isolated test folder: $testRoot"
if ($Isolated) {
    # Compile the same recipe with independent setup and app identities.
    # Never start the installed binary in this mode, even without other recorders.
    $v = (Get-Item -LiteralPath $portable).VersionInfo
    $compiler = Join-Path $root 'build\inno-7.1.1\ISCC.exe'
    & $compiler /Q "/O$testRoot" '/FTestSetup' "/DTestId=$tag" "/DReleaseVersion=$($v.FileVersion)" "/DNumericVersion=$($v.FileMajorPart).$($v.FileMinorPart).$($v.FileBuildPart).$($v.FilePrivatePart)" (Join-Path $root 'installer\recorder.iss')
    if ($LASTEXITCODE) { throw 'Test installer compile failed' }
    $installer = Join-Path $testRoot 'TestSetup.exe'
}
$extra = @('/NOCLOSEAPPLICATIONS','/NORESTARTAPPLICATIONS',"/DIR=""$appDir""")
Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class InstalledRecorderCheck {
    [DllImport("user32.dll",CharSet=CharSet.Unicode)] public static extern IntPtr FindWindow(string c, string n);
    [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr w,out int pid);
    [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr w,int m,int a,int b);
    public static IntPtr GetOwnWindow(int pid) {
        var h=FindWindow("SystemSoundRecorder.Bar.1",null);
        int id;
        GetWindowThreadProcessId(h,out id);
        return id==pid ? h : IntPtr.Zero;
    }
}
'@
try {
    foreach ($pass in @('install','reinstall')) {
        Test-ExistingRecorder
        Invoke-SetupCheck $installer $pass $extra
        $reg = Get-ItemProperty -LiteralPath $key
        Assert-InstallerCheck ($reg.DisplayName -eq $appName) 'Wrong Apps listing'
        Assert-InstallerCheck ($reg.DisplayVersion -eq (Get-Item -LiteralPath $portable).VersionInfo.FileVersion) 'Wrong version'
        Assert-InstallerCheck ($reg.InstallLocation.TrimEnd('\') -eq $appDir) 'Unexpected installation path'
        Assert-InstallerCheck ($reg.UninstallString.Trim('"') -eq $uninstall) 'Uninstall entry does not point into test folder'
        Assert-InstallerCheck ((Get-FileHash -LiteralPath $installed).Hash -eq $hash) 'Payload differs from portable executable'
        Assert-InstallerCheck (Test-Path -LiteralPath $link) 'No Start Menu shortcut'
        $shell = New-Object -ComObject WScript.Shell
        $shortcut = $shell.CreateShortcut($link)
        Assert-InstallerCheck ($shortcut.TargetPath -eq $installed) 'Bad shortcut target'
        Assert-InstallerCheck ($shortcut.WorkingDirectory -eq $appDir) 'Bad working directory'
        $contents = Get-ChildItem -LiteralPath $appDir -Force
        Write-Output "Contents after $pass : $($contents.Name -join ', ')"
        $allowed = @('SystemSoundRecorder.exe','unins000.exe','unins000.dat','unins000.msg')
        if ($pass -eq 'reinstall') { $allowed += 'test-recording.wav' }
        foreach ($item in $contents) { Assert-InstallerCheck ($item.Name -in $allowed) "Unexpected file $($item.Name)" }
        Assert-InstallerCheck (!(Test-Path -LiteralPath $startup)) 'Unexpected Startup shortcut'
        Assert-InstallerCheck (!(Test-Path -LiteralPath $defaultApp)) 'Unexpected default installation'
        Assert-InstallerCheck ((Get-RecorderPreferences) -eq $original) 'Recorder preferences changed'
        Test-ExistingRecorder
        if ($pass -eq 'install') {
            [IO.File]::WriteAllText($control,$tag)
            Write-Output "PASS per-user install, shortcut, registry, executable SHA-256 $hash"
        } else {
            Assert-InstallerCheck ([IO.File]::ReadAllText($control) -eq $tag) 'Reinstall affected test marker'
            Write-Output 'PASS in-place reinstall, original marker and settings intact'
        }
    }

    if (!$Isolated) {
    # Start only our copy. Do not click or use the recorder, or close a different PID.
    Test-ExistingRecorder
    $instance = Start-Process -FilePath $installed -WindowStyle Hidden -PassThru
    $until = [DateTime]::UtcNow.AddSeconds(10)
    do {
        Start-Sleep -Milliseconds 50
        $hwnd = [InstalledRecorderCheck]::GetOwnWindow($instance.Id)
    } until ($hwnd -ne [IntPtr]::Zero -or $instance.HasExited -or [DateTime]::UtcNow -gt $until)
    Assert-InstallerCheck ($hwnd -ne [IntPtr]::Zero) 'Installed application did not create its window'
    [void][InstalledRecorderCheck]::PostMessage($hwnd,0x10,0,0)
    Assert-InstallerCheck ($instance.WaitForExit(5000) -and $instance.ExitCode -eq 0) 'Installed application did not exit cleanly'
    Write-Output 'PASS installed executable launched and closed without capture'
    }
} finally {
    if ((Test-Path -LiteralPath $uninstall) -and (Test-Path -LiteralPath $key)) {
        $reg = Get-ItemProperty -LiteralPath $key
        if ($reg.InstallLocation.TrimEnd('\') -eq $appDir -and $reg.UninstallString.Trim('"') -eq $uninstall) {
            Test-ExistingRecorder
            Invoke-SetupCheck $uninstall 'uninstall'
        }
    }
}
Assert-InstallerCheck (!(Test-Path -LiteralPath $key)) 'Uninstall entry remained'
Assert-InstallerCheck (!(Test-Path -LiteralPath $link)) 'Shortcut remained'
Assert-InstallerCheck (!(Test-Path -LiteralPath $shortcutDir)) 'Test Start Menu group remained'
Assert-InstallerCheck (!(Test-Path -LiteralPath $defaultApp)) 'Unexpected install in user profile'
Assert-InstallerCheck ((Get-RecorderPreferences) -eq $original) 'Settings changed during uninstall'
Assert-InstallerCheck ((Get-FileHash -LiteralPath $portable).Hash -eq $hash) 'Portable executable modified'
Assert-InstallerCheck ([IO.File]::ReadAllText($control) -eq $tag) 'Uninstall affected a file outside the package'
Assert-InstallerCheck (@(Get-ChildItem -LiteralPath $appDir -Force).Count -eq 1) 'Payload or uninstall files remained'
Remove-Item -LiteralPath $control
[IO.Directory]::Delete($appDir,$false)
if ($Isolated) { Remove-Item -LiteralPath $installer }
Write-Output 'PASS uninstalled, test Start Menu group and Apps entry removed, unrelated file preserved'
