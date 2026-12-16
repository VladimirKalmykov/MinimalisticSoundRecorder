$ErrorActionPreference = 'Stop'
$exe = (Resolve-Path -LiteralPath "$PSScriptRoot\..\dist\SystemSoundRecorder.exe").Path
if (Get-Process -Name 'SystemSoundRecorder' -ErrorAction SilentlyContinue) { throw 'An existing recorder is running. Skipping smoke test.' }
Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class RecorderUI {
    [StructLayout(LayoutKind.Sequential)] public struct Rect { public int left,top,right,bottom; }
    [DllImport("user32.dll",CharSet=CharSet.Unicode)] public static extern IntPtr FindWindow(string c,string name);
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr w, out Rect r);
    [DllImport("user32.dll")] public static extern uint GetDpiForWindow(IntPtr w);
    [DllImport("user32.dll")] public static extern IntPtr SetThreadDpiAwarenessContext(IntPtr value);
    [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr w,out int pid);
    [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr w);
    [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr w,int m,int a,int b);
    public static void Click(IntPtr w,int x,int y) {
        double k = GetDpiForWindow(w)/96.0;
        int p = (int)((x+8)*k) | ((int)((y+8)*k)<<16);
        PostMessage(w,0x201,1,p);
        PostMessage(w,0x202,0,p);
    }
    public static int LogicalHeight(IntPtr w) {
        Rect r;
        GetWindowRect(w,out r);
        return (int)Math.Round((r.bottom-r.top)*96.0/GetDpiForWindow(w))-16;
    }
}
'@
$timer = [Diagnostics.Stopwatch]::StartNew()
$previousDpi = [RecorderUI]::SetThreadDpiAwarenessContext([IntPtr]::new(-4))
$app = Start-Process -FilePath $exe -WindowStyle Hidden -PassThru
$handle = [IntPtr]::Zero
try {
    do {
        Start-Sleep -Milliseconds 25
        $handle = [RecorderUI]::FindWindow('SystemSoundRecorder.Bar.1','Запись системного звука')
        if ($app.HasExited) { throw "App exited with code $($app.ExitCode)." }
        if ($timer.Elapsed.TotalSeconds -gt 20) { throw "Window not found. $($app.Id), $($app.MainWindowTitle)" }
    } until ($handle -ne [IntPtr]::Zero)
    $owner = 0
    [void][RecorderUI]::GetWindowThreadProcessId($handle,[ref]$owner)
    if ($owner -ne $app.Id) { $handle=[IntPtr]::Zero; throw 'Unexpected existing process.' }
    [void][RecorderUI]::PostMessage($handle,0x8002,0,0)
    do {
        Start-Sleep -Milliseconds 30
        if ($timer.Elapsed.TotalSeconds -gt 5) {
            $r = [RecorderUI+Rect]::new()
            [void][RecorderUI]::GetWindowRect($handle,[ref]$r)
            throw "Bar not ready. Visible $([RecorderUI]::IsWindowVisible($handle)) DPI $([RecorderUI]::GetDpiForWindow($handle)) height $([RecorderUI]::LogicalHeight($handle)) rect $($r.left) $($r.top) $($r.right) $($r.bottom)"
        }
    } until ([RecorderUI]::IsWindowVisible($handle) -and [RecorderUI]::LogicalHeight($handle) -eq 32)
    Write-Output "PASS launched, 32 DIP bar, $($timer.ElapsedMilliseconds) ms including polling"
    [RecorderUI]::Click($handle,352,16)
    Start-Sleep -Milliseconds 550
    if ([RecorderUI]::LogicalHeight($handle) -ne 250) { throw "settings height $([RecorderUI]::LogicalHeight($handle))" }
    [RecorderUI]::Click($handle,90,114)
    Start-Sleep -Milliseconds 350
    if ([RecorderUI]::LogicalHeight($handle) -eq 250) { throw 'Output selector did not open.' }
    [void][RecorderUI]::PostMessage($handle,0x100,27,0)
    Start-Sleep -Milliseconds 100
    [RecorderUI]::Click($handle,90,175)
    Start-Sleep -Milliseconds 350
    if ([RecorderUI]::LogicalHeight($handle) -eq 250) { throw 'Input selector did not open.' }
    Write-Output 'PASS settings and both device selectors'
    [void][RecorderUI]::PostMessage($handle,0x100,27,0)
    Start-Sleep -Milliseconds 150
    [RecorderUI]::Click($handle,95,222)
    Start-Sleep -Milliseconds 350
    if ([RecorderUI]::IsWindowVisible($handle)) { throw 'Tray hide failed' }
    $second = Start-Process -FilePath $exe -WindowStyle Hidden -PassThru
    if (!$second.WaitForExit(5000) -or $second.ExitCode -ne 0) { throw 'Second instance did not exit' }
    Start-Sleep -Milliseconds 300
    if (![RecorderUI]::IsWindowVisible($handle) -or $app.HasExited) { throw 'No restore' }
    Write-Output 'PASS tray and single-instance restore'
} finally {
    [void][RecorderUI]::SetThreadDpiAwarenessContext($previousDpi)
    if ($handle -ne [IntPtr]::Zero -and !$app.HasExited) {
        [void][RecorderUI]::PostMessage($handle,0x10,0,0)
        if (!$app.WaitForExit(5000) -or $app.ExitCode -ne 0) { throw 'App did not exit cleanly' }
        Write-Output 'PASS clean exit'
    }
}
