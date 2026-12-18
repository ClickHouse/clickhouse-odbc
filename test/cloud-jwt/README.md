# Cloud JWT tests

`driver/test/cloud_jwt_it.cpp` logs in to the Cloud test service with a JWT through the `AccessToken` connection attribute. CI signs a short-lived token on each run with a private key from a repo secret. The service trusts the token because a JWT provider on it checks the signature against the public keys in `jwks.json`.

The tests run in the Cloud test steps of the Linux, macOS and Windows workflows: on Linux and macOS in the step of the ANSI driver (with connection pooling) and in the step of the Unicode driver, on Windows in the step with connection pooling. They are skipped when the repo secret is not set, and on pull requests from forks.

## Files

- `jwks.json`: the public keys. They are safe to publish.
- `sign-jwt.sh`: signs a token with openssl. `sign-jwt.sh <key file> <seconds>` prints it. A negative number of seconds gives an expired token.
- `ci-sign.sh`: the CI step. It signs a valid token and an expired one, checks their signatures, masks them and writes them to the step outputs.

## The JWT provider

On the Cloud test service, in Settings, Security, JWT providers:

| Field | Value |
| --- | --- |
| Name | `odbc-ci` |
| Issuer | `https://github.com/ClickHouse/clickhouse-odbc` |
| Audience | `clickhouse-odbc-ci` |
| JWKS URL | `https://raw.githubusercontent.com/ClickHouse/clickhouse-odbc/<sha>/test/cloud-jwt/jwks.json` |
| Roles claim | blank |

`<sha>` is a commit of this repo that has `jwks.json`. Use a commit SHA, not a branch, because whoever can change the file can log in. The SHA must be on `master` after the pull request merges, so merge it with a merge commit. After a squash merge, change the URL to the squash commit.

The name of a provider cannot be changed later, and it cannot start with `cloud`, `clickhouse`, `ch`, `internal`, `system` or `default`.

Saving the provider restarts the service, which takes a few minutes. A replica that has not restarted rejects the tokens. This query lists `odbc-ci` on each replica once they all have it:

```sql
SELECT hostName(), name FROM clusterAllReplicas(default, system.user_directories)
```

The token claims are in `sign-jwt.sh`. The user name of the token starts with `JWT::odbc_ci`, from `sub`. `iat` is required. Without it the login fails with code 516.

The key ID (`kid`) of a key is the first 16 characters of the base64url SHA-256 of its public key in DER. `sign-jwt.sh` computes it from the private key, and the command below writes the same ID into `jwk.json`.

## Make a key

Run this in a directory outside the repo:

```bash
openssl genpkey -algorithm RSA -pkeyopt rsa_keygen_bits:2048 -out jwt_ci.key
uv run --no-project --with "pyjwt[crypto]" python -c "import base64,hashlib,json,jwt; from cryptography.hazmat.primitives import serialization as s; p=s.load_pem_private_key(open('jwt_ci.key','rb').read(),None).public_key(); k=jwt.algorithms.RSAAlgorithm.to_jwk(p,as_dict=True); k.pop('key_ops',None); d=p.public_bytes(s.Encoding.DER,s.PublicFormat.SubjectPublicKeyInfo); k.update(kid=base64.urlsafe_b64encode(hashlib.sha256(d).digest()).decode().rstrip('=')[:16],alg='RS256',use='sig'); print(json.dumps(k,indent=2))" > jwk.json
```

`jwk.json` is one key. `jwks.json` is `{"keys": [ ... ]}` with one or more of them.

Add `jwt_ci.key` as the repo secret `CLICKHOUSE_ODBC_TEST_JWT_PRIVATE_KEY`, the whole file with the BEGIN and END lines, and keep a backup in the password manager.

## Rotate the key

1. Make a new key.
2. Add its entry to `jwks.json` next to the old one, and merge it with a merge commit.
3. Point the JWKS URL to that commit and wait until every replica has restarted.
4. Replace the repo secret with the new key. Runs queued after that sign with it.
5. Once a new run passes and the runs queued before the swap have finished, remove the old entry from `jwks.json`, merge it, and point the URL to that commit.

## Troubleshooting

- A login that fails with code 516 gives no reason. The `JWTValidator` messages in `system.text_log` of the service give it.
- Messages about a missing `kid` from the built-in Cloud provider can be ignored. The same message from `odbc-ci` means `jwks.json` at the URL does not have the key of the secret.
- A malformed token fails with code 36, not 516. Use an expired token that is correctly signed to test a rejected token.
