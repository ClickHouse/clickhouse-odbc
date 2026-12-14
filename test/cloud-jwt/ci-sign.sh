#!/usr/bin/env bash
# CI step: signs the tokens of driver/test/cloud_jwt_it.cpp and writes them to the step outputs
# `token` and `expired_token`.
#
# Environment:
#   CLICKHOUSE_ODBC_TEST_JWT_PRIVATE_KEY  the PEM private key
set -euo pipefail

here=$(cd "$(dirname "$0")" && pwd)

command -v openssl
openssl version

# On Windows the openssl of Git for Windows is a native program, so it gets a D:/... path.
temp=${RUNNER_TEMP:-${TMPDIR:-/tmp}}
if command -v cygpath > /dev/null; then
    temp=$(cygpath -m "$temp")
fi
work=$(mktemp -d "$temp/jwt.XXXXXX")
trap 'rm -rf "$work"' EXIT
key=$work/key.pem
printf '%s\n' "$CLICKHOUSE_ODBC_TEST_JWT_PRIVATE_KEY" > "$key"
unset CLICKHOUSE_ODBC_TEST_JWT_PRIVATE_KEY
openssl pkey -in "$key" -pubout -out "$work/public.pem"

verify() {
    local signature=${1##*.}
    while (( ${#signature} % 4 )); do signature+="="; done
    printf '%s' "$signature" | tr -- '-_' '+/' | openssl base64 -d -A > "$work/signature"
    printf '%s' "${1%.*}" | openssl dgst -sha256 -verify "$work/public.pem" -signature "$work/signature" > /dev/null
}

# The Cloud tests take up to 30 minutes, with a second run of a failed shard.
token=$("$here/sign-jwt.sh" "$key" 2400)
echo "::add-mask::$token"
expired_token=$("$here/sign-jwt.sh" "$key" -600)
echo "::add-mask::$expired_token"
verify "$token"
verify "$expired_token"

{
    echo "token=$token"
    echo "expired_token=$expired_token"
} >> "$GITHUB_OUTPUT"
