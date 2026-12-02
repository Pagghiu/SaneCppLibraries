// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <openssl/err.h>
#include <openssl/ssl.h>
#include <unistd.h>

namespace
{
void check(bool success, const char* expression)
{
    if (success)
        return;
    std::fprintf(stderr, "OpenSSL assertion failed: %s\n", expression);
    ERR_print_errors_fp(stderr);
    std::exit(1);
}
#define REQUIRE(expression) check((expression), #expression)

struct Updates
{
    int requested = 0;
    int replied   = 0;
};

void onMessage(int writing, int, int type, const void* data, size_t size, SSL*, void* argument)
{
    const auto* message = static_cast<const unsigned char*>(data);
    if (type != SSL3_RT_HANDSHAKE or size == 0 or message[0] != SSL3_MT_KEY_UPDATE)
        return;
    auto& updates = *static_cast<Updates*>(argument);
    REQUIRE(size == 5 and message[4] == (writing ? SSL_KEY_UPDATE_REQUESTED : SSL_KEY_UPDATE_NOT_REQUESTED));
    if (writing)
        ++updates.requested;
    else
        ++updates.replied;
}

void readExact(unsigned char* output, size_t size)
{
    while (size)
    {
        const auto count = read(STDIN_FILENO, output, size);
        REQUIRE(count > 0);
        output += count;
        size -= static_cast<size_t>(count);
    }
}
} // namespace

int main(int argc, char** argv)
{
    if (argc != 2 and argc != 4)
        return 2;
    std::signal(SIGPIPE, SIG_IGN);
    const bool server  = argc == 4;
    SSL_CTX*   context = SSL_CTX_new(TLS_method());
    REQUIRE(context);
    SSL_CTX_clear_options(context, SSL_OP_IGNORE_UNEXPECTED_EOF);
    REQUIRE(SSL_CTX_set_min_proto_version(context, TLS1_3_VERSION) == 1);
    REQUIRE(SSL_CTX_set_max_proto_version(context, TLS1_3_VERSION) == 1);
    REQUIRE(SSL_CTX_set_ciphersuites(context, argv[1]) == 1);
    REQUIRE(SSL_CTX_set_num_tickets(context, 2) == 1);
    if (server)
    {
        REQUIRE(SSL_CTX_use_certificate_file(context, argv[2], SSL_FILETYPE_PEM) == 1);
        REQUIRE(SSL_CTX_use_PrivateKey_file(context, argv[3], SSL_FILETYPE_PEM) == 1);
    }
    else
    {
        unsigned char length[2], leaf[16384];
        readExact(length, sizeof(length));
        const size_t size = 256 * length[0] + length[1];
        REQUIRE(size > 0 and size <= sizeof(leaf));
        readExact(leaf, size);
        const unsigned char* cursor      = leaf;
        X509*                certificate = d2i_X509(nullptr, &cursor, static_cast<long>(size));
        REQUIRE(certificate and cursor == leaf + size);
        REQUIRE(X509_STORE_add_cert(SSL_CTX_get_cert_store(context), certificate) == 1);
        SSL_CTX_set_verify(context, SSL_VERIFY_PEER, nullptr);
        X509_free(certificate);
    }

    Updates updates;
    SSL*    tls = SSL_new(context);
    REQUIRE(tls and SSL_set_fd(tls, STDIN_FILENO) == 1);
    SSL_set_msg_callback(tls, onMessage);
    SSL_set_msg_callback_arg(tls, &updates);
    if (not server)
    {
        REQUIRE(SSL_set1_host(tls, "localhost") == 1);
        REQUIRE(SSL_set_tlsext_host_name(tls, "localhost") == 1);
    }
    REQUIRE((server ? SSL_accept(tls) : SSL_connect(tls)) == 1);
    REQUIRE(SSL_version(tls) == TLS1_3_VERSION and std::strcmp(SSL_get_cipher_name(tls), argv[1]) == 0);
    for (int round = 0; round < 3; ++round)
    {
        if (round)
        {
            REQUIRE(SSL_key_update(tls, SSL_KEY_UPDATE_REQUESTED) == 1);
            REQUIRE(SSL_do_handshake(tls) == 1);
        }
        const char sent = static_cast<char>('A' + round);
        char       echo = 0;
        REQUIRE(SSL_write(tls, &sent, 1) == 1);
        REQUIRE(SSL_read(tls, &echo, 1) == 1 and echo == sent);
        REQUIRE(updates.requested == round and updates.replied == round);
    }
    REQUIRE(SSL_shutdown(tls) >= 0);
    char      trailing;
    const int count = SSL_read(tls, &trailing, 1);
    REQUIRE(count == 0 and SSL_get_error(tls, count) == SSL_ERROR_ZERO_RETURN);
    REQUIRE(updates.requested == 2 and updates.replied == 2);
    std::printf("OpenSSL %s %s PASS (two ordered reciprocal KeyUpdates, authenticated close)\n",
                server ? "server" : "client", argv[1]);
    SSL_free(tls);
    SSL_CTX_free(context);
}
