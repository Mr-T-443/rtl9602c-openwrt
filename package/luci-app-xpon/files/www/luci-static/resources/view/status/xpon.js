'use strict';
'require view';
'require rpc';
'require poll';

const readStatus = rpc.declare({ object: 'xpon', method: 'status', reject: true });

function field(label, value) {
	return E('div', { 'class': 'tr' }, [
		E('strong', { 'class': 'td left' }, label),
		E('span', { 'class': 'td left' }, document.createTextNode(value || _('Unknown')))
	]);
}

return view.extend({
	render() {
		const panel = E('div', { 'class': 'table', 'aria-live': 'polite' });
		poll.add(async () => {
			try {
				const s = await readStatus();
				const rows = [field(_('PON mode'), s.mode), field(_('PON state'), s.state)];
				if (s.mode === 'EPON')
					rows.push(field(_('Optical signal'), s.signal));
				rows.push(field(_('Host link'), s.host));
				panel.replaceChildren(...rows);
			} catch (e) {
				panel.replaceChildren(field(_('Status'), _('XPON service unavailable')));
			}
		}, 5);
		return E('div', {}, [
			E('h2', {}, _('XPON status')), panel,
			E('p', {}, _('GPON O5 indicates operation. A valid EPON LLID alone does not confirm internet service.'))
		]);
	},
	handleSaveApply: null,
	handleSave: null,
	handleReset: null
});
