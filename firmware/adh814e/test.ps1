$passed = 0
$failed = 0

1..10 | ForEach-Object {
    $out = & python tools\adh814e_lab.py --port COM4 profile status 2>&1
    $ok = (
        $LASTEXITCODE -eq 0 -and
        ($out -join "`n") -match 'P01 LEGACY_10X10' -and
        ($out -join "`n") -match '映射有效\s*:\s*是' -and
        ($out -join "`n") -match '空闲态已实测\s*:\s*否' -and
        ($out -join "`n") -match '映射已实测\s*:\s*否'
    )

    if ($ok) {
        $passed++
        Write-Host "[PASS] $_/10" -ForegroundColor Green
    } else {
        $failed++
        Write-Host "[FAIL] $_/10" -ForegroundColor Red
        $out
    }

    Start-Sleep -Milliseconds 500
}

Write-Host "`nPASS: $passed | FAIL: $failed"