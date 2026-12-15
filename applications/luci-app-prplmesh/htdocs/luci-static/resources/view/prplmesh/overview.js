// SPDX-License-Identifier: BSD-2-Clause-Patent
'use strict';
'require view';
'require rpc';
'require ui';
'require poll';
'require prplmesh as mesh';

const getInfo = rpc.declare({ object: 'iwinfo', method: 'info', params: [ 'device' ], reject: true });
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

function topology(state) {
	const hint = !state.controller ? _('Open the controller to view the mesh topology.')
		: !state.cli ? _('Install prplmesh-cli on the controller to query the topology.')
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
				output.replaceChildren(E('pre', {}, [ map.lines.join('\n') ]));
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
		const radios = await Promise.all(state.radios.map(async r => ({
			...r, info: r.iface ? await L.resolveDefault(getInfo(r.iface), null) : null
		})));
		return { state, radios };
	},

	render(data) {
		const summary = new ui.Table([
			_('Local role'), _('Wired backhaul bridge'), _('Service enabled'), _('Start at boot'), _('Band steering')
		], { id: 'prplmesh-summary' });
		const services = new ui.Table([
			_('Transport'), _('Agent'), _('Controller')
		], { id: 'prplmesh-services' });
		const radios = new ui.Table([
			_('Radio'), _('Interface'), _('SSID'), _('BSSID'), _('Frequency'), _('Channel'), _('hostapd socket')
		], { id: 'prplmesh-radios' });
		const map = E('div');
		const warning = E('p', { 'class': 'alert-message warning', 'hidden': true }, [
			_('Refresh failed. Showing the last known local state.')
		]);
		let last;

		function update(snapshot) {
			warning.hidden = !!snapshot;
			if (!snapshot)
				return;
			const s = snapshot.state;
			const p = s.processes;
			summary.update([ [
				text(mesh.roles[s.role] || s.role), text(s.bridge), s.enabled ? _('Yes') : _('No'),
				s.boot ? _('Yes') : _('No'), s.steering_enabled ? _('Yes') : _('No')
			] ]);
			services.update([ [
				processState(p?.transport), processState(p?.agent),
				s.controller ? processState(p?.controller) : _('Not installed')
			] ]);
			radios.update(snapshot.radios.map(r => [
				text(r.name), text(r.iface), text(r.info?.ssid), text(r.info?.bssid),
				r.info?.frequency ? _('%.3f GHz').format(r.info.frequency / 1000) : '–',
				text(r.info?.channel), r.socket ? _('Present') : _('Missing')
			]), E('em', {}, [ _('No radios configured') ]));
			const key = [ s.controller, s.cli, p?.controller ].join('/');
			if (key !== last) {
				map.replaceChildren(topology(s));
				last = key;
			}
		}

		update(data);
		poll.add(async () => update(await L.resolveDefault(this.load(), null)), 10);
		return E('div', { 'class': 'cbi-map' }, [
			E('h2', {}, [ _('prplMesh overview') ]),
			E('div', { 'class': 'cbi-map-descr' }, [
				_('Local services and radios refresh every 10 seconds. Only the controller can confirm which agents have joined.')
			]),
			warning, E('div', { 'style': 'overflow-x: auto' }, [ summary.render(), services.render() ]),
			E('h3', {}, [ _('Local radios') ]),
			E('div', { 'style': 'overflow-x: auto' }, [ radios.render() ]),
			E('h3', {}, [ _('Mesh topology') ]), map
		]);
	}
});
