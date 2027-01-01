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
const exchanges = process.env.SC_HTTPS_NETWORK_REPEAT === '1' ? 100 : 1;
const fixture = readFileSync('Tests/Libraries/Tls/TlsTestPkcs12.h', 'utf8');
const certificate = new X509Certificate(fixture.split('ApiLocalhostPkcs12Certificate[] = R"(')[1].split(')"')[0]);
if (Date.parse(certificate.validTo) - Date.now() < 60 * 86400000) {
    console.warn('::warning::Renew the api.localhost certificate and PKCS#12 fixture before ' + certificate.validTo);
}
const encoded = fixture.split('ApiLocalhostPkcs12Base64[] = R"(')[1].split(')"')[0];
let requests = 0;
let handshakes = 0;
let requestConnection;
let responseConnection;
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
    assert.equal(req.headers.connection?.toLowerCase() ?? 'keep-alive', requestConnection);
    res.writeHead(200, {'Content-Length': 11, Connection: responseConnection});
    res.end('INDEPENDENT');
});
server.keepAliveTimeout = 0; // The client's watchdog bounds the exchange.
server.on('secureConnection', socket => {
    ++handshakes;
    assert.equal(socket.getProtocol(), 'TLSv1.3');
    assert.equal(socket.alpnProtocol, 'http/1.1');
});
server.on('tlsClientError', error => console.error('Network HTTPS peer:', error.message));

async function exchange(request, response) {
    requestConnection = request;
    responseConnection = response;
    const section = request === 'close'
        ? 'Network framework client verifies independent TLS13 server'
        : 'Network framework client requests keep-alive from independent TLS13 server';
    const before = requests;
    console.log(`${config}: ${section}, server Connection: ${response}`);
    const client = spawn('./SC.sh', ['build', 'run', 'SCTlsNetworkTest', config, '--',
        '--test', 'HttpsTest', '--test-section', section,
        '--port-offset', offset], {stdio: 'inherit'});
    const [code, signal] = await once(client, 'exit');
    assert.equal(code, 0, `Network HTTPS client failed: exit=${code}, signal=${signal}, handshakes=${handshakes}, requests=${requests}`);
    assert.equal(requests, before + exchanges);
    assert.equal(handshakes, requests);
}

server.listen(port, '127.0.0.1');
await once(server, 'listening');
try {
    await exchange('close', 'close');
    await exchange('keep-alive', 'close'); // The server can decline reuse.
    await exchange('keep-alive', 'keep-alive');
} finally {
    server.close();
    server.closeAllConnections();
}
