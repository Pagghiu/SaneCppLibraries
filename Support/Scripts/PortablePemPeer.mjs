// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import {get} from 'node:https';

const [path, port, version] = process.argv.slice(2);
const ca = readFileSync(path);
const protocol = 'TLSv' + version;
for (let i = 0; i < 2; ++i) {
    await new Promise((resolve, reject) => {
        get({host: '127.0.0.1', port, ca, servername: 'localhost', agent: false,
             minVersion: protocol, maxVersion: protocol, ALPNProtocols: ['http/1.1'],
             headers: {Host: 'localhost', Connection: 'close'}}, response => {
            assert.equal(response.socket.authorized, true);
            assert.equal(response.socket.getProtocol(), protocol);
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
    });
}
