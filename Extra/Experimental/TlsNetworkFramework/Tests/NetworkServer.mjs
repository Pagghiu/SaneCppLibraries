// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT

import assert from 'node:assert/strict';
import {spawn} from 'node:child_process';
import {X509Certificate} from 'node:crypto';
import {once} from 'node:events';
import {readFileSync} from 'node:fs';
import {createServer} from 'node:https';

const [config, offset] = process.argv.slice(2);
const port = 9072 + Number(offset);
const fixture = readFileSync('Tests/Libraries/Tls/TlsTestPkcs12.h', 'utf8');
const certificate = new X509Certificate(fixture.split('ApiLocalhostPkcs12Certificate[] = R"(')[1].split(')"')[0]);
if (Date.parse(certificate.validTo) - Date.now() < 60 * 86400000) {
    console.warn('::warning::Renew the api.localhost certificate and PKCS#12 fixture before ' + certificate.validTo);
}
const encoded = fixture.split('ApiLocalhostPkcs12Base64[] = R"(')[1].split(')"')[0];
let requests = 0;
const server = createServer({
    pfx: Buffer.from(encoded, 'base64'), passphrase: 'test',
    minVersion: 'TLSv1.3', maxVersion: 'TLSv1.3', ALPNProtocols: ['http/1.1']
}, (req, res) => {
    assert.equal(req.socket.getProtocol(), 'TLSv1.3');
    assert.equal(req.socket.alpnProtocol, 'http/1.1');
    assert.equal(req.socket.servername, 'api.localhost');
    assert.equal(req.headers.host, 'api.localhost:' + port);
    assert.equal(req.httpVersion, '1.1');
    assert.equal(req.method, 'GET');
    assert.equal(req.url, '/');
    ++requests;
    // Let the client verify the complete response and initiate teardown.
    // This test checks TLS metadata, not concurrent peer shutdown.
    assert.notEqual(req.headers.connection?.toLowerCase(), 'close');
    res.writeHead(200, {'Content-Length': 11});
    res.end('INDEPENDENT');
});
server.keepAliveTimeout = 0; // The client's watchdog bounds the exchange.
server.on('tlsClientError', error => console.error('Network HTTPS peer:', error.message));

server.listen(port, '127.0.0.1');
await once(server, 'listening');
try {
    const client = spawn('./SC.sh', ['build', 'run', 'SCTlsNetworkTest', config, '--',
        '--test', 'HttpsTest', '--test-section', 'Network framework client verifies independent TLS13 server',
        '--port-offset', offset], {stdio: 'inherit'});
    const [code, signal] = await once(client, 'exit');
    assert.equal(code, 0, `Network HTTPS client failed: exit=${code}, signal=${signal}, requests=${requests}`);
    assert.equal(requests, 1);
} finally {
    server.close();
    server.closeAllConnections();
}
