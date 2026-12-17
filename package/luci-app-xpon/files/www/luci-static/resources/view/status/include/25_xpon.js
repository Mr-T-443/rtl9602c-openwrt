'use strict';
'require baseclass';
'require rpc';

const readStatus = rpc.declare({ object: 'xpon', method: 'status', expect: {} });

function row(label, value) {
	return E('tr', { 'class': 'tr' }, [
		E('td', { 'class': 'td left', 'width': '33%' }, label),
		E('td', { 'class': 'td left' }, document.createTextNode(value || _('Unknown')))
	]);
}

function formatHost(data) {
	if (data.host_speed && data.host_speed !== 'unknown')
		return `${data.host} (${data.host_speed})`;
	return data.host;
}

function formatSlot(sys) {
	if (sys && sys.slot_running && sys.slot_running !== 'unknown')
		return `slot ${sys.slot_running} (${sys.rollback_status || 'unknown'})`;
	return _('Unknown');
}

function formatOptics(opt) {
	const rx = (opt && opt.rx_power) ? opt.rx_power : 'unknown';
	const tx = (opt && opt.tx_power) ? opt.tx_power : 'unknown';
	return `${rx} / ${tx}`;
}

return baseclass.extend({
	title: _('XPON'),

	load() {
		return readStatus().catch(() => null);
	},

	render(data) {
		if (!data || typeof data !== 'object' || !data.mode) {
			return E('table', { 'class': 'table' }, [
				row(_('Status'), _('XPON service unavailable'))
			]);
		}

		return E('table', { 'class': 'table' }, [
			row(_('PON Mode'), data.mode),
			row(_('PON State'), data.state),
			row(_('Optical Signal'), data.signal),
			row(_('Provisioning'), data.provisioning),
			row(_('Host Link'), formatHost(data)),
			row(_('Optical RX / TX'), formatOptics(data.optics)),
			row(_('Boot Slot'), formatSlot(data.system))
		]);
	}
});
