param([Parameter(Mandatory)][ValidateSet('Before','After')] [string]$Version,
      [Parameter(Mandatory)][string]$Cases, [Parameter(Mandatory)][string]$Log)
$ErrorActionPreference = 'Stop'
[Console]::OutputEncoding = [Text.UTF8Encoding]::new($false)
if ([Threading.Thread]::CurrentThread.ApartmentState -ne 'STA') { throw 'Use pwsh -STA' }
if (Test-Path -LiteralPath $Log) { throw 'Use a new event file' }
$out = Resolve-Path "$PSScriptRoot/../src/GenerativeIME.Tsf/build/x64/Live"
$env:PATH = "$out;$env:PATH"
$env:GIME_TEST_EVENTS = [IO.Path]::GetFullPath($Log)
Add-Type -AssemblyName PresentationFramework
Add-Type -TypeDefinition @"
using System.Runtime.InteropServices;
public static class LiveIme {
    [DllImport(@"$out\Live$Version.dll")] public static extern int LiveKey(uint key);
}
"@
$window = [Windows.Window]::new()
$window.Width = 560
$window.Height = 120
$window.Title = "GenerativeIME  入力テスト  $Version"
$box = [Windows.Controls.TextBox]::new()
$box.FontSize = 22
$box.Padding = '10'
$window.Content = $box
function Sync-LiveDispatcher {
    $window.Dispatcher.Invoke([Action]{}, [Windows.Threading.DispatcherPriority]::ApplicationIdle)
}
function Get-LiveDigest([string]$value) {
    [Convert]::ToHexString([Security.Cryptography.SHA256]::HashData([Text.Encoding]::UTF8.GetBytes($value)))
}
function Wait-LiveEditor {
    # A single synchronous Invoke may run before WPF finishes attaching its text store.
    $frame = [Windows.Threading.DispatcherFrame]::new()
    $timer = [Windows.Threading.DispatcherTimer]::new([Windows.Threading.DispatcherPriority]::ApplicationIdle)
    $timer.Interval = [TimeSpan]::FromMilliseconds(350)
    $timer.Add_Tick({ $frame.Continue = $false })
    $timer.Start()
    try { [Windows.Threading.Dispatcher]::PushFrame($frame) } finally { $timer.Stop() }
    if (!$box.IsKeyboardFocused -or $box.Text.Length) { throw 'Editor not ready' }
}
function Send-LiveKey([uint32]$key) {
    $hr = [LiveIme]::LiveKey($key)
    if ($hr -ne 0) { throw "Key failed $hr at case $index" }
    Sync-LiveDispatcher
}
try {
    $window.Show()
    $null = $window.Activate()
    $null = $box.Focus()
    Sync-LiveDispatcher
    if (!$box.IsKeyboardFocused) { throw 'No keyboard focus on the test editor' }
    $hr = [LiveIme]::LiveKey(0)
    if ($hr -ne 0) { throw "TSF attach failed $hr" }
    Wait-LiveEditor
    $index = 0
    foreach ($case in (Get-Content -LiteralPath $Cases -Encoding utf8)) {
        $keys, $expected = $case.Split("`t")
        if ($keys -notmatch '^[a-z]+$' -or !$expected) { throw 'Expected romaji and reference' }
        $box.Clear()
        Sync-LiveDispatcher
        $sequence = @($keys.ToUpperInvariant().ToCharArray()) + @(32)
        foreach ($key in $sequence) { Send-LiveKey $key }
        $initial = $box.Text -ceq $expected
        $initialHash = Get-LiveDigest $box.Text
        $retryHash = $null
        $cleared = $false
        $cycles = 0
        while ($box.Text -cne $expected -and $cycles -lt 3) {
            Send-LiveKey 32
            $cycles++
        }
        $retry = $box.Text -cne $expected
        if ($retry) {
            Send-LiveKey 27
            if ($box.Text.Length) { throw "Cancel failed at case $index" }
            $cleared = $true
            foreach ($key in $sequence) { Send-LiveKey $key }
            $retryHash = Get-LiveDigest $box.Text
        }
        Send-LiveKey 13
        $index++
        [pscustomobject]@{
            Case=$index; Initial=$initial; Cycles=$cycles; Retry=$retry; Matched=($box.Text -ceq $expected)
            InitialHash=$initialHash; RetryHash=$retryHash; Cleared=$cleared; FinalHash=(Get-LiveDigest $box.Text)
        } | ConvertTo-Json -Compress
    }
} finally { $window.Close() }
