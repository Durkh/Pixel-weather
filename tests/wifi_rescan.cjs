// SPDX-License-Identifier: Apache-2.0
// Run with node tests/wifi_rescan.cjs PORT /path/to/sim.log against a fresh
// PW_SIM_SLOW_RESCAN=1 interactive preview. Requires the Node ws package.
const assert = require('node:assert/strict');
const {readFileSync} = require('node:fs');
const {setTimeout: wait} = require('node:timers/promises');
const WebSocket = require('ws');
const [, , port, log] = process.argv;
const socket = new WebSocket('ws://127.0.0.1:' + port + '/ws');
const timeout = setTimeout(() => { throw Error('Preview timeout'); }, 25000);

async function touch(x, y, endY = y) {
    for (let i = 0; i <= 9; i++) {
        const py = Math.round(y + (endY - y) * Math.min(i / 8, 1));
        socket.send(JSON.stringify({jsonrpc: '2.0', method: 'feed_pointer',
            params: {x, y: py, pressed: i < 9}}));
        await wait(22);
    }
    await wait(650);
}

socket.on('open', async () => {
    try {
        await wait(600);
        await touch(240, 360, 100); // System
        await touch(360, 120);      // Wi-Fi
        await touch(86, 437);       // More
        await touch(86, 437);       // Previous
        await touch(120, 105);      // first network
        await touch(86, 210);       // Networks starts delayed rescan
        await touch(86, 437);       // More on the cached page
        await touch(120, 105);      // cached seventh network
        await wait(6500);           // the driver now reports a changed SSID
        await touch(380, 210);      // Connect must use the original seventh
        assert.match(readFileSync(log, 'utf8'), /connect 'Visitor' requested/);
        console.log('PASS cached Wi-Fi selection survives delayed rescan');
    } finally {
        clearTimeout(timeout);
        socket.close();
    }
});
