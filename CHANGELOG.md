# Changelog

The release notes of the ClickHouse ODBC driver, newest first. Each section is the
text of the [GitHub Release](https://github.com/ClickHouse/clickhouse-odbc/releases)
of that version. Only the heading levels are changed.

## [v1.7.0](https://github.com/ClickHouse/clickhouse-odbc/releases/tag/v1.7.0) - 2026-12-15

This release removes the ICU dependency: all platforms now use the same small UTF-8/UTF-16 converter, and the driver libraries on Linux and macOS are about 31 MB smaller. It finds parameter markers with the lexer of the ClickHouse server, resets a pooled connection when the Driver Manager asks for it, and fixes the text of `Float32` and `Float64` values and parameters. It updates the bundled curl to 8.23.0 and OpenSSL to 3.5.10. Versions no longer have the date as a fourth part.

> [!IMPORTANT]
> - The version has no date anymore. `SQLGetInfo(SQL_DRIVER_VER)` and the User-Agent change from `1.6.0.20261116` to `1.7.0`, the Windows file version changes from `1.6.0.10492` to `1.7.0.0`, and the tags change from `vX.Y.Z.YYYYMMDD` to `vX.Y.Z` (`vX.Y.Z-beta.N` for a beta).
> - On Linux and macOS, the driver no longer removes a leading U+FEFF (byte order mark) from text values, parameters, column names and query text. The Windows driver already kept it.
> - Bound `SQL_C_DOUBLE` and `SQL_C_FLOAT` parameters are now sent with all their digits, for example `1e-07` instead of `0.000000`.
> - A `?` or an `@name` in a comment, a back-quoted name or a heredoc is no longer a parameter marker. The driver sends it to the server unchanged, and `SQLNumParams` does not count it.
> - With Driver Manager connection pooling, the next user of a pooled connection gets the database that the connection started with, not the database that the previous user set.

### Fixed bugs:

- Send bound `SQL_C_DOUBLE` and `SQL_C_FLOAT` parameters with the shortest text that gives the same value. Before, they were sent with 6 decimal places, so `1e-7` was stored as `0`. Reading a `Float32` or `Float64` value as text with `RowBinaryWithNamesAndTypes` is fixed in the same way https://github.com/ClickHouse/clickhouse-odbc/issues/632
- Keep all digits when a `Float32` or `Float64` value is read as `SQL_C_NUMERIC` with a scale above 6. Before, `1e-7` at scale 9 gave `0`, now it gives `0.000000100`. The fractional digits are now truncated, not rounded to 6 decimals first: `0.9999999` at scale 0 was `1`, now it is `0`, as with `ODBCDriver2` https://github.com/ClickHouse/clickhouse-odbc/issues/632
- Return U+FFFD for text that is not valid UTF-8 or UTF-16 on Windows, as on the other platforms. Before, `SQLGetData` as `SQL_C_WCHAR` failed with "bad conversion" https://github.com/ClickHouse/clickhouse-odbc/issues/461
- Keep a leading U+FEFF in text values and parameters on Linux and macOS. Before, the driver removed it with no error https://github.com/ClickHouse/clickhouse-odbc/issues/656
- Do not take a `?` or an `@name` in a back-quoted name, a heredoc, a comment, or a string that holds the other quote character (for example `'a"b ?'`) as a parameter marker. The driver now finds the markers with a copy of the lexer of the ClickHouse server, so it reads the query as the server does https://github.com/ClickHouse/clickhouse-odbc/issues/654
- Send `@@name` variables, for example `SELECT @@version`, to the server. Before, the driver failed with `42000` before it sent the query https://github.com/ClickHouse/clickhouse-odbc/issues/790
- Reset the database and `SQL_ATTR_METADATA_ID` to the values that the connection started with on `SQL_ATTR_RESET_CONNECTION`. Before, the driver returned `SQL_ERROR`, and the next user of a pooled connection ran its queries in the database of the previous user https://github.com/ClickHouse/clickhouse-odbc/issues/748
- Mask the password of a `Url` value in the driver log. Before, the log showed it when `Url` was set in both the DSN and the connection string https://github.com/ClickHouse/clickhouse-odbc/pull/789

### Other changes:

- Remove the ICU dependency. All platforms now use the same UTF-8/UTF-16 converter. The driver libraries on Linux and macOS are about 31 MB smaller https://github.com/ClickHouse/clickhouse-odbc/issues/661
- Update the bundled curl from 8.19.0 to 8.23.0 https://github.com/ClickHouse/clickhouse-odbc/pull/663
- Update the bundled OpenSSL from 3.5.8 to 3.5.10, from upstream OpenSSL instead of the ClickHouse fork https://github.com/ClickHouse/clickhouse-odbc/issues/664
- Remove the date from the version: `1.7.0` instead of `1.7.0.YYYYMMDD` https://github.com/ClickHouse/clickhouse-odbc/pull/776
- Fail the Windows signing job when the MSI is not signed https://github.com/ClickHouse/clickhouse-odbc/pull/640
- Add Linux installation steps to the documentation https://github.com/ClickHouse/clickhouse-odbc/pull/617 (thanks @singhpratech)
- Document connection pooling with the Driver Manager in the README https://github.com/ClickHouse/clickhouse-odbc/issues/809
- Document the post-quantum TLS key exchange on each platform, and the groups to keep in an OpenSSL `Groups` setting https://github.com/ClickHouse/clickhouse-odbc/issues/804

**Full Changelog**: https://github.com/ClickHouse/clickhouse-odbc/compare/v1.6.0.20261116...v1.7.0

## [v1.6.0.20261116](https://github.com/ClickHouse/clickhouse-odbc/releases/tag/v1.6.0.20261116) - 2026-11-16

This release replaces the Poco HTTP client with libcurl, adds JWT authentication through a new `AccessToken` parameter, and fixes several bugs in parameter binding, column metadata and TLS handling. It also updates the bundled OpenSSL to 3.5.8. Linux, macOS and Windows manual-install assets are now attached to releases automatically.

### New features:

- Add the `AccessToken` connection parameter for JWT authentication (experimental). When it is set, the driver sends the token as `Authorization: Bearer` instead of the user name and password https://github.com/ClickHouse/clickhouse-odbc/issues/592

### Fixed bugs:

- Fix `SQLConnect` when the user name, password or DSN name contains `}`. Connection strings now also accept `}}` as an escaped `}` inside a braced value https://github.com/ClickHouse/clickhouse-odbc/issues/497 (thanks @RaphaelFakhri)
- Send NULL for a parameter when the indicator is `SQL_NULL_DATA` and a value buffer is bound. Before, the driver sent an empty string https://github.com/ClickHouse/clickhouse-odbc/issues/582 (thanks @singhpratech)
- Execute every parameter set of a parameter array during `SQLExecute` for statements that return no result set, such as `INSERT`. Before, only the first set was inserted. `SQL_ATTR_PARAMS_PROCESSED_PTR` now reports the correct count https://github.com/ClickHouse/clickhouse-odbc/issues/582 (thanks @singhpratech)
- Make `SQLRowCount` return `-1` when the number of affected rows is unknown https://github.com/ClickHouse/clickhouse-odbc/issues/335
- Report precision, scale and radix in `SQLColAttribute` and decimal digits in `SQLDescribeCol`. Before, they were always 0 https://github.com/ClickHouse/clickhouse-odbc/pull/583
- Reuse keep-alive connections. Before, every query opened a new connection and, over HTTPS, made a new TLS handshake https://github.com/ClickHouse/clickhouse-odbc/pull/587
- Fix TLS settings being shared by all connections in a process. After one connection with `SSLMode=allow`, later connections with `SSLMode=require` accepted any certificate https://github.com/ClickHouse/clickhouse-odbc/pull/598
- Fix corrupted results when two statements read from the same connection https://github.com/ClickHouse/clickhouse-odbc/pull/598
- Fix a crash of the application when `PrivateKeyFile` is an encrypted key https://github.com/ClickHouse/clickhouse-odbc/pull/598
- Fix the ClickHouse error message being lost when the connection is reset right after it https://github.com/ClickHouse/clickhouse-odbc/pull/598
- Fix compressed (zstd) responses with a `Content-Length` header not being decompressed https://github.com/ClickHouse/clickhouse-odbc/pull/598
- Fix client certificates selected by CN not being found on Windows when the CN is stored as a UTF8String https://github.com/ClickHouse/clickhouse-odbc/pull/598
- Do not send the user info from `Url` in the request URL or write it to the log https://github.com/ClickHouse/clickhouse-odbc/pull/598

### Other changes:

- Replace the Poco HTTP client with libcurl https://github.com/ClickHouse/clickhouse-odbc/pull/598
- Update the bundled OpenSSL from 3.2.1 to 3.5.8 https://github.com/ClickHouse/clickhouse-odbc/pull/594
- Build the driver with the system C++ standard library and link it statically, instead of the bundled LLVM libc++ https://github.com/ClickHouse/clickhouse-odbc/pull/591
- Publish a manual-install zip of the signed Windows driver with each release, for users who cannot use the MSI installer https://github.com/ClickHouse/clickhouse-odbc/pull/603
- Attach the Linux and macOS packages to releases automatically https://github.com/ClickHouse/clickhouse-odbc/pull/610

**Full Changelog**: https://github.com/ClickHouse/clickhouse-odbc/compare/v1.5.5.20260810...v1.6.0.20261116

## [v1.5.5.20260810](https://github.com/ClickHouse/clickhouse-odbc/releases/tag/v1.5.5.20260810) - 2026-08-10

This release fixes TLS certificate-chain validation on Windows when a server-provided intermediate CA certificate is not installed in the local Windows certificate store.

### Fixed bugs:

- Fix certificate-chain validation on Windows when required intermediate certificates are provided by the server but are not installed locally https://github.com/ClickHouse/clickhouse-odbc/issues/578

**Full Changelog**: https://github.com/ClickHouse/clickhouse-odbc/compare/v1.5.4.20260708...v1.5.5.20260810

## [v1.5.4.20260708](https://github.com/ClickHouse/clickhouse-odbc/releases/tag/v1.5.4.20260708) - 2026-07-08

This release improves date and time handling by adding support for ODBC time escape sequences and promoting ClickHouse Date32 as the primary date type used by the driver. It also removes the separate Power BI-specific driver build now that the Microsoft Power BI connector passes compatibility settings explicitly.

### New features:

- Add support for `{t ...}` time escape sequences https://github.com/ClickHouse/clickhouse-odbc/pull/563
- Add Date32 support and promote it as the primary date type for ODBC date bindings, date escape translation, and `SQLGetTypeInfo` output https://github.com/ClickHouse/clickhouse-odbc/pull/564

### Fixed bugs:

- Fix Linux builds so the driver library is checked for executable stack usage https://github.com/ClickHouse/clickhouse-odbc/issues/570
- Remove the Folly dependency https://github.com/ClickHouse/clickhouse-odbc/pull/573

### Other changes:

- Remove the separate Power BI-specific driver build and restore SQL compatibility settings to opt-in via DSN/connection string https://github.com/ClickHouse/clickhouse-odbc/pull/572

**Full Changelog**: https://github.com/ClickHouse/clickhouse-odbc/compare/v1.5.3.20260311...v1.5.4.20260708

## [v1.5.3.20260311](https://github.com/ClickHouse/clickhouse-odbc/releases/tag/v1.5.3.20260311) - 2026-03-11

> [!IMPORTANT]
> When installing the driver for use with Power BI, make sure to download the Power BI version of the driver, i.e., [clickhouse-odbc-1.5.3.20260311-powerbi-win64.msi](https://github.com/ClickHouse/clickhouse-odbc/releases/download/v1.5.3.20260311/clickhouse-odbc-1.5.3.20260311-powerbi-win64.msi).

This release fixes parameter binding when string values contain special characters such as newlines, tabs, or backslashes. It also corrects UTF-16 to/from UTF-8 conversion in the Unicode driver.

### New features:

- Add support for the ClickHouse Time type

### Fixed bugs:

- Parameters containing newlines, tabs, or backslashes could not be parsed by ClickHouse https://github.com/ClickHouse/clickhouse-odbc/issues/551
- Use the correct class for UTF-16 to/from UTF-8 conversion https://github.com/ClickHouse/clickhouse-odbc/pull/559

**Full Changelog**: https://github.com/ClickHouse/clickhouse-odbc/compare/v1.5.2.20260217...v1.5.3.20260311

## [v1.5.2.20260217](https://github.com/ClickHouse/clickhouse-odbc/releases/tag/v1.5.2.20260217) - 2026-02-17

> [!IMPORTANT]
> When installing the driver for use with Power BI, make sure to download the Power BI version of the driver, i.e., [clickhouse-odbc-1.5.2.20260217-powerbi-win64.msi](https://github.com/ClickHouse/clickhouse-odbc/releases/download/v1.5.2.20260217/clickhouse-odbc-1.5.2.20260217-powerbi-win64.msi).

This release introduces a new configuration option, SqlCompatibilitySettings. When enabled, it adjusts certain ClickHouse query settings to better align with standard SQL behavior. While it provides little benefit for user-written queries, it is important for queries generated by external tools such as Power BI, ensuring better compatibility with traditional databases.

You can read more about these settings on the [ODBC Driver documentation page](https://clickhouse.com/docs/interfaces/odbc#sql-compatibility-settings)

The Power BI connector does not yet support this new setting, though an update is currently in progress. In the meantime, if you are installing the driver for use with Power BI, please download and install the `-powerbi-win64` file, where `SqlCompatibilitySettings` is enabled by default.

> [!NOTE]
> If you connect to Power BI using a [readonly](https://clickhouse.com/docs/operations/settings/permissions-for-queries#readonly) user, make sure to set the `readonly` setting to `2` or enable user-level settings so that they are aligned with the driver configuration. You can find more information on the [ODBC Driver documentation page](https://clickhouse.com/docs/interfaces/odbc#readonly-users).

### New features:

- Compression is now enabled by default https://github.com/ClickHouse/clickhouse-odbc/pull/541
- Missing scalar functions have now been implemented https://github.com/ClickHouse/clickhouse-odbc/pull/549

### Fixed bugs:

- Bool columns are represented as a string https://github.com/ClickHouse/clickhouse-odbc/issues/486
- Power BI DirectQuery: ClickHouse fails to parse ODBC parameter placeholders in expressions https://github.com/ClickHouse/clickhouse-odbc/issues/501
- Unknown expression or function identifier 'SQL_TSI_FRAC_SECOND' https://github.com/ClickHouse/clickhouse-odbc/issues/513
- Power BI ODBC: ClickHouse throws 'CANNOT_INSERT_NULL_IN_ORDINARY_COLUMN' on Nullable Int/Decimal fields in DirectQuery mode https://github.com/ClickHouse/clickhouse-odbc/issues/502
- Power BI Direct Query Cannot Aggregate Nullable Columns https://github.com/ClickHouse/clickhouse-odbc/issues/488

**Full Changelog**: https://github.com/ClickHouse/clickhouse-odbc/compare/1.5.1.20251201...v1.5.2.20260217

## [1.5.1.20251201](https://github.com/ClickHouse/clickhouse-odbc/releases/tag/1.5.1.20251201) - 2025-12-01 (prerelease)

> [!IMPORTANT]
> This is a beta version.

In this version, compression is enabled by default so it can be tested with Power BI, where this option is not configurable.

**Full Changelog**: https://github.com/ClickHouse/clickhouse-odbc/compare/v1.5.0.20251127...1.5.1.20251201

## [v1.5.0.20251127](https://github.com/ClickHouse/clickhouse-odbc/releases/tag/v1.5.0.20251127) - 2025-11-27

> [!IMPORTANT]
> Please make sure to update your ClickHouse version to 24.11 or newer to get the most out this version.

### What's Changed
- The build includes the changes from 1.4.4.20251018 BETA, specifically an updated network stack that should reduce the Incomplete Input Stream errors (https://github.com/ClickHouse/clickhouse-odbc/issues/419).
- As a result of updating the network stack, the certificate validation error (https://github.com/ClickHouse/clickhouse-odbc/issues/443) has also been fixed.
- The driver now supports loading longs strings in parts using SQLGetData.
- The new version of the driver now supports compression (https://github.com/ClickHouse/clickhouse-odbc/issues/103). This option is currently disabled by default, but we plan to enable it after gathering enough feedback from our users. Because compression is not enabled by default, and the Power BI adapter does not allow changing driver configuration parameters, compression will not initially be enabled for Power BI. This will change once compression becomes enabled by default.

Special thanks to @ilejn for providing the initial implementation for the compression support.

**Full Changelog**: https://github.com/ClickHouse/clickhouse-odbc/compare/1.4.3.20250807...v1.5.0.20251127

## [v1.4.4.20251018](https://github.com/ClickHouse/clickhouse-odbc/releases/tag/v1.4.4.20251018) - 2025-10-18 (prerelease)

This beta version introduces significant changes under the hood. In general, its goal is to improve error handling for issues that occur while reading data from the server to the client. These fixes should address errors such as _Incomplete input stream_, particularly when the error is caused by networking issues or when ClickHouse raises an error while sending data. While such errors might not always be preventable, the goal is to display an informative message explaining why the error occurred.

Since these changes significantly affect how network traffic is handled, we are first releasing a public beta to gather community feedback. We especially recommend trying this release if you frequently encounter the _Incomplete input stream_ error.

## [1.4.3.20250807](https://github.com/ClickHouse/clickhouse-odbc/releases/tag/1.4.3.20250807) - 2025-08-07

### New Features

- https://github.com/ClickHouse/clickhouse-odbc/pull/518 Added Query ID to error messages. This is especially helpful for debugging the [#419: Incomplete input stream](https://github.com/ClickHouse/clickhouse-odbc/issues/419) bug, as it helps locate the corresponding query in `system.query_log`.
- https://github.com/ClickHouse/clickhouse-odbc/pull/520 Added a `ClientName` parameter to the driver configuration. This parameter will be included in the `User-Agent` header of each request to ClickHouse, fixes https://github.com/ClickHouse/clickhouse-odbc/issues/459.

## [1.4.2.20250618](https://github.com/ClickHouse/clickhouse-odbc/releases/tag/1.4.2.20250618) - 2025-06-18

### Bug Fixes

* Fix filter in Power BI for non-Latin characters (https://github.com/ClickHouse/clickhouse-odbc/issues/449)

## [1.4.1.20250523](https://github.com/ClickHouse/clickhouse-odbc/releases/tag/1.4.1.20250523) - 2025-05-23

This version includes the changes from  [1.3.4.20250417 BETA](https://github.com/ClickHouse/clickhouse-odbc/releases/tag/1.3.4.20250417), specifically in how the new driver reports data to client applications. It also adds details about supported types that were missing in previous versions of the driver.

Additionally, the driver includes several fixes and improvements:

- [Allow tilde (~) in passwords](https://github.com/ClickHouse/clickhouse-odbc/pull/498)
- [Implement SQLGetInfo(SQL_DBMV_VER) to get the version of the ClickHouse Server](https://github.com/ClickHouse/clickhouse-odbc/pull/496)
- Fixes [Int64 columns are loaded as binary columns in PowerBI](https://github.com/ClickHouse/clickhouse-odbc/issues/445)

**Note**: Power BI caches data definitions. This means that even if you update the driver and try to load a table previously accessed with the older driver, Power BI may still use the data definitions it received from the older version. To prevent issues such as numeric columns being recognized as binary data, you need to reload the table definitions by clicking the small reload button in the upper-right corner. See https://github.com/ClickHouse/clickhouse-odbc/issues/445#issuecomment-2904963145 for details.

## [1.3.4.20250417](https://github.com/ClickHouse/clickhouse-odbc/releases/tag/1.3.4.20250417) - 2025-04-17 (prerelease)

This beta version introduces significant changes under the hood. Specifically, we add more detailed information about supported data types that the driver shares with client applications. Instead of using general types such as `VARCHAR` or `INTEGER`, we now report the actual ClickHouse types and their properties. The change itself does not significantly affect visible behavior, and as far as we are aware, it only fixes one issue: [Int64 columns are loaded as binary columns in PowerBI](https://github.com/ClickHouse/clickhouse-odbc/issues/445). However, it paves the way for future improvements that were not possible without this change.

Knowing that we cannot foresee how other applications rely on the way the driver reports the supported types, we are first releasing a beta version to collect feedback.

Technical details:

- The `SQLGetTypeInfo` function now returns native ClickHouse types, as advertised in the documentation. Specifically, instead of using `TINYINT`, `SMALLINT`, `INT`, `REAL`, `TEXT`, `TIMESTAMP`, etc., it now returns `Int8`, `Int16`, `Int32`, `Float`, `String`, `DateTime64`.
- Many columns of the `SQLGetTypeInfo` function have been populated with relevant data, where previously they contained NULLs or simple placeholders.
- Similar to `SQLGetTypeInfo`, `SQLColumns` now also returns native type names and is populated with data that was previously missing.
- `DateTime64` now comes first when requesting type information for `SQL_TYPE_TIMESTAMP`. This allows using fractions of a second in the `WHERE` clause and is also compatible with `DateTime` as long as the fraction of a second is set to zero.

## [1.3.3.20250317](https://github.com/ClickHouse/clickhouse-odbc/releases/tag/1.3.3.20250317) - 2025-03-17

- Fixes  `[HY000] I/O error: Bad address error` and `[HY000] Incomplete input stream` errors (https://github.com/ClickHouse/clickhouse-odbc/issues/446, https://github.com/ClickHouse/clickhouse-odbc/issues/419, https://github.com/ClickHouse/clickhouse-odbc/issues/339)

## [1.3.2.20250227](https://github.com/ClickHouse/clickhouse-odbc/releases/tag/1.3.2.20250227) - 2025-02-27 (prerelease)

This release attempts to address the `[HY000] I/O error: Bad address error` and possibly the `[HY000] Incomplete input stream` error in Power BI. However, since we have not been able to reproduce these errors in our environment, we are releasing this as a beta to gather feedback from users experiencing the issues.

Note: This is not a final fix but an effort to further diagnose the problem.

Only the Windows version of the driver is included in this release, as the error occur only on Windows, and the fix modifies Windows-specific code.

## [1.3.1.20250213](https://github.com/ClickHouse/clickhouse-odbc/releases/tag/1.3.1.20250213) - 2025-02-13

### Improvements

- Added support for query parameters in function calls ([#467](https://github.com/ClickHouse/clickhouse-odbc/pull/467))

### Bug Fixes

- Fixed issues with the locate function ([#469](https://github.com/ClickHouse/clickhouse-odbc/pull/469))
- Resolved Power BI filter error ([#462](https://github.com/ClickHouse/clickhouse-odbc/issues/462))

## [v1.3.0.20241018](https://github.com/ClickHouse/clickhouse-odbc/releases/tag/v1.3.0.20241018) - 2024-10-18

### Improvements

* The driver is now built as a self-contained shared library (@alesapin) - see https://github.com/ClickHouse/clickhouse-odbc/issues/428 for more details.

### Breaking changes

* The driver no longer sets an autogenerated session_id to each request, as that could cause `SESSION_IS_LOCKED` errors. However, it is still possible to set a pre-defined session_id parameter via the `Url` DSN option. (@slvrtrn, https://github.com/ClickHouse/clickhouse-odbc/pull/457)

## [v1.2.1.20220905](https://github.com/ClickHouse/clickhouse-odbc/releases/tag/v1.2.1.20220905) - 2022-09-09

*WARNING: Before upgrading to a new version of the driver, make sure you read the release notes of all intermediate versions!*

Changes compared to [1.1.10.20210822](https://github.com/ClickHouse/clickhouse-odbc/releases/tag/v1.1.10.20210822)
### Features
- Added session_id to connection https://github.com/ClickHouse/clickhouse-odbc/pull/398 by @Enmk

### Building\Packaging
- CI/CD: Run CI/CD jobs every Monday at Midnight https://github.com/ClickHouse/clickhouse-odbc/pull/397 by @Enmk
- CI/CD: Upload CI/CD build artifacts https://github.com/ClickHouse/clickhouse-odbc/pull/399 by @filimonov
- CI/CD: MacOS CI/CD fixes https://github.com/ClickHouse/clickhouse-odbc/pull/404 by @Enmk
- CI/CD: Window CI/CD fixes https://github.com/ClickHouse/clickhouse-odbc/pull/405 by @Enmk
- CI/CD: Linux CI/CD simplification https://github.com/ClickHouse/clickhouse-odbc/pull/406 by @Enmk
- CI/CD: building binaries on CentOS https://github.com/ClickHouse/clickhouse-odbc/pull/408 by @Enmk

### Other
- Logging: https://github.com/ClickHouse/clickhouse-odbc/pull/375 - by @MinimaJack
- Docs: https://github.com/ClickHouse/clickhouse-odbc/commit/860b06f934d850e9db711f4922600c41d2a9498c by @traceon
- Docs: https://github.com/ClickHouse/clickhouse-odbc/commit/860b06f934d850e9db711f4922600c41d2a9498c by @traceon

## [v1.1.10.20210822](https://github.com/ClickHouse/clickhouse-odbc/releases/tag/v1.1.10.20210822) - 2021-08-22

*WARNING: Before upgrading to a new version of the driver, make sure you read the release notes of all intermediate versions!*

- Fixed compilation for recent versions of GCC/Clang/AppleClang (#356)
- Fixed handling of `Null` values and `Nothing` type (#356)
- Fixed `DateTime` type as `String` issues (#356)
- Implemented parametrized early connection/credential error detection (#356)
- Implemented parametrized big integer types handling as strings (#356)
- Various lesser fixes for [ClickHouse ODBC-based Tableau connector](https://github.com/Altinity/clickhouse-tableau-connector-odbc)

## [v1.1.9.20201226](https://github.com/ClickHouse/clickhouse-odbc/releases/tag/v1.1.9.20201226) - 2020-12-26

*WARNING: Before upgrading to a new version of the driver, make sure you read the release notes of all intermediate versions!*

- Fixed `HTTP 400 Bad request` issue when DSN does not have URL and have individual components instead (#306)
- Fixed the behavior of `SQLGetData` for cases when the size of the output buffer is `0` (#316)
- Fixed compilation for recent versions of GCC/Clang/AppleClang (#320)
- Fixed `SQL_DESC_OCTET_LENGTH` handling for array-bound parameters (#325)
- Fixed the issue of hanging connections in some client applications (#326)
- Implemented RPM packaging via CPack (#310)

## [v1.1.8.20200710](https://github.com/ClickHouse/clickhouse-odbc/releases/tag/v1.1.8.20200710) - 2020-07-10

*WARNING: Before upgrading to a new version of the driver, make sure you read the release notes of all intermediate versions!*

- The baseline version of ClickHouse server used for tests and feature support is set to 20.3 (#304)
- Implemented array binding/bulk fetch support (#302)
- Fixed row and column binding issues (#302)
- Fixed SSL/TLS connection issues in Windows (#305)
- Fixed passing `NULL` parameters into prepared statements (#304) (potentially breaking change, ClickHouse server must contain the following modification: https://github.com/ClickHouse/ClickHouse/pull/8517)
- Fixed the issue when closing a cursor leaves the statement in an unprepared state
- Fixed the issue when binding columns was not allowed on an unprepared statement

## [v1.1.7.20200414](https://github.com/ClickHouse/clickhouse-odbc/releases/tag/v1.1.7.20200414) - 2020-04-14

- Fixed parsing of escape sequences (#283, #284)
- Made ICU the default Unicode conversion back end in Unix builds (#278)
    - **Warning 1 (for Unix only)**:  only the system ICU packages are supported right now, which means, that 1) you will need to make sure that the corresponding run-time dependency is installed in your system, 2) system ICU may bring some other run-time dependencies and load additional (system) shared libraries like `libstdc++.so` and others. If this is not acceptable, you will need to build the driver with ICU disabled, using `-DCH_ODBC_USE_ICU=OFF` cmake switch.
    - **Warning 2 (for Unix only)**: the pre-built Linux package listed below is built on CentOS 7, and it depends on the default system version of ICU, which is ICU 50. If you plan to use it in any other Linux distribution, you have to make sure, that this exact version of ICU is available at run-time there. Otherwise, you will need to build the driver manually for your system so that it links with its ICU version. The process is trivial, follow the instructions at "Building from sources" section from `README.md`.

## [v1.1.6.20200320](https://github.com/ClickHouse/clickhouse-odbc/releases/tag/v1.1.6.20200320) - 2020-03-20

- Store and pass stateful converters in conversion contexts (#280) - increases performance of Unicode string conversion in Windows

## [v1.1.5.20200310](https://github.com/ClickHouse/clickhouse-odbc/releases/tag/v1.1.5.20200310) - 2020-03-10

- Fixed treating unknown types as Strings in ODBCDriver2 format (#276)

## [v1.1.4.20200302](https://github.com/ClickHouse/clickhouse-odbc/releases/tag/v1.1.4.20200302) - 2020-03-02

- Added `RowBinaryWithNamesAndTypes` format support, see [README.md#url-query-string](https://github.com/ClickHouse/clickhouse-odbc#url-query-string) on how to enable and use it. #242 (PR: #255)
- Fixed display size reporting. #261 (PR #264)
- Applied various performance optimizations. (PR #272 #270)
- Linux package is linked with C++ runtime statically, all internal symbols are hidden now. (PR #267)
- Fixed build issues on some platforms (Ubuntu 18.04, Alpine Linux). #263 #12 (PR #267)

## [v1.1.3.20200115](https://github.com/ClickHouse/clickhouse-odbc/releases/tag/v1.1.3.20200115) - 2020-01-15

* Added sample Tableau Datasource Customisation (.tdc) file for better driver capability detection
* Fixed catalog functions behaviour (affects SSIS)
* Fixed buffer filling (affects SSIS, Tableau, others)

**Note for Windows users**: If you have issues with using the driver (error 126) you need to install fresh [Microsoft Visual C++ Redistributable](https://support.microsoft.com/en-us/help/2977003/the-latest-supported-visual-c-downloads) manually. [#251]

**2020-02-06 Update**: Windows builds were reuploaded, now it should work properly w/o installing Microsoft Visual C++ Redistributable too.

## [v1.1.2.20191216](https://github.com/ClickHouse/clickhouse-odbc/releases/tag/v1.1.2.20191216) - 2019-12-16

- Fixes in DSN/connection string attributes handling
- SSLMode now must be set to "allow" to tolerate self-signed certificates
- Various fixes that improve the overall experience when working with Excel and Power BI

## [v1.1.1.20191108](https://github.com/ClickHouse/clickhouse-odbc/releases/tag/v1.1.1.20191108) - 2019-11-08

- Fixes in Fetch row size setting behavior
- Fixes in ODBC API function visibility
- Fixes in Unicode handling
- Fixes for Driver extended logging configuration clashes with Driver Manager configuration: 'Trace' renamed to 'DriverLog' ('yes'/'no'), 'TraceFile' renamed to 'DriverLogFile' (path to a file).

## [v1.1.0.20191028](https://github.com/ClickHouse/clickhouse-odbc/releases/tag/v1.1.0.20191028) - 2019-10-28

- Parametrized query support
- Descriptors support
- Full diagnostics support
- Decimal/Numeric, GUID type binding support
- Recent macOS, Windows, Linux compiler support
- Various other small fixes
- Handling redirects (https://github.com/ClickHouse/clickhouse-odbc/pull/201)

## [v1.0.0.20190611](https://github.com/ClickHouse/clickhouse-odbc/releases/tag/v1.0.0.20190611) - 2019-06-11

Fix logging

## [v1.0.0.20190523](https://github.com/ClickHouse/clickhouse-odbc/releases/tag/v1.0.0.20190523) - 2019-05-23

UNICODE fixes
fn WEEK

## [v1.0.0.20190409](https://github.com/ClickHouse/clickhouse-odbc/releases/tag/v1.0.0.20190409) - 2019-04-09

Linux unixodbc+unicode fixes
https fix

## [v1.0.0.20190201](https://github.com/ClickHouse/clickhouse-odbc/releases/tag/v1.0.0.20190201) - 2019-02-01

Allow connect to custom full url
Strict SSL

## [v1.0.0.20181017](https://github.com/ClickHouse/clickhouse-odbc/releases/tag/v1.0.0.20181017) - 2018-10-17

More functions supported

## [2018-09-03](https://github.com/ClickHouse/clickhouse-odbc/releases/tag/2018-09-03) - 2018-09-03

Support NULL.
THIS RELEASE (and all next) COMPATIBLE WITH CLICKHOUSE SERVER 18.10.3+
If you have older server -- use older releases.

## [2018-08-22](https://github.com/ClickHouse/clickhouse-odbc/releases/tag/2018-08-22) - 2018-08-22

Add param for mssql: stringmaxlength=8000;
Fixed fixedstring size parsing and using

## [2018-08-16](https://github.com/ClickHouse/clickhouse-odbc/releases/tag/2018-08-16) - 2018-08-16

Misc fixes

## [2018-08-14](https://github.com/ClickHouse/clickhouse-odbc/releases/tag/2018-08-14) - 2018-08-14

Timeout fixes.
linux, macos: build both UNICODE and ANSI libs

## [2018-08-06](https://github.com/ClickHouse/clickhouse-odbc/releases/tag/2018-08-06) - 2018-08-06

Some strings problems fixes

## [2018-05-15](https://github.com/ClickHouse/clickhouse-odbc/releases/tag/2018-05-15) - 2018-05-15

Support attributes SQL_ATTR_ROW_ARRAY_SIZE SQL_ATTR_ROWS_FETCHED_PTR.
SQLGetFunctions: add missing functions.

## [2018-04-25](https://github.com/ClickHouse/clickhouse-odbc/releases/tag/2018-04-25) - 2018-04-25

Windows build with https support.
Added functions: MOD, CURRENT_DATE, QUARTER, DAYOFWEEK, LCASE, LOCATE, LTRIM, DAYOFYEAR .
Fixed complex expression parsing.
Allow build with libiodbc.

## [2018-03-21](https://github.com/ClickHouse/clickhouse-odbc/releases/tag/2018-03-21) - 2018-03-21

Support CURRENT_TIMESTAMP, sql function call inside odbc function "SELECT {fn TIMESTAMPADD(SQL_TSI_DAY,1,CAST({fn CURRENT_TIMESTAMP(0)} AS DATE))}" (#69)

Can be compiled under macos and freebsd

## [2018-02-01](https://github.com/ClickHouse/clickhouse-odbc/releases/tag/2018-02-01) - 2018-02-01

CONVERT now support all types.
New functions added:
ROUND POWER TRUNCATE SQRT ABS TIMESTAMPDIFF TIMESTAMPADD CURDATE
Small fixes.

## [2017-11-07](https://github.com/ClickHouse/clickhouse-odbc/releases/tag/2017-11-07) - 2017-11-07

Configure connection timeout.

## [2017-10-31](https://github.com/ClickHouse/clickhouse-odbc/releases/tag/2017-10-31) - 2017-10-31

* interpret all unknown or unsupported types as String.

## [2017-10-30](https://github.com/ClickHouse/clickhouse-odbc/releases/tag/2017-10-30) - 2017-10-30

* fixes in SQLColumns;
* interpret all unknown or unsupported types as String.

## [2017-10-03](https://github.com/ClickHouse/clickhouse-odbc/releases/tag/2017-10-03) - 2017-10-03

Remove milliseconds from timestamps.

## [2017-09-15](https://github.com/ClickHouse/clickhouse-odbc/releases/tag/2017-09-15) - 2017-09-15

Some fixes.

## [2017-09-13-2](https://github.com/ClickHouse/clickhouse-odbc/releases/tag/2017-09-13-2) - 2017-09-13

Length / octet-length for string fields was fixed.

## [2017-09-13](https://github.com/ClickHouse/clickhouse-odbc/releases/tag/2017-09-13) - 2017-09-13

Fix some errors in processing of escape sequences.

## [2017-09-12](https://github.com/ClickHouse/clickhouse-odbc/releases/tag/2017-09-12) - 2017-09-12

Better support for Tableau features.

## [2017-09-01](https://github.com/ClickHouse/clickhouse-odbc/releases/tag/2017-09-01) - 2017-09-01

Improve Unicode support.

## [2017-08-24](https://github.com/ClickHouse/clickhouse-odbc/releases/tag/2017-08-24) - 2017-08-24

Some fixes related to data conversion.

## [2017-08-18](https://github.com/ClickHouse/clickhouse-odbc/releases/tag/2017-08-18) - 2017-08-18

Some fixes.

## [2017-08-04](https://github.com/ClickHouse/clickhouse-odbc/releases/tag/2017-08-04) - 2017-08-04

Some fixes.

## [2017-08-03](https://github.com/ClickHouse/clickhouse-odbc/releases/tag/2017-08-03) - 2017-08-03

Improvements in implementation of SQLTables.

## [2017-07-12](https://github.com/ClickHouse/clickhouse-odbc/releases/tag/2017-07-12) - 2017-07-12

Process CONVERT function inside escape sequences.

## [2017-06-09](https://github.com/ClickHouse/clickhouse-odbc/releases/tag/2017-06-09) - 2017-06-09

Add Microsoft Visual C++ Redistributable modules into installer package.

## [2017-05-17](https://github.com/ClickHouse/clickhouse-odbc/releases/tag/2017-05-17) - 2017-05-17

Supports for Nullable columns.

## [2017-04-26](https://github.com/ClickHouse/clickhouse-odbc/releases/tag/2017-04-26) - 2017-04-26

Read all params from configuration.

## [2017-04-18](https://github.com/ClickHouse/clickhouse-odbc/releases/tag/2017-04-18) - 2017-04-18

Custom queries works in MS Excel.
