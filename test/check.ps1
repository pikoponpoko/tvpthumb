# TVPthumb の動作確認（Windows）。.tvpp には書き込まない。結果は <Work>\check_log.txt
#   powershell -NoProfile -ExecutionPolicy Bypass -File check.ps1 -Tvpp <.tvpp> [-Work <フォルダー>] [-Install] [-QuickLook]
#   -Install    zip の install.bat でインストールし、prevhost.exe を終了してから、prevhost.exe（エクスプローラーと同じ道）での再生と、
#               エクスプローラーのプレビューウィンドウ（.tvpp を選んだ窓を開いて読む。プレビューウィンドウが閉じていれば確認できない）を試す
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

# 動作確認用の exe を流す。$timeout 秒で終わらなければ止めて NG（timeout）にする
function Step([string]$name, [string]$exe, [string[]]$a, [int]$timeout = 180) {
    "===== $name" | Add-Content -Encoding UTF8 $log
    $sw = [Diagnostics.Stopwatch]::StartNew()
    $psi = New-Object System.Diagnostics.ProcessStartInfo
    $psi.FileName = $exe
    $psi.Arguments = ($a | ForEach-Object { '"' + $_ + '"' }) -join ' '
    $psi.UseShellExecute = $false
    $psi.RedirectStandardOutput = $true
    $psi.RedirectStandardError = $true
    $psi.StandardOutputEncoding = [Text.Encoding]::UTF8
    $psi.StandardErrorEncoding = [Text.Encoding]::UTF8
    $p = [Diagnostics.Process]::Start($psi)
    $o = $p.StandardOutput.ReadToEndAsync()
    $e = $p.StandardError.ReadToEndAsync()
    if ($p.WaitForExit($timeout * 1000)) {
        $p.WaitForExit()
        $rc = $p.ExitCode
    } else {
        try { $p.Kill() } catch { }
        $p.WaitForExit()
        $rc = 'timeout'
    }
    ($o.Result + $e.Result).TrimEnd() | Add-Content -Encoding UTF8 $log
    "(exit $rc, $([math]::Round($sw.Elapsed.TotalSeconds, 1)) s)`r`n" | Add-Content -Encoding UTF8 $log
    $results.Add(('{0,-24} {1}' -f $name, $(if ($rc -eq 0) { 'OK' } elseif ($rc -eq 'timeout') { "NG (no answer in $timeout s, stopped)" } else { "NG (exit $rc)" })))
}

foreach ($f in "$dir\tvpthumb_x64.dll", "$dir\tvpthumb_x86.dll", $t64, $t86) {
    "$((Get-FileHash -LiteralPath $f).Hash.Substring(0, 16).ToLower())  $f" | Add-Content -Encoding UTF8 $log
}
'' | Add-Content -Encoding UTF8 $log

# 1. DLL を直接読む（登録しない）。file: SHCreateStreamOnFileEx、local: 同じスレッドのストリーム、path・item: パスを渡す、proxy: 別のスレッドから
foreach ($how in 'file', 'local', 'path', 'item', 'proxy') {
    Step "x64 play ($how)" $t64 @('play', "$dir\tvpthumb_x64.dll", $Tvpp, "$shots\x64_$how", '960', '600', $how)
}
Step 'x64 cycle' $t64 @('cycle', "$dir\tvpthumb_x64.dll", $Tvpp, '30')
Step 'x64 capi' $t64 @('capi', "$dir\tvpthumb_x64.dll", $Tvpp, "$Work\capi.raw", '320', '180')
Remove-Item -LiteralPath "$Work\capi.raw" -ErrorAction SilentlyContinue
foreach ($how in 'file', 'local') {
    Step "x86 play ($how)" $t86 @('play', "$dir\tvpthumb_x86.dll", $Tvpp, "$shots\x86_$how", '960', '600', $how)
}

# 2. インストールして prevhost.exe で
if ($Install) {
    "===== install.bat" | Add-Content -Encoding UTF8 $log
    $out = & cmd.exe /c "$dir\install.bat" 2>&1 | Out-String   # 引用符なしで呼ぶ（最後の待ちに入らない）
    $rc = $LASTEXITCODE
    $out.TrimEnd() | Add-Content -Encoding UTF8 $log
    $results.Add(('{0,-24} {1}' -f 'install.bat', $(if ($rc -eq 0) { 'OK' } else { "NG (exit $rc)" })))
    $inst = Get-ChildItem -LiteralPath "$env:LOCALAPPDATA\tvpthumb" -Recurse -File -ErrorAction SilentlyContinue | ForEach-Object { $_.FullName.Substring("$env:LOCALAPPDATA\tvpthumb".Length + 1) }
    "installed: $($inst -join ', ')`r`n" | Add-Content -Encoding UTF8 $log
    # 前の DLL を読み込んだままの prevhost.exe（プレビューの入れ物）を終了する。エクスプローラーは次に選んだときに起動し直す
    $ph = @(Get-Process -Name prevhost -ErrorAction SilentlyContinue)
    "===== prevhost.exe stopped: $($ph.Count)`r`n" | Add-Content -Encoding UTF8 $log
    $ph | Stop-Process -Force -ErrorAction SilentlyContinue
    Start-Sleep -Seconds 1
    Step 'x64 play (prevhost)' $t64 @('play', '-', $Tvpp, "$shots\host64", '960', '600', 'host')
    Step 'x86 play (prevhost)' $t86 @('play', '-', $Tvpp, "$shots\host86", '960', '600', 'host')
    Step 'thumbnail (shell)' $t64 @('shell', $Tvpp, "$shots\thumb.png", '256')

    # エクスプローラーのプレビューウィンドウ: .tvpp を選んだ窓を開き、その窓のプレビューの状態を 2 回読む。
    # 続けて同じフォルダーのいちばん小さい .tvpp を選び直し（前のプレビューの Unload が戻らないと、次のプレビューが出ない）、もう一度読む
    $sh = New-Object -ComObject Shell.Application
    $before = @($sh.Windows() | ForEach-Object { try { $_.HWND } catch { } })
    Start-Process -FilePath "$env:WINDIR\explorer.exe" -ArgumentList ('/select,"' + $Tvpp + '"')
    Start-Sleep -Seconds 10
    $win = $null
    foreach ($w in @($sh.Windows())) { try { if ($before -notcontains $w.HWND) { $win = $w } } catch { } }
    function ExplorerProbe([string]$name) {
        "===== $name" | Add-Content -Encoding UTF8 $log
        $out = & $t64 probe 3 ([string][int64]$win.HWND) 2>&1 | Out-String
        $rc = $LASTEXITCODE
        $out.TrimEnd() | Add-Content -Encoding UTF8 $log
        '' | Add-Content -Encoding UTF8 $log
        $playing = ($out -match 'after 3 s\s+frame\s+\d+ playing')
        $results.Add(('{0,-24} {1}' -f $name, $(if ($rc -eq 0 -and $playing) { 'OK (playing)' } elseif ($out -match 'no preview window') { 'CHECK (no preview: pane closed?)' } else { "NG (exit $rc)" })))
    }
    if (-not $win) {
        $results.Add('explorer preview         NG (window not found)')
    } else {
        ExplorerProbe 'explorer preview'
        $other = Get-ChildItem -LiteralPath (Split-Path -Parent $Tvpp) -File | Where-Object { $_.Extension -eq '.tvpp' -and $_.FullName -ne $Tvpp } | Sort-Object Length | Select-Object -First 1
        if ($other) {
            "switch to: $($other.Name) ($([math]::Round($other.Length / 1MB)) MB)" | Add-Content -Encoding UTF8 $log
            try {
                $win.Document.SelectItem($win.Document.Folder.ParseName($other.Name), 29)   # 選ぶ・ほかを外す・見える所へ・フォーカス
                Start-Sleep -Seconds 8
                ExplorerProbe 'explorer switch'
            } catch {
                $results.Add("explorer switch          NG ($($_.Exception.Message))")
            }
        }
        try { $win.Quit() } catch { }
    }
    Start-Sleep -Seconds 3
    $ph = @(Get-Process -Name prevhost -ErrorAction SilentlyContinue | ForEach-Object { "$($_.Id) $([math]::Round($_.CPU, 1))s" })
    "prevhost.exe after closing: $($ph -join ', ')" | Add-Content -Encoding UTF8 $log
    '' | Add-Content -Encoding UTF8 $log
}

# 3. ほかのビューアー
$found = @()
$qlExe = @("$env:ProgramFiles\QuickLook\QuickLook.exe", "${env:ProgramFiles(x86)}\QuickLook\QuickLook.exe", "$env:LOCALAPPDATA\Programs\QuickLook\QuickLook.exe") | Where-Object { Test-Path -LiteralPath $_ } | Select-Object -First 1
$qlProc = Get-Process -Name QuickLook -ErrorAction SilentlyContinue | Select-Object -First 1
if (-not $qlExe -and $qlProc) { try { $qlExe = $qlProc.Path } catch { } }
$qlAppx = Get-AppxPackage -Name '*QuickLook*' -ErrorAction SilentlyContinue | Select-Object -First 1
$qlApp = $null   # Store 版はファイルから起動できないので、スタートメニューの AppID で起動する
if ($qlAppx) { $qlApp = (Get-StartApps -ErrorAction SilentlyContinue | Where-Object { $_.AppID -like "$($qlAppx.PackageFamilyName)!*" } | Select-Object -First 1).AppID }
if ($qlExe) { $found += "QuickLook: $qlExe$(if ($qlProc) { ' (running)' })" }
if ($qlAppx) { $found += "QuickLook (Store): $($qlAppx.InstallLocation) $qlApp" }
if (Test-Path -LiteralPath "$env:APPDATA\pooi.moe\QuickLook") { $found += "QuickLook data: $env:APPDATA\pooi.moe\QuickLook" }
$pt = @("$env:LOCALAPPDATA\PowerToys\PowerToys.exe", "$env:ProgramFiles\PowerToys\PowerToys.exe") | Where-Object { Test-Path -LiteralPath $_ } | Select-Object -First 1
if ($pt) { $found += "PowerToys: $pt" }
$seer = @("${env:ProgramFiles(x86)}\Seer\Seer.exe", "$env:ProgramFiles\Seer\Seer.exe") | Where-Object { Test-Path -LiteralPath $_ } | Select-Object -First 1
if ($seer -or (Get-Process -Name Seer -ErrorAction SilentlyContinue)) { $found += "Seer: $seer" }
"===== viewers`r`n$(if ($found) { $found -join "`r`n" } else { 'none' })`r`n" | Add-Content -Encoding UTF8 $log

# 4. QuickLook のプラグイン
if ($QuickLook) {
    if (-not $qlExe -and -not $qlApp) {
        $results.Add('QuickLook                not installed')
    } else {
        $ql = Get-ChildItem -LiteralPath $dir -Filter '*.qlplugin' | Select-Object -First 1
        $portable = $qlExe -and (Test-Path -LiteralPath (Join-Path (Split-Path -Parent $qlExe) 'portable.lock'))
        $data = if ($portable) { Join-Path (Split-Path -Parent $qlExe) 'UserData' } else { "$env:APPDATA\pooi.moe\QuickLook" }
        $dst = "$data\QuickLook.Plugin\QuickLook.Plugin.TvppViewer"
        "===== QuickLook plugin -> $dst" | Add-Content -Encoding UTF8 $log
        Get-Process -Name QuickLook -ErrorAction SilentlyContinue | Stop-Process -Force
        Start-Sleep -Seconds 2
        if (Test-Path -LiteralPath $dst) { Remove-Item -LiteralPath $dst -Recurse -Force }
        New-Item -ItemType Directory -Force -Path $dst | Out-Null
        Copy-Item -LiteralPath $ql.FullName -Destination "$Work\plugin.zip" -Force
        Expand-Archive -Force -LiteralPath "$Work\plugin.zip" -DestinationPath $dst
        Remove-Item -LiteralPath "$Work\plugin.zip"
        if ($qlApp -and -not $portable) { Start-Process -FilePath "$env:WINDIR\explorer.exe" -ArgumentList "shell:AppsFolder\$qlApp" } else { Start-Process -FilePath $qlExe }
        Start-Sleep -Seconds 5
        # 開くのは QuickLook のパイプで頼む（エクスプローラーでスペースを押したときと同じ）
        function QlSend([string]$msg) {
            $pipe = 'QuickLook.App.Pipe.' + [Security.Principal.WindowsIdentity]::GetCurrent().User.Value
            $c = New-Object System.IO.Pipes.NamedPipeClientStream('.', $pipe, [System.IO.Pipes.PipeDirection]::Out)
            try {
                $c.Connect(3000)
                $w = New-Object System.IO.StreamWriter($c)
                $w.WriteLine($msg)
                $w.Flush()
                $w.Dispose()
                return $true
            } catch { return $false } finally { $c.Dispose() }
        }
        $sent = QlSend ('QuickLook.App.PipeMessages.Invoke|' + $Tvpp + '|')
        "QuickLook started ($(if ($qlApp -and -not $portable) { $qlApp } else { $qlExe })), pipe: $sent" | Add-Content -Encoding UTF8 $log
        Start-Sleep -Seconds 6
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
        QlSend 'QuickLook.App.PipeMessages.Close||' | Out-Null
    }
}

"===== summary`r`n$($results -join "`r`n")" | Add-Content -Encoding UTF8 $log
Get-Content -Encoding UTF8 $log
