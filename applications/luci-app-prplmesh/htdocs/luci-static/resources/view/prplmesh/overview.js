// SPDX-License-Identifier: BSD-2-Clause-Patent
'use strict';
'require view';
'require ui';
'require poll';
'require prplmesh as mesh';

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

function devices(lines, hints, address) {
	const { bridges, aps, clients } = mesh.parseMap(lines);
	const nodes = [];

	function table(id, headers, rows) {
		const view = new ui.Table(headers, { id });
		nodes.push(E('div', { 'style': 'overflow-x:auto' }, [ view.render() ]));
		view.update(rows);
	}

	if (bridges.length) {
		table('prplmesh-topology', [ _('Device'), _('Access points'), _('Status') ], bridges.map(b => {
			const { ip } = mesh.host(hints, b.mac, b.name, b.ipv4);
			const networks = aps.filter(ap => ap.bridge === b).map(ap => E('div', {}, [
				mesh.identity(ap.bssid, mesh.networkLabel(ap), ap.channel && _('Channel') + ' ' + ap.channel)
			]));
			return [
				mesh.identity(b.mac, mesh.bridgeLabel(b, hints, address), ip),
				networks.length ? E('div', {}, networks) : '–',
				b.active ? _('Active') : _('Inactive')
			];
		}));
	}
	if (clients.length) {
		nodes.push(E('h4', {}, [ _('Mesh clients') ]));
		table('prplmesh-topology-clients', [ _('Client'), _('Access point'), _('Signal') ], clients.map(c => {
			const { name, ip } = mesh.host(hints, c.mac, c.name, c.ipv4);
			return [
				mesh.identity(c.mac, name, ip),
				c.ap ? mesh.identity(c.ap.bssid, mesh.apLabel(c.ap, hints, address))
					: c.wired && c.bridge ? mesh.identity(c.bridge.mac, mesh.bridgeLabel(c.bridge, hints, address), _('Ethernet')) : '–',
				c.signal < 0 && c.signal > -127 ? _('%d dBm').format(c.signal) : '–'
			];
		}));
	}
	// Keep the filtered output available even if the CLI format changes.
	nodes.push(E('details', {}, [
		E('summary', {}, [ _('Radio and client details') ]),
		E('pre', { 'style': 'overflow:auto;max-height:24em' }, [ lines.join('\n') ])
	]));
	return E('div', {}, nodes);
}

function topology(state, hints) {
	const hint = !state.cli ? _('Install prplmesh-cli on the controller to query the topology.')
		: state.processes?.controller !== 'running' ? _('The controller is offline. No topology is available.')
		: null;
	if (hint)
		return E('p', {}, [ hint ]);

	const output = E('div');
	const button = E('button', {
		'type': 'button', 'class': 'btn cbi-button cbi-button-action',
		'click': ui.createHandlerFn(null, async function() {
			const map = await L.resolveDefault(mesh.getMap(), null);
			const error = mesh.mapError(map);
			if (error)
				output.textContent = error;
			else
				output.replaceChildren(devices(map.lines, hints(), state.address));
		})
	}, [ _('Query controller') ]);
	return E('div', {}, [ button, output ]);
}

return view.extend({
	handleSaveApply: null,
	handleSave: null,
	handleReset: null,

	async load() {
		const [ state, hints ] = await Promise.all([ mesh.status(), mesh.hints() ]);
		const radios = mesh.role(state).agent ? await Promise.all(state.radios.map(async r => ({
			...r, info: r.iface ? await L.resolveDefault(mesh.info(r.iface), null) : null
		}))) : [];
		return { state, radios, hints };
	},

	render(data) {
		const main = E('div');
		const map = E('div');
		const warning = E('p', { 'class': 'alert-message warning', 'hidden': true }, [
			_('Refresh failed. Showing the last known local state.')
		]);
		let last, hints;

		function update(snapshot) {
			warning.hidden = !!snapshot;
			if (!snapshot)
				return;
			hints = snapshot.hints;
			const s = snapshot.state, role = mesh.role(s), p = s.processes;
			const peers = s.pairing?.peers || [];
			const local = mesh.host(hints, s.address), peer = mesh.host(hints, peers[0]?.mac);
			const active = peers.filter(peer => peer.age != null).length;
			const service = [ _('Transport'), ...(role.agent ? [ _('Agent') ] : []),
				...(role.controller ? [ _('Controller') ] : []), _('Start at boot') ];
			const services = new ui.Table(service, { id: 'prplmesh-services' });
			const next = nextStep(s, role, peers);
			const nodes = [
				E('h2', {}, [ role.controller ? _('Mesh overview') : _('Access point overview') ]),
				E('div', { 'style': 'display:flex;flex-wrap:wrap;gap:.75em;margin:1em 0' }, [
					summary(_('Local role'), role.label, mesh.identity(s.address, local.name || local.ip, s.bridge)),
					summary(role.controller ? _('Remote agents') : _('Controller'),
						role.controller ? active + ' / ' + peers.length :
							(active ? _('Authenticated') : peers.length ? _('Waiting') : _('Not paired')),
						role.controller ? _('Authenticated / registered')
							: peers.length ? mesh.identity(peers[0].mac, peer.name, peer.ip) : _('Wired DPP')),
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
			const key = [ s.role, s.controller, s.cli, p?.controller, s.address ].join('/');
			if (key !== last) {
				map.replaceChildren(...(role.controller && s.controller
					? [ E('h3', {}, [ _('Mesh topology') ]), topology(s, () => hints) ] : []));
				last = key;
			}
		}

		update(data);
		poll.add(async () => update(await L.resolveDefault(this.load(), null)), 10);
		return E('div', { 'class': 'cbi-map' }, [ warning, main, map ]);
	}
});
