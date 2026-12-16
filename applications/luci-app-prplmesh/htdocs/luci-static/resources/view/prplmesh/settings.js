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

function general(m, state) {
	const s = m.section(form.NamedSection, 'config', 'prplmesh', _('Local device'));
	const role = s.option(form.ListValue, 'management_mode', _('Role'),
		_('Use one controller per network. The controller package must be installed locally to select a controller role.'));
	for (const [ value, label ] of Object.entries(mesh.roles))
		if (state.controller || value === 'Multi-AP-Agent' || value === state.role)
			role.value(value, label);
	role.rmempty = false;
	role.write = function(sid, value) {
		uci.set('prplmesh', sid, 'management_mode', value);
		uci.set('prplmesh', sid, 'master', value === 'Multi-AP-Agent' ? '0' : '1');
	};

	// OpenWrt's stock platform patch uses this value as a single bridge on both roles.
	const bridge = s.option(form.Value, 'backhaul_wire_iface', _('Wired backhaul bridge'));
	bridge.placeholder = 'br-lan';
	bridge.rmempty = false;
	bridge.validate = checkInterface;

	const measurements = s.option(form.ListValue, 'clients_measurement_mode', _('Client measurements'));
	measurements.value('0', _('Off'));
	measurements.value('1', _('All clients'));
	measurements.value('2', _('Only clients selected for steering'));
	measurements.default = '1';
	measurements.rmempty = false;
	if (state.controller) {
		const links = s.option(form.Flag, 'assoc_sta_link_metrics_inclusion_policy',
			_('Include client link metrics'), _('Required to measure the current connection for band steering.'));
		links.default = '1';
		links.rmempty = false;
		const traffic = s.option(form.Flag, 'assoc_sta_traffic_stats_inclusion_policy',
			_('Include client traffic statistics'), _('Required to confirm traffic after a voluntary transition.'));
		traffic.default = '1';
		traffic.rmempty = false;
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
	eligible.write = (sid, names) => uci.set('prplmesh', sid, 'hostap_iface_steer_vaps', names.join(','));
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
		return Promise.all([ mesh.status(), L.hasViewPermission() ? mesh.accessPoints() : null ]);
	},

	async render([ state, aps ]) {
		if (!L.hasViewPermission()) {
			this.handleSave = this.handleSaveApply = this.handleReset = null;
			return E('p', {}, [ _('Administrator access is required to edit prplMesh settings.') ]);
		}

		const m = new form.Map('prplmesh', _('prplMesh settings'),
			_('With prplMesh 6.2.0-r9 or later on every node, OpenWrt manages Wi-Fi. These settings control local measurements and steering.'));
		general(m, state);
		bindings(m, aps);
		return E('div', {}, [
			mesh.notice(state),
			E('a', { 'class': 'btn cbi-button', 'href': L.url('admin', 'network', 'wireless') },
				[ _('Manage Wi-Fi in OpenWrt') ]),
			await m.render()
		]);
	}
});
