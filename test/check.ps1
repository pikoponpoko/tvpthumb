# TVPthumb の動作確認（Windows）。.tvpp には書き込まない。結果は <Work>\check_log.txt
#   powershell -NoProfile -ExecutionPolicy Bypass -File check.ps1 -Tvpp <.tvpp> [-Work <フォルダー>] [-Install] [-QuickLook]
#   -Install    zip の install.bat でインストールし、prevhost.exe（エクスプローラーと同じ道）で再生を試す
#   -QuickLook  QuickLook があればプラグインを入れて QuickLook を再起動し、.tvpp を開いて 2 回撮る
param(
    [Parameter(Mandatory = $true)][string]$Tvpp,
    [string]$Zip,
    [string]$Work = "$env:TEMP\tvpthumb_check",
    [switch]$Install,
    [switch]$QuickLook
)
$ErrorActionPreference = 'Stop'
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
if (-not (Test-Path -LiteralPath $Tvpp)) { throw "not found: $Tvpp" }
$up = Split-Path -Parent $here
foreach ($d in $here, $up) {
    if (-not $Zip) { $Zip = (Get-ChildItem -LiteralPath $d -Filter 'tvpthumb-*.zip' -ErrorAction SilentlyContinue | Sort-Object Name | Select-Object -Last 1).FullName }
}
if (-not $Zip) { throw 'tvpthumb-*.zip not found (-Zip)' }
$pkg = Join-Path $Work 'pkg'
$shots = Join-Path $Work 'shots'
New-Item -ItemType Directory -Force -Path $pkg, $shots | Out-Null
Expand-Archive -Force -LiteralPath $Zip -DestinationPath $pkg
$dir = (Get-ChildItem -LiteralPath $pkg -Directory | Select-Object -First 1).FullName
# 動作確認用の exe は、このファイルの横・test・..\dist の順に探す
function TestExe([string]$name) {
    foreach ($d in $here, (Join-Path $here 'test'), (Join-Path $up 'dist')) {
        $f = Join-Path $d $name
        if (Test-Path -LiteralPath $f) { return $f }
    }
    throw "not found: $name"
}
$t64 = TestExe 'tvpthumb_test_x64.exe'
$t86 = TestExe 'tvpthumb_test_x86.exe'
$log = Join-Path $Work 'check_log.txt'
$results = New-Object System.Collections.Generic.List[string]
"TVPthumb check $(Get-Date -Format s)`r`nzip: $Zip`r`ntvpp: $Tvpp ($([math]::Round((Get-Item -LiteralPath $Tvpp).Length / 1MB)) MB)`r`n" | Set-Content -Encoding UTF8 $log
$ErrorActionPreference = 'Continue'   # ここからは外のコマンドの標準エラーで止めない

function Step([string]$name, [string]$exe, [string[]]$a) {
    "===== $name" | Add-Content -Encoding UTF8 $log
    $sw = [Diagnostics.Stopwatch]::StartNew()
    $out = & $exe @a 2>&1 | Out-String
    $rc = $LASTEXITCODE
    $out.TrimEnd() | Add-Content -Encoding UTF8 $log
    "(exit $rc, $([math]::Round($sw.Elapsed.TotalSeconds, 1)) s)`r`n" | Add-Content -Encoding UTF8 $log
    $results.Add(('{0,-24} {1}' -f $name, $(if ($rc -eq 0) { 'OK' } else { "NG (exit $rc)" })))
}

# 1. DLL を直接読む（登録しない）
Step 'x64 play (file)' $t64 @('play', "$dir\tvpthumb_x64.dll", $Tvpp, "$shots\x64", '960', '600')
Step 'x64 play (proxy)' $t64 @('play', "$dir\tvpthumb_x64.dll", $Tvpp, "$shots\x64p", '960', '600', 'proxy')
Step 'x64 cycle' $t64 @('cycle', "$dir\tvpthumb_x64.dll", $Tvpp, '20')
Step 'x64 capi' $t64 @('capi', "$dir\tvpthumb_x64.dll", $Tvpp, "$Work\capi.raw", '320', '180')
Remove-Item -LiteralPath "$Work\capi.raw" -ErrorAction SilentlyContinue
Step 'x86 play (file)' $t86 @('play', "$dir\tvpthumb_x86.dll", $Tvpp, "$shots\x86", '960', '600')

# 2. インストールして prevhost.exe で
if ($Install) {
    "===== install.bat" | Add-Content -Encoding UTF8 $log
    $out = & cmd.exe /c "$dir\install.bat" 2>&1 | Out-String   # 引用符なしで呼ぶ（最後の待ちに入らない）
    $rc = $LASTEXITCODE
    $out.TrimEnd() | Add-Content -Encoding UTF8 $log
    $results.Add(('{0,-24} {1}' -f 'install.bat', $(if ($rc -eq 0) { 'OK' } else { "NG (exit $rc)" })))
    Step 'x64 play (prevhost)' $t64 @('play', '-', $Tvpp, "$shots\host64", '960', '600', 'host')
    Step 'x86 play (prevhost)' $t86 @('play', '-', $Tvpp, "$shots\host86", '960', '600', 'host')
    Step 'thumbnail (shell)' $t64 @('shell', $Tvpp, "$shots\thumb.png", '256')
}

# 3. ほかのビューアー
$found = @()
$qlExe = @("$env:ProgramFiles\QuickLook\QuickLook.exe", "${env:ProgramFiles(x86)}\QuickLook\QuickLook.exe", "$env:LOCALAPPDATA\Programs\QuickLook\QuickLook.exe") | Where-Object { Test-Path -LiteralPath $_ } | Select-Object -First 1
$qlProc = Get-Process -Name QuickLook -ErrorAction SilentlyContinue | Select-Object -First 1
if (-not $qlExe -and $qlProc) { try { $qlExe = $qlProc.Path } catch { } }
$qlAppx = Get-AppxPackage -Name '*QuickLook*' -ErrorAction SilentlyContinue | Select-Object -First 1
if ($qlExe) { $found += "QuickLook: $qlExe$(if ($qlProc) { ' (running)' })" }
if ($qlAppx) { $found += "QuickLook (Store): $($qlAppx.InstallLocation)" }
if (Test-Path -LiteralPath "$env:APPDATA\pooi.moe\QuickLook") { $found += "QuickLook data: $env:APPDATA\pooi.moe\QuickLook" }
$pt = @("$env:LOCALAPPDATA\PowerToys\PowerToys.exe", "$env:ProgramFiles\PowerToys\PowerToys.exe") | Where-Object { Test-Path -LiteralPath $_ } | Select-Object -First 1
if ($pt) { $found += "PowerToys: $pt" }
$seer = @("${env:ProgramFiles(x86)}\Seer\Seer.exe", "$env:ProgramFiles\Seer\Seer.exe") | Where-Object { Test-Path -LiteralPath $_ } | Select-Object -First 1
if ($seer -or (Get-Process -Name Seer -ErrorAction SilentlyContinue)) { $found += "Seer: $seer" }
"===== viewers`r`n$(if ($found) { $found -join "`r`n" } else { 'none' })`r`n" | Add-Content -Encoding UTF8 $log

# 4. QuickLook のプラグイン
if ($QuickLook) {
    if (-not $qlExe) {
        $results.Add('QuickLook                not installed')
    } else {
        $ql = Get-ChildItem -LiteralPath $dir -Filter '*.qlplugin' | Select-Object -First 1
        $qlDir = Split-Path -Parent $qlExe
        $data = if (Test-Path -LiteralPath (Join-Path $qlDir 'portable.lock')) { Join-Path $qlDir 'UserData' } else { "$env:APPDATA\pooi.moe\QuickLook" }
        $dst = "$data\QuickLook.Plugin\QuickLook.Plugin.TvppViewer"
        "===== QuickLook plugin -> $dst" | Add-Content -Encoding UTF8 $log
        Get-Process -Name QuickLook -ErrorAction SilentlyContinue | Stop-Process -Force
        Start-Sleep -Seconds 2
        if (Test-Path -LiteralPath $dst) { Remove-Item -LiteralPath $dst -Recurse -Force }
        New-Item -ItemType Directory -Force -Path $dst | Out-Null
        Copy-Item -LiteralPath $ql.FullName -Destination "$Work\plugin.zip" -Force
        Expand-Archive -Force -LiteralPath "$Work\plugin.zip" -DestinationPath $dst
        Remove-Item -LiteralPath "$Work\plugin.zip"
        Start-Process -FilePath $qlExe
        Start-Sleep -Seconds 4
        Start-Process -FilePath $qlExe -ArgumentList ('"' + $Tvpp + '"')
        Start-Sleep -Seconds 4
        Add-Type -AssemblyName System.Drawing
        Add-Type @'
using System;
using System.Runtime.InteropServices;
public static class W {
    [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
    [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
    [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
    [DllImport("user32.dll")] public static extern int GetWindowTextLength(IntPtr h);
    public delegate bool EnumProc(IntPtr h, IntPtr l);
    [DllImport("user32.dll")] public static extern bool EnumWindows(EnumProc f, IntPtr l);
    public struct RECT { public int Left, Top, Right, Bottom; }
}
'@
        [W]::SetProcessDPIAware() | Out-Null
        $pids = @(Get-Process -Name QuickLook -ErrorAction SilentlyContinue | ForEach-Object { $_.Id })
        $best = [IntPtr]::Zero; $area = 0
        $cb = [W+EnumProc]{ param($h, $l)
            [uint32]$p = 0; [W]::GetWindowThreadProcessId($h, [ref]$p) | Out-Null
            if ($pids -contains $p -and [W]::IsWindowVisible($h)) {
                $r = New-Object W+RECT; [W]::GetWindowRect($h, [ref]$r) | Out-Null
                $a = ($r.Right - $r.Left) * ($r.Bottom - $r.Top)
                if ($a -gt $script:area) { $script:area = $a; $script:best = $h }
            }
            return $true }
        [W]::EnumWindows($cb, [IntPtr]::Zero) | Out-Null
        if ($best -eq [IntPtr]::Zero) {
            $results.Add('QuickLook                NG (no window)')
        } else {
            $r = New-Object W+RECT; [W]::GetWindowRect($best, [ref]$r) | Out-Null
            $hashes = @()
            foreach ($i in 1, 2) {
                $bmp = New-Object System.Drawing.Bitmap ($r.Right - $r.Left), ($r.Bottom - $r.Top)
                $g = [System.Drawing.Graphics]::FromImage($bmp)
                $g.CopyFromScreen($r.Left, $r.Top, 0, 0, $bmp.Size)
                $f = "$shots\quicklook_$i.png"
                $bmp.Save($f, [System.Drawing.Imaging.ImageFormat]::Png)
                $g.Dispose(); $bmp.Dispose()
                $hashes += (Get-FileHash -LiteralPath $f).Hash
                Start-Sleep -Seconds 1
            }
            $moving = $hashes[0] -ne $hashes[1]
            "===== QuickLook`r`nwindow $($r.Right - $r.Left)x$($r.Bottom - $r.Top), frames differ: $moving`r`n" | Add-Content -Encoding UTF8 $log
            $results.Add(('{0,-24} {1}' -f 'QuickLook', $(if ($moving) { 'OK (playing)' } else { 'CHECK (same picture twice)' })))
        }
    }
}

"===== summary`r`n$($results -join "`r`n")" | Add-Content -Encoding UTF8 $log
Get-Content -Encoding UTF8 $log
