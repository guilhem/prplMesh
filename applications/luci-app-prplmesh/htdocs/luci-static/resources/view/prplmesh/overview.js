// SPDX-License-Identifier: BSD-2-Clause-Patent
'use strict';
'require view';
'require rpc';
'require ui';
'require poll';
'require prplmesh as mesh';

const getMap = rpc.declare({ object: 'luci.prplmesh', method: 'topology', reject: true });

function text(value) {
	return E('span', {}, [ value || '–' ]);
}

function processState(state) {
	switch (state) {
	case 'running': return E('span', { 'class': 'label success' }, [ _('Running') ]);
	case 'starting': return E('span', { 'class': 'label warning' }, [ _('Starting') ]);
	case 'stopped': return E('span', { 'class': 'label' }, [ _('Stopped') ]);
	default: return _('Unknown');
	}
}

function link(name, label) {
	return E('a', { 'class': 'btn cbi-button cbi-button-action', 'href': mesh.page(name) }, [ label ]);
}

function summary(title, value, detail) {
	return E('div', { 'class': 'ifacebox', 'style': 'flex:1 1 11em;margin:0;white-space:normal' }, [
		E('div', { 'class': 'ifacebox-head' }, [ E('strong', {}, [ title ]) ]),
		E('div', { 'class': 'ifacebox-body', 'style': 'padding:.75em' }, [
			E('strong', {}, [ value ]), E('br'), E('small', {}, [ detail ])
		])
	]);
}

function nextStep(s, role, peers) {
	if (!role.supported)
		return [ _('Select an agent role in Settings. A standalone controller cannot register the wired bridge.'),
			link('settings', _('Review role')) ];
	if (s.dpp === false)
		return [ _('Update the native prplMesh packages on this device to use DPP pairing.') ];
	if (!s.address)
		return [ _('The wired bridge has no usable address.'), link('settings', _('Check bridge')) ];
	if (s.pairing?.error || !peers.length || !s.pairing?.identity)
		return [ role.controller ? _('Pair a remote agent to exchange measurements.')
			: _('Pair this access point with its controller.'), link('pairing', _('Set up DPP')) ];
	if (!role.controller && peers.length > 1)
		return [ _('Keep only one controller on this agent.'), link('pairing', _('Review pairing')) ];
	if (!s.enabled)
		return [ _('The service is disabled. Pairing is saved locally.'), link('settings', _('Settings')) ];
	if (!s.processes)
		return [ _('Service status unavailable.') ];
	if (s.processes.transport !== 'running' || s.processes.agent !== 'running' ||
	    (role.controller && s.processes.controller !== 'running') || !s.radios.length ||
	    s.radios.some(r => !r.socket))
		return [ _('Check the local services and radio bindings.'), link('settings', _('Check settings')) ];
	if (peers.some(p => p.age == null))
		return [ _('Waiting for authenticated traffic. Check pairing on both devices.'), link('pairing', _('Review pairing')) ];
	if (role.controller && (!s.link_metrics || !s.traffic_stats))
		return [ _('Enable client link metrics and traffic statistics in Settings before enabling steering.'),
			link('settings', _('Check settings')) ];
	return [];
}

// BML formats each bridge as a named or anonymous AL address. Keep the
// complete filtered map available even if a future CLI changes the format.
function devices(lines) {
	const entries = [];
	for (const line of lines) {
		const m = line.match(/^\s*(GW|IRE)_BRIDGE: (?:name: (.*), )?AL-MAC: ([0-9a-f:]{17}), ipv4: ([0-9.]+), Status: (Active|Inactive)$/i);
		if (m)
			entries.push([ text(m[2] || (m[1] === 'GW' ? _('Gateway') : _('Agent'))),
				text(m[3]), text(m[4] === '0.0.0.0' ? null : m[4]), m[5] === 'Active' ? _('Active') : _('Inactive') ]);
	}
	const details = E('details', {}, [
		E('summary', {}, [ _('Radio and client details') ]),
		E('pre', { 'style': 'overflow:auto;max-height:24em' }, [ lines.join('\n') ])
	]);
	if (!entries.length)
		return details;
	const table = new ui.Table([ _('Device'), _('Bridge MAC'), _('IPv4 address'), _('Status') ], { id: 'prplmesh-topology' });
	const result = E('div', {}, [ table.render(), details ]);
	table.update(entries);
	return result;
}

function topology(state) {
	const hint = !state.cli ? _('Install prplmesh-cli on the controller to query the topology.')
		: state.processes?.controller !== 'running' ? _('The controller is offline. No topology is available.')
		: null;
	if (hint)
		return E('p', {}, [ hint ]);

	const output = E('div');
	const button = E('button', {
		'type': 'button', 'class': 'btn cbi-button cbi-button-action',
		'click': ui.createHandlerFn(null, async function() {
			const map = await L.resolveDefault(getMap(), null);
			if (map?.lines?.length)
				output.replaceChildren(devices(map.lines));
			else
				output.textContent = map?.error === 'busy' ? _('A query is already in progress.')
					: Array.isArray(map?.lines) ? _('The controller returned an empty map.')
					: _('The controller did not return a map. Check the service and try again.');
		})
	}, [ _('Query controller') ]);
	return E('div', {}, [ button, output ]);
}

return view.extend({
	handleSaveApply: null,
	handleSave: null,
	handleReset: null,

	async load() {
		const state = await mesh.status();
		const radios = mesh.role(state).agent ? await Promise.all(state.radios.map(async r => ({
			...r, info: r.iface ? await L.resolveDefault(mesh.info(r.iface), null) : null
		}))) : [];
		return { state, radios };
	},

	render(data) {
		const main = E('div');
		const map = E('div');
		const warning = E('p', { 'class': 'alert-message warning', 'hidden': true }, [
			_('Refresh failed. Showing the last known local state.')
		]);
		let last;

		function update(snapshot) {
			warning.hidden = !!snapshot;
			if (!snapshot)
				return;
			const s = snapshot.state, role = mesh.role(s), p = s.processes;
			const peers = s.pairing?.peers || [];
			const active = peers.filter(peer => peer.age != null).length;
			const service = [ _('Transport'), ...(role.agent ? [ _('Agent') ] : []),
				...(role.controller ? [ _('Controller') ] : []), _('Start at boot') ];
			const services = new ui.Table(service, { id: 'prplmesh-services' });
			const next = nextStep(s, role, peers);
			const nodes = [
				E('h2', {}, [ role.controller ? _('Mesh overview') : _('Access point overview') ]),
				E('div', { 'style': 'display:flex;flex-wrap:wrap;gap:.75em;margin:1em 0' }, [
					summary(_('Local role'), role.label, s.bridge || '–'),
					summary(role.controller ? _('Remote agents') : _('Controller'),
						role.controller ? active + ' / ' + peers.length :
							(active ? _('Authenticated') : peers.length ? _('Waiting') : _('Not paired')),
						role.controller ? _('Authenticated / registered') : peers[0]?.mac || _('Wired DPP')),
					summary(_('Band steering'), s.steering_enabled ? _('Enabled') : _('Disabled'),
						role.controller ? _('Network policy') : _('Local participation'))
				])
			];
			if (next.length)
				nodes.push(E('div', { 'class': 'alert-message notice',
					'style': 'display:flex;align-items:center;justify-content:space-between;gap:.5em;flex-wrap:wrap' }, next));
			nodes.push(E('h3', {}, [ _('Local services') ]), services.render());
			services.update([ [ processState(p?.transport), ...(role.agent ? [ processState(p?.agent) ] : []),
				...(role.controller ? [ s.controller ? processState(p?.controller) : _('Not installed') ] : []),
				s.boot ? _('Yes') : _('No') ] ]);
			if (role.agent) {
				const radios = new ui.Table([
					_('Radio'), _('Interface'), _('SSID'), _('BSSID'), _('Frequency'), _('Channel'), _('hostapd socket')
				], { id: 'prplmesh-radios' });
				nodes.push(E('h3', {}, [ _('Local radios') ]),
					E('div', { 'style': 'overflow-x:auto' }, [ radios.render() ]));
				radios.update(snapshot.radios.map(r => [
					text(r.name), text(r.iface), text(r.info?.ssid), text(r.info?.bssid),
					r.info?.frequency ? _('%.3f GHz').format(r.info.frequency / 1000) : '–',
					text(r.info?.channel), r.socket ? _('Present') : _('Missing')
				]), E('em', {}, [ _('No radios configured') ]));
			}
			main.replaceChildren(...nodes);
			const key = [ s.role, s.controller, s.cli, p?.controller ].join('/');
			if (key !== last) {
				map.replaceChildren(...(role.controller && s.controller
					? [ E('h3', {}, [ _('Mesh topology') ]), topology(s) ] : []));
				last = key;
			}
		}

		update(data);
		poll.add(async () => update(await L.resolveDefault(this.load(), null)), 10);
		return E('div', { 'class': 'cbi-map' }, [ warning, main, map ]);
	}
});
