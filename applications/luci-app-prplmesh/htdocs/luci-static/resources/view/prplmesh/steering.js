// SPDX-License-Identifier: BSD-2-Clause-Patent
'use strict';
'require view';
'require form';
'require poll';
'require rpc';
'require ui';
'require prplmesh as mesh';

const getDecisions = rpc.declare({ object: 'luci.prplmesh', method: 'decisions', reject: true });
const outcomes = {
	sample: _('Measurement'),
	candidate: _('Candidate'),
	offered: _('Transition offered'),
	declined: _('Declined'),
	unconfirmed: _('Unconfirmed'),
	'could not send opportunity': _('Request failed'),
	'associated and traffic resumed': _('Traffic resumed on 6 GHz'),
	'returned to source': _('Returned to 5 GHz')
};

function history() {
	const table = new ui.Table([
		_('Time'), _('Client'), _('5 GHz load'), _('6 GHz load'), _('RCPI'), _('Rounds'), _('Decision')
	], { id: 'prplmesh-decisions' });
	const load = n => n > 0 ? '%d%%'.format(Math.round(n * 100 / 255)) : '–';

	poll.add(async function() {
		const reply = await L.resolveDefault(getDecisions(), null);
		const rows = (reply?.events || []).reverse().map(e => [
			[ e.time, new Date(e.time).toLocaleTimeString() ], E('span', {}, [ e.sta ]),
			load(e.load5), load(e.load6), e.rcpi >= 0 ? e.rcpi : '–',
			e.hits != null ? '%d / 3'.format(e.hits) : '–', outcomes[e.result] || '–'
		]);
		const empty = reply?.events ? _('No recent steering decisions') : _('Decision history unavailable');
		table.update(rows, E('em', {}, [ empty ]));
	}, 15);

	return E('div', { 'class': 'cbi-section' }, [
		E('h3', {}, [ _('Recent controller decisions') ]),
		E('p', {}, [ _('Up to 25 decisions from the last 250 local log entries. A successful move requires traffic on the target network.') ]),
		E('div', { 'style': 'overflow-x: auto' }, [ table.render() ])
	]);
}

function trial(m) {
	const s = m.section(form.NamedSection, 'config', 'prplmesh', _('5 to 6 GHz trial'),
		_('Configure the same client and BSSIDs on both agents and the controller. Start with Observe on a test network. Even observation can trigger brief off-channel scans.'));
	const mode = s.option(form.ListValue, 'six_ghz_mode', _('Local mode'),
		_('Suggest lets the client decide whether to move. Enable it on the controller and source agent only after checking the measurements.'));
	for (const [ value, label ] of Object.entries(mesh.modes))
		mode.value(value, label);
	mode.default = 'off';
	mode.rmempty = false;

	const fields = [];
	for (const [ key, title ] of [
		[ 'six_ghz_sta', _('Client MAC address') ],
		[ 'six_ghz_source', _('5 GHz source BSSID') ],
		[ 'six_ghz_target', _('6 GHz target BSSID') ]
	]) {
		const o = s.option(form.Value, key, title);
		fields.push(o);
		o.depends('six_ghz_mode', 'observe');
		o.depends('six_ghz_mode', 'suggest');
		o.retain = true;
		o.rmempty = false;
		o.datatype = 'macaddr';
		o.validate = function(sid, value) {
			if (!value || value === '00:00:00:00:00:00' || (parseInt(value.slice(0, 2), 16) & 1))
				return _('Enter a nonzero unicast MAC address.');
			if (fields.some(f => f !== this && f.formvalue(sid)?.toLowerCase() === value.toLowerCase()))
				return _('The client and both BSSIDs must be different.');
			return true;
		};
	}
}

return view.extend({
	load: mesh.status,

	async render(state) {
		const nodes = [
			E('h2', {}, [ _('Band steering') ]),
			E('p', { 'class': 'cbi-map-descr' }, [
				_('A candidate needs three favorable rounds, RCPI of at least 90, 5 GHz load of at least 128/255 and a load advantage of at least 51/255 for 6 GHz. Both loads must be nonzero.')
			])
		];
		if (L.hasViewPermission()) {
			const m = new form.Map('prplmesh');
			trial(m);
			nodes.push(mesh.notice(state), await m.render());
		}
		else {
			this.handleSave = this.handleSaveApply = this.handleReset = null;
			nodes.push(E('p', {}, [ _('Local mode'), ' · ', mesh.modes[state.mode] || '–' ]));
		}
		if (state.controller)
			nodes.push(history());
		else
			nodes.push(E('p', {}, [ _('Open the controller to see recent decisions.') ]));
		return E('div', {}, nodes);
	}
});
