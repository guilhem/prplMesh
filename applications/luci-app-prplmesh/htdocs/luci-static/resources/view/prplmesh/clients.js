// SPDX-License-Identifier: BSD-2-Clause-Patent
'use strict';
'require view';
'require rpc';
'require poll';
'require prplmesh as mesh';
'require ui';

const getStations = rpc.declare({ object: 'iwinfo', method: 'assoclist', params: [ 'device' ], reject: true });
const getHints = rpc.declare({ object: 'luci-rpc', method: 'getHostHints', expect: { '': {} } });

async function getAP({ device, info }) {
	if (!info?.mode)
		return { device, unavailable: true };

	const getClients = rpc.declare({
		object: 'hostapd.' + device, method: 'get_clients', expect: { clients: {} }
	});
	const [ peers, clients ] = await Promise.all([
		L.resolveDefault(getStations(device), null),
		L.resolveDefault(getClients(), {})
	]);

	if (!Array.isArray(peers?.results))
		return { device, unavailable: true };

	return { device, info, clients, stations: peers.results };
}

function capability(bytes, bit) {
	const byte = bytes?.[bit >> 3];
	if (!Number.isInteger(byte) || byte < 0 || byte > 255)
		return _('Unknown');
	return (byte & (1 << (bit % 8))) ? _('Yes') : _('No');
}

function rate(kbps) {
	return Number.isFinite(kbps) && kbps > 0 ? _('%.1f Mbit/s').format(kbps / 1000) : '–';
}

function row(ap, station, hints) {
	const mac = station.mac.toUpperCase();
	const host = hints[mac] || hints[mac.toLowerCase()];
	const label = host?.name || host?.ipaddrs?.[0] || host?.ip6addrs?.[0];
	const client = ap.clients[mac] || ap.clients[mac.toLowerCase()];
	const freq = ap.info.frequency;
	// iwinfo transports the signed dBm reading in a 32-bit ubus field.
	const signal = station.signal | 0;

	return [
		E('span', { 'data-value': label || mac }, label
			? [ label, E('br'), E('small', {}, [ mac ]) ] : [ mac ]),
		E('span', { 'data-value': ap.device, 'title': ap.info.bssid }, [
			ap.info.ssid || '–', E('br'), E('small', {}, [ ap.device ])
		]),
		Number.isFinite(freq) && freq > 0 ? _('%.3f GHz').format(freq / 1000) : '–',
		signal < 0
			? E('span', { 'data-value': signal + 256 }, [ _('%d dBm').format(signal) ]) : '–',
		E('span', { 'data-value': station.rx?.rate || 0 }, [
			rate(station.rx?.rate), E('br'), rate(station.tx?.rate)
		]),
		capability(client?.rrm, 5),
		capability(client?.extended_capabilities, 19)
	];
}

return view.extend({
	handleSaveApply: null,
	handleSave: null,
	handleReset: null,

	async load() {
		const state = await mesh.status();
		const role = mesh.role(state);
		if (!role.supported || !role.agent)
			return { state };

		const radios = await mesh.accessPoints();
		if (!radios?.length)
			return { state, aps: radios };

		const [ aps, hints ] = await Promise.all([
			Promise.all(radios.map(getAP)), L.resolveDefault(getHints(), {})
		]);
		return { state, aps, hints };
	},

	render(data) {
		const role = mesh.role(data.state);
		if (!role.supported || !role.agent) {
			return E('div', { 'class': 'cbi-map' }, [
				E('h2', {}, [ _('Clients') ]),
				E('p', {}, [ _('This view requires a local agent. Open an access point to see its clients or select a supported role here.') ]),
				E('a', { 'class': 'btn cbi-button', 'href': mesh.page('settings') }, [ _('Settings') ])
			]);
		}

		const warning = E('p', { 'class': 'alert-message warning' });
		const table = new ui.Table([
			_('Client'), _('Access point'), _('Frequency'), _('Signal'),
			_('RX / TX rate'), _('802.11k'), _('802.11v')
		], { id: 'prplmesh-clients' });

		function update(snapshot) {
			const rows = [];
			const missing = [];

			for (const ap of snapshot?.aps || []) {
				if (ap.unavailable)
					missing.push(ap.device);
				else {
					for (const sta of ap.stations.sort((a, b) => L.naturalCompare(a.mac, b.mac)))
						rows.push(row(ap, sta, snapshot.hints));
				}
			}

			warning.hidden = !missing.length;
			warning.textContent = _('Unable to read client data for %s.').format(missing.join(', '));
			const empty = !snapshot?.aps || missing.length ? _('Client data unavailable')
				: !snapshot.aps.length ? _('No local access points found. Check Network → Wireless.')
				: _('No clients are connected to this device.');
			table.update(rows, E('em', {}, [ empty ]));
		}

		update(data);
		poll.add(async () => update(await L.resolveDefault(this.load(), null)), 10);
		return E('div', { 'class': 'cbi-map' }, [
			E('h2', {}, [ _('Local Wi-Fi clients') ]),
			E('div', { 'class': 'cbi-map-descr' }, [
				_('Clients on all local access points are listed, including those outside prplMesh. Support for 802.11k and 802.11v does not guarantee 6 GHz support.')
			]),
			warning, E('div', { 'style': 'overflow-x: auto' }, [ table.render() ])
		]);
	}
});
