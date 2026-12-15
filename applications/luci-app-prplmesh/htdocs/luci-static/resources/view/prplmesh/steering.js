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

return view.extend({
	load: mesh.status,

	async render(state) {
		const controller = state.controller &&
			[ 'Multi-AP-Controller', 'Multi-AP-Controller-and-Agent' ].includes(state.role);
		const nodes = [
			E('h2', {}, [ _('Band steering') ]),
			E('p', { 'class': 'cbi-map-descr' }, [
				_('When 5 GHz is busy, the controller can suggest a less loaded 6 GHz access point on the same network. Each client decides whether to move.')
			])
		];
		if (controller && !state.traffic_stats)
			nodes.push(E('p', { 'class': 'alert-message warning' }, [
				_('To enable steering, turn on client traffic statistics in Settings. The controller needs them to confirm a move.')
			]));

		if (L.hasViewPermission()) {
			const m = new form.Map('prplmesh');
			const s = m.section(form.NamedSection, 'config', 'prplmesh', _('Local device'));
			const prefer = s.option(form.Flag, 'prefer_6ghz', _('Prefer 6 GHz'),
				_('Enable this on the controller and each source access point. The destination only needs to report its radio load.'));
			prefer.default = '0';
			prefer.rmempty = false;
			prefer.validate = sid => !controller || state.traffic_stats || prefer.formvalue(sid) !== '1' ||
				_('Enable client traffic statistics in Settings first.');
			nodes.push(mesh.notice(state), await m.render());
		}
		else {
			this.handleSave = this.handleSaveApply = this.handleReset = null;
			nodes.push(E('p', {}, [ _('Prefer 6 GHz'), ' · ', state.prefer_6ghz ? _('Yes') : _('No') ]));
		}
		if (controller)
			nodes.push(history());
		else
			nodes.push(E('p', {}, [ _('Open the controller to see recent decisions.') ]));
		return E('div', {}, nodes);
	}
});
