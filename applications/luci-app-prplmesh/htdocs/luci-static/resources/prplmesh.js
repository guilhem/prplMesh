// SPDX-License-Identifier: BSD-2-Clause-Patent
'use strict';
'require baseclass';
'require rpc';

const status = rpc.declare({ object: 'luci.prplmesh', method: 'status', reject: true });
const getMap = rpc.declare({ object: 'luci.prplmesh', method: 'topology', reject: true });
const getHints = rpc.declare({ object: 'luci-rpc', method: 'getHostHints', expect: { '': {} } });

const devices = rpc.declare({ object: 'iwinfo', method: 'devices', reject: true });
const info = rpc.declare({ object: 'iwinfo', method: 'info', params: [ 'device' ], reject: true });

function host(hints, mac, name, ipv4) {
	const hint = mac && (hints?.[mac.toUpperCase()] || hints?.[mac.toLowerCase()]);
	const known = value => typeof value === 'string' && value && value !== 'N/A' && value !== '0.0.0.0' && value !== '::';
	return {
		name: [ hint?.name, name ].find(known),
		ip: [ hint?.ipaddrs?.[0], ipv4, hint?.ip6addrs?.[0] ].find(known)
	};
}

function identity(mac, label, detail) {
	const values = Array.from(new Set([ label, detail, mac ].filter(Boolean)));
	const title = values.shift() || '–';
	return E('span', { 'data-value': title }, values.length
		? [ title, E('br'), E('small', {}, [ values.join(' · ') ]) ] : [ title ]);
}

// bml_conn_map indents children by four spaces. A nested agent can appear
// before its parent's radios, so the last bridge seen is not always their owner.
function parseMap(lines) {
	const bridges = [], aps = [], clients = [], levels = [];
	for (const line of lines) {
		const text = line.trimStart();
		const depth = (line.length - text.length) / 4;
		if (!Number.isInteger(depth))
			continue;
		levels.length = depth;
		const parent = levels[depth - 1] || {};
		let m;
		if ((m = text.match(/^(GW|IRE)_BRIDGE: (?:name: (.*), )?AL-MAC: ([0-9a-f:]{17}), ipv4: ([0-9.]+), Status: (Active|Inactive)$/i))) {
			const bridge = { gateway: m[1] === 'GW', name: m[2], mac: m[3], ipv4: m[4], active: m[5] === 'Active' };
			bridges.push(bridge);
			levels.push({ bridge });
		}
		else if (text.startsWith('ETHERNET:')) {
			levels.push({ bridge: parent.bridge, wired: true });
		}
		else if ((m = text.match(/^RADIO(?:: \S*)? mac: [0-9a-f:]{17}, ch: (\d+|N\/A)(?:\(CAC\))?, bw: .*, freq: (\d+)MHz$/i))) {
			levels.push({ bridge: parent.bridge, channel: +m[1] || undefined, frequency: +m[2] || undefined });
		}
		else if ((m = text.match(/^[fb]VAP\[\d+\]: \S* bssid: ([0-9a-f:]{17}), ssid: (.*)$/i))) {
			const ap = { ...parent, bssid: m[1], ssid: m[2] === 'N/A' ? '' : m[2] };
			aps.push(ap);
			levels.push({ bridge: ap.bridge, ap });
		}
		else if ((m = text.match(/^CLIENT: mac: ([0-9a-f:]{17}), ipv4: ([0-9.]+)(?:, name: (.*?))?(?:, ch: \d+, bw: .*, rx_rssi: (-?\d+))?$/i))) {
			clients.push({ ...parent, mac: m[1], ipv4: m[2], name: m[3], signal: +m[4] });
		}
	}
	return { bridges, aps, clients };
}

function networkLabel({ ssid, frequency }) {
	const band = frequency >= 5925 && frequency <= 7125 ? _('6 GHz')
		: frequency >= 4900 && frequency < 5925 ? _('5 GHz')
		: frequency >= 2400 && frequency <= 2500 ? _('2.4 GHz') : null;
	return [ ssid, band ].filter(Boolean).join(' · ');
}

function bridgeLabel(bridge, hints, localAddress) {
	const { name, ip } = host(hints, bridge.mac, bridge.name, bridge.ipv4);
	return name || ip || (localAddress && bridge.mac?.toLowerCase() === localAddress.toLowerCase()
		? _('This device') : bridge.gateway ? _('Gateway') : _('Agent'));
}

return baseclass.extend({
	status,
	info,
	getMap,
	parseMap,
	host,
	identity,
	networkLabel,
	bridgeLabel,

	mapError(map) {
		if (map?.error === 'busy')
			return _('A query is already in progress.');
		if (!Array.isArray(map?.lines))
			return _('The controller did not return a map. Check the service and try again.');
		return map.lines.length ? null : _('The controller returned an empty map.');
	},

	apLabel(ap, hints, localAddress) {
		const device = ap.bridge && bridgeLabel(ap.bridge, hints, localAddress);
		return [ device, networkLabel(ap) ].filter(Boolean).join(' · ');
	},

	hints() {
		return L.resolveDefault(getHints(), {});
	},

	async accessPoints() {
		const radios = await L.resolveDefault(devices(), null);
		if (!Array.isArray(radios?.devices))
			return null;

		const interfaces = await Promise.all(radios.devices.sort(L.naturalCompare).map(async device => ({
			device, info: await L.resolveDefault(info(device), null)
		})));
		// Keep unreadable interfaces so the Clients view can flag partial results.
		return interfaces.filter(ap => !ap.info?.mode || ap.info.mode === 'Master' || ap.info.mode === 'ap');
	},

	roles: {
		'Multi-AP-Agent': _('Agent'),
		'Multi-AP-Controller-and-Agent': _('Controller and agent'),
		'Multi-AP-Controller': _('Controller')
	},

	role(state) {
		const combined = state.role === 'Multi-AP-Controller-and-Agent';
		const agent = combined || state.role === 'Multi-AP-Agent';
		const controller = combined || state.role === 'Multi-AP-Controller';
		return {
			agent, controller, supported: agent && (!controller || !!state.controller),
			label: this.roles[state.role] || _('Unknown')
		};
	},

	page(name) {
		return L.url('admin', 'network', 'prplmesh', name);
	},

	notice(state) {
		const active = state.enabled || Object.values(state.processes || {}).some(p => p !== 'stopped');
		return E('div', { 'class': active ? 'alert-message warning' : 'alert-message notice' }, [
			active
				? _('Applying changes can restart prplMesh and briefly interrupt measurements and steering.')
				: _('prplMesh is disabled. You can prepare this device before enabling it.')
		]);
	}
});
