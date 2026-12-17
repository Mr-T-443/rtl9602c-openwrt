'use strict';
// Mock the LuCI view, baseclass and polling interfaces to test both status/xpon.js and include/25_xpon.js.
const assert = require('node:assert/strict');
const fs = require('node:fs');

function element(tag, attrs, children) {
	return { tag, attrs, children, replaceChildren(...nodes) { this.children = nodes; } };
}
const identity = x => x;

function collectRowValues(node, out = []) {
	if (!node || typeof node !== 'object') return out;
	if (node.attrs && node.attrs.class === 'tr' && Array.isArray(node.children) && node.children.length >= 2) {
		out.push([node.children[0].children, node.children[1].children]);
		return out;
	}
	if (Array.isArray(node.children)) {
		for (const c of node.children) collectRowValues(c, out);
	}
	return out;
}

async function testStatusView() {
	const path = 'package/luci-app-xpon/files/www/luci-static/resources/view/status/xpon.js';
	const source = fs.readFileSync(path, 'utf8');
	let refresh;
	let reply;
	const poll = { add(fn, interval) { assert.equal(interval, 5); refresh = fn; } };
	const rpc = {
		declare(spec) {
			assert.equal(spec.object, 'xpon');
			assert.equal(spec.method, 'status');
			return async () => {
				if (reply instanceof Error) throw reply;
				return reply;
			};
		}
	};

	const view = new Function('view', 'poll', 'rpc', 'document', 'E', '_', source)(
		{ extend: identity }, poll, rpc, { createTextNode: identity }, element, identity
	);
	assert.equal(view.handleSaveApply, null);
	assert.equal(view.handleSave, null);
	assert.equal(view.handleReset, null);

	const root = view.render();
	const panel = root.children[1];

	reply = {
		mode: 'EPON', state: 'valid LLID', signal: 'present', signal_detect: 'present',
		rx_sync: 'locked', laser: 'on', host: 'up', host_speed: '2500BASE-X',
		provisioning: 'oam complete', oam_state: 'complete (auth ok)',
		uptime_s: 3661, los_events: 2, errors: 5, llid_valid: 1,
		fec_us: 'on', fec_ds: 'off', oam_rx: 42, oam_tx: 41,
		optics: { rx_power: '-18.4 dBm', tx_power: '2.1 dBm', voltage: '3.3 V', temperature: '44.0 C', bias_current: '12.0 mA', soc_temp: '51.2 C' },
		system: { firmware: 'openwrt-exp', slot_running: '1', slot_committed: '0', rollback_status: 'trial (uncommitted)', slot_next_boot: '0', other_slot_check: 'ok', mem_total_kb: 30720, mem_avail_kb: 24576 }
	};
	await refresh();
	const eponRows = Object.fromEntries(collectRowValues(panel));
	assert.equal(eponRows['PON mode'], 'EPON');
	assert.equal(eponRows['PON registration state'], 'valid LLID');
	assert.equal(eponRows['Host link mode'], '2500BASE-X');
	assert.equal(eponRows['Optical RX power'], '-18.4 dBm');
	assert.equal(eponRows['Valid EPON LLIDs'], '1');
	assert.equal(eponRows['Rollback status'], 'trial (uncommitted)');
	assert.equal(eponRows['Available / Total RAM'], '24.0 MiB / 30.0 MiB');

	// Offline error handling
	reply = new Error('offline');
	await refresh();
	const errRows = Object.fromEntries(collectRowValues(panel));
	assert.equal(errRows['Status'], 'XPON service unavailable');

	// Recovery into GPON
	reply = { mode: 'GPON', state: 'O5', signal: 'present', host: 'up', host_speed: '1000BASE-X', provisioning: 'omci/alloc active', uptime_s: 120, los_events: 0, errors: 0 };
	await refresh();
	const gponRows = Object.fromEntries(collectRowValues(panel));
	assert.equal(gponRows['PON mode'], 'GPON');
	assert.equal(gponRows['PON registration state'], 'O5');
	assert.equal(gponRows['State uptime'], '0h 2m 0s');
	assert.equal(gponRows['Valid EPON LLIDs'], undefined);
}

async function testOverviewInclude() {
	const path = 'package/luci-app-xpon/files/www/luci-static/resources/view/status/include/25_xpon.js';
	const source = fs.readFileSync(path, 'utf8');
	let reply;
	const rpc = {
		declare(spec) {
			assert.equal(spec.object, 'xpon');
			assert.equal(spec.method, 'status');
			return async () => {
				if (reply instanceof Error) throw reply;
				return reply;
			};
		}
	};
	const inc = new Function('baseclass', 'rpc', 'document', 'E', '_', source)(
		{ extend: identity }, rpc, { createTextNode: identity }, element, identity
	);
	assert.equal(inc.title, 'XPON');

	reply = {
		mode: 'EPON', state: 'valid LLID', signal: 'present', provisioning: 'oam complete',
		host: 'up', host_speed: '2500BASE-X',
		optics: { rx_power: '-18.4 dBm', tx_power: '2.1 dBm' },
		system: { slot_running: '0', rollback_status: 'committed' }
	};
	const loaded = await inc.load();
	const rows = Object.fromEntries(collectRowValues(inc.render(loaded)));
	assert.equal(rows['PON Mode'], 'EPON');
	assert.equal(rows['Host Link'], 'up (2500BASE-X)');
	assert.equal(rows['Optical RX / TX'], '-18.4 dBm / 2.1 dBm');
	assert.equal(rows['Boot Slot'], 'slot 0 (committed)');

	reply = new Error('rpc down');
	const offline = await inc.load();
	const offlineRows = Object.fromEntries(collectRowValues(inc.render(offline)));
	assert.equal(offlineRows['Status'], 'XPON service unavailable');
}

Promise.all([testStatusView(), testOverviewInclude()])
	.then(() => console.log('All LuCI status and overview view tests passed.'))
	.catch(err => { console.error(err); process.exitCode = 1; });
