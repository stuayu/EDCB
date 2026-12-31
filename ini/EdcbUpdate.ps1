# stuayu/EDCB の最新リリースで、このフォルダのバイナリを更新する。
# ini、Setting、HttpPublic、BonDriver は変更しない。
#   -CheckOnly  版を表示するだけ
#   -Yes        確認を出さない
#   -Tag        指定したリリースを入れる (戻すときにも使う)
param([switch]$CheckOnly, [switch]$Yes, [string]$Tag)

$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
[Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12
Add-Type -AssemblyName System.Windows.Forms
Add-Type -AssemblyName System.IO.Compression.FileSystem
Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class EdcbWin {
    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    static extern IntPtr FindWindowEx(IntPtr parent, IntPtr after, string cls, string title);
    [DllImport("user32.dll")]
    static extern uint GetWindowThreadProcessId(IntPtr hwnd, out uint pid);
    [DllImport("user32.dll")]
    static extern bool PostMessage(IntPtr hwnd, uint msg, IntPtr w, IntPtr l);
    public static bool CloseByClass(string cls, int pid) {
        bool sent = false;
        IntPtr h = IntPtr.Zero;
        while ((h = FindWindowEx(IntPtr.Zero, h, cls, null)) != IntPtr.Zero) {
            uint p;
            GetWindowThreadProcessId(h, out p);
            if (p == (uint)pid) { sent |= PostMessage(h, 0x0010, IntPtr.Zero, IntPtr.Zero); }
        }
        return sent;
    }
}
'@

$dir = $PSScriptRoot

function Say($text) { Write-Host $text }
function Finish($text, $code) {
    Say $text
    if (-not $Yes) { [void][Windows.Forms.MessageBox]::Show($text, 'EDCB 更新') }
    exit $code
}
function Get-Installed {
    $v = (Get-Item (Join-Path $dir 'EpgTimerSrv.exe')).VersionInfo.ProductVersion
    if ($v -match 'stuayu-\d{8}\.\d+') { return $Matches[0] }
    return "$v".Trim()
}
function Get-Arch {
    $fs = [IO.File]::OpenRead((Join-Path $dir 'EpgTimerSrv.exe'))
    try {
        $br = New-Object IO.BinaryReader($fs)
        $fs.Position = 0x3C
        $fs.Position = $br.ReadInt32() + 4
        if ($br.ReadUInt16() -eq 0x8664) { return 'x64' }
        return 'Win32'
    } finally { $fs.Close() }
}
# このフォルダの exe から起動しているプロセス
function Get-Running($name) {
    @(Get-Process -Name $name -ErrorAction SilentlyContinue | Where-Object {
        $_.Path -and $_.Path.StartsWith($dir + '\', [StringComparison]::OrdinalIgnoreCase)
    })
}
# 録画中、または 15 分以内に始まる予約があればその説明を返す
function Get-Busy {
    if (@(Get-Running 'EpgDataCap_Bon').Count -gt 0) { return 'EpgDataCap_Bon が動いています (録画、EPG取得、または視聴中)。' }
    $file = Join-Path $dir 'Setting\Reserve.txt'
    if (-not (Test-Path -LiteralPath $file)) { return $null }
    $now = Get-Date
    foreach ($line in Get-Content -LiteralPath $file -Encoding UTF8) {
        $c = $line -split "`t"
        if ($c.Count -lt 13) { continue }
        # 無効予約は対象外 (RESERVE_DATA::IsNoRec と同じ判定)
        $mode = 0
        if ([int]::TryParse($c[12], [ref]$mode) -and ([math]::Floor($mode / 5) % 2) -ne 0) { continue }
        $start = [datetime]::MinValue
        $length = [timespan]::Zero
        if (-not [datetime]::TryParse($c[0] + ' ' + $c[1], [ref]$start)) { continue }
        if (-not [timespan]::TryParse($c[2], [ref]$length)) { continue }
        if ($start.AddMinutes(-15) -le $now -and $now -lt $start.Add($length).AddMinutes(1)) {
            return "予約が録画中か、まもなく始まります: $($c[0]) $($c[1]) $($c[3])"
        }
    }
    return $null
}
function Wait-Exit($procs, $seconds) {
    $limit = (Get-Date).AddSeconds($seconds)
    foreach ($p in $procs) {
        $ms = [int][math]::Max(0, ($limit - (Get-Date)).TotalMilliseconds)
        if (-not $p.WaitForExit($ms)) { return $false }
    }
    return $true
}

try {
    if (-not (Test-Path -LiteralPath (Join-Path $dir 'EpgTimerSrv.exe'))) { Finish "EpgTimerSrv.exe が $dir にありません。" 1 }
    $api = 'https://api.github.com/repos/stuayu/EDCB/releases/'
    $url = if ($Tag) { $api + 'tags/' + $Tag } else { $api + 'latest' }
    $release = Invoke-RestMethod -Uri $url -Headers @{ 'User-Agent' = 'EdcbUpdate' }
    $current = Get-Installed
    $latest = $release.tag_name
    Say "現在: $current"
    Say "配布: $latest"
    if ($CheckOnly) { exit 0 }
    if ($current -eq $latest) { Finish "最新版です ($current)。" 0 }

    $arch = Get-Arch
    $asset = @($release.assets | Where-Object { $_.name -eq "EDCB-$latest-$arch.zip" })
    if ($asset.Count -ne 1) { Finish "このリリースに $arch 版の zip がありません。" 1 }
    $asset = $asset[0]
    if ("$($asset.digest)" -notmatch '^sha256:([0-9a-fA-F]{64})$') { Finish 'リリースのハッシュ値を取得できないので中止します。' 1 }
    $hash = $Matches[1]

    $busy = Get-Busy
    if ($busy) { Finish "$busy`n後で実行してください。" 2 }
    if (-not $Yes) {
        $answer = [Windows.Forms.MessageBox]::Show("$current → $latest に更新します。`nEpgTimerSrv と EpgTimer を再起動します。", 'EDCB 更新', 'OKCancel')
        if ($answer -ne 'OK') { exit 0 }
    }

    $work = Join-Path $env:TEMP ('edcb-update-' + [guid]::NewGuid().ToString('N'))
    New-Item -ItemType Directory -Path $work | Out-Null
    $zip = Join-Path $work $asset.name
    Say "ダウンロードしています: $($asset.name)"
    Invoke-WebRequest -Uri $asset.browser_download_url -OutFile $zip -UseBasicParsing
    if ((Get-FileHash -LiteralPath $zip -Algorithm SHA256).Hash -ne $hash) { Finish 'ハッシュ値が一致しないので中止します。' 1 }
    $new = Join-Path $work 'new'
    [IO.Compression.ZipFile]::ExtractToDirectory($zip, $new)
    $files = @(Get-ChildItem -LiteralPath $new -Recurse -File | Where-Object { $_.Extension -ne '.ini' } |
        ForEach-Object { $_.FullName.Substring($new.Length + 1) })
    if ($files -notcontains 'EpgTimerSrv.exe') { Finish 'zip の中身が想定と違うので中止します。' 1 }

    # ダウンロード中に状況が変わっていないか確認する
    $busy = Get-Busy
    if ($busy) { Finish "$busy`n後で実行してください。" 2 }

    $service = Get-Service -Name 'EpgTimer Service' -ErrorAction SilentlyContinue
    $useService = $service -and $service.Status -eq 'Running'
    $srv = @(Get-Running 'EpgTimerSrv')
    $gui = @(Get-Running 'EpgTimer') + @(Get-Running 'EpgTimerNW')
    $mySession = (Get-Process -Id $PID).SessionId
    if (-not $useService -and @($srv + $gui | Where-Object { $_.SessionId -ne $mySession }).Count -gt 0) {
        Finish 'EpgTimerSrv が別のログオンセッションで動いています。その画面から実行してください。' 1
    }
    $guiPaths = @($gui | ForEach-Object { $_.Path })
    $srvPath = Join-Path $dir 'EpgTimerSrv.exe'

    foreach ($p in $gui) { [void]$p.CloseMainWindow() }
    if (-not (Wait-Exit $gui 15)) { $gui | Where-Object { -not $_.HasExited } | Stop-Process -Force }
    Get-Running 'EpgTimerAdminProxy' | Stop-Process -Force

    $backup = Join-Path $dir ('backup\update-' + (Get-Date -Format 'yyyyMMdd-HHmmss'))
    $done = New-Object Collections.ArrayList
    $failure = $null
    try {
        if ($useService) {
            Stop-Service -Name 'EpgTimer Service'
        } else {
            foreach ($p in $srv) { [void][EdcbWin]::CloseByClass('EpgTimer Service', $p.Id) }
        }
        if (-not (Wait-Exit $srv 90)) { throw 'EpgTimerSrv が終了しません。' }

        # EpgTimerNW.exe は EpgTimer.exe の複製
        if (Test-Path -LiteralPath (Join-Path $dir 'EpgTimerNW.exe')) {
            Copy-Item -LiteralPath (Join-Path $new 'EpgTimer.exe') -Destination (Join-Path $new 'EpgTimerNW.exe')
            $files += 'EpgTimerNW.exe'
        }
        foreach ($f in $files) {
            $dst = Join-Path $dir $f
            $existed = Test-Path -LiteralPath $dst
            if ($existed) {
                $old = Join-Path $backup $f
                New-Item -ItemType Directory -Force -Path (Split-Path $old) | Out-Null
                Copy-Item -LiteralPath $dst -Destination $old
            }
            New-Item -ItemType Directory -Force -Path (Split-Path $dst) | Out-Null
            [void]$done.Add(@($f, $existed))
            Copy-Item -LiteralPath (Join-Path $new $f) -Destination $dst -Force
        }
    } catch {
        $failure = $_.Exception.Message
        foreach ($d in $done) {
            $dst = Join-Path $dir $d[0]
            try {
                if ($d[1]) {
                    $old = Join-Path $backup $d[0]
                    if ((Get-FileHash -LiteralPath $dst).Hash -ne (Get-FileHash -LiteralPath $old).Hash) { Copy-Item -LiteralPath $old -Destination $dst -Force }
                }
                elseif (Test-Path -LiteralPath $dst) { Remove-Item -LiteralPath $dst -Force }
            } catch { Say "戻せませんでした: $dst ($($_.Exception.Message))" }
        }
    }

    # 失敗して元に戻した場合も、止めたものは起動し直す
    if ($useService) {
        Start-Service -Name 'EpgTimer Service'
    } elseif ($srv.Count -gt 0 -and @(Get-Running 'EpgTimerSrv').Count -eq 0) {
        Start-Process -FilePath $srvPath -WorkingDirectory $dir
    }
    foreach ($path in $guiPaths) { Start-Process -FilePath $path -WorkingDirectory $dir }
    Remove-Item -LiteralPath $work -Recurse -Force -ErrorAction SilentlyContinue

    if ($failure) { Finish "更新に失敗したので元に戻しました。`n$failure" 1 }
    Finish "$(Get-Installed) に更新しました。`n以前のファイル: $backup" 0
} catch {
    Finish "更新できませんでした。`n$($_.Exception.Message)" 1
}
