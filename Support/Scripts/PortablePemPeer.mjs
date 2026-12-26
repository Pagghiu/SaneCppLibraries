// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import {X509Certificate} from 'node:crypto';
import {request} from 'node:https';

const [path, chain, port, version, pairs] = process.argv.slice(2);
const ca = readFileSync(path);
const leaf = new X509Certificate(readFileSync(chain)).raw;
const mixed = version === '1.2-1.3';
for (let i = 0; i < Number(pairs); ++i) {
    const ready = [];
    const peer = (minVersion, maxVersion) => new Promise((resolve, reject) => {
        const req = request({host: '127.0.0.1', port, ca, servername: 'localhost', agent: false,
             minVersion, maxVersion, ALPNProtocols: ['http/1.1'],
             headers: {Host: 'localhost', Connection: 'close'}}, response => {
            assert.equal(response.statusCode, 200);
            let body = '';
            response.setEncoding('utf8');
            response.on('data', chunk => body += chunk);
            response.on('error', reject);
            response.on('end', () => {
                assert.equal(body, 'Hello over HTTPS\n');
                resolve();
            });
        }).on('error', reject);
        req.on('socket', socket => socket.once('secureConnect', () => {
            assert.equal(socket.authorized, true);
            assert.equal(socket.getProtocol(), maxVersion);
            assert.deepEqual(socket.getPeerCertificate().raw, leaf);
            ready.push(req);
            if (ready.length === 2) {
                for (const pending of ready) pending.end();
            }
        }));
    });
    const low = mixed ? 'TLSv1.2' : 'TLSv' + version;
    const high = mixed ? 'TLSv1.3' : low;
    await Promise.all([peer(low, low), peer(i === 0 ? high : low, high)]);
}
