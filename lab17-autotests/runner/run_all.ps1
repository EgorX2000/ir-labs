param(
    [switch]$Build,
    [switch]$WithPython,
    [switch]$WithMongo,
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
[System.IO.Directory]::CreateDirectory($out) | Out-Null

$labs = @(
    [pscustomobject]@{ Id = '4-03'; Name = 'ЛР 3. Токенизация'; Kind = 'C++'; Dir = 'lab03-tokenization' },
    [pscustomobject]@{ Id = '4-04'; Name = 'ЛР 4. Стемминг'; Kind = 'C++'; Dir = 'lab04-stemming' },
    [pscustomobject]@{ Id = '4-05'; Name = 'ЛР 5. Закон Ципфа'; Kind = 'C++'; Dir = 'lab05-zipf' },
    [pscustomobject]@{ Id = '7'; Name = 'ЛР 7. Булев индекс'; Kind = 'C++'; Dir = 'lab07-boolean-index' },
    [pscustomobject]@{ Id = '8'; Name = 'ЛР 8. Булев поиск'; Kind = 'C++'; Dir = 'lab08-boolean-search' },
    [pscustomobject]@{ Id = '11'; Name = 'ЛР 11. Сжатие'; Kind = 'C++'; Dir = 'lab11-compression' },
    [pscustomobject]@{ Id = '13'; Name = 'ЛР 13. TF-IDF'; Kind = 'C++'; Dir = 'lab13-tfidf' }
)

$results = @()

foreach ($lab in $labs) {
    $labDir = Join-Path $workspace $lab.Dir
    $cmakeDir = $labDir
    $buildDir = Join-Path $labDir 'build'
    $logPath = Join-Path $out ("ctest-" + $lab.Id + ".log")
    $buildLog = Join-Path $out ("build-" + $lab.Id + ".log")
    $junitPath = Join-Path $out ("junit-" + $lab.Id + ".xml")

    $configureCode = 0
    $buildCode = 0
    if ($Build -or -not (Test-Path (Join-Path $buildDir 'CTestTestfile.cmake'))) {
        & cmake -S $cmakeDir -B $buildDir -G Ninja -DCMAKE_BUILD_TYPE=Release *> $buildLog
        $configureCode = $LASTEXITCODE
        if ($configureCode -eq 0) {
            & cmake --build $buildDir --parallel 4 *>> $buildLog
            $buildCode = $LASTEXITCODE
        } else {
            $buildCode = $configureCode
        }
    }

    $testCode = 1
    $text = ''
    if ($configureCode -eq 0 -and $buildCode -eq 0 -and (Test-Path (Join-Path $buildDir 'CTestTestfile.cmake'))) {
        & ctest --test-dir $buildDir --output-on-failure --output-junit $junitPath *> $logPath
        $testCode = $LASTEXITCODE
        $text = Get-Content -LiteralPath $logPath -Raw -ErrorAction SilentlyContinue
    } else {
        Set-Content -LiteralPath $logPath -Value 'build/configure failed; tests not run' -Encoding utf8
    }

    $total = 0
    $failed = 0
    $passed = 0
    $seconds = 0.0
    if ($text -match '(\d+)% tests passed, (\d+) tests failed out of (\d+)') {
        $failed = [int]$Matches[2]
        $total = [int]$Matches[3]
        $passed = $total - $failed
    }
    if ($text -match 'Total Test time \(real\)\s*=\s*([0-9.]+)') {
        $seconds = [double]$Matches[1]
    }
    if ($text -match 'No tests were found') {
        $total = 0
        $failed = 0
        $passed = 0
        $testCode = 0
    }

    $status = if ($configureCode -ne 0 -or $buildCode -ne 0) {
        'build-failed'
    } elseif ($testCode -ne 0 -or $failed -gt 0) {
        'failed'
    } elseif ($total -eq 0) {
        'no-tests'
    } else {
        'passed'
    }

    $results += [pscustomobject]@{
        id = $lab.Id
        name = $lab.Name
        kind = $lab.Kind
        directory = $lab.Dir
        build = $Build -or (-not (Test-Path (Join-Path $buildDir 'CTestTestfile.cmake')))
        configure_exit = $configureCode
        build_exit = $buildCode
        tests = $total
        passed = $passed
        failed = $failed
        duration_seconds = $seconds
        status = $status
        ctest_log = [System.IO.Path]::GetFileName($logPath)
        junit = [System.IO.Path]::GetFileName($junitPath)
    }
}

# Python tests are optional: #1 is offline, #2 uses MongoDB and a local HTTP
# server and is therefore only enabled explicitly with -WithMongo.
if ($WithPython) {
    $pyDir = Join-Path $workspace 'lab01-corpus'
    $pyLog = Join-Path $out 'python-1.log'
    $pyErr = Join-Path $out 'python-1.err.log'
    $python = (Get-Command python).Source
    $proc = Start-Process -FilePath $python `
        -ArgumentList @('-X', 'utf8', '-m', 'unittest', 'discover', '-s', 'tests', '-v') `
        -WorkingDirectory $pyDir -NoNewWindow -Wait -PassThru `
        -RedirectStandardOutput $pyLog -RedirectStandardError $pyErr
    $pyCode = $proc.ExitCode
    $pyText = (Get-Content -LiteralPath $pyLog -Raw -ErrorAction SilentlyContinue) +
              (Get-Content -LiteralPath $pyErr -Raw -ErrorAction SilentlyContinue)
    Set-Content -LiteralPath $pyLog -Value $pyText -Encoding utf8
    $pyRan = 0
    if ($pyText -match 'Ran (\d+) tests?') { $pyRan = [int]$Matches[1] }
    $results += [pscustomobject]@{
        id = '1'
        name = 'ЛР 1. Корпус (Python)'
        kind = 'Python'
        directory = 'lab01-corpus'
        build = $false
        configure_exit = 0
        build_exit = 0
        tests = $pyRan
        passed = if ($pyCode -eq 0) { $pyRan } else { 0 }
        failed = if ($pyCode -eq 0) { 0 } else { $pyRan }
        duration_seconds = 0.0
        status = if ($pyCode -eq 0) { 'passed' } else { 'failed' }
        ctest_log = 'python-1.log'
        junit = $null
    }
}

if ($WithMongo) {
    $robotDir = Join-Path $workspace 'lab02-robot'
    $py = Join-Path $robotDir '.venv\Scripts\python.exe'
    $pyLog = Join-Path $out 'python-2.log'
    $pyErr = Join-Path $out 'python-2.err.log'
    $proc = Start-Process -FilePath $py `
        -ArgumentList @('-X', 'utf8', '-m', 'scripts.check') `
        -WorkingDirectory $robotDir -NoNewWindow -Wait -PassThru `
        -RedirectStandardOutput $pyLog -RedirectStandardError $pyErr
    $pyCode = $proc.ExitCode
    $pyText = (Get-Content -LiteralPath $pyLog -Raw -ErrorAction SilentlyContinue) +
              (Get-Content -LiteralPath $pyErr -Raw -ErrorAction SilentlyContinue)
    Set-Content -LiteralPath $pyLog -Value $pyText -Encoding utf8
    $pyRan = 0
    if ($pyText -match 'Ran (\d+) tests?') { $pyRan = [int]$Matches[1] }
    $results += [pscustomobject]@{
        id = '2'
        name = 'ЛР 2. Робот (Python, Mongo)'
        kind = 'Python'
        directory = 'lab02-robot'
        build = $false
        configure_exit = 0
        build_exit = 0
        tests = $pyRan
        passed = if ($pyCode -eq 0) { $pyRan } else { 0 }
        failed = if ($pyCode -eq 0) { 0 } else { $pyRan }
        duration_seconds = 0.0
        status = if ($pyCode -eq 0) { 'passed' } else { 'failed' }
        ctest_log = 'python-2.log'
        junit = $null
    }
}

$totalTests = ($results | Measure-Object -Property tests -Sum).Sum
$totalPassed = ($results | Measure-Object -Property passed -Sum).Sum
$totalFailed = ($results | Measure-Object -Property failed -Sum).Sum
$totalSeconds = [math]::Round((($results | Measure-Object -Property duration_seconds -Sum).Sum), 3)

$summary = [pscustomobject]@{
    generated_at = (Get-Date).ToString('o')
    workspace = $workspace
    build_requested = [bool]$Build
    python_included = [bool]$WithPython
    mongo_included = [bool]$WithMongo
    labs = $results
    totals = [pscustomobject]@{
        labs = $results.Count
        tests = $totalTests
        passed = $totalPassed
        failed = $totalFailed
        duration_seconds = $totalSeconds
    }
}

$jsonPath = Join-Path $out 'summary.json'
Write-Utf8NoBom $jsonPath (($summary | ConvertTo-Json -Depth 8) + "`n")

$lines = @(
    '# Сводка существующих тестов',
    '',
    ('Сформирована: ' + $summary.generated_at),
    '',
    '| Лаба | Тип | Тестов | Прошло | Упало | Время, с | Статус |',
    '|---|---|---:|---:|---:|---:|---|'
)
foreach ($row in $results) {
    $lines += ('| ' + $row.name + ' | ' + $row.kind + ' | ' + $row.tests + ' | ' + $row.passed + ' | ' + $row.failed + ' | ' + ([math]::Round($row.duration_seconds, 3)) + ' | ' + $row.status + ' |')
}
$lines += ''
$lines += ('Всего: **' + $totalTests + '** тестов, **' + $totalPassed + '** прошло, **' + $totalFailed + '** упало.')
$lines += ''
$lines += 'Логи: `results/ctest-*.log`, JUnit: `results/junit-*.xml`, машинная сводка: `results/summary.json`.'
$lines += ''
$lines += 'Примечание: это только прогон имеющихся тестов; новые тесты в ЛР 17 не добавлялись.'
$mdPath = Join-Path $out 'summary.md'
Write-Utf8NoBom $mdPath (($lines -join "`n") + "`n")

Write-Output ($lines -join "`n")
Write-Output ('SUMMARY_JSON=' + $jsonPath)
if ($totalFailed -gt 0 -or ($results | Where-Object { $_.status -eq 'build-failed' })) {
    exit 1
}
exit 0
