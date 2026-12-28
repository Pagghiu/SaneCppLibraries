// Copyright (c) Stefano Cristiano
// SPDX-License-Identifier: MIT

import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import {Agent, get} from 'node:https';
import {connect} from 'node:net';
import {once} from 'node:events';
import {execFileSync} from 'node:child_process';

const ca = readFileSync(0);
const port = Number(process.argv[2]);
const deadline = setTimeout(() => {
    console.error('Network.framework HTTPS peer timed out');
    process.exit(1);
}, process.argv[3] === 'stress' ? 100000 : 5000);

function request(version, agent = false, path = '/network') {
    return new Promise((resolve, reject) => {
        const req = get({
            host: '127.0.0.1', port, path, agent, ca,
            servername: 'api.localhost', headers: {Host: 'api.localhost'},
            ALPNProtocols: ['http/1.1'], minVersion: version, maxVersion: version,
            rejectUnauthorized: true
        }, response => {
            const socket = response.socket;
            assert.equal(socket.authorized, true);
            assert.equal(socket.getProtocol(), version);
            assert.equal(socket.alpnProtocol, 'http/1.1');
            assert.equal(response.httpVersion, '1.1');
            assert.equal(response.statusCode, 200);
            let body = '';
            response.setEncoding('utf8');
            response.on('data', chunk => body += chunk);
            response.on('error', reject);
            response.on('end', () => {
                resolve({body, socket});
            });
        });
        req.on('error', reject);
    });
}

function rejectTls12() {
    return assert.rejects(request('TLSv1.2'), error =>
        error.code === 'ERR_SSL_TLSV1_ALERT_PROTOCOL_VERSION' ||
        (error.code === 'EPROTO' && /SSL alert number 70\b/.test(error.message)));
}

if (process.argv[3] === 'fixed' || process.argv[3] === 'mixed') {
    const agents = [0, 1].map(() => new Agent({keepAlive: true, maxSockets: 1}));
    const round = () => Promise.all(agents.map((agent, index) =>
        request(index === 0 && process.argv[3] === 'mixed' ? 'TLSv1.2' : 'TLSv1.3', agent)));
    try {
        const first = await round();
        assert.notEqual(first[0].socket, first[1].socket);
        const second = await round();
        for (const i of [0, 1]) {
            assert.equal(first[i].body, 'FIXED');
            assert.equal(second[i].body, 'FIXED');
            assert.equal(first[i].socket, second[i].socket);
        }
    } finally {
        for (const agent of agents) agent.destroy();
    }
} else if (process.argv[3] === 'stress') {
    const read = (agent, path) => request('TLSv1.3', agent, path);
    for (let i = 0; i < 2000; ++i) {
        const path = '/fresh/' + i;
        assert.equal((await read(false, path)).body, path);
        if ((i + 1) % 500 === 0) {
            const rss = execFileSync('/bin/ps', ['-p', String(process.ppid), '-o', 'rss='], {encoding: 'utf8'});
            console.log('Server RSS (KiB) after', i + 1, 'connections:', rss.trim());
        }
    }
    const peers = Array.from({length: 16}, () => new Agent({keepAlive: true, maxSockets: 1}));
    const sockets = [];
    for (const [i, peer] of peers.entries()) {
        const path = '/active/' + i;
        const response = await read(peer, path);
        assert.equal(response.body, path);
        sockets.push(response.socket);
    }
    assert.equal(new Set(sockets).size, peers.length);
    await assert.rejects(read(false, '/excess'), {code: 'ECONNRESET'});
    await Promise.all(peers.map(async (peer, i) => {
        const path = '/again/' + i;
        const result = await read(peer, path);
        assert.equal(result.socket, sockets[i]);
        assert.equal(result.body, path);
    }));
    async function waitFor(path, expected) {
        for (;;) {
            const result = await read(peers[0], path);
            assert.equal(result.socket, sockets[0]);
            if (result.body === expected) return;
            assert.equal(result.body, 'BUSY');
        }
    }
    peers.pop().destroy();
    await waitFor('/idle', 'IDLE');
    const pending = connect(port, '127.0.0.1');
    await once(pending, 'connect');
    await waitFor('/pending', 'WAITING');
    await assert.rejects(read(peers[0], '/stop'), {code: 'ECONNRESET'});
    pending.destroy();
    for (const peer of peers) peer.destroy();
} else if (process.argv[3] === 'concurrent') {
    const first = new Agent({keepAlive: true, maxSockets: 1});
    const second = new Agent({keepAlive: true, maxSockets: 1});
    const replacement = new Agent({keepAlive: true, maxSockets: 1});
    const read = (agent, path) => request('TLSv1.3', agent, path);
    const a = await read(first, '/first');
    assert.equal(a.body, 'FIRST');
    async function waitForSlot() {
        for (;;) {
            const status = await read(first, '/idle');
            assert.equal(status.socket, a.socket);
            if (status.body === 'IDLE') return;
            assert.equal(status.body, 'BUSY');
        }
    }
    await rejectTls12();
    await waitForSlot();
    const b = await read(second, '/second');
    assert.equal(b.body, 'SECOND');
    assert.notEqual(a.socket, b.socket);
    await assert.rejects(read(false, '/excess'), {code: 'ECONNRESET'});
    const [again, other] = await Promise.all([read(first, '/first'), read(second, '/second')]);
    assert.equal(again.socket, a.socket);
    assert.equal(other.socket, b.socket);
    assert.equal(again.body, 'FIRST');
    assert.equal(other.body, 'SECOND');
    second.destroy();
    await waitForSlot();
    assert.equal((await read(replacement, '/replacement')).body, 'REUSED');
    await assert.rejects(read(first, '/stop'), {code: 'ECONNRESET'});
    first.destroy();
    replacement.destroy();
} else if (process.argv[3] === 'TLSv1.2') {
    await rejectTls12();
} else {
    assert.equal(process.argv[3], 'TLSv1.3');
    assert.equal((await request('TLSv1.3')).body, 'INDEPENDENT');
}
clearTimeout(deadline);
