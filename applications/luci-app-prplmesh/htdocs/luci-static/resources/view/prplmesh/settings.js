// SPDX-License-Identifier: BSD-2-Clause-Patent
'use strict';
'require view';
'require form';
'require uci';
'require ui';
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

function bindings(m) {
	const s = m.section(form.TableSection, 'wifi-device', _('Radio bindings'),
		_('Match the primary access point to the existing OpenWrt wireless sections. Changes affect prplMesh on this device only.'));
	s.addremove = false;

	const iface = s.option(form.Value, 'hostap_iface', _('AP interface'));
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
			if (list?.includes(previous))
				uci.set('prplmesh', section, key, list.map(i => i === previous ? name : i).join(','));
		}
		uci.set('prplmesh', sid, 'hostap_iface', name);
	};

	for (const [ key, title ] of [
		[ 'wireless_section', _('Wi-Fi interface section') ],
		[ 'wireless_device', _('Radio section') ]
	]) {
		const option = s.option(form.Value, key, title);
		option.datatype = 'uciname';
		option.rmempty = false;
	}
}

function profiles() {
	const table = new ui.Table([ _('SSID'), _('Bands'), _('Encryption'), _('Purpose') ],
		{ id: 'prplmesh-profiles' });
	const rows = uci.sections('prplmesh', 'bss_profile').map(p => {
		const purpose = [];
		if (!/^(0|false|no|off)$/i.test(p.fronthaul)) purpose.push(_('Clients'));
		if (/^(1|true|yes|on)$/i.test(p.backhaul)) purpose.push(_('Backhaul'));
		return [ p.ssid, p.bands, p.encryption, purpose.join(', ') ].map(v => E('span', {}, [ v || '–' ]));
	});
	table.update(rows, E('em', {}, [ _('No explicit profiles defined') ]));
	return E('div', { 'class': 'cbi-section' }, [
		E('h3', {}, [ _('Configured Wi-Fi profiles') ]),
		E('p', {}, [ _('These are the saved prplMesh profiles. Changing a network under Wireless does not synchronize its passphrase here.') ]),
		E('div', { 'style': 'overflow-x: auto' }, [ table.render() ])
	]);
}

return view.extend({
	load: mesh.status,

	async render(state) {
		if (!L.hasViewPermission()) {
			this.handleSave = this.handleSaveApply = this.handleReset = null;
			return E('p', {}, [ _('Administrator access is required to edit prplMesh settings.') ]);
		}

		const m = new form.Map('prplmesh', _('prplMesh settings'),
			_('Starting prplMesh can replace existing Wi-Fi profiles. Service activation is kept separate from these settings.'));
		general(m, state);
		bindings(m);
		return E('div', {}, [ mesh.notice(state), await m.render(), profiles() ]);
	}
});
