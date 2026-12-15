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
# program without the test, a DSN for which no shard wrote a line, and a first attempt of a shard in which the test did
# not pass give a warning; with CH_EXPECT_HYBRID_KEX=1, they fail the run, so that a strict run cannot pass without a
# checked handshake. A GTEST_FILTER that leaves the test out turns these checks off, and fails a strict run. A PQ-TLS
# line of a first attempt with TLS 1.2, or (strict) without X25519MLKEM768, fails the run: a service can use another
# group on each connection.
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

# Whether a test list of gtest has TLSHandshakeTest.UsesTLS13AndOffersTheHybridGroup.
lists_the_test() {
    awk '/^[^ ]/ { suite = $1 } suite == "TLSHandshakeTest." && $1 == "UsesTLS13AndOffersTheHybridGroup" { found = 1 }
         END { exit !found }' <<< "$1"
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
    if grep -qF '[ RUN      ] TLSHandshakeTest.' "$log" && ! grep -qF '[       OK ] TLSHandshakeTest.' "$log"; then
        strict_error "$label: TLSHandshakeTest did not pass"
    fi
}

for program in clickhouse-odbc-client-it clickhouse-odbcw-client-it clickhouse-odbc-nano-it; do
    expect_handshake=0
    if [[ $program == *-client-it ]]; then
        if ! lists_the_test "$(GTEST_FILTER='*' "$bindir/$program" --gtest_list_tests 2>&1)"; then
            strict_error "$program has no TLSHandshakeTest.UsesTLS13AndOffersTheHybridGroup"
        elif ! lists_the_test "$("$bindir/$program" --gtest_list_tests 2>&1)"; then
            if [[ ${CH_EXPECT_HYBRID_KEX:-} == 1 ]]; then
                echo "::error::$program: GTEST_FILTER leaves TLSHandshakeTest out, and CH_EXPECT_HYBRID_KEX=1"
                failed=1
            fi
        else
            expect_handshake=1
        fi
    fi
    for dsn in "$@"; do
        start=$SECONDS
        checked=0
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
            # Prints the PQ-TLS lines of the shard.
            if grep -h '^PQ-TLS ' "$log"; then
                checked=1
            fi
        done
        if ((expect_handshake && !checked)); then
            strict_error "$program, $dsn: no shard reported a TLS handshake of TLSHandshakeTest (it skipped, or did not run)"
        fi
        echo "$program, $dsn: $((SECONDS - start)) s for $shards shards"
    done
done

exit "$failed"
