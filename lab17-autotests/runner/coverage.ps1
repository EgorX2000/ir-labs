param(
    [switch]$Rebuild,
    [string]$OutDir = (Join-Path $PSScriptRoot '..\results')
)

$ErrorActionPreference = 'SilentlyContinue'

function Write-Utf8NoBom([string]$Path, [string]$Text) {
    [System.IO.File]::WriteAllText($Path, $Text, [System.Text.UTF8Encoding]::new($false))
}

$root = Split-Path -Parent $PSScriptRoot
$workspace = Split-Path -Parent $root
if ([System.IO.Path]::IsPathRooted($OutDir)) {
    $out = [System.IO.Path]::GetFullPath($OutDir)
} else {
    $out = [System.IO.Path]::GetFullPath((Join-Path (Get-Location) $OutDir))
}
$coverageRoot = Join-Path $root 'coverage'
[System.IO.Directory]::CreateDirectory($out) | Out-Null
[System.IO.Directory]::CreateDirectory($coverageRoot) | Out-Null

# Existing tests only.
$labs = @(
    [pscustomobject]@{ Id = '4-03'; Name = 'ЛР 3. Токенизация'; Dir = 'lab03-tokenization'; Sources = @('tokenizer.cpp', 'main.cpp') },
    [pscustomobject]@{ Id = '4-04'; Name = 'ЛР 4. Стемминг'; Dir = 'lab04-stemming'; Sources = @('stemmer.cpp', 'search.cpp', 'main.cpp') },
    [pscustomobject]@{ Id = '4-05'; Name = 'ЛР 5. Закон Ципфа'; Dir = 'lab05-zipf'; Sources = @('frequencies.cpp', 'main.cpp') },
    [pscustomobject]@{ Id = '7'; Name = 'ЛР 7. Булев индекс'; Dir = 'lab07-boolean-index'; Sources = @('index.cpp', 'main.cpp') },
    [pscustomobject]@{ Id = '8'; Name = 'ЛР 8. Булев поиск'; Dir = 'lab08-boolean-search'; Sources = @('search.cpp', 'main.cpp') },
    [pscustomobject]@{ Id = '11'; Name = 'ЛР 11. Сжатие'; Dir = 'lab11-compression'; Sources = @('index_v2.cpp', 'codec.cpp', 'dictionary_codec.cpp', 'compressed_index.cpp', 'index_compress.cpp', 'build_main.cpp', 'compress_main.cpp', 'index_info_main.cpp', 'verify_main.cpp', 'measure_main.cpp') },
    [pscustomobject]@{ Id = '13'; Name = 'ЛР 13. TF-IDF'; Dir = 'lab13-tfidf'; Sources = @('tfidf.cpp', 'query.cpp', 'ranked_search.cpp', 'search_main.cpp') }
)

function Add-Source-Coverage {
    param([string]$LabId, [string]$Source, [double]$LinePct, [int]$LineCount, [double]$BranchPct, [int]$BranchCount, $Agg)
    if ($LineCount -le 0) { return }
    $coveredLines = [int][math]::Round($LinePct * $LineCount / 100.0)
    $coveredBranches = if ($BranchCount -gt 0) { [int][math]::Round($BranchPct * $BranchCount / 100.0) } else { 0 }
    $Agg.lines_total += $LineCount
    $Agg.lines_covered += $coveredLines
    $Agg.branches_total += $BranchCount
    $Agg.branches_covered += $coveredBranches
    $Agg.files += [pscustomobject]@{
        source = $Source
        line_percent = $LinePct
        line_count = $LineCount
        line_covered = $coveredLines
        branch_percent = $BranchPct
        branch_count = $BranchCount
        branch_covered = $coveredBranches
    }
}

$coverageResults = @()
foreach ($lab in $labs) {
    $labDir = Join-Path $workspace $lab.Dir
    $buildDir = Join-Path $root ("coverage-build\" + $lab.Id)
    $labCoverageDir = Join-Path $coverageRoot $lab.Id
    [System.IO.Directory]::CreateDirectory($labCoverageDir) | Out-Null
    $entry = [pscustomobject]@{
        id = $lab.Id
        name = $lab.Name
        status = 'not-run'
        note = ''
        tests = 0
        passed = 0
        failed = 0
        lines_total = 0
        lines_covered = 0
        line_percent = 0.0
        branches_total = 0
        branches_covered = 0
        branch_percent = 0.0
        files = @()
        build_log = ''
        ctest_log = ''
    }

    if ($lab.Skip) {
        $entry.status = 'skipped'
        $entry.note = $lab.Skip
        $coverageResults += $entry
        continue
    }

    $cmakeDir = $labDir
    if ($Rebuild -or -not (Test-Path (Join-Path $buildDir 'build.ninja'))) {
        [System.IO.Directory]::CreateDirectory($buildDir) | Out-Null
        & cmake -S $cmakeDir -B $buildDir -G Ninja -DCMAKE_BUILD_TYPE=Debug `
            '-DCMAKE_CXX_FLAGS=--coverage' '-DCMAKE_C_FLAGS=--coverage' `
            '-DCMAKE_EXE_LINKER_FLAGS=--coverage' *> (Join-Path $buildDir 'configure.log')
        $configure = $LASTEXITCODE
        if ($configure -eq 0) {
            & cmake --build $buildDir --parallel 4 *> (Join-Path $buildDir 'build.log')
            $build = $LASTEXITCODE
        } else {
            $build = $configure
        }
    } else {
        $configure = 0
        $build = 0
    }
    $entry.build_log = (Join-Path $buildDir 'build.log')
    if ($configure -ne 0 -or $build -ne 0) {
        $entry.status = 'build-failed'
        $entry.note = "configure=$configure build=$build"
        $coverageResults += $entry
        continue
    }

    & ctest --test-dir $buildDir --output-on-failure *> (Join-Path $buildDir 'ctest.log')
    $ctestCode = $LASTEXITCODE
    $ctestText = Get-Content -LiteralPath (Join-Path $buildDir 'ctest.log') -Raw -ErrorAction SilentlyContinue
    $entry.ctest_log = (Join-Path $buildDir 'ctest.log')
    if ($ctestText -match '(\d+)% tests passed, (\d+) tests failed out of (\d+)') {
        $entry.failed = [int]$Matches[2]
        $entry.tests = [int]$Matches[3]
        $entry.passed = $entry.tests - $entry.failed
    }
    if ($ctestCode -ne 0 -or $entry.failed -gt 0) {
        $entry.status = 'test-failed'
        $entry.note = "ctest exit $ctestCode"
        $coverageResults += $entry
        continue
    }

    $agg = [pscustomobject]@{ lines_total = 0; lines_covered = 0; branches_total = 0; branches_covered = 0; files = @() }
    $gcnoFiles = Get-ChildItem -LiteralPath $buildDir -Recurse -File -Filter '*.gcno' |
        Where-Object { $_.FullName -notmatch '\\CompilerId|\\googletest|\\\.deps|\\CMakeFiles\\CMake' }
    foreach ($gcno in $gcnoFiles) {
        $base = $gcno.BaseName
        $isWanted = $false
        foreach ($name in $lab.Sources) {
            if ($base -eq $name) { $isWanted = $true; break }
        }
        if (-not $isWanted) { continue }

        Push-Location $buildDir
        try {
            $gcovOut = & gcov -b -c $gcno.FullName 2>&1 | Out-String
        } finally {
            Pop-Location
        }

        $lines = $gcovOut -split "`r?`n"
        for ($i = 0; $i -lt $lines.Count; $i++) {
            if ($lines[$i] -notmatch "^File '(.+)'") { continue }
            $source = $Matches[1] -replace '/', '\'
            $sourceName = [System.IO.Path]::GetFileName($source)
            if ($lab.Sources -notcontains $sourceName) { continue }
            $linePct = 0.0
            $lineCount = 0
            $branchPct = 0.0
            $branchCount = 0
            for ($j = $i + 1; $j -lt [math]::Min($i + 8, $lines.Count); $j++) {
                if ($lines[$j] -match 'Lines executed:([0-9.]+)% of ([0-9]+)') {
                    $linePct = [double]$Matches[1]
                    $lineCount = [int]$Matches[2]
                }
                if ($lines[$j] -match 'Branches executed:([0-9.]+)% of ([0-9]+)') {
                    $branchPct = [double]$Matches[1]
                    $branchCount = [int]$Matches[2]
                }
            }
            Add-Source-Coverage -LabId $lab.Id -Source $source -LinePct $linePct -LineCount $lineCount `
                -BranchPct $branchPct -BranchCount $branchCount -Agg $agg
        }
    }

    $entry.lines_total = $agg.lines_total
    $entry.lines_covered = $agg.lines_covered
    $entry.branches_total = $agg.branches_total
    $entry.branches_covered = $agg.branches_covered
    $entry.line_percent = if ($agg.lines_total -gt 0) { [math]::Round(100.0 * $agg.lines_covered / $agg.lines_total, 2) } else { 0.0 }
    $entry.branch_percent = if ($agg.branches_total -gt 0) { [math]::Round(100.0 * $agg.branches_covered / $agg.branches_total, 2) } else { 0.0 }
    $entry.files = $agg.files
    $entry.status = 'measured'
    $coverageResults += $entry
}

$json = [pscustomobject]@{
    generated_at = (Get-Date).ToString('o')
    note = 'Покрытие только по существующим тестам; новые тесты не добавлялись.'
    labs = $coverageResults
}
Write-Utf8NoBom (Join-Path $out 'coverage.json') (($json | ConvertTo-Json -Depth 10) + "`n")

$lines = @(
    '# Покрытие существующих тестов',
    '',
    ('Сформировано: ' + $json.generated_at),
    '',
    '| Лаба | Тестов | Прошло | Строк | Покрыто строк | Строки, % | Ветви, % | Статус |',
    '|---|---:|---:|---:|---:|---:|---:|---|'
)
foreach ($r in $coverageResults) {
    $lines += ('| ' + $r.name + ' | ' + $r.tests + ' | ' + $r.passed + ' | ' + $r.lines_total + ' | ' + $r.lines_covered + ' | ' + $r.line_percent + ' | ' + $r.branch_percent + ' | ' + $r.status + ' |')
}
$lines += ''
$lines += 'Покрытие рассчитано по существующим C++-тестам всех лабораторий.'
Write-Utf8NoBom (Join-Path $out 'coverage.md') (($lines -join "`n") + "`n")
Write-Output ($lines -join "`n")
Write-Output ('COVERAGE_JSON=' + (Join-Path $out 'coverage.json'))
