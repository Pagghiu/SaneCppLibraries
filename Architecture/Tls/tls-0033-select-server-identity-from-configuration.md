# TLS-0033: Select server identity from configuration

Status: Accepted for Draft.

Applications should not select a provider at compile time merely to populate
server options. TlsServerIdentity describes one borrowed configuration:
certificate and private key, archive and optional password, or leaf and
key name with optional intermediates. TlsServerOptions::setIdentity checks
the combination before replacing the default identity. It leaves protocol,
trust and SNI policy intact and does not add storage to the connection.

Keep the existing provider fields for source compatibility. Native setup
remains responsible for format and provider compatibility, key access and
certificate validation. Unsupported inputs fail rather than triggering
conversion, persistent key import or provider fallback. File handling and
secret retrieval stay in the application.
