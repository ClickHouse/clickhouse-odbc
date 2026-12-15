// The ClientHello of a new SSL_CTX of the bundled OpenSSL, for tls_handshake_it.cpp: its reference. This program runs
// no driver code, and the test starts it with the environment that the test program got from its parent, so a setting
// that the driver code makes for its process (an OpenSSL configuration that it loads, or an OPENSSL_CONF that it sets)
// cannot change it. It loads the OpenSSL configuration as each process does (OPENSSL_CONF, else the default file of the
// bundled OpenSSL). The ClientHello goes to a memory BIO, not to a server.
//
// Output, on stdout:
//   client_hello <the handshake message, in hex>
//   hybrid_group <1 if the bundled OpenSSL has the group X25519MLKEM768, whatever the configuration says, else 0>

#include <openssl/bio.h>
#include <openssl/ssl.h>

#include <cstddef>
#include <cstdio>
#include <memory>
#include <vector>

namespace {

std::vector<unsigned char> client_hello;

void onMessage(int write_p, int, int content_type, const void * buf, std::size_t len, SSL *, void *) {
    const auto * data = static_cast<const unsigned char *>(buf);
    if (write_p && content_type == SSL3_RT_HANDSHAKE && len > 0 && data[0] == SSL3_MT_CLIENT_HELLO && client_hello.empty())
        client_hello.assign(data, data + len);
}

} // namespace

int main() {
    std::unique_ptr<SSL_CTX, decltype(&SSL_CTX_free)> context(SSL_CTX_new(TLS_client_method()), &SSL_CTX_free);
    if (!context) {
        std::fprintf(stderr, "SSL_CTX_new() failed\n");
        return 1;
    }
    SSL_CTX_set_msg_callback(context.get(), onMessage);

    std::unique_ptr<SSL, decltype(&SSL_free)> ssl(SSL_new(context.get()), &SSL_free);
    BIO * read_bio = BIO_new(BIO_s_mem());
    BIO * write_bio = BIO_new(BIO_s_mem());
    if (!ssl || !read_bio || !write_bio) {
        BIO_free(read_bio);
        BIO_free(write_bio);
        std::fprintf(stderr, "SSL_new() or BIO_new() failed\n");
        return 1;
    }
    SSL_set_bio(ssl.get(), read_bio, write_bio);
    SSL_set_connect_state(ssl.get());
    SSL_do_handshake(ssl.get()); // sends the ClientHello, then waits for the server, which never answers
    if (client_hello.empty()) {
        std::fprintf(stderr, "no ClientHello\n");
        return 1;
    }

    std::unique_ptr<SSL_CTX, decltype(&SSL_CTX_free)> probe(SSL_CTX_new(TLS_client_method()), &SSL_CTX_free);
    const bool hybrid_group = probe && SSL_CTX_set1_groups_list(probe.get(), "X25519MLKEM768") == 1;

    std::printf("client_hello ");
    for (const auto byte : client_hello)
        std::printf("%02x", static_cast<unsigned>(byte));
    std::printf("\nhybrid_group %d\n", hybrid_group ? 1 : 0);
    return std::fflush(stdout) == 0 ? 0 : 1;
}
