# shot.ps1 — summon the search box, capture it, hand focus back.
#
# The box hides itself whenever it loses activation, so a plain screen grab
# races with whatever the user clicks. Instead: post its own "show" message
# (WM_APP+1, see LiteWindow.cpp), grab immediately, then give the foreground
# back to whoever had it — which makes the box hide again on its own.
#
# The PowerShell host is DPI-unaware: window rects come back in logical units
# while the desktop backbuffer is physical, so scale by physical/logical.
#
# Usage: .\shot.ps1 -Out before.png [-ProcessId 1234] [-Margin 44] [-Query "abc"]
param(
    [Parameter(Mandatory = $true)][string]$Out,
    [int]$ProcessId = 0,
    [int]$Margin = 44,
    [string]$Query = '',
    [switch]$Stays      # do not restore the previous foreground window
)

Add-Type -AssemblyName System.Drawing, System.Windows.Forms

if (-not ([System.Management.Automation.PSTypeName]'ShotWin').Type) {
    Add-Type -Namespace '' -Name 'ShotWin' -MemberDefinition @'
[StructLayout(LayoutKind.Sequential)] public struct RECT { public int Left, Top, Right, Bottom; }
public delegate bool EnumProc(IntPtr h, IntPtr l);
[DllImport("user32.dll")] public static extern bool EnumWindows(EnumProc cb, IntPtr l);
[DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
[DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetClassNameW(IntPtr h, System.Text.StringBuilder b, int n);
[DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
[DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
[DllImport("user32.dll")] public static extern int GetSystemMetrics(int i);
[DllImport("user32.dll")] public static extern IntPtr GetDC(IntPtr h);
[DllImport("gdi32.dll")] public static extern int GetDeviceCaps(IntPtr dc, int i);
[DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
[DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
[DllImport("user32.dll")] public static extern bool PostMessageW(IntPtr h, uint msg, IntPtr wp, IntPtr lp);
'@
}

$cls = 'WinShunLiteFrame'
$script:found = [IntPtr]::Zero
$cb = [ShotWin+EnumProc]{
    param($hw, $l)
    $sb = New-Object System.Text.StringBuilder 256
    [void][ShotWin]::GetClassNameW($hw, $sb, 256)
    if ($sb.ToString() -ne $cls) { return $true }
    if ($ProcessId -ne 0) {
        $owner = 0
        [void][ShotWin]::GetWindowThreadProcessId($hw, [ref]$owner)
        if ($owner -ne $ProcessId) { return $true }
    }
    $script:found = $hw
    return $false
}
[void][ShotWin]::EnumWindows($cb, [IntPtr]::Zero)
$h = $script:found
if ($h -eq [IntPtr]::Zero) { Write-Error "no $cls window (pid=$ProcessId)"; exit 1 }

$before = [ShotWin]::GetForegroundWindow()
# WM_APP+1 == kShowMessage: summon (never dismiss),
[void][ShotWin]::PostMessageW($h, 0x8001, [IntPtr]::Zero, [IntPtr]::Zero)
Start-Sleep -Milliseconds 450
if ($Query) {
    [System.Windows.Forms.SendKeys]::SendWait($Query)
    Start-Sleep -Milliseconds 800
}
Start-Sleep -Milliseconds 250

# physical / logical scale
$dc = [ShotWin]::GetDC([IntPtr]::Zero)
$physW = [ShotWin]::GetDeviceCaps($dc, 118)
$physH = [ShotWin]::GetDeviceCaps($dc, 117)
$logW = [ShotWin]::GetSystemMetrics(0)
$logH = [ShotWin]::GetSystemMetrics(1)
$s = if ($logW -gt 0) { $physW / $logW } else { 1.0 }

$r = New-Object ShotWin+RECT
[void][ShotWin]::GetWindowRect($h, [ref]$r)

$screen = New-Object System.Drawing.Bitmap $physW, $physH
$g = [System.Drawing.Graphics]::FromImage($screen)
$g.CopyFromScreen(0, 0, 0, 0, (New-Object System.Drawing.Size $physW, $physH))
$g.Dispose()

$cx = [int][math]::Round(($r.Left - $Margin) * $s)
$cy = [int][math]::Round(($r.Top - $Margin) * $s)
$cw = [int][math]::Round((($r.Right - $r.Left) + 2 * $Margin) * $s)
$ch = [int][math]::Round((($r.Bottom - $r.Top) + 2 * $Margin) * $s)
if ($cx -lt 0) { $cw += $cx; $cx = 0 }
if ($cy -lt 0) { $ch += $cy; $cy = 0 }
if ($cx + $cw -gt $physW) { $cw = $physW - $cx }
if ($cy + $ch -gt $physH) { $ch = $physH - $cy }

$crop = $screen.Clone((New-Object System.Drawing.Rectangle $cx, $cy, $cw, $ch), $screen.PixelFormat)
$dir = Split-Path -Parent $Out
if ($dir -and -not (Test-Path -LiteralPath $dir)) { New-Item -ItemType Directory -Force -Path $dir | Out-Null }
$crop.Save($Out, [System.Drawing.Imaging.ImageFormat]::Png)
$crop.Dispose(); $screen.Dispose()

$visible = [ShotWin]::IsWindowVisible($h)
"captured {0}  visible={1}  crop={2},{3} {4}x{5}  win={6},{7} {8}x{9}" -f `
    $Out, $visible, $cx, $cy, $cw, $ch, $r.Left, $r.Top, ($r.Right - $r.Left), ($r.Bottom - $r.Top)

if (-not $Stays -and $before -ne [IntPtr]::Zero) {
    # Give the foreground back; the box sees WA_INACTIVE and hides itself.
    [void][ShotWin]::SetForegroundWindow($before)
}
