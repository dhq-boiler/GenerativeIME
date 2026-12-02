# Build a bounded, candidate-only trial from a current native probe report.
# Output is reviewed data; this script does not edit the runtime dictionary.
param([int]$MaxReadings = 300)
$ErrorActionPreference = 'Stop'
if ($MaxReadings -lt 1 -or $MaxReadings -gt 300) { throw 'MaxReadings must be 1..300' }
$root = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$outDir = Join-Path $PSScriptRoot 'out'
$rows = @(Import-Csv (Join-Path $outDir 'conj_revalidated_before.tsv') -Delimiter "`t" -Encoding UTF8)
if ($rows.Count -ne 3814) { throw 'Unexpected review count; review the extraction inputs before rebuilding the trial' }
# Defer archaic, unusual, or questionable generated spellings in this first trial.
# ReadsAs alone proves pronunciation, not usefulness in modern writing.
$deferredSurfaces = @(
    '能った','膿まれる','績まれる','生もう','膿もう','績もう','於こう','陰ろう',
    '片せ','交って','支って','敵え','借って','借ろう','刳ろう','放いた','恋おう',
    '放こう','樵ろう','急こう','咳こう','反ろう','手折れ','堪れ','足ろう','次ごう',
    '瞑れ','綯った','並み居た','綯わない','熨した','矧いだ','刷こう','佩こう',
    '干ない','古せ','撫そう','満とう','燃そう','結おう'
)
$blockedReadings = @('きた','きて','きたら','きます','きました','ました','ます','です','ない','なら','した','しろ')
$dictionary = [System.Collections.Generic.List[string]]::new()
$fixture = [System.Collections.Generic.List[string]]::new()
$decisions = [System.Collections.Generic.List[object]]::new()
$dictionary.Add(';; Candidate-only trial 2026-10-01: baseline order retained, missing forms appended.')
$fixture.Add('# reading' + "`t" + 'added_surface' + "`t" + 'baseline_head')
$readings = 0
foreach ($row in $rows) {
    if (-not $row.missing_valid) { continue }
    $reason = ''
    if ($row.user -ne '0') { $reason = 'user-dictionary' }
    elseif ($row.direct -ne '1') { $reason = 'would-change-direct-entry-authority' }
    elseif ($row.reading.Length -lt 3 -or $blockedReadings -contains $row.reading) { $reason = 'short-or-grammatical-reading' }
    elseif (@($row.raw -split '/').Count + @($row.missing_valid -split '/').Count -gt 32) { $reason = 'candidate-budget' }
    $accepted = [System.Collections.Generic.List[string]]::new()
    foreach ($surface in ($row.missing_valid -split '/')) {
        $surfaceReason = $reason
        if (-not $surfaceReason -and $deferredSurfaces -contains $surface) { $surfaceReason = 'deferred-unusual-spelling' }
        if (-not $surfaceReason -and $readings -ge $MaxReadings) { $surfaceReason = 'trial-limit' }
        $decisions.Add([pscustomobject]@{ reading=$row.reading; surface=$surface; decision=$(if ($surfaceReason) {'DEFER'} else {'ADD'}); reason=$surfaceReason })
        if (-not $surfaceReason) { $accepted.Add($surface) }
    }
    if ($accepted.Count -eq 0) { continue }
    $existing = @($row.raw -split '/')
    $dictionary.Add($row.reading + ' /' + (($existing + $accepted.ToArray()) -join '/') + '/')
    foreach ($surface in $accepted) { $fixture.Add($row.reading + "`t" + $surface + "`t" + $row.head) }
    $readings++
}
$utf8 = [System.Text.UTF8Encoding]::new($false)
[System.IO.File]::WriteAllLines((Join-Path $outDir 'conj_candidate_trial.utf8'), $dictionary, $utf8)
[System.IO.File]::WriteAllLines((Join-Path $root 'corpus/goldens/conjugation-candidates-20261001.tsv'), $fixture, $utf8)
$decisions | Export-Csv (Join-Path $outDir 'conj_candidate_trial_decisions.csv') -NoTypeInformation -Encoding UTF8
Write-Output ('readings=' + $readings + ' added_surfaces=' + ($fixture.Count - 1) + ' deferred_surfaces=' + @($decisions | Where-Object { $_.decision -eq 'DEFER' }).Count)
