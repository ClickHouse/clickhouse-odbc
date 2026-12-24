# ODBC Driver for ClickHouse  <!-- omit in toc -->

[![Build and Test - Linux](https://github.com/ClickHouse/clickhouse-odbc/actions/workflows/Linux.yml/badge.svg)](https://github.com/ClickHouse/clickhouse-odbc/actions/workflows/Linux.yml)
[![Build and Test - macOS](https://github.com/ClickHouse/clickhouse-odbc/actions/workflows/macOS.yml/badge.svg)](https://github.com/ClickHouse/clickhouse-odbc/actions/workflows/macOS.yml)
[![Build and Test - Windows](https://github.com/ClickHouse/clickhouse-odbc/actions/workflows/Windows.yml/badge.svg)](https://github.com/ClickHouse/clickhouse-odbc/actions/workflows/Windows.yml)

## Introduction <!-- omit in toc -->

This is the official ODBC driver implementation for accessing ClickHouse as a data source.

For more information on ClickHouse go to [ClickHouse home page](https://clickhouse.com).

For more information on what ODBC is go to [ODBC Overview](https://docs.microsoft.com/en-us/sql/odbc/reference/odbc-overview).

The canonical repo for this driver is located at [https://github.com/ClickHouse/clickhouse-odbc](https://github.com/ClickHouse/clickhouse-odbc).

See [LICENSE](LICENSE) file for licensing information.

## Table of contents <!-- omit in toc -->

- [Installation](#installation)
- [Configuration](#configuration)
  - [URL query string](#url-query-string)
  - [OAuth (ClickHouse Cloud)](#oauth-clickhouse-cloud)
  - [Connection pooling](#connection-pooling)
  - [Troubleshooting: driver manager tracing and driver logging](#troubleshooting-driver-manager-tracing-and-driver-logging)
- [Building from sources](#building-from-sources)
- [Appendices](#appendices)
  - [Run-time dependencies: Windows](#run-time-dependencies-windows)
  - [Run-time dependencies: macOS](#run-time-dependencies-macos)
  - [Run-time dependencies: Red Hat/CentOS](#run-time-dependencies-red-hatcentos)
  - [Run-time dependencies: Debian/Ubuntu](#run-time-dependencies-debianubuntu)
  - [Configuration: MDAC/WDAC (Microsoft/Windows Data Access Components)](#configuration-mdacwdac-microsoftwindows-data-access-components)
  - [Configuration: UnixODBC](#configuration-unixodbc)
  - [Configuration: iODBC](#configuration-iodbc)
  - [Enabling driver manager tracing: MDAC/WDAC (Microsoft/Windows Data Access Components)](#enabling-driver-manager-tracing-mdacwdac-microsoftwindows-data-access-components)
  - [Enabling driver manager tracing: UnixODBC](#enabling-driver-manager-tracing-unixodbc)
  - [Enabling driver manager tracing: iODBC](#enabling-driver-manager-tracing-iodbc)
  - [Building from sources: Windows](#building-from-sources-windows)
  - [Building from sources: macOS](#building-from-sources-macos)
  - [Building from sources: Red Hat/CentOS](#building-from-sources-red-hatcentos)
  - [Building from sources: Debian/Ubuntu](#building-from-sources-debianubuntu)

## Installation

Pre-built binary packages of the release versions of the driver available for the most common platforms at:

- [Releases](https://github.com/ClickHouse/clickhouse-odbc/releases)

Each release has these packages:

- Windows x64, for the MDAC/WDAC driver manager: the `.msi` installer, and (since 1.5.5) `clickhouse-odbc-<version>-win64-manual-install.zip` for an installation without the installer.
- Linux x86_64, for UnixODBC: `clickhouse-odbc-linux-Clang-UnixODBC-Release.zip`.
- macOS arm64, for UnixODBC: `clickhouse-odbc-macos-AppleClang-UnixODBC-Release.zip`.

For a 32-bit application on Windows, build the driver from sources. The build does not support other 32-bit platforms.

CI tests the driver against the ClickHouse server versions in [`.github/clickhouse-versions.json`](.github/clickhouse-versions.json). For better compatibility, use ClickHouse server 24.11 or later. Older servers can have problems, for example with `Null` values and `Nullable` types, or with time zones in date and time conversions.

Note, that since ODBC drivers are not used directly by a user, but rather accessed through applications, which in their turn access the driver through ODBC driver manager, user have to install the driver for the **same architecture** (32- or 64-bit) as the application that is going to access the driver. Moreover, both the driver and the application must be compiled for (and actually use during run-time) the **same ODBC driver manager implementation** (we call them "ODBC providers" here). There are three supported ODBC providers:

- ODBC driver manager associated with **MDAC** (Microsoft Data Access Components, sometimes referenced as WDAC, Windows Data Access Components) - the standard ODBC provider of Windows
- **UnixODBC** - the most common ODBC provider in Unix-like systems. Theoretically, could be used in Cygwin or MSYS/MinGW environments in Windows too.
- **iODBC** - less common ODBC provider, mainly used in Unix-like systems, however, it is the standard ODBC provider in macOS. Theoretically, could be used in Cygwin or MSYS/MinGW environments in Windows too.

If you have [Homebrew](https://brew.sh/) installed (usually applicable to macOS only, but can also be available in Linux), just execute:

```sh
brew install clickhouse-odbc
```

If you don't see a package that matches your platforms under [Releases](https://github.com/ClickHouse/clickhouse-odbc/releases), or the version of your system is significantly different than those of the available packages, or maybe you want to try a bleeding edge version of the code that hasn't been released yet, you can always build the driver manually from sources:

- [Building from sources](#building-from-sources)

Note, that it is always a good idea to install the driver from the corresponding **native** package (if one is supported for your platform, like <!-- `.deb`, `.rpm`, -->`.msi`, etc., which you can also easily create if you are building from sources), than use the binaries that were manually copied to a destination folder.

Native packages will have all the dependency information so when you install the driver using a native package, all required run-time packages will be installed automatically. If you use manual packaging, i.e., just extract driver binaries to some folder, you also have to make sure that all the run-time dependencies are satisfied in your system manually:

- [Run-time dependencies: Windows](#run-time-dependencies-windows)
- [Run-time dependencies: macOS](#run-time-dependencies-macos)
- [Run-time dependencies: Red Hat/CentOS](#run-time-dependencies-red-hatcentos)
- [Run-time dependencies: Debian/Ubuntu](#run-time-dependencies-debianubuntu)

## Configuration

The first step usually consists of registering the driver so that the corresponding ODBC provider is able to locate it.

The next step is defining one or more DSNs, associated with the newly registered driver, and setting driver-specific parameters in the body of those DSN definitions.

All this involves modifying a dedicated registry keys in case of MDAC, or editing `odbcinst.ini` (for driver registration) and `odbc.ini` (for DSN definition) files for UnixODBC or iODBC, directly or indirectly.

This will be performed automatically using some default values if you are installing the driver using native installers.

Otherwise, if you are configuring manually, or need to modify the default configuration created by the installer, please see the exact locations of files (or registry keys) that need to be modified in the corresponding section below:

- [Configuration: MDAC/WDAC (Microsoft/Windows Data Access Components)](#configuration-mdacwdac-microsoftwindows-data-access-components)
- [Configuration: UnixODBC](#configuration-unixodbc)
- [Configuration: iODBC](#configuration-iodbc)

The list of DSN parameters recognized by the driver is as follows:

|        Parameter        |                                                      Default value                                                       | Description                                                                                                                                                                                                                                                                                                                                                                                                                  |
| :---------------------: | :----------------------------------------------------------------------------------------------------------------------: | :--------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
|          `Url`          |                                                          empty                                                           | URL that points to a running ClickHouse instance, may include username, password, port, database, etc. Also, see [URL query string](#url-query-string)                                                                                                                                                                                                                                                                       |
|         `Proto`         | deduced from `Url`, or from `Port` and `SSLMode`: `https` if `443` or `8443` or `SSLMode` is not empty, `http` otherwise; with OAuth, `https` for a host of ClickHouse Cloud, see [OAuth (ClickHouse Cloud)](#oauth-clickhouse-cloud) | Protocol, one of: `http`, `https` |
|   `Server` or `Host`    |                                        deduced from `Url`, `localhost` otherwise                                         | IP or hostname of a server with a running ClickHouse instance on it                                                                                                                                                                                                                                                                                                                                                          |
|         `Port`          |                         deduced from `Url`, or from `Proto`: `8443` if `https`, `8123` otherwise                         | Port on which the ClickHouse instance is listening                                                                                                                                                                                                                                                                                                                                                                           |
|         `Path`          |                                                         `/query`                                                         | Path portion of the URL                                                                                                                                                                                                                                                                                                                                                                                                      |
|   `UID` or `Username`   |                                                        `default`                                                         | User name                                                                                                                                                                                                                                                                                                                                                                                                                    |
|   `PWD` or `Password`   |                                                          empty                                                           | Password                                                                                                                                                                                                                                                                                                                                                                                                                     |
|      `AccessToken`      | empty | A JWT that the driver sends to the server as the bearer token (`Authorization: Bearer <JWT>`), in place of the user name and password (experimental). The driver does not read it: the application gets a new one when it expires. When both `AccessToken` and a password are set, the driver uses `AccessToken`. Cannot be used together with `OAuthAccessToken` |
|   `OAuthAccessToken`    | empty | An OAuth access token of the identity provider of ClickHouse Cloud. The driver exchanges it for a ClickHouse JWT, see [OAuth (ClickHouse Cloud)](#oauth-clickhouse-cloud) |
| `OAuthTokenExchangeUrl` | for a host of ClickHouse Cloud: the token exchange endpoint of the ClickHouse Cloud API | The endpoint that exchanges the access token for a ClickHouse JWT. Required for a host that is not a host of ClickHouse Cloud. Must be an `https` URL, or an `http` URL of a loopback address |
|       `Database`        |                                                        `default`                                                         | Database name to connect to                                                                                                                                                                                                                                                                                                                                                                                                  |
|        `Timeout`        |                                                           `30`                                                           | Connection timeout in seconds. It is also the time in seconds with no data sent or received after which a request fails. `SQL_ATTR_LOGIN_TIMEOUT` and `SQL_ATTR_CONNECTION_TIMEOUT` override these two times (`0` there disables the timeout; `Timeout=0` gives the default 30 s)                                                                                                                                            |
| `VerifyConnectionEarly` |                                                          `off`                                                           | Verify the connection and credentials during `SQLConnect` and similar calls (adds a typical overhead of one trivial remote query execution), otherwise, possible connection-related failures will be detected later, during `SQLExecute` and similar calls                                                                                                                                                                   |
|        `SSLMode`        |                                                          empty                                                           | Certificate verification method (used by TLS/SSL connections), one of: `allow`, `prefer`, `require`. With `allow` the server certificate is not verified at all (neither the trust chain nor the host name); with any other value the connection fails if the certificate is not trusted or does not match the host name. On Windows, the connection fails for a revoked server certificate, but not when the revocation status is not available |
|    `PrivateKeyFile`     |                                                          empty                                                           | Client certificate for TLS/SSL connections. On Linux and macOS: path to the private key file (PEM). On Windows: the subject common name of a certificate in the `CurrentUser\MY` (Personal) certificate store, or a store reference in the form `CurrentUser\MY\<SHA-1 thumbprint>`; PKCS#12 (`.pfx`/`.p12`) files are not supported, import them into the store instead                                                     |
|    `CertificateFile`    |                                                          empty                                                           | Path to the client certificate file (PEM), used by TLS/SSL connections on Linux and macOS, ignored on Windows (the certificate comes from the store, see `PrivateKeyFile`); if the private key and the certificate are stored in the same file, this can be empty if `PrivateKeyFile` is specified                                                                                                                           |
|      `CALocation`       |                                                          empty                                                           | Path to the file or directory containing the CA/root certificates, used by TLS/SSL connections on Linux and macOS, ignored on Windows (the system certificate store is used)                                                                                                                                                                                                                                                 |
|    `HugeIntAsString`    |                                                          `off`                                                           | Report integer column types that may underflow or overflow 64-bit signed integer (`SQL_BIGINT`) as a `String`/`SQL_VARCHAR`                                                                                                                                                                                                                                                                                                  |
|    `StringMaxLength`    |                                                        `16777215`                                                        | The maximum length that the driver reports for a `String` or `FixedString` column (`SQL_DESC_LENGTH`). The DSN setup dialog on Windows saves `1048575` when the DSN has no value                                                                                                                                                                                                                                             |
|       `DriverLog`       |                                  `on` if `CMAKE_BUILD_TYPE` is `Debug`, `off` otherwise                                  | Enable or disable the extended driver logging                                                                                                                                                                                                                                                                                                                                                                                |
|     `DriverLogFile`     |               `\temp\clickhouse-odbc-driver.log`  on Windows, `/tmp/clickhouse-odbc-driver.log` otherwise                | Path to the extended driver log file (used when `DriverLog` is `on`)                                                                                                                                                                                                                                                                                                                                                         |
|     `AutoSessionId`     |                                                          `off`                                                           | Auto generate session_id required to use some features of CH (e.g. TEMPORARY TABLE)                                                                                                                                                                                                                                                                                                                                          |
|      `ClientName`       |                                                          empty                                                           | Sets additional information about the calling application. This string will be used as a prefix for the User-Agent header.                                                                                                                                                                                                                                                                                                   |
|      `Compression`      |                                                           `on`                                                           | Enables compression for data sent from ClickHouse to the driver                                                                                                                                                                                                                                                                                                                                                              |
| `SqlCompatibilitySettings` |                                                          `off`                                                           | Enables query settings such as `cast_keep_nullable` and `prefer_column_name_to_alias` that make ClickHouse behave more like a traditional relational database.                          |

### URL query string

Some of configuration parameters can be passed to the server as a part of the query string of the URL.

The list of parameters in the query string of the URL that are also recognized by the driver is as follows:

|    Parameter     | Default value | Description                                                                                                                                                            |
| :--------------: | :-----------: | :--------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
|    `database`    |   `default`   | Database name to connect to                                                                                                                                            |
| `default_format` | `ODBCDriver2` | Default wire format of the resulting data that the server will send to the driver. Formats supported by the driver are: `ODBCDriver2` and `RowBinaryWithNamesAndTypes` (experimental) |
|   `session_id`   |     empty     | Server session ID. When it is not empty, the driver does not add the session ID of `AutoSessionId` |
| `enable_http_compression` | set by `Compression` | When it is not empty, the driver does not add `enable_http_compression=1` for `Compression` |
| `cast_keep_nullable` | set by `SqlCompatibilitySettings` | When it is not empty, the driver does not add `cast_keep_nullable=1` for `SqlCompatibilitySettings` |
| `prefer_column_name_to_alias` | set by `SqlCompatibilitySettings` | When it is not empty, the driver does not add `prefer_column_name_to_alias=1` for `SqlCompatibilitySettings` |

Note, that currently there is a difference in timezone handling between `ODBCDriver2` and `RowBinaryWithNamesAndTypes` formats: in `ODBCDriver2` date and time values are presented to the ODBC application in server's timezone, wherease in `RowBinaryWithNamesAndTypes` they are converted to local timezone. This behavior will be changed/parametrized in future. If server and ODBC application timezones are the same, date and time values handling will effectively be identical between these two formats.

### OAuth (ClickHouse Cloud)

With `OAuthAccessToken`, the driver authenticates to ClickHouse Cloud with a ClickHouse JWT, instead of `UID` and `PWD`:

1. The application gets an OAuth access token from the identity provider of ClickHouse Cloud.
2. The driver exchanges the access token for a ClickHouse JWT at the token exchange endpoint of ClickHouse Cloud. It sends the JWT to the server as the bearer token (`Authorization: Bearer <JWT>`).
3. The driver does not know when the access token expires. When the token exchange endpoint rejects it, for example because it has expired, the statement fails with SQLSTATE 28000, and the application connects again with a new access token.

For a host of ClickHouse Cloud (`*.clickhouse.cloud`), the driver knows the token exchange endpoint. For another host, set `OAuthTokenExchangeUrl`. `AccessToken` cannot be used together with OAuth.

HTTPS:

- With OAuth, `Proto` is `https` by default for a host of ClickHouse Cloud, if `Proto`, the scheme of `Url` and `Port` are not set.
- The connection fails if it uses `http`, except to a loopback address (`localhost`, `127.0.0.0/8`, `::1`). The same rule applies to `OAuthTokenExchangeUrl`.
- The driver does not follow a redirect to another scheme, host or port.

Renewal of the JWT:

A ClickHouse JWT is valid for about 5 minutes. The driver gets a new one before it expires, and when the server rejects it, so the application does not need to renew it.

If the server rejects the JWT of a query that starts with `SELECT`, `SHOW`, `DESCRIBE`, `DESC` or `EXISTS`, the query is automatically re-sent once with a new JWT. This is not done if the query has `INTO OUTFILE` or a second statement, or if the URL has a `query` parameter. Other statements, e.g. `INSERT` or a query that starts with `WITH`, are not re-sent: the statement fails with SQLSTATE 28000, because the driver cannot know if a write ran, so the application decides if it executes the statement again. If the server rejects the new JWT too, the statement also fails with SQLSTATE 28000.

> [!WARNING]
> A read-only query can still have side effects, for example a table function or a dictionary that sends a request to another system. If a proxy between the driver and the server removes the `X-ClickHouse-Query-Id` header from error responses, such a query can run twice when the driver re-sends it.

### Connection pooling

Each ODBC connection keeps its HTTP connection to the server open between queries. This is HTTP keep-alive, and for HTTPS the TLS session also stays open. `SQLDisconnect` closes the HTTP connection. Thus an application that connects for each query opens a new HTTP connection each time, and for HTTPS it also makes a new TLS handshake each time.

To reuse connections, turn on the connection pooling of the driver manager. The pool is in the process of the application. Thus pooling does not help a program that starts a new process for each query. The driver does not support driver-aware pooling (`SQL_CP_DRIVER_AWARE`, see [#745](https://github.com/ClickHouse/clickhouse-odbc/issues/745)).

UnixODBC:

- In `odbcinst.ini`, set `Pooling = Yes` in the `[ODBC]` section.
- In the section of the driver, set `CPTimeout`. It is the number of seconds that an unused connection stays in the pool. Without `CPTimeout`, UnixODBC does not pool the connections of the driver.
- The application must keep its environment handle between the connects. When the application frees its environment handle, UnixODBC closes the pooled connections of that environment.

From UnixODBC 2.3.12, the application can also turn pooling on with `SQL_ATTR_CONNECTION_POOLING`, as on Windows. Then `Pooling = Yes` is not necessary.

```ini
[ODBC]
Pooling = Yes

[ClickHouse ODBC Driver (Unicode)]
Driver    = /usr/local/lib64/libclickhouseodbcw.so
CPTimeout = 60
```

Windows (the MDAC/WDAC driver manager):

- The application turns pooling on before it allocates its environment handle. It calls `SQLSetEnvAttr` with a null environment handle, and sets `SQL_ATTR_CONNECTION_POOLING` to `SQL_CP_ONE_PER_DRIVER` or `SQL_CP_ONE_PER_HENV`.
- The `CPTimeout` value of the driver is the time that an unused connection stays in the pool. To set it, open the **Connection Pooling** tab of the ODBC Data Source Administrator, and double-click the driver.

See [Driver Manager Connection Pooling](https://learn.microsoft.com/en-us/sql/odbc/reference/develop-app/driver-manager-connection-pooling).

Pooling with iODBC is not tested.

In the list below, a user of a pooled connection is one connect of the application, from `SQLConnect` or `SQLDriverConnect` to `SQLDisconnect`. The next user gets the connection as the previous user left it, with these exceptions and limits:

- Before the driver manager puts a connection into the pool, it can tell the driver to reset the connection (`SQL_ATTR_RESET_CONNECTION`). Then the driver sets the current catalog (`SQL_ATTR_CURRENT_CATALOG`), `SQL_ATTR_METADATA_ID`, `SQL_ATTR_LOGIN_TIMEOUT` and `SQL_ATTR_CONNECTION_TIMEOUT` back to their values at the connect. Driver versions 1.7.0-beta.1 and older do not do this reset ([#748](https://github.com/ClickHouse/clickhouse-odbc/issues/748)).
- UnixODBC sends this reset only when both of these are true:
  - The application set `SQL_ATTR_ODBC_VERSION` to `SQL_OV_ODBC3_80`.
  - The driver is the ANSI driver, or UnixODBC is version 2.3.13 or later. Before 2.3.13, UnixODBC sends the reset only through `SQLSetConnectAttr`, and the Unicode driver has only `SQLSetConnectAttrW`.

  With no reset, the next user gets the catalog, the `SQL_ATTR_METADATA_ID` value and the timeouts of the previous user. Thus an application that changes them must set them again after each connect.
- UnixODBC selects a pooled connection only by the connection arguments. These are the data source, the user name and the password, or the connection string. The attributes that the application sets before the connect do not apply to a pooled connection. The ODBC version of its environment does not apply either. The pooled connection keeps the attributes and the ODBC version of the connect that opened it.
- With `AutoSessionId`, a pooled connection keeps its server session. Thus the next user gets the temporary tables and the `SET` settings of the previous user ([#751](https://github.com/ClickHouse/clickhouse-odbc/issues/751)).
- Sometimes a reused HTTP connection closes after the server ran a statement, but before the response arrives. Then libcurl sends the statement again, and the server runs it two times ([#655](https://github.com/ClickHouse/clickhouse-odbc/issues/655)). Pooling reuses HTTP connections more often, so this can happen more often with pooling.

### Troubleshooting: driver manager tracing and driver logging

To debug issues with the driver, first things that need to be done are:

- enabling driver manager tracing:
  - [Enabling driver manager tracing: MDAC/WDAC (Microsoft/Windows Data Access Components)](#enabling-driver-manager-tracing-mdacwdac-microsoftwindows-data-access-components)
  - [Enabling driver manager tracing: UnixODBC](#enabling-driver-manager-tracing-unixodbc)
  - [Enabling driver manager tracing: iODBC](#enabling-driver-manager-tracing-iodbc)
- enabling driver logging, see `DriverLog` and `DriverLogFile` DSN parameters above
- making sure that the application is allowed to create and write these driver log and driver manager trace files

## Building from sources

The general requirements for building the driver from sources are as follows:

- CMake 3.21 and later on Windows (C++23 and the Visual Studio 2022 generator), CMake 3.25 and later on macOS and Linux (required by the bundled OpenSSL)
- On x86_64 Linux, an assembler that supports the AVX-IFMA instructions used by the bundled OpenSSL:
  Clang 16 and later, or GNU binutils 2.40 and later. With an older binutils (e.g. Ubuntu 22.04, RHEL 9),
  GCC can still be used for C and C++ if a recent Clang is used as the assembler: `-DCMAKE_ASM_COMPILER=clang-18`.
  The configuration step checks this and stops with an explanation if the assembler is too old.
- A compiler toolchain with C++23 and C11 support. CI builds the driver with:
  - Clang 18 and GCC 12 on Linux
  - Apple Clang (Xcode) on macOS
  - Microsoft Visual Studio 2022 on Windows
- On macOS, the driver is built for macOS 13.4 and later by default. To build for a newer macOS, set `CMAKE_OSX_DEPLOYMENT_TARGET`, or the `MACOSX_DEPLOYMENT_TARGET` environment variable. A target before macOS 13.3 does not build, and 13.3 builds only with some SDKs: the C++ library of the macOS SDK has the floating-point `std::to_chars` from macOS 13.3 or 13.4, depending on the SDK.

Additional requirements exist for each platform, which also depend on whether packaging and/or testing is performed.

Clone the repo without `--recursive`, and initialize the submodules with `git submodule update --init`, as in the steps below. A recursive clone also clones the test submodules of the bundled OpenSSL, which the build does not use.

A clone made before the bundled OpenSSL came from upstream still fetches `contrib/openssl` from the ClickHouse fork. Run `git submodule sync contrib/openssl` once in it, before `git submodule update --init`.

See the exact steps for each platform in the corresponding section below:

- [Building from sources: Windows](#building-from-sources-windows)
- [Building from sources: macOS](#building-from-sources-macos)
- [Building from sources: Red Hat/CentOS](#building-from-sources-red-hatcentos)
- [Building from sources: Debian/Ubuntu](#building-from-sources-debianubuntu)

The list of configuration options recognized during the CMake generation step is as follows:

|                 Option                 |                        Default value                         | Description                                                                              |
| :------------------------------------: | :----------------------------------------------------------: | :--------------------------------------------------------------------------------------- |
|           `CMAKE_BUILD_TYPE`           |                       `RelWithDebInfo`                       | Build type, one of: `Debug`, `Release`, `RelWithDebInfo`                                 |
|    `CH_ODBC_ALLOW_UNSAFE_DISPATCH`     |                             `ON`                             | Allow unchecked handle dispatching (may slightly increase performance in some scenarios) |
|        `CH_ODBC_ENABLE_INSTALL`        |                             `ON`                             | Enable install targets (required for packaging)                                          |
|        `CH_ODBC_ENABLE_TESTING`        |              inherits value of `BUILD_TESTING`               | Enable test targets                                                                      |
|       `CH_ODBC_DEFAULT_DSN_ANSI`       |                   `ClickHouse DSN (ANSI)`                    | Default ANSI DSN name                                                                    |
|     `CH_ODBC_DEFAULT_DSN_UNICODE`      |                  `ClickHouse DSN (Unicode)`                  | Default Unicode DSN name                                                                 |
|            `TEST_DSN_LIST`             | `${CH_ODBC_DEFAULT_DSN_ANSI};${CH_ODBC_DEFAULT_DSN_UNICODE}` | `;`-separated list of DSNs, each test will be executed with each of these DSNs           |
|            `BUILD_TESTING`             |                            `OFF`                             | Build the test targets                                                                   |
|           `CH_ODBC_TEST_TLS`           |                            `OFF`                             | Enable the TLS integration tests (they need the TLS test server of `test/docker-compose.tls.yml`); needs `CH_ODBC_ENABLE_TESTING` |
|     `CH_ODBC_ENABLE_CODE_COVERAGE`     |                            `OFF`                             | Build the driver with Clang code coverage instrumentation (`-fprofile-instr-generate -fcoverage-mapping`) |
|               `SANITIZE`               |                            empty                             | Build with a sanitizer, one of: `address`, `thread`, `undefined`                         |
|     `CMAKE_OSX_DEPLOYMENT_TARGET`      |                            `13.4`                            | The oldest macOS version that the driver runs on (macOS only)                            |

Configuration options above can be specified in the first `cmake` command (generation step) in a form of `-Dopt=val`.

## Appendices

### Run-time dependencies: Windows

All modern Windows systems come with preinstalled MDAC driver manager.

The driver links the C/C++ runtime statically, so no Visual C++ Redistributable needs to be installed.

### Run-time dependencies: macOS

#### iODBC <!-- omit in toc -->

Execute the following in the terminal (assuming you have [Homebrew](https://brew.sh/) installed):

```sh
brew update
brew install libiodbc
```

#### UnixODBC <!-- omit in toc -->

Execute the following in the terminal (assuming you have [Homebrew](https://brew.sh/) installed):

```sh
brew update
brew install unixodbc
```

### Run-time dependencies: Red Hat/CentOS

#### UnixODBC <!-- omit in toc -->

Execute the following in the terminal:

```sh
sudo yum install unixODBC
```

#### iODBC <!-- omit in toc -->

Execute the following in the terminal:

```sh
sudo yum install libiodbc
```

### Run-time dependencies: Debian/Ubuntu

#### UnixODBC <!-- omit in toc -->

Execute the following in the terminal:

```sh
sudo apt install unixodbc
```

#### iODBC <!-- omit in toc -->

Execute the following in the terminal:

```sh
sudo apt install libiodbc2
```

### Configuration: MDAC/WDAC (Microsoft/Windows Data Access Components)

To configure already installed drivers and DSNs, or create new DSNs, use Microsoft ODBC Data Source Administrator tool:

- for 32-bit applications (and drivers) execute `%systemdrive%\Windows\SysWoW64\Odbcad32.exe`
- for 64-bit applications (and drivers) execute `%systemdrive%\Windows\System32\Odbcad32.exe`

For full description of ODBC configuration mechanism in Windows, as well as for the case when you want to learn how to manually register a driver and have a full control on configuration in general, see:

- [Installing and Configuring the ODBC Software](https://docs.microsoft.com/en-us/sql/odbc/reference/install/installing-and-configuring-the-odbc-software)

Note, that the keys are subject to "Registry Redirection" mechanism, with [caveats](https://support.microsoft.com/en-ae/help/942976/odbc-administrator-tool-displays-both-the-32-bit-and-the-64-bit-user-d).

You can find sample configuration for this driver here (just map the keys to corresponding sections in registry):

- [odbcinst.ini.sample](packaging/odbcinst.ini.sample)
- [odbc.ini.sample](packaging/odbc.ini.sample)

### Configuration: UnixODBC

In short, usually you will end up editing `/etc/odbcinst.ini` and `/etc/odbc.ini` for system-wide driver and DSN entries, and `~/.odbcinst.ini` and `~/.odbc.ini` for user-wide driver and DSN entries.

There can be exceptions to this, as these paths are configurable during the compilation of UnixODBC itself, or during the run-time via `ODBCINI`, `ODBCINSTINI`, and `ODBCSYSINI`.

For more info, see:

- [unixODBC without the GUI](http://www.unixodbc.org/odbcinst.html)
- [odbcinst - An unixODBC tool for manipulating configuration files](http://manpages.ubuntu.com/manpages/cosmic/man1/odbcinst.1.html)
- [unixODBC - An ODBC implementation for Unix](http://manpages.ubuntu.com/manpages/cosmic/man7/unixODBC.7.html) - for description of recognized run-time environment variables

You can find sample configuration for this driver here:

- [odbcinst.ini.sample](packaging/odbcinst.ini.sample)
- [odbc.ini.sample](packaging/odbc.ini.sample)

These samples can be added to the corresponding configuration files using the `odbcinst` tool (assuming the package is installed under `/usr/local`):

```sh
odbcinst -i -d -f /usr/local/share/doc/clickhouse-odbc/config/odbcinst.ini.sample
odbcinst -i -s -l -f /usr/local/share/doc/clickhouse-odbc/config/odbc.ini.sample
```

### Configuration: iODBC

In short, usually you will end up editing `/etc/odbcinst.ini` and `/etc/odbc.ini` for system-wide driver and DSN entries, and `~/.odbcinst.ini` and `~/.odbc.ini` for user-wide driver and DSN entries.

In macOS, if those INI files exist, they usually are symbolic or hard links to `/Library/ODBC/odbcinst.ini` and `/Library/ODBC/odbc.ini` for system-wide, and `~/Library/ODBC/odbcinst.ini` and `~/Library/ODBC/odbc.ini` for user-wide configs respectively.

There can be exceptions to this, as these paths are configurable during the compilation of iODBC itself, or during the run-time via `ODBCINI` and `ODBCINSTINI`. Note, that `ODBCINSTINI` in iODBC contains the full path to the file, while for UnixODBC it is a file name, and the file itself is expected to be under `ODBCSYSINI` dir.

For more info, see:

- [What's an odbc.ini and what do I put in it?](http://www.iodbc.org/dataspace/doc/iodbc/wiki/iodbcWiki/FAQ#What%27s%20an%20odbc.ini%20and%20what%20do%20I%20put%20in%20it%3F)
- [What's a libiodbc and what goes in my Driver= lines in odbc.ini?](http://www.iodbc.org/dataspace/doc/iodbc/wiki/iodbcWiki/FAQ#What%27s%20a%20libiodbc%20and%20what%20goes%20in%20my%20Driver%3D%20lines%20in%20odbc.ini%3F)

You can find sample configuration for this driver here:

- [odbcinst.ini.sample](packaging/odbcinst.ini.sample)
- [odbc.ini.sample](packaging/odbc.ini.sample)

### Enabling driver manager tracing: MDAC/WDAC (Microsoft/Windows Data Access Components)

Comprehensive explanations (possibly, with some irrelevant vendor-specific details though) on how to enable ODBC driver manager tracing could be found at the following links:

- [5.8.1 Enabling ODBC Tracing on Windows](https://dev.mysql.com/doc/connector-odbc/en/connector-odbc-configuration-trace-windows.html)
- [ODBC Troubleshooting: How to Enable Driver-manager Tracing](https://www.simba.com/blog/odbc-troubleshooting-tracing/)
- [Enabling Tracing](https://docs.microsoft.com/en-us/sql/odbc/reference/develop-app/enabling-tracing)

### Enabling driver manager tracing: UnixODBC

Comprehensive explanations (possibly, with some irrelevant vendor-specific details though) on how to enable ODBC driver manager tracing could be found at the following links:

- [ODBC Troubleshooting: How to Enable Driver-manager Tracing](https://www.simba.com/blog/odbc-troubleshooting-tracing/)
- [How do I turn unixODBC tracing on or off?](https://www.easysoft.com/support/kb/kb00945.html)

### Enabling driver manager tracing: iODBC

Comprehensive explanations (possibly, with some irrelevant vendor-specific details though) on how to enable ODBC driver manager tracing could be found at the following links:

- [ODBC Troubleshooting: How to Enable Driver-manager Tracing](https://www.simba.com/blog/odbc-troubleshooting-tracing/)
- [Tracing Application Behavior](http://www.iodbc.org/dataspace/doc/iodbc/wiki/iodbcWiki/FAQ#Tracing%20Application%20Behavior)

### Building from sources: Windows

#### Build-time dependencies <!-- omit in toc -->

CMake bundled with the recent versions of Visual Studio can be used.

An SDK required for building the ODBC driver is included in Windows SDK, which in its turn is also bundled with Visual Studio.

You will need to install WiX toolset to be able to generate `.msi` packages. You can download and install it from [WiX toolset home page](https://wixtoolset.org/).

#### Build steps <!-- omit in toc -->

All of the following commands have to be issued in Visual Studio Command Prompt:

- use `x86 Native Tools Command Prompt for VS 2022` or equivalent for 32-bit builds
- use `x64 Native Tools Command Prompt for VS 2022` or equivalent for 64-bit builds

Clone the repo with submodules:

```sh
git clone git@github.com:ClickHouse/clickhouse-odbc.git
git -C clickhouse-odbc submodule update --init
```

Enter the cloned source tree, create a temporary build folder, and generate the solution and project files in it:

```sh
cd clickhouse-odbc
mkdir build
cd build

# Configuration options for the project can be specified in the next command in a form of '-Dopt=val'

# Use the following command for 32-bit build only.
cmake -A Win32 -DCMAKE_BUILD_TYPE=RelWithDebInfo ..

# Use the following command for 64-bit build only.
cmake -A x64 -DCMAKE_BUILD_TYPE=RelWithDebInfo ..
```

Build the generated solution in-place:

```sh
cmake --build . --config RelWithDebInfo
cmake --build . --config RelWithDebInfo --target package
```

...and, optionally, run tests (note, that the tests are built only when the generation step has `-DBUILD_TESTING=ON`, and that for non-unit tests, preconfigured driver and DSN entries must exist, that point to the binaries generated in this build folder):

```sh
ctest -C RelWithDebInfo --output-on-failure
```

...or open the IDE and build the `ALL_BUILD`, `PACKAGE`, and `RUN_TESTS` projects manually from there:

```sh
cmake --open .
```

### Building from sources: macOS

#### Build-time dependencies <!-- omit in toc -->

You will need a recent Xcode with C++23 support and its Command Line Tools installed, as well as up-to-date Homebrew available in the system. The driver that you build runs on macOS 13.4 and later (see `CMAKE_OSX_DEPLOYMENT_TARGET` above).

Install [Homebrew](https://brew.sh/) using the following command, and follow the printed instructions on any additional steps required to complete the installation:

```sh
/bin/bash -c "$(curl -fsSL https://raw.githubusercontent.com/Homebrew/install/HEAD/install.sh)"
```

Then, install the latest [Xcode](https://apps.apple.com/am/app/xcode/id497799835?mt=12) from App Store. Open it at least once to accept the end-user license agreement and automatically install the required components.

Then, make sure that the latest Command Line Tools are installed and selected in the system:

```sh
sudo rm -rf /Library/Developer/CommandLineTools
sudo xcode-select --install
```

Reboot.

#### Build-time dependencies: iODBC <!-- omit in toc -->

Execute the following in the terminal:

```sh
brew update
brew install git cmake make libiodbc
```

#### Build-time dependencies: UnixODBC <!-- omit in toc -->

Execute the following in the terminal:

```sh
brew update
brew install git cmake make unixodbc
```

#### Build steps <!-- omit in toc -->

Clone the repo with submodules:

```sh
git clone git@github.com:ClickHouse/clickhouse-odbc.git
git -C clickhouse-odbc submodule update --init
```

Enter the cloned source tree, create a temporary build folder, and generate a Makefile for the project in it:

```sh
cd clickhouse-odbc
mkdir build
cd build

# Configuration options for the project can be specified in the next command in a form of '-Dopt=val'.

# You may also add '-G Xcode' to the next command, in order to use Xcode as a build system or IDE, and generate the solution and project files instead of Makefile.
cmake -DCMAKE_BUILD_TYPE=RelWithDebInfo ..
```

Build the generated solution in-place:

```sh
cmake --build . --config RelWithDebInfo
cmake --build . --config RelWithDebInfo --target package
```

...and, optionally, run tests (note, that the tests are built only when the generation step has `-DBUILD_TESTING=ON`, and that for non-unit tests, preconfigured driver and DSN entries must exist, that point to the binaries generated in this build folder):

```sh
ctest -C RelWithDebInfo --output-on-failure
```

...or, if you configured the project with '-G Xcode' initially, open the IDE and build the `ALL_BUILD`, `PACKAGE`, and `RUN_TESTS` targets manually from there:

```sh
cmake --open .
```

### Building from sources: Red Hat/CentOS

#### Build-time dependencies: UnixODBC <!-- omit in toc -->

Execute the following in the terminal:

```sh
sudo yum install epel-release
sudo yum groupinstall "Development Tools"
sudo yum install centos-release-scl
sudo yum install devtoolset-11
sudo yum install git cmake3 rpm-build libstdc++-static unixODBC-devel
```

#### Build-time dependencies: iODBC <!-- omit in toc -->

Execute the following in the terminal:

```sh
sudo yum install epel-release
sudo yum groupinstall "Development Tools"
sudo yum install centos-release-scl
sudo yum install devtoolset-11
sudo yum install git cmake3 rpm-build libstdc++-static libiodbc-devel
```

#### Build steps <!-- omit in toc -->

All of the following commands have to be issued right after this one command issued in the same terminal session:

```sh
scl enable devtoolset-11 -- bash
```

Clone the repo with submodules:

```sh
git clone git@github.com:ClickHouse/clickhouse-odbc.git
(cd clickhouse-odbc && git submodule update --init)
```

Enter the cloned source tree, create a temporary build folder, and generate a Makefile for the project in it:

```sh
cd clickhouse-odbc
mkdir build
cd build

# Configuration options for the project can be specified in the next command in a form of '-Dopt=val'

cmake3 -DCMAKE_BUILD_TYPE=RelWithDebInfo ..
```

Build the generated solution in-place:

```sh
cmake3 --build . --config RelWithDebInfo
cmake3 --build . --config RelWithDebInfo --target package
```

...and, optionally, run tests (note, that the tests are built only when the generation step has `-DBUILD_TESTING=ON`, and that for non-unit tests, preconfigured driver and DSN entries must exist, that point to the binaries generated in this build folder):

```sh
ctest3 -C RelWithDebInfo --output-on-failure
```

### Building from sources: Debian/Ubuntu

#### Build-time dependencies: UnixODBC <!-- omit in toc -->

Execute the following in the terminal:

```sh
sudo apt install build-essential git cmake unixodbc-dev
```

#### Build-time dependencies: iODBC <!-- omit in toc -->

Execute the following in the terminal:

```sh
sudo apt install build-essential git cmake libiodbc2-dev
```

#### Build steps <!-- omit in toc -->

Assuming, that the system `cc` and `c++` are pointing to the compilers that satisfy the minimum requirements from [Building from sources](#building-from-sources).

If the version of `cmake` is not recent enough, you can install a newer version by folowing instructions from one of these pages:

- [Kitware APT Repository](https://apt.kitware.com/)
- [Installing CMake](https://cmake.org/install/)

On Ubuntu 22.04 and older, the system assembler and Clang are too old for the bundled OpenSSL (see [Building from sources](#building-from-sources)). Install a recent Clang from [apt.llvm.org](https://apt.llvm.org/) and either use it as the compiler, or pass `-DCMAKE_ASM_COMPILER=clang-18` to the configuration step to keep GCC for C and C++.

Clone the repo with submodules:

```sh
git clone git@github.com:ClickHouse/clickhouse-odbc.git
git -C clickhouse-odbc submodule update --init
```

Enter the cloned source tree, create a temporary build folder, and generate a Makefile for the project in it:

```sh
cd clickhouse-odbc
mkdir build
cd build

# Configuration options for the project can be specified in the next command in a form of '-Dopt=val'

cmake -DCMAKE_BUILD_TYPE=RelWithDebInfo ..
```

Build the generated solution in-place:

```sh
cmake --build . --config RelWithDebInfo
cmake --build . --config RelWithDebInfo --target package
```

...and, optionally, run tests (note, that the tests are built only when the generation step has `-DBUILD_TESTING=ON`, and that for non-unit tests, preconfigured driver and DSN entries must exist, that point to the binaries generated in this build folder):

```sh
ctest -C RelWithDebInfo --output-on-failure
```
