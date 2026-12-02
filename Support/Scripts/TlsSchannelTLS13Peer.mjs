// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
import tls from 'node:tls';
import { readFileSync } from 'node:fs';
if (process.argv.length !== 4) throw new Error('Loopback tunnel port and public root PEM required');
const port = Number(process.argv[2]);
if (!Number.isInteger(port) || port < 1024 || port > 65535) throw new Error('Invalid port');
const request = Buffer.from('SC-TLS13-REQUEST\n');
const expected = Buffer.from('SC-TLS13-RESPONSE\n');
let bytes = Buffer.alloc(0);
let authenticated = false;
let ended = false;
const socket = tls.connect({ host: '127.0.0.1', port, servername: 'localhost', ca: readFileSync(process.argv[3]),
    rejectUnauthorized: true, minVersion: 'TLSv1.3', maxVersion: 'TLSv1.3' });
const watchdog = setTimeout(() => socket.destroy(new Error('Independent peer deadline')), 10000);
socket.on('secureConnect', () => {
    if (!socket.authorized || socket.getProtocol() !== 'TLSv1.3') return socket.destroy(new Error('Unauthenticated/wrong protocol'));
    authenticated = true;
    socket.write(request);
});
socket.on('data', data => {
    bytes = Buffer.concat([bytes, data]);
    if (bytes.length > expected.length) return socket.destroy(new Error('Unexpected response length'));
    if (bytes.length === expected.length) {
        if (!bytes.equals(expected)) return socket.destroy(new Error('Unexpected response bytes'));
        socket.end();
    }
});
socket.on('end', () => { ended = true; });
socket.on('error', error => { console.error(error.message); process.exitCode = 1; });
socket.on('close', hadError => {
    clearTimeout(watchdog);
    if (hadError || !authenticated || !ended || !bytes.equals(expected)) {
        process.exitCode = 1;
        return;
    }
    console.log(JSON.stringify({ State: 'IndependentAuthenticatedTLS13PeerPassed', Protocol: 'TLSv1.3',
        RequestBytes: request.length, ResponseBytes: bytes.length, PeerEnd: ended, TLSSecretsLogged: false,
        NodeVersion: process.version, OpenSSLVersion: process.versions.openssl }));
});
