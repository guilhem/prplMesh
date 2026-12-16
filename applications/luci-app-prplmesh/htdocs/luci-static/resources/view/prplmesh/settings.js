// SPDX-License-Identifier: BSD-2-Clause-Patent
'use strict';
'require view';
'require form';
'require uci';
'require prplmesh as mesh';

function checkInterface(sid, name) {
	return /^[a-zA-Z0-9_][a-zA-Z0-9_.-]{0,14}$/.test(name) ||
		_('Enter a single Linux interface name of up to 15 characters.');
}

const agentRole = 'Multi-AP-Agent';
const combinedRole = 'Multi-AP-Controller-and-Agent';

function general(m, state, current) {
	const s = m.section(form.NamedSection, 'config', 'prplmesh', _('Local device'));
	const role = s.option(form.ListValue, 'management_mode', _('Role'), state.controller
		? _('Use one controller per network. Apply a role change before editing the new role’s settings.')
		: _('Install prplmesh-controller to run the controller on this device.'));
	if (!current.supported)
		role.value('', _('Choose a supported role'));
	role.value(agentRole, mesh.roles[agentRole]);
	if (state.controller)
		role.value(combinedRole, mesh.roles[combinedRole]);
	role.rmempty = false;
	role.forcewrite = true;
	role.validate = (sid, value) => value === agentRole || (state.controller && value === combinedRole) ||
		_('Choose a supported role.');
	role.write = function(sid, value) {
		// The controller flag follows the role. The gateway setting is independent.
		const master = value === combinedRole ? '1' : '0';
		if (uci.get('prplmesh', sid, 'management_mode') !== value)
			uci.set('prplmesh', sid, 'management_mode', value);
		if (uci.get('prplmesh', sid, 'master') !== master)
			uci.set('prplmesh', sid, 'master', master);
	};

	if (!current.supported)
		return;

	// OpenWrt's stock platform patch uses this value as a single bridge on both roles.
	const bridge = s.option(form.Value, 'backhaul_wire_iface', _('Wired backhaul bridge'));
	bridge.placeholder = 'br-lan';
	bridge.rmempty = false;
	bridge.validate = checkInterface;

	if (state.dpp) {
		const enabled = s.option(form.Flag, 'enabled', _('Enable prplMesh'),
			_('Pair both devices first. To manage startup at boot, use System → Startup.'));
		enabled.default = '0';
		enabled.rmempty = false;
		enabled.validate = sid => {
			if (state.enabled || enabled.formvalue(sid) !== '1')
				return true;
			if (role.formvalue(sid) !== state.role || bridge.formvalue(sid) !== state.bridge)
				return _('Apply the role and bridge changes first, then verify pairing before enabling prplMesh.');
			const peers = state.pairing.peers.length;
			return (state.canPair && state.pairing.identity && !state.pairing.error &&
				peers > 0 && (current.controller || peers === 1)) ||
				_('Complete DPP pairing before enabling prplMesh.');
		};
	}

	const measurements = s.option(form.ListValue, 'clients_measurement_mode', _('Client measurements'));
	measurements.value('0', _('Off'));
	measurements.value('1', _('All clients'));
	measurements.value('2', _('Only clients selected for steering'));
	measurements.default = '1';
	measurements.rmempty = false;
	if (current.controller) {
		for (const [ key, label, description ] of [
			[ 'assoc_sta_link_metrics_inclusion_policy', _('Include client link metrics'),
				_('The controller uses link metrics to score the current connection.') ],
			[ 'assoc_sta_traffic_stats_inclusion_policy', _('Include client traffic statistics'),
				_('The controller uses traffic statistics to verify a move.') ]
		]) {
			const metric = s.option(form.Flag, key, label, description);
			metric.default = '1';
			metric.rmempty = false;
			metric.depends('management_mode', combinedRole);
			metric.retain = true;
			metric.validate = sid => !state.steering_enabled || metric.formvalue(sid) === '1' ||
				_('Disable band steering before turning off a required metric.');
		}
	}
}

function bindings(m, aps) {
	const s = m.section(form.TableSection, 'wifi-device', _('Radio bindings'),
		_('Choose the primary AP interface for each radio. If the radio is offline, enter its Linux interface name.'));
	s.addremove = false;

	const iface = s.option(form.Value, 'hostap_iface', _('AP interface'));
	const eligible = s.option(form.DynamicList, 'hostap_iface_steer_vaps', _('Steering interfaces'),
		_('Leave empty to use only the primary AP. Otherwise list all eligible interfaces on this radio, including the primary AP if needed.'));
	eligible.load = sid => uci.get('prplmesh', sid, 'hostap_iface_steer_vaps')?.split(',').filter(Boolean) || [];
	eligible.write = (sid, names) => {
		// LuCI can save a list edit and a primary interface rename in the same pass.
		const previous = iface.cfgvalue(sid);
		const primary = iface.formvalue(sid);
		const updated = names.map(name => primary && name === previous ? primary : name);
		uci.set('prplmesh', sid, 'hostap_iface_steer_vaps', Array.from(new Set(updated)).join(','));
	};
	eligible.validate = (sid, name) => !name || checkInterface(sid, name);

	for (const { device, info } of aps || []) {
		if (!info?.mode || checkInterface(null, device) !== true)
			continue;

		const label = info.frequency ? device + ' · ' + _('%.3f GHz').format(info.frequency / 1000) : device;
		iface.value(device, label);
		eligible.value(device, label);
	}
	iface.rmempty = false;
	iface.validate = function(sid, name) {
		// Reserve the previous names until the change has been saved. This also
		// prevents a swap from retargeting another radio in the mandatory list.
		for (const other of s.cfgsections()) {
			if (other !== sid && (this.formvalue(other) === name || this.cfgvalue(other) === name))
				return _('Choose an interface that is not assigned to another radio.');
		}
		return checkInterface(sid, name);
	};
	iface.write = function(sid, name) {
		const previous = this.cfgvalue(sid);
		for (const [ section, key ] of [
			[ 'config', 'mandatory_interfaces' ],
			[ sid, 'hostap_iface_monitor_vaps' ],
			[ sid, 'hostap_iface_steer_vaps' ]
		]) {
			const list = uci.get('prplmesh', section, key)?.split(',');
			if (list?.includes(previous)) {
				const renamed = list.map(i => i === previous ? name : i);
				uci.set('prplmesh', section, key, Array.from(new Set(renamed)).join(','));
			}
		}
		uci.set('prplmesh', sid, 'hostap_iface', name);
	};
}

return view.extend({
	async load() {
		const state = await mesh.status();
		const current = mesh.role(state);
		const aps = L.hasViewPermission() && current.supported && current.agent
			? await mesh.accessPoints() : null;
		return [ state, aps ];
	},

	async render([ state, aps ]) {
		const current = mesh.role(state);
		const nodes = [ E('h2', {}, [ _('prplMesh settings') ]) ];
		if (!current.supported) {
			nodes.push(E('p', { 'class': 'alert-message warning' }, [
				current.controller && !state.controller
					? _('The controller package is missing. Install prplmesh-controller or choose Agent.')
					: _('This role is unsupported. Choose Agent or run the controller together with an agent.')
			]));
		}
		if (!L.hasViewPermission()) {
			this.handleSave = this.handleSaveApply = this.handleReset = null;
			nodes.push(E('p', {}, [ _('Local role'), ' · ', current.label ]));
			if (current.supported)
				nodes.push(E('p', {}, [ _('Wired backhaul bridge'), ' · ', state.bridge || '–' ]));
			nodes.push(E('p', {}, [ _('Administrator access is required to edit prplMesh settings.') ]));
			return E('div', { 'class': 'cbi-map' }, nodes);
		}

		const m = new form.Map('prplmesh');
		general(m, state, current);
		if (current.supported && current.agent) {
			bindings(m, aps);
			nodes.push(E('p', { 'class': 'cbi-map-descr' }, [
				_('OpenWrt manages Wi-Fi. Select the local interfaces that prplMesh can measure and use for steering.')
			]));
		}
		nodes.push(mesh.notice(state), await m.render());
		if (current.supported && current.agent)
			nodes.push(E('a', { 'class': 'btn cbi-button', 'href': L.url('admin', 'network', 'wireless') },
				[ _('Manage Wi-Fi in OpenWrt') ]));
		return E('div', {}, nodes);
	}
});
