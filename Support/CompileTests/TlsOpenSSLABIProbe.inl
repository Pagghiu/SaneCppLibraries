// OpenSSL is a runtime-loaded Tls provider on Apple and Linux platforms.

#include <openssl/bio.h>
#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/ssl.h>
#include <openssl/x509.h>

SC_TLS_ABI_EXPECT(TLS_client_method, const SSL_METHOD* (*)());
SC_TLS_ABI_EXPECT(TLS_server_method, const SSL_METHOD* (*)());
SC_TLS_ABI_EXPECT(SSL_CTX_new, SSL_CTX* (*)(const SSL_METHOD*));
SC_TLS_ABI_EXPECT(SSL_CTX_free, void (*)(SSL_CTX*));
SC_TLS_ABI_EXPECT(SSL_CTX_ctrl, long (*)(SSL_CTX*, int, long, void*));
SC_TLS_ABI_EXPECT(SSL_CTX_set_verify, void (*)(SSL_CTX*, int, SSL_verify_cb));
SC_TLS_ABI_EXPECT(SSL_CTX_set_default_verify_paths, int (*)(SSL_CTX*));
SC_TLS_ABI_EXPECT(SSL_CTX_load_verify_locations, int (*)(SSL_CTX*, const char*, const char*));
SC_TLS_ABI_EXPECT(SSL_CTX_use_certificate, int (*)(SSL_CTX*, X509*));
SC_TLS_ABI_EXPECT(SSL_CTX_use_PrivateKey, int (*)(SSL_CTX*, EVP_PKEY*));
SC_TLS_ABI_EXPECT(SSL_CTX_check_private_key, int (*)(const SSL_CTX*));
SC_TLS_ABI_EXPECT(SSL_CTX_get_cert_store, X509_STORE* (*)(const SSL_CTX*));
SC_TLS_ABI_EXPECT(X509_STORE_add_cert, int (*)(X509_STORE*, X509*));
SC_TLS_ABI_EXPECT(SSL_CTX_callback_ctrl, long (*)(SSL_CTX*, int, void (*)(void)));
SC_TLS_ABI_EXPECT(SSL_CTX_set_alpn_protos, int (*)(SSL_CTX*, const unsigned char*, unsigned int));
SC_TLS_ABI_EXPECT(SSL_CTX_set_alpn_select_cb, void (*)(SSL_CTX*, SSL_CTX_alpn_select_cb_func, void*));
SC_TLS_ABI_EXPECT(SSL_new, SSL* (*)(SSL_CTX*));
SC_TLS_ABI_EXPECT(SSL_free, void (*)(SSL*));
SC_TLS_ABI_EXPECT(SSL_set_SSL_CTX, SSL_CTX* (*)(SSL*, SSL_CTX*));
SC_TLS_ABI_EXPECT(SSL_get_servername, const char* (*)(const SSL*, int));
SC_TLS_ABI_EXPECT(SSL_set_bio, void (*)(SSL*, BIO*, BIO*));
SC_TLS_ABI_EXPECT(SSL_set_connect_state, void (*)(SSL*));
SC_TLS_ABI_EXPECT(SSL_set_accept_state, void (*)(SSL*));
SC_TLS_ABI_EXPECT(SSL_do_handshake, int (*)(SSL*));
SC_TLS_ABI_EXPECT(SSL_get_error, int (*)(const SSL*, int));
SC_TLS_ABI_EXPECT(SSL_is_init_finished, int (*)(const SSL*));
SC_TLS_ABI_EXPECT(SSL_read, int (*)(SSL*, void*, int));
SC_TLS_ABI_EXPECT(SSL_write, int (*)(SSL*, const void*, int));
SC_TLS_ABI_EXPECT(SSL_shutdown, int (*)(SSL*));
SC_TLS_ABI_EXPECT(SSL_get_version, const char* (*)(const SSL*));
SC_TLS_ABI_EXPECT(SSL_get0_alpn_selected, void (*)(const SSL*, const unsigned char**, unsigned int*));
SC_TLS_ABI_EXPECT(SSL_get_current_cipher, const SSL_CIPHER* (*)(const SSL*));
SC_TLS_ABI_EXPECT(SSL_CIPHER_get_name, const char* (*)(const SSL_CIPHER*));
SC_TLS_ABI_EXPECT(SSL_set1_host, int (*)(SSL*, const char*));
SC_TLS_ABI_EXPECT(SSL_ctrl, long (*)(SSL*, int, long, void*));
SC_TLS_ABI_EXPECT(BIO_s_mem, const BIO_METHOD* (*)());
SC_TLS_ABI_EXPECT(BIO_new, BIO* (*)(const BIO_METHOD*));
SC_TLS_ABI_EXPECT(BIO_read, int (*)(BIO*, void*, int));
SC_TLS_ABI_EXPECT(BIO_write, int (*)(BIO*, const void*, int));
SC_TLS_ABI_EXPECT(BIO_ctrl, long (*)(BIO*, int, long, void*));
SC_TLS_ABI_EXPECT(BIO_free, int (*)(BIO*));
SC_TLS_ABI_EXPECT(BIO_new_mem_buf, BIO* (*)(const void*, int));
SC_TLS_ABI_EXPECT(PEM_read_bio_X509, X509* (*)(BIO*, X509**, pem_password_cb*, void*));
SC_TLS_ABI_EXPECT(PEM_read_bio_PrivateKey, EVP_PKEY* (*)(BIO*, EVP_PKEY**, pem_password_cb*, void*));
static_assert(TlsABISame<pem_password_cb*, int (*)(char*, int, int, void*)>::value, "PEM password callback ABI");
SC_TLS_ABI_EXPECT(X509_free, void (*)(X509*));
SC_TLS_ABI_EXPECT(EVP_PKEY_free, void (*)(EVP_PKEY*));
SC_TLS_ABI_EXPECT(ERR_clear_error, void (*)());

static_assert(SSL_ERROR_WANT_READ == 2, "SSL_ERROR_WANT_READ value");
static_assert(SSL_ERROR_WANT_WRITE == 3, "SSL_ERROR_WANT_WRITE value");
static_assert(SSL_ERROR_ZERO_RETURN == 6, "SSL_ERROR_ZERO_RETURN value");
static_assert(SSL_VERIFY_PEER == 1, "SSL_VERIFY_PEER value");
static_assert(SSL_VERIFY_FAIL_IF_NO_PEER_CERT == 2, "SSL_VERIFY_FAIL_IF_NO_PEER_CERT value");
static_assert(BIO_CTRL_PENDING == 10, "BIO_CTRL_PENDING value");
static_assert(TLSEXT_NAMETYPE_host_name == 0, "TLSEXT_NAMETYPE_host_name value");
static_assert(SSL_TLSEXT_ERR_OK == 0, "SSL_TLSEXT_ERR_OK value");
static_assert(SSL_TLSEXT_ERR_NOACK == 3, "SSL_TLSEXT_ERR_NOACK value");
static_assert(SSL_TLSEXT_ERR_ALERT_WARNING == 1, "SSL_TLSEXT_ERR_ALERT_WARNING value");
static_assert(SSL_CTRL_SET_TLSEXT_HOSTNAME == 55, "SSL_CTRL_SET_TLSEXT_HOSTNAME value");
static_assert(SSL_CTRL_EXTRA_CHAIN_CERT == 14, "SSL_CTRL_EXTRA_CHAIN_CERT value");
static_assert(SSL_CTRL_SET_MIN_PROTO_VERSION == 123, "SSL_CTRL_SET_MIN_PROTO_VERSION value");
static_assert(SSL_CTRL_SET_MAX_PROTO_VERSION == 124, "SSL_CTRL_SET_MAX_PROTO_VERSION value");
