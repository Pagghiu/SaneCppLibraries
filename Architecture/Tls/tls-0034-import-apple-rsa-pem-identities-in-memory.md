# TLS-0034: Import RSA PEM server identities in memory on Apple

Status: Accepted for Draft.

The same leaf-first PEM certificate input and unencrypted PKCS#8 RSA private
key used on Linux should work for Secure Transport and Network.framework.
Keep PKCS#12 as a separate option; reject mixed input. No file IO, keychain
lookup, keychain import, interactive prompt or provider fallback is required.

Restrict certificate envelopes before SecItemImport with no destination
keychain. Check the returned types and count. For private keys accept a
bounded version-zero RSA PrivateKeyInfo wrapper without optional attributes.
Decode into an 8 KiB transient buffer, clear it on every exit and pass the
inner PKCS#1 representation to SecKeyCreateWithData. Security.framework
owns key parsing and SecIdentityCreate checks the leaf/key pairing.

Secure Transport takes the identity followed by intermediates. The separate
Network.framework adapter wraps the identity with its certificate chain and
retains that chain through identity close. Neither changes client trust.

Windows remains governed by TLS-0015. In an ARM64 Windows probe an unnamed
Software KSP PKCS#8 import succeeded and its public key matched the leaf.
With CERT_NCRYPT_KEY_HANDLE_PROP_ID in a memory store, AcquireCredentialsHandle
returned SEC_E_NO_CREDENTIALS for both 1.2 and 1.3. This is not a reason to
persist keys automatically. See [Microsoft's ephemeral key note](https://learn.microsoft.com/en-us/dotnet/core/extensions/sslstream-troubleshooting#handshake-failed-with-ephemeral-keys).
