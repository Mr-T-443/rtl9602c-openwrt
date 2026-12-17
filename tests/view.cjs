'use strict';
// Mock the LuCI view and polling interfaces so stale data and errors are testable.
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = 'package/luci-app-xpon/files/www/luci-static/resources/view/status/xpon.js';
const source = fs.readFileSync(path, 'utf8');
let refresh;
let reply;
const poll = { add(fn, interval) { assert.equal(interval, 5); refresh = fn; } };
const rpc = { declare(spec) {
    assert.equal(spec.object, 'xpon');
    assert.equal(spec.method, 'status');
    return async () => {
        if (reply instanceof Error) throw reply;
        return reply;
    };
} };
function element(tag, attrs, children) {
    return { tag, attrs, children, replaceChildren(...nodes) { this.children = nodes; } };
}
const identity = x => x;
const view = new Function('view', 'poll', 'rpc', 'document', 'E', '_', source)(
    { extend: identity }, poll, rpc, { createTextNode: identity }, element, identity);
const table = view.render().children[1];
async function check(data, expected) {
    reply = data;
    await refresh();
    assert.deepEqual(table.children.map(row => row.children[1].children), expected);
}
async function test() {
    assert.equal(view.handleSaveApply, null);
    await check({ mode: 'EPON', state: 'valid LLID', signal: 'present', host: 'up' },
                ['EPON', 'valid LLID', 'present', 'up']);
    await check({ mode: 'GPON', state: 'O5', host: 'down' }, ['GPON', 'O5', 'down']);
    await check(new Error('offline'), ['XPON service unavailable']);
    await check({ mode: 'GPON', state: 'O2', host: 'up' }, ['GPON', 'O2', 'up']);
}
test().catch(err => { console.error(err); process.exitCode = 1; });
