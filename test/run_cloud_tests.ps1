# Runs the C++ integration tests against the ClickHouse Cloud DSNs as parallel gtest shards.
#
# Most of the time of a test against Cloud is network latency, so the shards of one test program
# run at the same time in one job. Shard <i> connects through the DSN "<DSN> <i>", whose database
# is its own, because the tests use fixed table names. A failed shard runs once more, as
# `ctest --repeat until-pass:2` does for a whole test.
#
# Usage, from the build directory:
#   run_cloud_tests.ps1 -Shards <n> -BinDir <test program directory> -Dsns "<DSN>", "<DSN>"
param(
    [Parameter(Mandatory = $true)] [int] $Shards,
    [Parameter(Mandatory = $true)] [string] $BinDir,
    [Parameter(Mandatory = $true)] [string[]] $Dsns
)

$ErrorActionPreference = "Stop"
$logDir = Join-Path ([System.IO.Path]::GetTempPath()) ("cloud-tests-" + [guid]::NewGuid())
New-Item -ItemType Directory -Path $logDir | Out-Null
$failed = $false

function Start-Shard($Program, $Dsn, $Index, $Log) {
    # A started process takes the environment of this one.
    $env:GTEST_TOTAL_SHARDS = "$Shards"
    $env:GTEST_SHARD_INDEX = "$Index"
    $process = Start-Process -FilePath (Join-Path $BinDir "$Program.exe") -ArgumentList "`"$Dsn $Index`"" `
        -RedirectStandardOutput $Log -RedirectStandardError "$Log.err" -NoNewWindow -PassThru
    # Without the handle in the cache, ExitCode is empty after the process exits.
    $null = $process.Handle
    return $process
}

function Show-Log($Log) {
    Get-Content $Log | Write-Host
    Get-Content "$Log.err" | Write-Host
}

foreach ($program in "clickhouse-odbc-client-it", "clickhouse-odbcw-client-it", "clickhouse-odbc-nano-it") {
    foreach ($dsn in $Dsns) {
        $watch = [System.Diagnostics.Stopwatch]::StartNew()
        $started = @()
        for ($i = 0; $i -lt $Shards; $i++) {
            $log = Join-Path $logDir ("{0}-{1}-{2}.log" -f $program, $i, ($dsn -replace ' ', '_'))
            $started += [pscustomobject]@{ Index = $i; Log = $log; Process = (Start-Shard $program $dsn $i $log) }
        }
        foreach ($shard in $started) {
            $shard.Process.WaitForExit()
            if ($shard.Process.ExitCode -ne 0) {
                Write-Host "::group::$program, $dsn, shard $($shard.Index): failed, runs once more"
                Show-Log $shard.Log
                Write-Host "::endgroup::"
                $retry = Start-Shard $program $dsn $shard.Index $shard.Log
                $retry.WaitForExit()
                if ($retry.ExitCode -ne 0) {
                    Write-Host "$program, $dsn, shard $($shard.Index): failed again"
                    Show-Log $shard.Log
                    $failed = $true
                }
            }
        }
        Write-Host ("{0}, {1}: {2:N0} s for {3} shards" -f $program, $dsn, $watch.Elapsed.TotalSeconds, $Shards)
    }
}

if ($failed) {
    exit 1
}
exit 0
