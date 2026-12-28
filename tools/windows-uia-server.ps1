# Copyright 2026 Crescent Authors. MIT License.
# Windows only. What cua-driver is to chromium-archive-elsewhere-window.mjs on macOS: it reads and acts on the windows of a test browser through UI Automation. The browser runs --headless=new, so its windows are
# never shown: nothing here moves the pointer, takes the keyboard, or brings a window to the front. Keys and clicks are messages posted to the window itself.
# One JSON request per line on stdin, one JSON answer per line on stdout.
$ErrorActionPreference = 'Stop'
[Console]::InputEncoding = [Text.UTF8Encoding]::new($false)
[Console]::OutputEncoding = [Text.UTF8Encoding]::new($false)
Add-Type -AssemblyName UIAutomationClient, UIAutomationTypes
Add-Type @"
using System; using System.Text; using System.Collections.Generic; using System.Runtime.InteropServices;
public static class Win {
  delegate bool Proc(IntPtr h, IntPtr l);
  [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
  [StructLayout(LayoutKind.Sequential)] public struct POINT { public int X, Y; }
  [DllImport("user32.dll")] static extern bool EnumWindows(Proc p, IntPtr l);
  [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] static extern int GetClassName(IntPtr h, StringBuilder s, int n);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] static extern int GetWindowText(IntPtr h, StringBuilder s, int n);
  [DllImport("user32.dll")] static extern bool IsWindowVisible(IntPtr h);
  [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
  [DllImport("user32.dll")] public static extern bool ScreenToClient(IntPtr h, ref POINT p);
  [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr h, uint m, IntPtr w, IntPtr l);
  [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
  public static List<object[]> Of(uint want) {
    var found = new List<object[]>();
    EnumWindows((h, l) => { uint p; GetWindowThreadProcessId(h, out p); if (p != want) return true;
      var c = new StringBuilder(256); GetClassName(h, c, 256); if (c.ToString() != "Chrome_WidgetWin_1") return true;
      var t = new StringBuilder(512); GetWindowText(h, t, 512); RECT r; GetWindowRect(h, out r);
      found.Add(new object[] { h.ToInt64(), t.ToString(), IsWindowVisible(h), r.L, r.T, r.R - r.L, r.B - r.T }); return true; }, IntPtr.Zero);
    return found;
  }
}
"@
[void][Win]::SetProcessDPIAware()
$A = [System.Windows.Automation.AutomationElement]
$everything = [System.Windows.Automation.Condition]::TrueCondition
$below = [System.Windows.Automation.TreeScope]::Descendants

function Get-Parts($handle) {
  $cache = [System.Windows.Automation.CacheRequest]::new()
  $cache.Add($A::NameProperty); $cache.Add($A::ControlTypeProperty); $cache.Add($A::BoundingRectangleProperty); $cache.Add($A::HasKeyboardFocusProperty)
  $cache.Add($A::IsInvokePatternAvailableProperty)
  $on = $cache.Activate()
  try { $A::FromHandle([IntPtr][long]$handle).FindAll($below, $everything) } finally { $on.Dispose() }
}
function ConvertTo-Part($e) {
  $c = $e.Cached
  $r = $c.BoundingRectangle
  $frame = $null
  if (-not $r.IsEmpty) { $frame = @{x = $r.X; y = $r.Y; width = $r.Width; height = $r.Height} }
  @{label = $c.Name; role = ($c.ControlType.ProgrammaticName -replace '^ControlType\.', ''); frame = $frame; focused = $c.HasKeyboardFocus}
}
# What is called so: exactly, else with it in the name (as written, else in any case). Of a role when one is asked for; one that can be pressed before one that cannot.
function Find-Part($handle, $name, $role) {
  $all = @(Get-Parts $handle | Where-Object { -not $role -or ($_.Cached.ControlType.ProgrammaticName -replace '^ControlType\.', '') -eq $role })
  foreach ($test in @({ param($n) $n -ceq $name }, { param($n) $n.Contains($name) }, { param($n) $n.ToLowerInvariant().Contains($name.ToLowerInvariant()) })) {
    $hits = @($all | Where-Object { $_.Cached.Name -and (& $test $_.Cached.Name) })
    if ($hits.Count) {
      $pressable = @($hits | Where-Object { $_.GetCachedPropertyValue($A::IsInvokePatternAvailableProperty) })
      if ($pressable.Count) { return $pressable[0] }
      return $hits[0]
    }
  }
  return $null
}
function Get-Spot($handle, $part) {
  $r = $part.Cached.BoundingRectangle
  $p = New-Object Win+POINT
  $p.X = [int]($r.X + $r.Width / 2); $p.Y = [int]($r.Y + [Math]::Min($r.Height / 2, 14))
  return $p
}
function New-LParam($x, $y) { [IntPtr][long](($y -band 0xFFFF) * 65536 + ($x -band 0xFFFF)) }

while ($null -ne ($line = [Console]::In.ReadLine())) {
  $q = $line | ConvertFrom-Json
  try {
    $h = [IntPtr][long]$q.window
    switch ($q.do) {
      'windows' { $value = @([Win]::Of([uint32]$q.pid) | ForEach-Object { @{id = $_[0]; title = $_[1]; visible = $_[2]; x = $_[3]; y = $_[4]; width = $_[5]; height = $_[6]} }) }
      'elements' {
        $want = [string]$q.query
        $value = @(Get-Parts $q.window | Where-Object { -not $want -or ($_.Cached.Name -and $_.Cached.Name.ToLowerInvariant().Contains($want.ToLowerInvariant())) } | ForEach-Object { ConvertTo-Part $_ })
      }
      'invoke' {
        $part = Find-Part $q.window $q.name $q.role
        if ($null -eq $part) { throw "nothing is called '$($q.name)'" }
        # (A menu item with a check mark has no press of its own: it is toggled, which chooses it.)
        $press = $null
        if ($part.TryGetCurrentPattern([System.Windows.Automation.InvokePattern]::Pattern, [ref]$press)) { $press.Invoke() }
        else { $part.GetCurrentPattern([System.Windows.Automation.TogglePattern]::Pattern).Toggle() }
        $value = $true
      }
      'focus' {
        $part = Find-Part $q.window $q.name $q.role
        if ($null -eq $part) { throw "nothing is called '$($q.name)'" }
        $part.SetFocus()
        $value = $true
      }
      'key' {
        [void][Win]::PostMessage($h, 0x100, [IntPtr][int]$q.vk, [IntPtr]1)
        [void][Win]::PostMessage($h, 0x101, [IntPtr][int]$q.vk, [IntPtr]0xC0000001L)
        $value = $true
      }
      'rightclick' {
        $part = Find-Part $q.window $q.name $q.role
        if ($null -eq $part) { throw "nothing is called '$($q.name)'" }
        $p = Get-Spot $h $part
        [void][Win]::ScreenToClient($h, [ref]$p)
        [void][Win]::PostMessage($h, 0x200, [IntPtr]0, (New-LParam $p.X $p.Y))
        [void][Win]::PostMessage($h, 0x204, [IntPtr]2, (New-LParam $p.X $p.Y))
        [void][Win]::PostMessage($h, 0x205, [IntPtr]0, (New-LParam $p.X $p.Y))
        $value = $true
      }
      'open' {
        # A menu item's submenu: there is nothing to invoke on it, it is expanded.
        $part = Find-Part $q.window $q.name $q.role
        if ($null -eq $part) { throw "nothing is called '$($q.name)'" }
        $part.GetCurrentPattern([System.Windows.Automation.ExpandCollapsePattern]::Pattern).Expand()
        $value = $true
      }
      'value' {
        # What a text field says, set as a whole.
        $part = Find-Part $q.window $q.name $q.role
        if ($null -eq $part) { throw "nothing is called '$($q.name)'" }
        $part.GetCurrentPattern([System.Windows.Automation.ValuePattern]::Pattern).SetValue([string]$q.text)
        $value = $true
      }
      default { throw "unknown request $($q.do)" }
    }
    $answer = @{id = $q.id; value = $value}
  } catch {
    $answer = @{id = $q.id; error = [string]$_.Exception.Message}
  }
  [Console]::Out.WriteLine((ConvertTo-Json -InputObject $answer -Compress -Depth 6))
}
