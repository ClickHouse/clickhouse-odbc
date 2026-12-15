#!/usr/bin/env bash
# Runs the C++ integration tests against the ClickHouse Cloud DSNs as parallel gtest shards.
#
# Most of the time of a test against Cloud is network latency, so the shards of one test program
# run at the same time in one job. Shard <i> connects through the DSN "<DSN> <i>", whose database
# is its own, because the tests use fixed table names. A failed shard runs once more, as
# `ctest --repeat until-pass:2` does for a whole test.
#
# TLSHandshakeTest (driver/test/tls_handshake_it.cpp) runs with CH_ODBC_TEST_TLS_HANDSHAKE=1, which the script sets,
# and writes a PQ-TLS line for its TLS handshake: the script prints these lines, and checks each of them, also those of a
# first attempt of a shard that runs again (a service can use another group on each connection): TLS 1.3 and a hybrid
# post-quantum group, else the run fails. The run fails too for a client-it program without the test, a GTEST_FILTER
# that leaves it out, a first attempt in which it did not pass, and a DSN without exactly one PQ-TLS line, so that the
# run cannot pass without a checked handshake.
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

# An error that fails the run.
handshake_error() {
    echo "::error::$1"
    failed=1
}

# Whether a test list of gtest has TLSHandshakeTest.UsesTLS13AndOffersTheHybridGroup.
lists_the_test() {
    awk '/^[^ ]/ { suite = $1 } suite == "TLSHandshakeTest." && $1 == "UsesTLS13AndOffersTheHybridGroup" { found = 1 }
         END { exit !found }' <<< "$1"
}

# The PQ-TLS lines of a shard log, each one alone, wherever they are in a line of the log.
handshake_lines() {
    grep -aoE 'PQ-TLS protocol=[^ ]+ tls=[^ ]+ group=[^ ]+ hybrid_support=[^ ]+ stack=[^=]+ cloud=[^ ]+ strict=[01]' "$1"
}

# Prints and checks each PQ-TLS line of a shard log, and sets checked_lines to their number.
check_lines() {
    local log=$1 label=$2 line fields='^PQ-TLS protocol=[^ ]+ tls=([^ ]+) group=([^ ]+) '
    checked_lines=0
    # A record in another form is not checked below: it fails the run.
    if [[ $(grep -ao 'PQ-TLS protocol=' "$log" | wc -l) -ne $(handshake_lines "$log" | wc -l) ]]; then
        handshake_error "$label: a PQ-TLS line in an unknown form"
        grep -a 'PQ-TLS protocol=' "$log"
    fi
    while IFS= read -r line; do
        echo "$line"
        checked_lines=$((checked_lines + 1))
        if ! [[ $line =~ $fields ]]; then
            handshake_error "$label: a PQ-TLS line in an unknown form"
            continue
        fi
        if [[ ${BASH_REMATCH[1]} != TLSv1.3 ]]; then
            handshake_error "$label: a TLS handshake did not use TLS 1.3"
            continue
        fi
        case ${BASH_REMATCH[2]} in
            X25519MLKEM768 | SecP256r1MLKEM768 | SecP384r1MLKEM1024) ;;
            *) handshake_error "$label: a TLS handshake did not use a hybrid post-quantum group" ;;
        esac
    done < <(handshake_lines "$log")
}

# The checks of TLSHandshakeTest for the log of a first attempt of a shard that runs once more.
check_first_attempt() {
    local log=$1 label=$2
    check_lines "$log" "$label"
    local test=TLSHandshakeTest.UsesTLS13AndOffersTheHybridGroup
    if grep -qF "[ RUN      ] $test" "$log" && ! grep -qF "[       OK ] $test" "$log"; then
        handshake_error "$label: TLSHandshakeTest did not pass"
    fi
}

for program in clickhouse-odbc-client-it clickhouse-odbcw-client-it clickhouse-odbc-nano-it; do
    expect_handshake=0
    if [[ $program == *-client-it ]]; then
        if ! lists_the_test "$(GTEST_FILTER='*' "$bindir/$program" --gtest_list_tests 2>&1)"; then
            handshake_error "$program has no TLSHandshakeTest.UsesTLS13AndOffersTheHybridGroup"
        elif ! lists_the_test "$("$bindir/$program" --gtest_list_tests 2>&1)"; then
            handshake_error "$program: GTEST_FILTER leaves TLSHandshakeTest out"
        else
            expect_handshake=1
        fi
    fi
    for dsn in "$@"; do
        start=$SECONDS
        lines=0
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
                check_first_attempt "$log" "$program, $dsn, shard $i, first attempt"
                if ! run_shard "$program" "$dsn" "$i" "$log"; then
                    echo "$program, $dsn, shard $i: failed again"
                    cat "$log"
                    failed=1
                fi
            fi
            check_lines "$log" "$program, $dsn, shard $i"
            lines=$((lines + checked_lines))
        done
        # One shard runs the test, which makes one TLS connection.
        if ((expect_handshake && lines != 1)); then
            handshake_error "$program, $dsn: $lines PQ-TLS lines of TLSHandshakeTest, not 1 (it did not report one handshake)"
        fi
        echo "$program, $dsn: $((SECONDS - start)) s for $shards shards"
    done
done

exit "$failed"
