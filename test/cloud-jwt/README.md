# Cloud JWT tests

`driver/test/cloud_jwt_it.cpp` logs in to the Cloud test service with a JWT through the `AccessToken` connection attribute. CI signs a short-lived token on each run with a private key from a repo secret. The service trusts the token because a JWT provider on it checks the signature against the public key in `jwks.json`.

The tests run in the Cloud test step of the Linux, macOS and Windows workflows. They are skipped when the repo secret is not set, and on pull requests from forks.

## Files

- `jwks.json`: the public key. It is safe to publish.
- `sign-jwt.sh`: signs a token with openssl. `sign-jwt.sh <key file> <seconds>` prints it. A negative number of seconds gives an expired token.
- `ci-sign.sh`: the CI step. It signs a valid token and an expired one, masks them, writes them to the step outputs, and checks that the service accepts the valid one.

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

The token claims are in `sign-jwt.sh`. The user of the token is `JWT::odbc_ci`, from `sub`. `iat` is required. Without it the login fails with code 516.

## Make the key

```bash
openssl genpkey -algorithm RSA -pkeyopt rsa_keygen_bits:2048 -out jwt_ci.key
uv run --no-project --with "pyjwt[crypto]" python -c "import json,jwt; from cryptography.hazmat.primitives.serialization import load_pem_private_key as l; k=jwt.algorithms.RSAAlgorithm.to_jwk(l(open('jwt_ci.key','rb').read(),None).public_key(),as_dict=True); k.pop('key_ops',None); k.update(kid='odbc-ci-1',alg='RS256',use='sig'); print(json.dumps({'keys':[k]},indent=2))" > jwks.json
```

Keep `jwt_ci.key` out of the repo. Add it as the repo secret `CLICKHOUSE_ODBC_TEST_JWT_PRIVATE_KEY`, the whole file with the BEGIN and END lines, and keep a backup in the password manager.

## Rotate the key

1. Make a new key with a new `kid`, such as `odbc-ci-2`, and set it in `sign-jwt.sh`.
2. Put both keys in `jwks.json` and merge it.
3. Point the JWKS URL to that commit and wait for the restart.
4. Replace the repo secret.
5. Remove the old key from `jwks.json` and point the URL to that commit.

## Troubleshooting

- A login that fails with code 516 gives no reason. The `JWTValidator` messages in `system.text_log` of the service give it. A message that the JWKS has no key with your `kid` comes from the built-in Cloud provider and can be ignored.
- A malformed token fails with code 36, not 516. Use an expired token that is correctly signed to test a rejected token.
