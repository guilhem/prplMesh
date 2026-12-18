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
	better: _('Gain confirmed this round'),
	stay: _('Gain below minimum'),
	missing: _('Incomplete measurements'),
	weak: _('Target signal below −75 dBm'),
	candidate: _('Ready to offer'),
	offered: _('Transition offered'),
	declined: _('Declined'),
	unconfirmed: _('Unconfirmed'),
	'could not send steering request': _('Request failed'),
	'no longer associated': _('Client left the source access point'),
	'associated and traffic resumed': _('Traffic resumed'),
	'returned to source': _('Returned to source')
};

const criteria = [
	[ 'capacity', 30, _('Channel width'), _('Wider channels indicate potential capacity. Actual throughput may vary.') ],
	[ 'airtime', 25, _('Available airtime'), _('Prefer less busy channels.') ],
	[ 'signal', 15, _('Signal quality'), _('Compare the signal at the current access point with the client’s beacon report for the target.') ],
	[ 'band', 15, _('Band preference'), _('Use the preferences from the Steering tab.') ],
	[ 'backhaul', 10, _('Backhaul'), _('Prefer a wired connection between access points.') ],
	[ 'history', 5, _('Client history'), _('Reduce the score after a declined or failed move.') ]
];

function breakdown(event) {
	const entries = criteria.map(([ key, , label ]) =>
		E('div', {}, [ label, ' · ', String(event[key]) ]));
	return E('details', {}, [
		E('summary', {}, [ String(event.score) ]), ...entries
	]);
}

function history(state) {
	const table = new ui.Table([
		_('Time'), _('Client'), _('Bands'), _('Target access point'), _('Current score'),
		_('Target score'), _('Gain'), _('Rounds'), _('Decision')
	], { id: 'prplmesh-decisions' });
	let reply, hints = {}, clients = [], aps = state.aps || [];
	const hideMissing = E('input', {
		'type': 'checkbox', 'class': 'cbi-input-checkbox', 'aria-controls': 'prplmesh-decisions', 'change': update
	});
	const count = E('span');
	const filter = E('div', { 'hidden': true }, [
		E('p', {}, [ _('Scores require a recent 802.11k beacon report, the client’s signal at the current access point and channel load at both access points. Check Clients on the current access point.') ]),
		E('label', {}, [ hideMissing, ' ', _('Hide incomplete measurements'), ' ', count ])
	]);

	function update() {
		const events = reply?.events || [];
		const filtered = events.filter(e => e.result !== 'missing');
		const missing = events.length - filtered.length;
		filter.hidden = !missing;
		count.textContent = '(' + missing + ')';
		const rows = (hideMissing.checked ? filtered : events.slice()).reverse().map(e => {
			const client = clients.find(c => c.mac.toLowerCase() === e.sta.toLowerCase());
			const host = mesh.host(hints, e.sta, client?.name, client?.ipv4);
			const ap = e.target && aps.find(a => a.bssid.toLowerCase() === e.target.toLowerCase());
			const measured = e.score != null && e.current != null && e.result !== 'missing';
			const gain = e.score - e.current;
			return [
				[ e.time, new Date(e.time).toLocaleTimeString() ], mesh.identity(e.sta, host.name, host.ip),
				e.from ? e.from + ' → ' + e.to + ' GHz' : '–',
				e.target ? mesh.identity(e.target, ap && mesh.apLabel(ap, hints, state.address)) : '–',
				measured ? e.current : '–', measured ? breakdown(e) : '–',
				measured ? (gain > 0 ? '+' : '') + gain : '–',
				measured && e.hits != null ? e.hits + ' / 3' : '–', outcomes[e.result] || '–'
			];
		});
		const empty = !reply?.events ? _('Decision history unavailable')
			: events.length && !rows.length ? _('All recent decisions have incomplete measurements.')
			: !state.steering_enabled ? _('Band steering is disabled. No recent decisions.')
			: _('No recent decisions. The controller needs measurements from eligible clients and access points.');
		table.update(rows, E('em', {}, [ empty ]));
	}

	poll.add(async function() {
		[ reply, hints ] = await Promise.all([ L.resolveDefault(getDecisions(), null), mesh.hints() ]);
		update();
	}, 15);

	const nodes = [
		E('h3', {}, [ _('Recent controller decisions') ]),
		E('p', {}, [ _('Expand a target score to see each criterion on a scale of 0 to 100. Up to 25 decisions appear from the last 250 local log entries.') ])
	];
	if (state.cli && state.processes?.controller === 'running') {
		nodes.push(E('button', {
			'type': 'button', 'class': 'btn cbi-button cbi-button-action',
			'click': ui.createHandlerFn(null, async function() {
				const map = await L.resolveDefault(mesh.getMap(), null);
				const error = mesh.mapError(map);
				if (error) {
					ui.addNotification(null, E('p', {}, [ error ]), 'warning');
					return;
				}
				const topology = mesh.parseMap(map.lines);
				clients = topology.clients;
				aps = [ ...(state.aps || []), ...topology.aps ];
				update();
			})
		}, [ _('Look up device names') ]));
	}
	nodes.push(filter, E('div', { 'style': 'overflow-x: auto' }, [ table.render() ]));
	return E('div', { 'class': 'cbi-section' }, nodes);
}

function scoring(s) {
	const weights = [];
	function points(tab, key, label, description, initial, min = 0) {
		const o = s.taboption(tab, form.Value, key, label, description);
		o.default = String(initial);
		o.rmempty = false;
		o.datatype = 'range(' + min + ',100)';
		o.validate = (sid, value) => {
			if (!/^[0-9]{1,3}$/.test(value) || +value < min || +value > 100)
				return min ? _('Enter a whole number from 1 to 100.') : _('Enter a whole number from 0 to 100.');
			if (tab === 'weights' && !weights.some(w => +(w === o ? value : w.formvalue(sid)) > 0))
				return _('Give at least one criterion a positive weight.');
			return true;
		};
		return o;
	}

	points('steering', 'steering_min_gain', _('Minimum gain'),
		_('The target must beat the current score by this many points for three rounds. Each client then has a five-minute cooldown after an offer.'), 5, 1);
	for (const [ key, label, initial ] of [
		[ '2g', _('2.4 GHz preference'), 20 ],
		[ '5g', _('5 GHz preference'), 60 ],
		[ '6g', _('6 GHz preference'), 100 ]
	])
		points('steering', 'steering_preference_' + key, label, null, initial);

	for (const [ key, initial, label, description ] of criteria)
		weights.push(points('weights', 'steering_weight_' + key, label, description, initial));
}

return view.extend({
	async load() {
		const state = await mesh.status();
		const role = mesh.role(state);
		if (!role.supported || !role.controller)
			return state;

		const radios = await mesh.accessPoints();
		const aps = (radios || []).filter(r => r.info?.bssid)
			.map(r => ({ ...r.info, bridge: { mac: state.address } }));
		return { ...state, aps };
	},

	async render(state) {
		const role = mesh.role(state);
		const controller = role.controller && state.controller;
		const missing = controller && !(state.traffic_stats && state.link_metrics);
		const nodes = [ E('h2', {}, [ _('Band steering') ]) ];
		if (!role.supported || !L.hasViewPermission())
			this.handleSave = this.handleSaveApply = this.handleReset = null;

		if (!role.supported || missing) {
			nodes.push(E('p', { 'class': 'alert-message warning' }, [
				!role.supported ? _('Select a supported role in Settings to configure band steering.')
					: _('Enable client link metrics and traffic statistics in Settings before enabling steering.'),
				' ', E('a', { 'href': mesh.page('settings') }, [ _('Settings') ])
			]));
		}
		if (role.supported) {
			nodes.push(E('p', { 'class': 'cbi-map-descr' }, [
				controller
					? _('The controller compares access points across the mesh. Clients decide whether to move.')
					: _('This agent can suggest a move to its clients when the controller requests one. Clients decide whether to move.')
			]));
		}

		if (role.supported && L.hasViewPermission()) {
			const m = new form.Map('prplmesh');
			const s = m.section(form.NamedSection, 'config', 'prplmesh', role.label);
			if (controller) {
				s.tab('steering', _('Steering'), _('Set each band preference from 0 to 100. Higher values favour that band.'));
				s.tab('weights', _('Score weights'), _('Use relative weights from 0 to 100. A weight of zero ignores a criterion. The total can differ from 100.'));
			}
			const option = controller ? s.taboption.bind(s, 'steering') : s.option.bind(s);
			const enabled = option(form.Flag, 'steering_enabled', _('Enable band steering'), controller
				? _('Enable steering on each participating agent as well.')
				: _('Set band preferences and review decisions on the controller.'));
			enabled.default = '0';
			enabled.rmempty = false;
			enabled.validate = sid => !missing || enabled.formvalue(sid) !== '1' ||
				_('Enable client link metrics and traffic statistics in Settings first.');
			if (controller)
				scoring(s);
			nodes.push(mesh.notice(state), await m.render());
		}
		else if (role.supported) {
			nodes.push(E('p', {}, [ role.label, ' · ', _('Band steering'), ' · ', state.steering_enabled ? _('Yes') : _('No') ]));
			if (!controller)
				nodes.push(E('p', {}, [ _('Open the controller to see recent decisions.') ]));
		}
		if (role.supported)
			nodes.push(E('p', {}, [ _('Use the same SSID and passphrase with SAE and CCMP on each participating access point in Network → Wireless.') ]));
		if (controller)
			nodes.push(history(state));
		return E('div', {}, nodes);
	}
});
