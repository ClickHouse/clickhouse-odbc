#!/usr/bin/env bash
# Runs the C++ integration tests against the ClickHouse Cloud DSNs as parallel gtest shards.
#
# Most of the time of a test against Cloud is network latency, so the shards of one test program
# run at the same time in one job. Shard <i> connects through the DSN "<DSN> <i>", whose database
# is its own, because the tests use fixed table names. A failed shard runs once more, as
# `ctest --repeat until-pass:2` does for a whole test.
#
# TLSHandshakeTest (driver/test/tls_handshake_it.cpp) writes a PQ-TLS line for each TLS handshake: the script prints
# these lines of each shard that passed. With CH_EXPECT_HYBRID_KEX=1, the script fails when no shard wrote one, so that a
# strict run cannot pass with no handshake checked.
#
# Usage, from the build directory: run_cloud_tests.sh <shards> <test program directory> <DSN>...
set -uo pipefail

shards=$1
bindir=$2
shift 2

logdir=$(mktemp -d)
failed=0
tls_handshakes=0

run_shard() {
    local program=$1 dsn=$2 index=$3 log=$4
    GTEST_TOTAL_SHARDS=$shards GTEST_SHARD_INDEX=$index "$bindir/$program" "$dsn $index" > "$log" 2>&1
}

for program in clickhouse-odbc-client-it clickhouse-odbcw-client-it clickhouse-odbc-nano-it; do
    for dsn in "$@"; do
        start=$SECONDS
        pids=()
        for ((i = 0; i < shards; i++)); do
            run_shard "$program" "$dsn" "$i" "$logdir/$program-$i-${dsn// /_}.log" &
            pids[i]=$!
        done
        for ((i = 0; i < shards; i++)); do
            log="$logdir/$program-$i-${dsn// /_}.log"
            if ! wait "${pids[i]}"; then
                echo "::group::$program, $dsn, shard $i: failed, runs once more"
                cat "$log"
                echo "::endgroup::"
                if ! run_shard "$program" "$dsn" "$i" "$log"; then
                    echo "$program, $dsn, shard $i: failed again"
                    cat "$log"
                    failed=1
                    continue
                fi
            fi
            grep -h '^PQ-TLS ' "$log" || true
            tls_handshakes=$((tls_handshakes + $(grep -c '^PQ-TLS ' "$log")))
        done
        echo "$program, $dsn: $((SECONDS - start)) s for $shards shards"
    done
done

if [[ ${CH_EXPECT_HYBRID_KEX:-} == 1 && $tls_handshakes -eq 0 ]]; then
    echo "CH_EXPECT_HYBRID_KEX=1, but no test reported a TLS handshake (TLSHandshakeTest did not run, or skipped)"
    failed=1
fi

exit "$failed"
