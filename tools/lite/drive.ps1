# drive.ps1 — type into the box without taking the foreground.
#
# Posts WM_CHAR straight at the query control (the EDIT child today, the frame
# once the card is self-drawn), so the text lands in the box no matter which
# window happens to own the foreground. SetWindowText would be easier but it
# does not raise EN_CHANGE, so no search would run.
#
# Usage: .\drive.ps1 -ProcessId 1234 -Text "win"
param(
    [Parameter(Mandatory = $true)][int]$ProcessId,
    [Parameter(Mandatory = $true)][string]$Text,
    [int]$DelayMs = 60
)

if (-not ([System.Management.Automation.PSTypeName]'DrvWin').Type) {
    Add-Type -Namespace '' -Name 'DrvWin' -MemberDefinition @'
public delegate bool EnumProc(IntPtr h, IntPtr l);
public delegate bool EnumChildProc(IntPtr h, IntPtr l);
[DllImport("user32.dll")] public static extern bool EnumWindows(EnumProc cb, IntPtr l);
[DllImport("user32.dll")] public static extern bool EnumChildWindows(IntPtr parent, EnumChildProc cb, IntPtr l);
[DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
[DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetClassNameW(IntPtr h, System.Text.StringBuilder b, int n);
[DllImport("user32.dll")] public static extern bool PostMessageW(IntPtr h, uint msg, IntPtr wp, IntPtr lp);
'@
}

$script:frame = [IntPtr]::Zero
$cb = [DrvWin+EnumProc]{
    param($hw, $l)
    $sb = New-Object System.Text.StringBuilder 256
    [void][DrvWin]::GetClassNameW($hw, $sb, 256)
    if ($sb.ToString() -ne 'WinShunLiteFrame') { return $true }
    $owner = 0
    [void][DrvWin]::GetWindowThreadProcessId($hw, [ref]$owner)
    if ($owner -ne $ProcessId) { return $true }
    $script:frame = $hw
    return $false
}
[void][DrvWin]::EnumWindows($cb, [IntPtr]::Zero)
if ($script:frame -eq [IntPtr]::Zero) { Write-Error "no frame for pid $ProcessId"; exit 1 }

# The query control: the EDIT child if there is one, otherwise the frame itself.
$script:edit = $script:frame
$cc = [DrvWin+EnumChildProc]{
    param($hw, $l)
    $sb = New-Object System.Text.StringBuilder 256
    [void][DrvWin]::GetClassNameW($hw, $sb, 256)
    if ($sb.ToString() -eq 'Edit') { $script:edit = $hw; return $false }
    return $true
}
[void][DrvWin]::EnumChildWindows($script:frame, $cc, [IntPtr]::Zero)

$WM_CHAR = 0x0102
$WM_KEYDOWN = 0x0100
$WM_KEYUP = 0x0101
$VK_END = 0x23
# Caret to the end first: show() leaves the text selected, and typing would
# replace it (which is fine) — but a second drive call should append.
[void][DrvWin]::PostMessageW($script:edit, $WM_KEYDOWN, [IntPtr]$VK_END, [IntPtr]::Zero)
[void][DrvWin]::PostMessageW($script:edit, $WM_KEYUP, [IntPtr]$VK_END, [IntPtr]::Zero)
Start-Sleep -Milliseconds 60

foreach ($ch in $Text.ToCharArray()) {
    [void][DrvWin]::PostMessageW($script:edit, $WM_CHAR, [IntPtr][int][char]$ch, [IntPtr]1)
    Start-Sleep -Milliseconds $DelayMs
}
Start-Sleep -Milliseconds 500
"typed '{0}' into hwnd={1} (frame {2})" -f $Text, $script:edit, $script:frame
