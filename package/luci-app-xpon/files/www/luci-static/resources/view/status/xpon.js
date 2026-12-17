'use strict';
'require view';
'require rpc';
'require poll';

const readStatus = rpc.declare({ object: 'xpon', method: 'status', reject: true });

function field(label, value) {
	const text = (value === null || value === undefined || value === '') ? _('Unknown') : String(value);
	return E('div', { 'class': 'tr' }, [
		E('strong', { 'class': 'td left', 'width': '35%' }, label),
		E('span', { 'class': 'td left' }, document.createTextNode(text))
	]);
}

function fmtCount(val) {
	return (typeof val === 'number' && val >= 0) ? String(val) : _('Unknown');
}

function fmtUptime(sec) {
	if (typeof sec !== 'number' || sec < 0)
		return _('Unknown');
	const h = Math.floor(sec / 3600);
	const m = Math.floor((sec % 3600) / 60);
	const s = sec % 60;
	return `${h}h ${m}m ${s}s`;
}

function fmtMemory(sys) {
	if (!sys || typeof sys.mem_total_kb !== 'number' || sys.mem_total_kb <= 0)
		return _('Unknown');
	const avail = (typeof sys.mem_avail_kb === 'number' && sys.mem_avail_kb >= 0)
		? `${(sys.mem_avail_kb / 1024).toFixed(1)} MiB`
		: _('Unknown');
	return `${avail} / ${(sys.mem_total_kb / 1024).toFixed(1)} MiB`;
}

function section(title, rows) {
	return E('div', { 'class': 'cbi-section' }, [
		E('h3', {}, title),
		E('div', { 'class': 'table' }, rows)
	]);
}

function renderStatus(s) {
	const opt = s.optics || {};
	const sys = s.system || {};

	const linkRows = [
		field(_('PON mode'), s.mode),
		field(_('PON registration state'), s.state),
		field(_('Optical signal'), s.signal),
		field(_('Provisioning / OAM state'), s.provisioning),
		field(_('Host link'), s.host),
		field(_('Host link mode'), s.host_speed),
		field(_('Laser state'), s.laser),
		field(_('End-to-end internet'), _('Not verified by PON status alone'))
	];

	if (s.mode === 'EPON') {
		linkRows.push(field(_('Signal detect / RX sync'), `${s.signal_detect || 'unknown'} / ${s.rx_sync || 'unknown'}`));
		linkRows.push(field(_('Valid EPON LLIDs'), fmtCount(s.llid_valid)));
		linkRows.push(field(_('EPON OAM state'), s.oam_state));
		linkRows.push(field(_('FEC (US / DS)'), `${s.fec_us || 'unknown'} / ${s.fec_ds || 'unknown'}`));
	}

	const opticsRows = [
		field(_('Optical RX power'), opt.rx_power),
		field(_('Optical TX power'), opt.tx_power),
		field(_('Supply voltage'), opt.voltage),
		field(_('Module temperature'), opt.temperature),
		field(_('Laser bias current'), opt.bias_current),
		field(_('SoC temperature (uncalibrated)'), opt.soc_temp)
	];

	const counterRows = [
		field(_('State uptime'), fmtUptime(s.uptime_s)),
		field(_('LOS events'), fmtCount(s.los_events)),
		field(_('Error / reset counters'), fmtCount(s.errors))
	];
	if (s.mode === 'EPON') {
		counterRows.push(field(_('OAM frames (RX / TX)'), `${fmtCount(s.oam_rx)} / ${fmtCount(s.oam_tx)}`));
	}

	const sysRows = [
		field(_('Firmware version'), sys.firmware),
		field(_('Active boot slot'), sys.slot_running),
		field(_('Committed slot'), sys.slot_committed),
		field(_('Rollback status'), sys.rollback_status),
		field(_('Next boot slot'), sys.slot_next_boot),
		field(_('Inactive slot check'), sys.other_slot_check),
		field(_('Available / Total RAM'), fmtMemory(sys))
	];

	return [
		section(_('PON & Host Link'), linkRows),
		section(_('Optical Diagnostics'), opticsRows),
		section(_('Counters & Events'), counterRows),
		section(_('Firmware, Boot Slot & Memory'), sysRows)
	];
}

return view.extend({
	render() {
		const panel = E('div', { 'aria-live': 'polite' });
		poll.add(async () => {
			try {
				const s = await readStatus();
				panel.replaceChildren(...renderStatus(s));
			} catch (e) {
				panel.replaceChildren(
					E('div', { 'class': 'table' }, [field(_('Status'), _('XPON service unavailable'))])
				);
			}
		}, 5);
		return E('div', {}, [
			E('h2', {}, _('XPON status')),
			panel,
			E('p', {}, _('GPON O5 or EPON OAM completion indicates optical registration and control-plane provisioning. Neither a valid LLID nor O5 alone confirms end-to-end internet connectivity.'))
		]);
	},
	handleSaveApply: null,
	handleSave: null,
	handleReset: null
});
