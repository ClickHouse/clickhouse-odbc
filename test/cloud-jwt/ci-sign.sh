#!/usr/bin/env bash
# CI step: signs the tokens of driver/test/cloud_jwt_it.cpp and checks that the Cloud service
# accepts the valid one. Writes the step outputs `token` and `expired_token`.
#
# Environment:
#   CLICKHOUSE_ODBC_TEST_JWT_PRIVATE_KEY  the PEM private key
#   CLOUD_HOST                            the host name of the Cloud test service
#   TEST_DATABASE                         optional, the check uses its first shard database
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

database=${TEST_DATABASE:+${TEST_DATABASE}_0}
user=$(curl --fail-with-body -sS -X POST \
    "https://$CLOUD_HOST:8443/?database=${database:-default}" \
    -H "Authorization: Bearer $token" \
    --data-binary "SELECT currentUser()")
echo "The JWT logs in as: $user"
