// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT

import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import {get} from 'node:https';

const ca = readFileSync(0);
const port = Number(process.argv[2]);
const deadline = setTimeout(() => {
    console.error('Network.framework HTTPS peer timed out');
    process.exit(1);
}, 5000);

function request(version) {
    return new Promise((resolve, reject) => {
        const req = get({
            host: '127.0.0.1', port, path: '/network', agent: false, ca,
            servername: 'api.localhost', headers: {Host: 'api.localhost'},
            ALPNProtocols: ['http/1.1'], minVersion: version, maxVersion: version,
            rejectUnauthorized: true
        }, response => {
            const socket = response.socket;
            assert.equal(socket.authorized, true);
            assert.equal(socket.getProtocol(), 'TLSv1.3');
            assert.equal(socket.alpnProtocol, 'http/1.1');
            assert.equal(response.httpVersion, '1.1');
            assert.equal(response.statusCode, 200);
            let body = '';
            response.setEncoding('utf8');
            response.on('data', chunk => body += chunk);
            response.on('error', reject);
            response.on('end', () => {
                assert.equal(body, 'INDEPENDENT');
                resolve();
            });
        });
        req.on('error', reject);
    });
}

if (process.argv[3] === 'TLSv1.2') {
    await assert.rejects(request('TLSv1.2'), error =>
        error.code === 'ERR_SSL_TLSV1_ALERT_PROTOCOL_VERSION' ||
        (error.code === 'EPROTO' && /SSL alert number 70\b/.test(error.message)));
} else {
    assert.equal(process.argv[3], 'TLSv1.3');
    await request('TLSv1.3');
}
clearTimeout(deadline);
