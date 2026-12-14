#!/usr/bin/env bash
# Signs an RS256 JWT for the odbc-ci JWT provider of the Cloud test service and prints it.
# See README.md in this directory.
#
# Usage: sign-jwt.sh <private key file> <seconds until expiry>
# A negative number of seconds gives a token that has already expired.
set -euo pipefail

if [[ $# -ne 2 || ! $2 =~ ^-?[0-9]+$ ]]; then
    echo "Usage: $0 <private key file> <seconds until expiry>" >&2
    exit 2
fi

key=$1
expires_in=$2

issuer="https://github.com/ClickHouse/clickhouse-odbc"
audience="clickhouse-odbc-ci"
subject="odbc_ci"

b64url() {
    openssl base64 -A | tr '+/' '-_' | tr -d '=\r\n'
}

# The key ID comes from the public key, as in the README, so a new key needs no change here.
key_id=$(openssl pkey -in "$key" -pubout -outform DER | openssl dgst -sha256 -binary | b64url | cut -c1-16)

now=$(date +%s)
exp=$((now + expires_in))
# Back-dated for clock skew. iat must not be after exp.
iat=$(( (now < exp ? now : exp) - 60 ))

header=$(printf '{"alg":"RS256","typ":"JWT","kid":"%s"}' "$key_id" | b64url)
payload=$(printf '{"iss":"%s","aud":"%s","sub":"%s","iat":%d,"exp":%d}' \
    "$issuer" "$audience" "$subject" "$iat" "$exp" | b64url)
signature=$(printf '%s.%s' "$header" "$payload" | openssl dgst -sha256 -sign "$key" -binary | b64url)

if [[ -z $signature ]]; then
    echo "Signing failed" >&2
    exit 1
fi

printf '%s.%s.%s\n' "$header" "$payload" "$signature"
