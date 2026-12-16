// TLS integration tests: certificate verification, SSLMode, CALocation, the default CA store and
// the client certificate.
//
// They are built only with -DCH_ODBC_TEST_TLS=ON, and need the TLS endpoints of
// test/docker-compose.tls.yml (see test/tls/server-config.xml) and the certificates of
// test/tls/gen-certs.sh. The environment variables (all required; the URLs are https://<host>:<port>):
//
//   CH_ODBC_TLS_TEST_URL_TEST_CA             certificate of the test CA, e.g. https://localhost:8443
//   CH_ODBC_TLS_TEST_URL_OTHER_CA            certificate of the other CA (8444)
//   CH_ODBC_TLS_TEST_URL_WRONG_HOST          certificate of the test CA for 127.0.0.1 only, by
//                                            another name: https://localhost:8445
//   CH_ODBC_TLS_TEST_URL_CLIENT_CERTIFICATE  requires a client certificate of the test CA (8446)
//   CH_ODBC_TLS_TEST_CERTS                   the output directory of gen-certs.sh
//   CH_ODBC_TLS_TEST_CLIENT_CERTIFICATE_THUMBPRINT
//                                            Windows only: the SHA-1 thumbprint of client.crt
//
// Linux and macOS: the tests connect with `Driver=<path of the driver library>` (unixODBC). The case
// SystemStore also needs ca.crt in the system certificate store: with no CALocation, the bundled curl
// uses the default store of the bundled OpenSSL (CURL_CA_FALLBACK, OPENSSLDIR=/etc/ssl). No other
// case depends on the system store: the CALocation cases use the other CA, which is never in the
// system store; the other cases name ca.crt in CALocation, which replaces the store, or do not verify
// (SSLMode=allow), or expect a refusal for a CA that is never in the store.
//
// Windows: the tests connect by the driver names that .github/workflows/Windows.yml registers, and
// check that the Driver Manager loaded the driver of this build. curl uses Schannel, and the driver
// ignores CALocation and CertificateFile (README): the system store
// decides which CAs are trusted, and PrivateKeyFile names a certificate in the CurrentUser\MY store.
// So each case that verifies the certificate needs ca.crt in the system store (Root), and the client
// certificate cases need client.pfx in CH_ODBC_TLS_TEST_CERTS and its certificate with the key in
// CurrentUser\MY (the TLS step of .github/workflows/Windows.yml makes both). The certificates of
// gen-certs.sh have no revocation information, so these cases connect only because the driver ignores
// an unknown revocation status (CURLSSLOPT_REVOKE_BEST_EFFORT).
//
// Linux and macOS: the cases HybridOnly* connect to a TLS server in the test process that accepts
// only TLS 1.3 and the hybrid post-quantum group X25519MLKEM768 (HybridOnlyServer). It needs no
// endpoint of its own: it sends the requests on to the endpoint of the test CA. These cases use an
// OpenSSL configuration of their own (TLSCase::openssl_groups), so that the configuration of the
// host does not change the groups that the driver offers. Not on Windows: there the driver uses
// Schannel, which the configuration of Windows sets (docs/index.mdx, "Post-quantum TLS").
//
// Each case is a ctest entry of its own, so that each case runs in its own process, and TLS state
// in the process cannot change the result of another case (as in #595). The OpenSSL configuration
// of a case (TLSCase::openssl_groups) needs this too: OpenSSL reads it once in a process.

#include "driver/test/client_test_base.h"
#include "driver/test/client_utils.h"

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdlib>
#include <filesystem>
#include <optional>
#include <ostream>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

#if !defined(_WIN32)
#    include <openssl/err.h>
#    include <openssl/ssl.h>

#    include <netdb.h>
#    include <netinet/in.h>
#    include <poll.h>
#    include <sys/socket.h>
#    include <arpa/inet.h>
#    include <fcntl.h>
#    include <unistd.h>

#    include <atomic>
#    include <chrono>
#    include <cerrno>
#    include <condition_variable>
#    include <csignal>
#    include <fstream>
#    include <iostream>
#    include <memory>
#    include <mutex>
#    include <thread>
#    include <utility>
#endif

#ifndef CH_ODBC_TLS_TEST_DRIVER
#    error "CH_ODBC_TLS_TEST_DRIVER must be the path of the driver library"
#endif

namespace {

std::string requiredEnv(const char * name) {
    const char * value = std::getenv(name);
    if (value == nullptr || *value == '\0')
        throw std::runtime_error(std::string("The TLS integration tests need the environment variable ") + name);
    return value;
}

std::string randomHex() {
    std::random_device device;
    std::mt19937_64 generator(device());
    static constexpr char digits[] = "0123456789abcdef";
    std::string result;
    for (int i = 0; i < 16; ++i)
        result += digits[generator() % 16];
    return result;
}

// A connection string attribute, with the value in braces.
std::string attribute(const std::string & key, const std::string & value) {
    if (value.find('}') != std::string::npos)
        throw std::runtime_error("A value of the TLS test environment contains '}': " + value);
    return ";" + key + "={" + value + "}";
}

enum class Endpoint {
    TestCA,
    OtherCA,
    WrongHost,
    WrongHostControl,
    ClientCertificate,
#if !defined(_WIN32)
    HybridOnly, // HybridOnlyServer
#endif
};

enum class CA {
    None,
    TestCA,           // ca.crt as a file
    OtherCAFile,      // other-ca.crt as a file
    OtherCADirectory, // other-ca.crt in a hashed directory
};

// How the connection names the client certificate of the test client (README, PrivateKeyFile).
enum class ClientCertificate {
    None,
    // Linux and macOS: CertificateFile and PrivateKeyFile, the PEM files client.crt and client.key.
    // Windows: PrivateKeyFile, the subject common name of client.crt in CurrentUser\MY.
    Default,
    StoreReference, // Windows: PrivateKeyFile=CurrentUser\MY\<SHA-1 thumbprint>
    PKCS12File,     // Windows: PrivateKeyFile=client.pfx, which is not supported
    // Windows: PrivateKeyFile is the common name, and CertificateFile names another certificate,
    // which the driver ignores.
    NameAndOtherCertificateFile,
    // Windows: CertificateFile=CurrentUser\MY\<SHA-1 thumbprint>, and no PrivateKeyFile. The driver
    // ignores CertificateFile, so the client presents no certificate.
    StoreReferenceInCertificateFile,
};

struct TLSConnection {
    Endpoint endpoint;
    std::string ssl_mode = {};       // the value of SSLMode; empty: not in the connection string
    CA ca = CA::None;                // CALocation
    ClientCertificate client_certificate = ClientCertificate::None;
    bool server_and_port = false;    // Server= and Port= of the URL, in place of Url=
    bool verify_early = false;       // VerifyConnectionEarly=on: the driver runs `SELECT 1` at connect
};

struct TLSCase {
    std::string name;
    TLSConnection connection;
    bool connects; // false: the connection is refused, and the query does not reach the server
    // For a refused case: connections that differ from it in one point each, and must connect, in the
    // same process, so that the refusal has only the reason that the case tests.
    std::vector<TLSConnection> controls = {};
    // For a refused case: the driver refuses the connection string at connect, before it sends a request,
    // also with no VerifyConnectionEarly.
    bool refused_at_connect = false;
    // Groups of the OpenSSL configuration of the process (OPENSSL_CONF), for the case and its controls, for example
    // "DEFAULT" (the built-in default groups of the bundled OpenSSL). Empty: the configuration of the host.
    std::string openssl_groups = {};
};

void PrintTo(const TLSCase & test_case, std::ostream * os) {
    *os << test_case.name;
}

struct HostAndPort {
    std::string host;
    std::string port;
};

// The host and the port of https://<host>:<port>, with no path.
HostAndPort hostAndPort(const std::string & variable, const std::string & url) {
    static const std::string scheme = "https://";
    const auto colon = url.rfind(':');
    if (url.rfind(scheme, 0) != 0 || colon < scheme.size() || url.find('/', scheme.size()) != std::string::npos)
        throw std::runtime_error(variable + " must be an https://<host>:<port> URL: " + url);
    return {url.substr(scheme.size(), colon - scheme.size()), url.substr(colon + 1)};
}

#if !defined(_WIN32)

std::string openSSLErrors() {
    std::string result;
    while (const auto code = ERR_get_error()) {
        char buffer[256];
        ERR_error_string_n(code, buffer, sizeof(buffer));
        result += std::string(" ") + buffer;
    }
    return result;
}

template <typename T, void (*Free)(T *)>
struct OpenSSLDeleter {
    void operator()(T * pointer) const {
        Free(pointer);
    }
};

using SSLContextPtr = std::unique_ptr<SSL_CTX, OpenSSLDeleter<SSL_CTX, SSL_CTX_free>>;
using SSLPtr = std::unique_ptr<SSL, OpenSSLDeleter<SSL, SSL_free>>;
using SSLConfPtr = std::unique_ptr<SSL_CONF_CTX, OpenSSLDeleter<SSL_CONF_CTX, SSL_CONF_CTX_free>>;

// The code points of groups in the TLS supported_groups and key_share extensions.
constexpr int x25519_code_point = 0x001D;
constexpr int x25519mlkem768_code_point = 0x11EC;

// A socket that is closed at the end of its scope.
class Socket {
public:
    explicit Socket(int fd) : fd_(fd) {}
    ~Socket() {
        if (fd_ >= 0)
            close(fd_);
    }
    Socket(const Socket &) = delete;
    Socket & operator=(const Socket &) = delete;
    int fd() const { return fd_; }

private:
    int fd_;
};

// A TLS server that accepts only TLS 1.3 and the group X25519MLKEM768: it applies the commands of the OpenSSL
// configuration file of "How to require it" in
// https://clickhouse.com/docs/resources/support-center/knowledge-base/general-faqs/post-quantum-cryptography
// to its own SSL_CTX of the bundled OpenSSL. A ClickHouse server reads such a file only for the whole process, so the
// TLS test server cannot have one endpoint with it. This server sends the requests that it decrypts on to the endpoint
// of the test CA, through a TLS connection of its own. It records the first key share of each ClientHello, and the
// result of each handshake.
class HybridOnlyServer {
public:
    struct Handshakes {
        std::vector<int> first_key_shares; // the group of the first key share of each ClientHello; 0: none
        std::vector<std::string> groups;   // the negotiated group of each completed handshake
        int failed = 0;                    // handshakes that failed
        std::vector<std::string> errors;   // errors of the connections to the endpoint of the test CA
    };

    HybridOnlyServer(const HostAndPort & upstream, const std::string & certificate_file, const std::string & key_file,
        const std::string & ca_file)
        : upstream_(upstream)
    {
        // The driver can close a connection while this server writes to it.
        std::signal(SIGPIPE, SIG_IGN);

        server_context_.reset(SSL_CTX_new(TLS_server_method()));
        client_context_.reset(SSL_CTX_new(TLS_client_method()));
        SSLConfPtr conf(SSL_CONF_CTX_new());
        if (!server_context_ || !client_context_ || !conf)
            throw std::runtime_error("HybridOnlyServer: SSL_CTX_new() failed:" + openSSLErrors());

        SSL_CONF_CTX_set_flags(conf.get(), SSL_CONF_FLAG_FILE | SSL_CONF_FLAG_SERVER);
        SSL_CONF_CTX_set_ssl_ctx(conf.get(), server_context_.get());
        if (SSL_CONF_cmd(conf.get(), "Groups", "X25519MLKEM768") <= 0 || SSL_CONF_cmd(conf.get(), "MinProtocol", "TLSv1.3") <= 0
            || !SSL_CONF_CTX_finish(conf.get()))
            throw std::runtime_error("HybridOnlyServer: the bundled OpenSSL does not accept the configuration:" + openSSLErrors());
        if (SSL_CTX_use_certificate_chain_file(server_context_.get(), certificate_file.c_str()) != 1
            || SSL_CTX_use_PrivateKey_file(server_context_.get(), key_file.c_str(), SSL_FILETYPE_PEM) != 1
            || SSL_CTX_check_private_key(server_context_.get()) != 1)
            throw std::runtime_error("HybridOnlyServer: cannot use " + certificate_file + " and " + key_file + ":" + openSSLErrors());
        SSL_CTX_set_client_hello_cb(server_context_.get(), &HybridOnlyServer::onClientHello, this);

        if (SSL_CTX_load_verify_locations(client_context_.get(), ca_file.c_str(), nullptr) != 1)
            throw std::runtime_error("HybridOnlyServer: cannot read " + ca_file + ":" + openSSLErrors());
        SSL_CTX_set_verify(client_context_.get(), SSL_VERIFY_PEER, nullptr);

        listener_ = socket(AF_INET, SOCK_STREAM, 0);
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        socklen_t size = sizeof(address);
        if (listener_ < 0 || bind(listener_, reinterpret_cast<sockaddr *>(&address), size) != 0 || listen(listener_, 16) != 0
            || getsockname(listener_, reinterpret_cast<sockaddr *>(&address), &size) != 0) {
            if (listener_ >= 0)
                close(listener_);
            throw std::runtime_error("HybridOnlyServer: cannot listen on 127.0.0.1");
        }
        port_ = std::to_string(ntohs(address.sin_port));
        acceptor_ = std::thread(&HybridOnlyServer::acceptConnections, this);
    }

    ~HybridOnlyServer() {
        stopping_ = true;
        if (acceptor_.joinable())
            acceptor_.join();
        for (auto & connection : connections_)
            connection.join();
        if (listener_ >= 0)
            close(listener_);
    }

    HybridOnlyServer(const HybridOnlyServer &) = delete;
    HybridOnlyServer & operator=(const HybridOnlyServer &) = delete;

    const std::string & port() const {
        return port_;
    }

    // The handshakes so far, after the handshakes that run now end.
    Handshakes handshakes() {
        std::unique_lock lock(mutex_);
        if (!handshake_done_.wait_for(lock, std::chrono::seconds(30), [this] { return running_handshakes_ == 0; }))
            throw std::runtime_error("HybridOnlyServer: a handshake did not end in 30 seconds");
        return handshakes_;
    }

private:
    static int onClientHello(SSL * ssl, int * /* alert */, void * arg) {
        // The key_share extension of a ClientHello: the size of the list (2 bytes), then for each key share its group
        // (2 bytes), the size of its key (2 bytes) and the key.
        const unsigned char * data = nullptr;
        std::size_t size = 0;
        int group = 0;
        if (SSL_client_hello_get0_ext(ssl, TLSEXT_TYPE_key_share, &data, &size) == 1 && size >= 4)
            group = (data[2] << 8) | data[3];
        auto & server = *static_cast<HybridOnlyServer *>(arg);
        std::lock_guard lock(server.mutex_);
        server.handshakes_.first_key_shares.push_back(group);
        return SSL_CLIENT_HELLO_SUCCESS;
    }

    void acceptConnections() {
        while (!stopping_) {
            pollfd listening{listener_, POLLIN, 0};
            if (poll(&listening, 1, 100) <= 0)
                continue;
            const int fd = accept(listener_, nullptr, nullptr);
            if (fd < 0)
                continue;
            std::lock_guard lock(mutex_);
            ++running_handshakes_;
            connections_.emplace_back(&HybridOnlyServer::serve, this, fd);
        }
    }

    // The handshake with the client, then the relay of the data in both directions.
    void serve(int fd) {
        Socket client_socket(fd);
        setTimeouts(fd);
        SSLPtr client(SSL_new(server_context_.get()));
        const bool accepted = client && SSL_set_fd(client.get(), fd) == 1 && SSL_accept(client.get()) == 1;
        {
            std::lock_guard lock(mutex_);
            if (accepted)
                handshakes_.groups.emplace_back(SSL_get0_group_name(client.get()) ? SSL_get0_group_name(client.get()) : "");
            else
                ++handshakes_.failed;
            --running_handshakes_;
        }
        handshake_done_.notify_all();
        ERR_clear_error();
        if (!accepted)
            return;

        std::string error;
        Socket upstream_socket(connectUpstream(error));
        SSLPtr upstream(upstream_socket.fd() >= 0 ? SSL_new(client_context_.get()) : nullptr);
        if (upstream_socket.fd() >= 0) {
            setTimeouts(upstream_socket.fd());
            if (!upstream || SSL_set_fd(upstream.get(), upstream_socket.fd()) != 1
                || SSL_set_tlsext_host_name(upstream.get(), upstream_.host.c_str()) != 1
                || SSL_set1_host(upstream.get(), upstream_.host.c_str()) != 1 || SSL_connect(upstream.get()) != 1)
                error = "TLS handshake with " + upstream_.host + ":" + upstream_.port + " failed:" + openSSLErrors();
        }
        if (!error.empty()) {
            // Also on stderr: the driver reports only that the connection ended, and the test can stop at that error.
            std::cerr << "HybridOnlyServer: " << error << std::endl;
            std::lock_guard lock(mutex_);
            handshakes_.errors.push_back(error);
            return;
        }

        fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
        fcntl(upstream_socket.fd(), F_SETFL, fcntl(upstream_socket.fd(), F_GETFL) | O_NONBLOCK);
        while (!stopping_) {
            pollfd sockets[] = {{fd, POLLIN, 0}, {upstream_socket.fd(), POLLIN, 0}};
            poll(sockets, 2, (SSL_pending(client.get()) > 0 || SSL_pending(upstream.get()) > 0) ? 0 : 100);
            if (!forward(client.get(), upstream.get(), upstream_socket.fd()) || !forward(upstream.get(), client.get(), fd))
                break;
        }
        SSL_shutdown(client.get());
        SSL_shutdown(upstream.get());
        ERR_clear_error();
    }

    // A connection to the endpoint of the test CA, or -1 and the error. Each address has 10 seconds.
    int connectUpstream(std::string & error) const {
        addrinfo hints{};
        hints.ai_socktype = SOCK_STREAM;
        addrinfo * addresses = nullptr;
        if (getaddrinfo(upstream_.host.c_str(), upstream_.port.c_str(), &hints, &addresses) != 0) {
            error = "cannot resolve " + upstream_.host;
            return -1;
        }
        int fd = -1;
        for (auto * address = addresses; address && fd < 0 && !stopping_; address = address->ai_next) {
            fd = socket(address->ai_family, address->ai_socktype, address->ai_protocol);
            if (fd >= 0 && !connectWithDeadline(fd, address)) {
                close(fd);
                fd = -1;
            }
        }
        freeaddrinfo(addresses);
        if (fd < 0)
            error = "cannot connect to " + upstream_.host + ":" + upstream_.port;
        return fd;
    }

    // A non-blocking connect, with a deadline and the stop of the server. The socket is blocking again after it.
    bool connectWithDeadline(int fd, const addrinfo * address) const {
        const int flags = fcntl(fd, F_GETFL);
        if (flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) != 0)
            return false;
        bool connected = ::connect(fd, address->ai_addr, address->ai_addrlen) == 0;
        if (!connected && errno == EINPROGRESS) {
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
            while (!stopping_ && std::chrono::steady_clock::now() < deadline) {
                pollfd socket{fd, POLLOUT, 0};
                if (poll(&socket, 1, 100) > 0) {
                    int result = 0;
                    socklen_t size = sizeof(result);
                    connected = getsockopt(fd, SOL_SOCKET, SO_ERROR, &result, &size) == 0 && result == 0;
                    break;
                }
            }
        }
        return connected && fcntl(fd, F_SETFL, flags) == 0;
    }

    // Time limits for the blocking handshakes.
    static void setTimeouts(int fd) {
        timeval timeout{10, 0};
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));
    }

    // Sends the data that `from` has received to `to`. False when a connection ends.
    bool forward(SSL * from, SSL * to, int to_fd) const {
        char buffer[16384];
        while (true) {
            const int size = SSL_read(from, buffer, sizeof(buffer));
            if (size <= 0) {
                const int error = SSL_get_error(from, size);
                return error == SSL_ERROR_WANT_READ || error == SSL_ERROR_WANT_WRITE;
            }
            // SSL_write writes all of the data, or nothing (no SSL_MODE_ENABLE_PARTIAL_WRITE).
            while (true) {
                const int written = SSL_write(to, buffer, size);
                if (written > 0)
                    break;
                const int error = SSL_get_error(to, written);
                if (stopping_ || (error != SSL_ERROR_WANT_WRITE && error != SSL_ERROR_WANT_READ))
                    return false;
                pollfd socket{to_fd, static_cast<short>(error == SSL_ERROR_WANT_WRITE ? POLLOUT : POLLIN), 0};
                poll(&socket, 1, 100);
            }
        }
    }

    const HostAndPort upstream_;
    SSLContextPtr server_context_;
    SSLContextPtr client_context_;
    int listener_ = -1;
    std::string port_;
    std::atomic<bool> stopping_ = false;
    std::thread acceptor_;

    std::mutex mutex_;
    std::condition_variable handshake_done_;
    int running_handshakes_ = 0;
    std::vector<std::thread> connections_;
    Handshakes handshakes_;
};

HybridOnlyServer & hybridOnlyServer();

#endif

HostAndPort endpointAddress(Endpoint endpoint) {
    std::string variable;
    switch (endpoint) {
        case Endpoint::TestCA:            variable = "CH_ODBC_TLS_TEST_URL_TEST_CA"; break;
        case Endpoint::OtherCA:           variable = "CH_ODBC_TLS_TEST_URL_OTHER_CA"; break;
        case Endpoint::WrongHost:
        case Endpoint::WrongHostControl:  variable = "CH_ODBC_TLS_TEST_URL_WRONG_HOST"; break;
        case Endpoint::ClientCertificate: variable = "CH_ODBC_TLS_TEST_URL_CLIENT_CERTIFICATE"; break;
#if !defined(_WIN32)
        // The certificate of the server (server.crt) names localhost and 127.0.0.1. It listens on 127.0.0.1 only.
        case Endpoint::HybridOnly:        return {"127.0.0.1", hybridOnlyServer().port()};
#endif
    }
    auto address = hostAndPort(variable, requiredEnv(variable.c_str()));

    // The certificate of this endpoint names 127.0.0.1 only. The control connects to the same port
    // by that address.
    if (endpoint == Endpoint::WrongHost && address.host == "127.0.0.1")
        throw std::runtime_error(variable + " must use a host name that is not 127.0.0.1");
    if (endpoint == Endpoint::WrongHostControl)
        address.host = "127.0.0.1";

    return address;
}

std::string certificate(const std::string & file) {
#if defined(_WIN32)
    // A backslash, so that PrivateKeyFile=<path of client.pfx> is a path for the driver, never a common
    // name, also when CH_ODBC_TLS_TEST_CERTS has no backslash.
    return requiredEnv("CH_ODBC_TLS_TEST_CERTS") + "\\" + file;
#else
    return requiredEnv("CH_ODBC_TLS_TEST_CERTS") + "/" + file;
#endif
}

#if !defined(_WIN32)
// Started at the first use, for the rest of the process.
HybridOnlyServer & hybridOnlyServer() {
    static HybridOnlyServer server(
        endpointAddress(Endpoint::TestCA), certificate("server.crt"), certificate("server.key"), certificate("ca.crt"));
    return server;
}

// A file that is removed at the end of its scope.
class TemporaryFile {
public:
    explicit TemporaryFile(std::filesystem::path path) : path_(std::move(path)) {}
    ~TemporaryFile() {
        std::error_code ec;
        std::filesystem::remove(path_, ec);
    }
    TemporaryFile(const TemporaryFile &) = delete;
    TemporaryFile & operator=(const TemporaryFile &) = delete;
    const std::filesystem::path & path() const { return path_; }

private:
    std::filesystem::path path_;
};

// Sets OPENSSL_CONF to a configuration file with these groups in its system_default section, as a file of the host
// can have. The bundled OpenSSL of the driver reads the file when curl initializes it, at the first connection of the
// process.
std::unique_ptr<TemporaryFile> useOpenSSLGroups(const std::string & groups) {
    auto result = std::make_unique<TemporaryFile>(
        std::filesystem::temp_directory_path() / ("clickhouse-odbc-tls-it-" + randomHex() + ".cnf"));
    const auto & path = result->path();
    std::ofstream file(path);
    file << "openssl_conf = openssl_init\n"
            "[openssl_init]\n"
            "ssl_conf = ssl_sect\n"
            "[ssl_sect]\n"
            "system_default = system_default_sect\n"
            "[system_default_sect]\n"
            "Groups = " << groups << "\n";
    file.close();
    if (!file)
        throw std::runtime_error("Cannot write " + path.string());
    if (setenv("OPENSSL_CONF", path.c_str(), 1) != 0)
        throw std::runtime_error("Cannot set OPENSSL_CONF");
    return result;
}
#endif

// The reference to client.crt in the CurrentUser\MY store (Windows).
std::string storeReference() {
    return "CurrentUser\\MY\\" + requiredEnv("CH_ODBC_TLS_TEST_CLIENT_CERTIFICATE_THUMBPRINT");
}

std::string driverAttribute() {
#if defined(_WIN32)
    // The Windows Driver Manager finds a driver by its registered name, not by a path.
#    if defined(UNICODE)
    return "Driver={ClickHouse ODBC Driver (Unicode)}";
#    else
    return "Driver={ClickHouse ODBC Driver (ANSI)}";
#    endif
#else
    return "Driver={" CH_ODBC_TLS_TEST_DRIVER "}";
#endif
}

std::string connectionString(const TLSConnection & connection) {
    std::string result = driverAttribute();
    const auto address = endpointAddress(connection.endpoint);

    if (connection.server_and_port) {
        result += attribute("Server", address.host);
        result += attribute("Port", address.port);
    }
    else {
        result += attribute("Url", "https://" + address.host + ":" + address.port);
    }

    if (!connection.ssl_mode.empty())
        result += attribute("SSLMode", connection.ssl_mode);

    switch (connection.ca) {
        case CA::None:             break;
        case CA::TestCA:           result += attribute("CALocation", certificate("ca.crt")); break;
        case CA::OtherCAFile:      result += attribute("CALocation", certificate("other-ca.crt")); break;
        case CA::OtherCADirectory: result += attribute("CALocation", certificate("other-ca-dir")); break;
    }

    switch (connection.client_certificate) {
        case ClientCertificate::None:
            break;
        case ClientCertificate::Default:
#if defined(_WIN32)
            // The subject common name of client.crt (test/tls/gen-certs.sh).
            result += attribute("PrivateKeyFile", "clickhouse-odbc-test-client");
#else
            result += attribute("CertificateFile", certificate("client.crt"));
            result += attribute("PrivateKeyFile", certificate("client.key"));
#endif
            break;
        case ClientCertificate::StoreReference:
            result += attribute("PrivateKeyFile", storeReference());
            break;
        case ClientCertificate::StoreReferenceInCertificateFile:
            result += attribute("CertificateFile", storeReference());
            break;
        case ClientCertificate::PKCS12File:
            result += attribute("PrivateKeyFile", certificate("client.pfx"));
            break;
        case ClientCertificate::NameAndOtherCertificateFile:
            result += attribute("PrivateKeyFile", "clickhouse-odbc-test-client");
            result += attribute("CertificateFile", certificate("other-server.crt"));
            break;
    }

    if (connection.verify_early)
        result += attribute("VerifyConnectionEarly", "on");

    return result;
}

// A case at the endpoint of the other CA, which the client does not trust. The controls show that
// only the CA of the certificate makes the connection fail.
TLSCase untrustedCA(const std::string & name, const TLSConnection & connection) {
    std::vector<TLSConnection> controls;
#if defined(_WIN32)
    // The system store decides, and CALocation is ignored (README). So one control connects with the
    // same attributes to an endpoint with a certificate of the test CA, which is in the store, and one
    // does not verify the certificate of the same endpoint. With Server and Port, the trusted endpoint
    // is the one for 127.0.0.1: its port is not 443 or 8443, so that SSLMode still selects https.
    auto trusted_endpoint = connection;
    trusted_endpoint.endpoint = (connection.server_and_port ? Endpoint::WrongHostControl : Endpoint::TestCA);
    auto no_verification = connection;
    no_verification.ssl_mode = "allow";
    controls = {trusted_endpoint, no_verification};
#else
    // CALocation names the other CA.
    auto trusted_ca = connection;
    trusted_ca.ca = CA::OtherCAFile;
    controls = {trusted_ca};
#endif
    return TLSCase{name, connection, false, controls};
}

} // namespace

class TLSTest
    : public ClientTestWithParamBase<TLSCase>
{
public:
    TLSTest()
        : ClientTestWithParamBase<TLSCase>(/*skip_connect = */true)
    {
    }

protected:
    void disconnect() {
        if (hstmt) {
            ODBC_CALL_ON_STMT_THROW(hstmt, SQLFreeHandle(SQL_HANDLE_STMT, hstmt));
            hstmt = nullptr;
        }
        SQLDisconnect(hdbc);
    }

    void execute(const std::string & query) {
        auto encoded = fromUTF8<PTChar>(query);
        ODBC_CALL_ON_STMT_THROW(hstmt, SQLExecDirect(hstmt, ptcharCast(encoded.data()), SQL_NTS));
        ODBC_CALL_ON_STMT_THROW(hstmt, SQLFreeStmt(hstmt, SQL_CLOSE));
    }

#if defined(_WIN32)
    // A registered driver name can name another build of the driver (an installed driver, another
    // build type). The Driver Manager must have loaded the driver of this build.
    void expectDriverOfThisBuild() {
        const std::filesystem::path expected(CH_ODBC_TLS_TEST_DRIVER);
        const HMODULE module = GetModuleHandleW(expected.filename().c_str());
        ASSERT_NE(module, nullptr) << expected.filename() << " is not loaded";
        std::wstring loaded(32768, L'\0');
        const auto size = GetModuleFileNameW(module, loaded.data(), static_cast<DWORD>(loaded.size()));
        ASSERT_GT(size, 0u) << "GetModuleFileNameW() failed";
        loaded.resize(size);
        std::error_code ec;
        EXPECT_TRUE(std::filesystem::equivalent(loaded, expected, ec))
            << "The Driver Manager loaded " << std::filesystem::path(loaded) << ", not " << expected
            << (ec ? " (" + ec.message() + ")" : std::string());
    }
#endif

    // The number of queries in system.query_log that contain `<prefix><id>`. The query itself does
    // not contain that text, so it does not find itself.
    std::string queriesInLog(const std::string & prefix, const std::string & id) {
        return singleStringQuery(
            "SELECT count() FROM system.query_log WHERE position(query, concat('" + prefix + "', '" + id + "')) > 0")
            .value_or("<no rows>");
    }
};

TEST_P(TLSTest, Query) {
    const auto & test_case = GetParam();
    const auto id = randomHex();
    const auto marker = "tls_it_case_" + id;

#if !defined(_WIN32)
    // OpenSSL reads OPENSSL_CONF at its first use in the process.
    static int cases_in_this_process = 0;
    ++cases_in_this_process;
    std::unique_ptr<TemporaryFile> openssl_configuration;
    if (!test_case.openssl_groups.empty()) {
        ASSERT_EQ(cases_in_this_process, 1)
            << "OpenSSL reads its configuration once in a process: run this case in a process of its own (its ctest entry)";
        openssl_configuration = useOpenSSLGroups(test_case.openssl_groups);
    }
#endif

    for (std::size_t i = 0; i < test_case.controls.size(); ++i) {
        const auto control_marker = "tls_it_control_" + std::to_string(i) + "_" + id;
        connect(connectionString(test_case.controls[i]));
        ASSERT_EQ(singleStringQuery("SELECT '" + control_marker + "'").value_or("<no rows>"), control_marker)
            << "Control connection " << i << " does not work";
        disconnect();
    }

    const auto refused_at_connect =
        !test_case.connects && (test_case.connection.verify_early || test_case.refused_at_connect);
    auto connection_string = fromUTF8<PTChar>(connectionString(test_case.connection));
    const auto rc = SQLDriverConnect(
        hdbc, NULL, ptcharCast(connection_string.data()), SQL_NTS, NULL, 0, NULL, SQL_DRIVER_NOPROMPT);

    // The SQLSTATE of a refusal is not checked: the driver reports HY000 for all transport errors (#606).
    if (refused_at_connect) {
        ASSERT_EQ(rc, SQL_ERROR) << "The connection was not refused at connect";
    }
    else {
        ODBC_CALL_ON_DBC_THROW(hdbc, rc);
        ODBC_CALL_ON_DBC_THROW(hdbc, SQLAllocHandle(SQL_HANDLE_STMT, hdbc, &hstmt));

        const auto query = "SELECT '" + marker + "'";
        if (test_case.connects) {
            EXPECT_EQ(singleStringQuery(query).value_or("<no rows>"), marker);
        }
        else {
            auto encoded = fromUTF8<PTChar>(query);
            ASSERT_EQ(SQLExecDirect(hstmt, ptcharCast(encoded.data()), SQL_NTS), SQL_ERROR) << "The connection was not refused";
        }
    }

    disconnect();

#if !defined(_WIN32)
    // The handshakes of the case with HybridOnlyServer (its controls do not connect to it).
    if (test_case.connection.endpoint == Endpoint::HybridOnly) {
        const auto handshakes = hybridOnlyServer().handshakes();
        EXPECT_TRUE(handshakes.errors.empty()) << "HybridOnlyServer: " << ::testing::PrintToString(handshakes.errors);
        ASSERT_FALSE(handshakes.first_key_shares.empty()) << "No ClientHello reached HybridOnlyServer";
        if (test_case.connects) {
            // A first key share of another group gets a HelloRetryRequest, and then X25519MLKEM768 too.
            for (const auto group : handshakes.first_key_shares) {
                EXPECT_EQ(group, x25519mlkem768_code_point)
                    << "The first key share of a ClientHello is not X25519MLKEM768: group 0x" << std::hex << group;
            }
            EXPECT_EQ(handshakes.failed, 0);
            EXPECT_EQ(handshakes.groups, std::vector<std::string>(handshakes.groups.size(), "X25519MLKEM768"));
        }
        else {
            // The driver offered X25519 only, so the handshake refused the connection, not a later step.
            for (const auto group : handshakes.first_key_shares) {
                EXPECT_EQ(group, x25519_code_point)
                    << "The OpenSSL configuration of the case does not reach the driver: first key share 0x" << std::hex << group;
            }
            EXPECT_GT(handshakes.failed, 0) << "No handshake with HybridOnlyServer failed";
            EXPECT_TRUE(handshakes.groups.empty()) << "Handshakes with HybridOnlyServer completed: " << ::testing::PrintToString(handshakes.groups);
        }
    }
#endif

    // Which queries reached the server, from system.query_log, through the test CA endpoint.
    connect(connectionString({.endpoint = Endpoint::TestCA, .ca = CA::TestCA}));
#if defined(_WIN32)
    expectDriverOfThisBuild();
#endif
    execute("SYSTEM FLUSH LOGS");

    // Each control reached this server, not another one.
    for (std::size_t i = 0; i < test_case.controls.size(); ++i) {
        EXPECT_NE(queriesInLog("tls_it_control_" + std::to_string(i) + "_", id), "0")
            << "The query of control connection " << i << " is not in system.query_log";
    }

    if (!refused_at_connect) {
        if (test_case.connects)
            EXPECT_NE(queriesInLog("tls_it_case_", id), "0") << "The query is not in system.query_log";
        else
            EXPECT_EQ(queriesInLog("tls_it_case_", id), "0") << "The query of a refused connection reached the server";
    }
}

namespace {

std::vector<TLSCase> tlsCases() {
    std::vector<TLSCase> cases = {
#if !defined(_WIN32)
        // CALocation, with the other CA: it is never in the system store.
        TLSCase{"CALocationFile",
            {.endpoint = Endpoint::OtherCA, .ca = CA::OtherCAFile}, true},
        TLSCase{"CALocationFileRequire",
            {.endpoint = Endpoint::OtherCA, .ssl_mode = "require", .ca = CA::OtherCAFile}, true},
        TLSCase{"CALocationDirectory",
            {.endpoint = Endpoint::OtherCA, .ca = CA::OtherCADirectory}, true},
#endif

        // No CALocation: the system store (needs ca.crt there).
        TLSCase{"SystemStore",
            {.endpoint = Endpoint::TestCA}, true},

        // A certificate of a CA that is not trusted.
        untrustedCA("UntrustedCA",
            {.endpoint = Endpoint::OtherCA, .ca = CA::TestCA}),
        untrustedCA("UntrustedCANoCALocation",
            {.endpoint = Endpoint::OtherCA}),
        untrustedCA("UntrustedCAPrefer",
            {.endpoint = Endpoint::OtherCA, .ssl_mode = "prefer", .ca = CA::TestCA}),
        untrustedCA("UntrustedCARequire",
            {.endpoint = Endpoint::OtherCA, .ssl_mode = "require", .ca = CA::TestCA}),
        untrustedCA("UntrustedCAVerifyConnectionEarly",
            {.endpoint = Endpoint::OtherCA, .ca = CA::TestCA, .verify_early = true}),
        TLSCase{"UntrustedCAAllow",
            {.endpoint = Endpoint::OtherCA, .ssl_mode = "allow"}, true},

        // Server and Port with SSLMode, no Url: the port is not 443 or 8443, so only SSLMode makes it
        // https. The controls connect only with TLS.
        untrustedCA("UntrustedCAServerAndPort",
            {.endpoint = Endpoint::OtherCA, .ssl_mode = "require", .ca = CA::TestCA, .server_and_port = true}),

        // A certificate for another host name. The controls use the name in the certificate (the chain is
        // trusted), and the same name with SSLMode=allow (the name reaches the endpoint).
        TLSCase{"HostNameMismatch",
            {.endpoint = Endpoint::WrongHost, .ca = CA::TestCA}, false,
            {TLSConnection{.endpoint = Endpoint::WrongHostControl, .ca = CA::TestCA},
             TLSConnection{.endpoint = Endpoint::WrongHost, .ssl_mode = "allow", .ca = CA::TestCA}}},
        TLSCase{"HostNameMismatchPrefer",
            {.endpoint = Endpoint::WrongHost, .ssl_mode = "prefer", .ca = CA::TestCA}, false,
            {TLSConnection{.endpoint = Endpoint::WrongHostControl, .ssl_mode = "prefer", .ca = CA::TestCA},
             TLSConnection{.endpoint = Endpoint::WrongHost, .ssl_mode = "allow", .ca = CA::TestCA}}},
        TLSCase{"HostNameMismatchRequire",
            {.endpoint = Endpoint::WrongHost, .ssl_mode = "require", .ca = CA::TestCA}, false,
            {TLSConnection{.endpoint = Endpoint::WrongHostControl, .ssl_mode = "require", .ca = CA::TestCA},
             TLSConnection{.endpoint = Endpoint::WrongHost, .ssl_mode = "allow", .ca = CA::TestCA}}},
        TLSCase{"HostNameMismatchAllow",
            {.endpoint = Endpoint::WrongHost, .ssl_mode = "allow"}, true},

        // An endpoint that requires a client certificate. The control presents one.
        TLSCase{"ClientCertificate",
            {.endpoint = Endpoint::ClientCertificate, .ca = CA::TestCA, .client_certificate = ClientCertificate::Default}, true},
        TLSCase{"NoClientCertificate",
            {.endpoint = Endpoint::ClientCertificate, .ca = CA::TestCA}, false,
            {TLSConnection{.endpoint = Endpoint::ClientCertificate, .ca = CA::TestCA, .client_certificate = ClientCertificate::Default}}},

#if !defined(_WIN32)
        // A server that accepts only X25519MLKEM768: the driver offers it with the default groups of the bundled
        // OpenSSL, and sends its key share first. With Groups = X25519 in the OpenSSL configuration the driver is
        // refused, and the control shows that it still connects to a server that accepts X25519.
        TLSCase{"HybridOnly",
            {.endpoint = Endpoint::HybridOnly, .ca = CA::TestCA}, true, {},
            /* refused_at_connect = */ false, /* openssl_groups = */ "DEFAULT"},
        TLSCase{"HybridOnlyGroupsX25519",
            {.endpoint = Endpoint::HybridOnly, .ca = CA::TestCA}, false,
            {TLSConnection{.endpoint = Endpoint::TestCA, .ca = CA::TestCA}},
            /* refused_at_connect = */ false, /* openssl_groups = */ "X25519"},
#endif

#if defined(_WIN32)
        // CALocation is ignored (README): a CA in CALocation is not trusted, and does not replace the
        // system store (the control at the endpoint of the test CA connects).
        untrustedCA("CALocationIgnored",
            {.endpoint = Endpoint::OtherCA, .ca = CA::OtherCAFile}),

        // The other forms of PrivateKeyFile (README): a reference to the certificate in the store, and a
        // PKCS#12 file, which is not supported. The control names the certificate by its common name.
        // The PKCS#12 case must be refused at connect, where the driver checks the value: a refusal at
        // the query could also come from curl, which cannot open client.pfx without its password.
        // CertificateFile is ignored: the client presents the certificate of PrivateKeyFile, not the
        // file, and a store reference in CertificateFile presents no certificate (the control has the
        // same reference in PrivateKeyFile).
        TLSCase{"ClientCertificateStoreReference",
            {.endpoint = Endpoint::ClientCertificate, .client_certificate = ClientCertificate::StoreReference}, true},
        TLSCase{"CertificateFileIgnored",
            {.endpoint = Endpoint::ClientCertificate, .client_certificate = ClientCertificate::NameAndOtherCertificateFile}, true},
        TLSCase{"CertificateFileStoreReferenceIgnored",
            {.endpoint = Endpoint::ClientCertificate, .client_certificate = ClientCertificate::StoreReferenceInCertificateFile}, false,
            {TLSConnection{.endpoint = Endpoint::ClientCertificate, .client_certificate = ClientCertificate::StoreReference}}},
        TLSCase{"ClientCertificatePKCS12File",
            {.endpoint = Endpoint::ClientCertificate, .client_certificate = ClientCertificate::PKCS12File}, false,
            {TLSConnection{.endpoint = Endpoint::ClientCertificate, .client_certificate = ClientCertificate::Default}},
            /* refused_at_connect = */ true},
#endif
    };
    return cases;
}

} // namespace

INSTANTIATE_TEST_SUITE_P(
    TLS,
    TLSTest,
    ::testing::ValuesIn(tlsCases()),
    [] (const auto & param_info) {
        return param_info.param.name;
    }
);
