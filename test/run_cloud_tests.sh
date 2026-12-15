#!/usr/bin/env bash
# Runs the C++ integration tests against the ClickHouse Cloud DSNs as parallel gtest shards.
#
# Most of the time of a test against Cloud is network latency, so the shards of one test program
# run at the same time in one job. Shard <i> connects through the DSN "<DSN> <i>", whose database
# is its own, because the tests use fixed table names. A failed shard runs once more, as
# `ctest --repeat until-pass:2` does for a whole test.
#
# TLSHandshakeTest (driver/test/tls_handshake_it.cpp) runs with CH_ODBC_TEST_TLS_HANDSHAKE=1, which the script sets,
# and writes a PQ-TLS line for each TLS handshake: the script prints these lines of each shard that passed. A client-it
# program without the test, a shard in which the test ran but wrote no line (it skipped), and a first attempt of a shard
# in which the test failed give a warning; with CH_EXPECT_HYBRID_KEX=1, they fail the run, so that a strict run cannot
# pass without a checked handshake. (A GTEST_FILTER can leave the test out of a run.) A PQ-TLS line of a first attempt
# with TLS 1.2, or (strict) without X25519MLKEM768, fails the run: a service can use another group on each connection.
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

# A warning, or with CH_EXPECT_HYBRID_KEX=1 an error that fails the run.
strict_error() {
    if [[ ${CH_EXPECT_HYBRID_KEX:-} == 1 ]]; then
        echo "::error::$1, and CH_EXPECT_HYBRID_KEX=1"
        failed=1
    else
        echo "::warning::$1"
    fi
}

# The checks of TLSHandshakeTest for the log of a shard that runs once more.
check_handshakes() {
    local log=$1 label=$2 line
    while IFS= read -r line; do
        if [[ $line != *" tls=TLSv1.3 "* ]]; then
            echo "::error::$label: a TLS handshake did not use TLS 1.3"
            failed=1
        elif [[ ${CH_EXPECT_HYBRID_KEX:-} == 1 && $line != *" group=X25519MLKEM768 "* ]]; then
            echo "::error::$label: a TLS handshake did not use X25519MLKEM768, and CH_EXPECT_HYBRID_KEX=1"
            failed=1
        fi
    done < <(grep '^PQ-TLS ' "$log")
    if grep -qF '[  FAILED  ] TLSHandshakeTest.' "$log"; then
        strict_error "$label: TLSHandshakeTest failed"
    fi
}

for program in clickhouse-odbc-client-it clickhouse-odbcw-client-it clickhouse-odbc-nano-it; do
    if [[ $program == *-client-it ]]; then
        tests=$("$bindir/$program" --gtest_list_tests --gtest_filter='TLSHandshakeTest.*' 2>&1)
        if ! grep -q '^TLSHandshakeTest\.' <<< "$tests"; then
            strict_error "$program has no TLSHandshakeTest"
        fi
    fi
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
                strict_error "$program, $dsn, shard $i: TLSHandshakeTest reported no TLS handshake (it skipped)"
            fi
        done
        echo "$program, $dsn: $((SECONDS - start)) s for $shards shards"
    done
done

exit "$failed"
