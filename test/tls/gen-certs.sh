#!/usr/bin/env bash
# Generates the certificates for the TLS integration tests (driver/test/tls_it.cpp) and for the
# TLS test server (test/docker-compose.tls.yml). Run it before the server starts, and restart the
# server after each run.
#
#   test/tls/gen-certs.sh [<output directory>]     (default: test/tls/certs, git-ignored)
#
# The files are new on each run, so that no key is in the repository and no certificate expires.
# The certificates are valid for one day, and the CA keys are deleted, so that no other
# certificate can be signed with them. The server keys are readable by everyone, so that the
# server in the container can read them. The script replaces only the files that it writes.
#
# The case SystemStore needs ca.crt in the system certificate store; on Windows, every case that
# verifies a certificate needs it, because the driver ignores CALocation there. Because the server
# keys are readable by everyone, add it only on a machine that only you use, and remove it after the
# tests, as the TLS steps of .github/workflows/Linux.yml and Windows.yml do.
#
#   ca.crt                         the test CA
#   server.crt, server.key         signed by the test CA, for localhost and 127.0.0.1
#   ip-only.crt, ip-only.key       signed by the test CA, for 127.0.0.1 only
#   client.crt, client.key         client certificate, signed by the test CA
#   other-ca.crt                   another CA
#   other-ca-dir/                  other-ca.crt in a hashed directory (`openssl rehash`)
#   other-server.crt, .key         signed by the other CA, for localhost and 127.0.0.1

set -euo pipefail

out=${1:-"$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)/certs"}
days=1

files=(ca.crt ca.key server.crt server.key ip-only.crt ip-only.key client.crt client.key
       other-ca.crt other-ca.key other-server.crt other-server.key)

if [[ ! -e "$out" ]]; then
    mkdir -p "$out"
    chmod 755 "$out"  # the server in the container reads the files
fi
if [[ ! -w "$out" ]]; then
    echo "$out is not writable. A server that started before this script creates it as root:" \
         "stop the server, remove the directory, and run this script again." >&2
    exit 1
fi
if [[ $(stat -c %A "$out" 2>/dev/null || stat -f %Sp "$out") != *[xt] ]]; then
    echo "Warning: other users cannot enter $out, so the server in the container cannot read the files." >&2
fi
cd "$out"
rm -f "${files[@]}"
if [[ -d other-ca-dir ]]; then
    find other-ca-dir -maxdepth 1 -type l -lname other-ca.crt -exec rm -f {} +
    rm -f other-ca-dir/other-ca.crt
fi

# Runs a command, and shows its output only when it fails (openssl writes progress to stderr).
quiet() {
    local output
    if ! output=$("$@" 2>&1); then
        echo "$output" >&2
        return 1
    fi
}

new_ca() {  # <name> <subject>
    quiet openssl req -x509 -newkey rsa:2048 -nodes -sha256 -days "$days" \
        -keyout "$1.key" -out "$1.crt" -subj "$2" \
        -addext "basicConstraints=critical,CA:TRUE" \
        -addext "keyUsage=critical,keyCertSign,cRLSign"
}

new_cert() {  # <name> <subject> <CA name> <extensions>
    quiet openssl req -newkey rsa:2048 -nodes -sha256 -keyout "$1.key" -out "$1.csr" -subj "$2"
    quiet openssl x509 -req -sha256 -days "$days" -in "$1.csr" -CA "$3.crt" -CAkey "$3.key" \
        -set_serial "0x$(openssl rand -hex 16)" -extfile <(printf '%s\n' "$4") -out "$1.crt"
    rm "$1.csr"
}

server_ext() {  # <subjectAltName>
    printf 'basicConstraints=CA:FALSE\nkeyUsage=critical,digitalSignature,keyEncipherment\nextendedKeyUsage=serverAuth\nsubjectAltName=%s' "$1"
}

new_ca ca "/CN=clickhouse-odbc test CA"
new_ca other-ca "/CN=clickhouse-odbc other test CA"

new_cert server "/CN=localhost" ca "$(server_ext 'DNS:localhost,IP:127.0.0.1')"
new_cert ip-only "/CN=127.0.0.1" ca "$(server_ext 'IP:127.0.0.1')"
new_cert other-server "/CN=localhost" other-ca "$(server_ext 'DNS:localhost,IP:127.0.0.1')"
new_cert client "/CN=clickhouse-odbc-test-client" ca \
    "$(printf 'basicConstraints=CA:FALSE\nkeyUsage=critical,digitalSignature\nextendedKeyUsage=clientAuth')"

rm ca.key other-ca.key

mkdir -p other-ca-dir
cp other-ca.crt other-ca-dir/
openssl rehash other-ca-dir

chmod 755 other-ca-dir
chmod 644 other-ca-dir/other-ca.crt ca.crt server.crt server.key ip-only.crt ip-only.key client.crt other-ca.crt \
    other-server.crt other-server.key
chmod 600 client.key  # read by the tests only

echo "TLS test certificates written to $out"
