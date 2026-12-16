// SPDX-License-Identifier: BSD-2-Clause-Patent
'use strict';
'require baseclass';
'require rpc';

const status = rpc.declare({ object: 'luci.prplmesh', method: 'status', reject: true });

const devices = rpc.declare({ object: 'iwinfo', method: 'devices', reject: true });
const info = rpc.declare({ object: 'iwinfo', method: 'info', params: [ 'device' ], reject: true });

return baseclass.extend({
	status,
	info,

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
