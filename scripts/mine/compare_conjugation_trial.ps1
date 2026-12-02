# Check the entire archived review set, not just the trial's selected readings.
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$outDir = Join-Path $PSScriptRoot 'out'
$before = @(Import-Csv (Join-Path $outDir 'conj_revalidated_before.tsv') -Delimiter "`t" -Encoding UTF8)
$after = @(Import-Csv (Join-Path $outDir 'conj_revalidated_after.tsv') -Delimiter "`t" -Encoding UTF8)
if ($before.Count -ne 3814 -or $after.Count -ne $before.Count) { throw 'Probe row count mismatch' }
$baseline = @{}
foreach ($row in $before) {
    if ($baseline.ContainsKey($row.reading)) { throw 'Duplicate baseline reading' }
    $baseline[$row.reading] = $row
}
$seen = @{}
$headChanges = 0; $splitChanges = 0; $orderChanges = 0; $authorityChanges = 0
$topBefore = 0; $topAfter = 0; $directBefore = 0; $directAfter = 0; $directPairs = 0
foreach ($row in $after) {
    if (-not $baseline.ContainsKey($row.reading) -or $seen.ContainsKey($row.reading)) { throw 'Unexpected or duplicate after reading' }
    $seen[$row.reading] = $true
    $old = $baseline[$row.reading]
    if ($old.head -cne $row.head) { $headChanges++ }
    if ($old.split_top -cne $row.split_top) { $splitChanges++ }
    if ($old.direct -ne $row.direct -or $old.user -ne $row.user) { $authorityChanges++ }
    $oldRaw = @($old.raw -split '/' | Where-Object { $_ })
    $newRaw = @($row.raw -split '/' | Where-Object { $_ })
    if ($newRaw.Count -lt $oldRaw.Count) { $orderChanges++ }
    else {
        for ($i = 0; $i -lt $oldRaw.Count; $i++) {
            if ($oldRaw[$i] -cne $newRaw[$i]) { $orderChanges++; break }
        }
    }
    $expected = @($old.expected -split '/' | Where-Object { $_ })
    if ($expected -ccontains $old.head) { $topBefore++ }
    if ($expected -ccontains $row.head) { $topAfter++ }
    if ($old.direct -eq '1') {
        $oldCandidates = @($old.candidates -split '/' | Where-Object { $_ })
        $newCandidates = @($row.candidates -split '/' | Where-Object { $_ })
        foreach ($surface in $expected) {
            $directPairs++
            if ($oldCandidates -ccontains $surface) { $directBefore++ }
            if ($newCandidates -ccontains $surface) { $directAfter++ }
        }
    }
}
$fixture = @(Get-Content (Join-Path $root 'corpus/goldens/conjugation-candidates-20261001.tsv') -Encoding UTF8 | Where-Object { $_ -and -not $_.StartsWith('#') })
$covered = 0
foreach ($line in $fixture) {
    $fields = $line -split "`t"
    $row = $after | Where-Object { $_.reading -ceq $fields[0] }
    if ($fields.Count -ne 3 -or -not $row) { throw 'Malformed or missing trial fixture' }
    if (@($row.candidates -split '/') -ccontains $fields[1]) { $covered++ }
}
$summary = [ordered]@{
    reviewRows=$before.Count; trialReadings=($fixture | ForEach-Object { ($_ -split "`t")[0] } | Sort-Object -Unique).Count
    trialAddedSurfaces=$fixture.Count; trialCoveredSurfaces=$covered
    wholeReadingHeadChanges=$headChanges; splitMecabTopChanges=$splitChanges
    originalCandidateOrderChanges=$orderChanges; directAuthorityChanges=$authorityChanges
    reviewExpectedTopBefore=$topBefore; reviewExpectedTopAfter=$topAfter
    directExpectedPairs=$directPairs; directExpectedCoveredBefore=$directBefore; directExpectedCoveredAfter=$directAfter
}
$summary | ConvertTo-Json | Set-Content (Join-Path $outDir 'conj_candidate_trial_summary.json') -Encoding UTF8
$summary | ConvertTo-Json
if ($fixture.Count -eq 0 -or $covered -ne $fixture.Count -or $headChanges -or $splitChanges -or $orderChanges -or $authorityChanges) { exit 1 }
exit 0
