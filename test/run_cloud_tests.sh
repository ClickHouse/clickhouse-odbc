#!/usr/bin/env bash
# Runs the C++ integration tests against the ClickHouse Cloud DSNs as parallel gtest shards.
#
# Most of the time of a test against Cloud is network latency, so the shards of one test program
# run at the same time in one job. Shard <i> connects through the DSN "<DSN> <i>", whose database
# is its own, because the tests use fixed table names. A failed shard runs once more, as
# `ctest --repeat until-pass:2` does for a whole test.
#
# TLSHandshakeTest (driver/test/tls_handshake_it.cpp) runs with CH_ODBC_TEST_TLS_HANDSHAKE=1, which the script sets,
# and writes a PQ-TLS line for each TLS handshake: the script prints these lines of each shard that passed. A shard in
# which the test ran but wrote no line (it skipped) gives a warning; with CH_EXPECT_HYBRID_KEX=1, the shard fails, so that
# a strict run cannot pass when the test ran and skipped. (A GTEST_FILTER can leave the test out of a run.) The second
# attempt of a shard does not hide a handshake of the first one: a service can use another group on each connection.
#
# Usage, from the build directory: run_cloud_tests.sh <shards> <test program directory> <DSN>...
set -uo pipefail

shards=$1
bindir=$2
shift 2

logdir=$(mktemp -d)
failed=0
export CH_ODBC_TEST_TLS_HANDSHAKE=1

run_shard() {
    local program=$1 dsn=$2 index=$3 log=$4
    # The check of TLSHandshakeTest below reads the plain output format of gtest.
    GTEST_COLOR=no GTEST_BRIEF=0 GTEST_TOTAL_SHARDS=$shards GTEST_SHARD_INDEX=$index "$bindir/$program" "$dsn $index" > "$log" 2>&1
}

# The checks of TLSHandshakeTest that depend on the service, for the PQ-TLS lines of a shard that runs once more.
check_handshakes() {
    local log=$1 label=$2 line
    while IFS= read -r line; do
        if [[ $line != *" tls=TLSv1.3 "* ]]; then
            echo "::error::$label: a TLS handshake did not use TLS 1.3"
            failed=1
        elif [[ ${CH_EXPECT_HYBRID_KEX:-} == 1 && $line != *" group=X25519MLKEM768 "* && $line != *" hybrid_support=no:openssl-before-3.5 "* ]]; then
            echo "::error::$label: a TLS handshake did not use X25519MLKEM768, and CH_EXPECT_HYBRID_KEX=1"
            failed=1
        fi
    done < <(grep '^PQ-TLS ' "$log")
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
                check_handshakes "$log" "$program, $dsn, shard $i, first attempt"
                if ! run_shard "$program" "$dsn" "$i" "$log"; then
                    echo "$program, $dsn, shard $i: failed again"
                    cat "$log"
                    failed=1
                    continue
                fi
            fi
            # Prints the PQ-TLS lines of the shard; none from a shard in which TLSHandshakeTest ran: it skipped.
            if ! grep -h '^PQ-TLS ' "$log" && grep -qF '[ RUN      ] TLSHandshakeTest.' "$log"; then
                if [[ ${CH_EXPECT_HYBRID_KEX:-} == 1 ]]; then
                    echo "::error::$program, $dsn, shard $i: TLSHandshakeTest reported no TLS handshake (it skipped), and CH_EXPECT_HYBRID_KEX=1"
                    failed=1
                else
                    echo "::warning::$program, $dsn, shard $i: TLSHandshakeTest reported no TLS handshake (it skipped)"
                fi
            fi
        done
        echo "$program, $dsn: $((SECONDS - start)) s for $shards shards"
    done
done

exit "$failed"
