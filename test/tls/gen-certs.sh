#!/usr/bin/env bash
# Generates the certificates for the TLS integration tests (driver/test/tls_it.cpp) and for the
# TLS test server (test/docker-compose.tls.yml). Run it before the server starts.
#
#   test/tls/gen-certs.sh [<output directory>]     (default: test/tls/certs, git-ignored)
#
# The files are new on each run, so that no key is in the repository and no certificate expires.
# They are test keys only: all files are readable by everyone, so that the server in the container
# can read them.
#
#   ca.crt                     test CA
#   ca-dir/                    ca.crt in a hashed directory (`openssl rehash`), for CALocation=<dir>
#   server.crt, server.key     signed by the test CA, for localhost and 127.0.0.1
#   wrong-host.crt, .key       signed by the test CA, for another host name only
#   untrusted-ca.crt           a second CA that the tests do not trust
#   untrusted.crt, .key        signed by the untrusted CA, for localhost and 127.0.0.1
#   client.crt, client.key     client certificate, signed by the test CA

set -euo pipefail

out=${1:-"$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)/certs"}
days=30

rm -rf "$out"
mkdir -p "$out/ca-dir"
cd "$out"

new_ca() {  # <name> <subject>
    openssl req -x509 -newkey rsa:2048 -nodes -sha256 -days "$days" \
        -keyout "$1.key" -out "$1.crt" -subj "$2" \
        -addext "basicConstraints=critical,CA:TRUE" \
        -addext "keyUsage=critical,keyCertSign,cRLSign" 2>/dev/null
}

new_cert() {  # <name> <subject> <CA name> <extensions>
    openssl req -newkey rsa:2048 -nodes -sha256 -keyout "$1.key" -out "$1.csr" -subj "$2" 2>/dev/null
    openssl x509 -req -sha256 -days "$days" -in "$1.csr" -CA "$3.crt" -CAkey "$3.key" \
        -set_serial "0x$(openssl rand -hex 16)" -extfile <(printf '%s\n' "$4") -out "$1.crt" 2>/dev/null
    rm "$1.csr"
}

server_ext() {  # <subjectAltName>
    printf 'basicConstraints=CA:FALSE\nkeyUsage=critical,digitalSignature,keyEncipherment\nextendedKeyUsage=serverAuth\nsubjectAltName=%s' "$1"
}

new_ca ca "/CN=clickhouse-odbc test CA"
new_ca untrusted-ca "/CN=clickhouse-odbc untrusted test CA"

new_cert server "/CN=localhost" ca "$(server_ext 'DNS:localhost,IP:127.0.0.1')"
new_cert wrong-host "/CN=wrong-host.invalid" ca "$(server_ext 'DNS:wrong-host.invalid')"
new_cert untrusted "/CN=localhost" untrusted-ca "$(server_ext 'DNS:localhost,IP:127.0.0.1')"
new_cert client "/CN=clickhouse-odbc-test-client" ca \
    "$(printf 'basicConstraints=CA:FALSE\nkeyUsage=critical,digitalSignature\nextendedKeyUsage=clientAuth')"

# The CA keys are not needed after this point.
rm ca.key untrusted-ca.key

cp ca.crt ca-dir/
openssl rehash ca-dir

chmod 755 . ca-dir
chmod 644 ./*.crt ./*.key

echo "TLS test certificates written to $out"
