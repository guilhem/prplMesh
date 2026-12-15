// SPDX-License-Identifier: BSD-2-Clause-Patent
'use strict';
'require baseclass';
'require rpc';

const status = rpc.declare({ object: 'luci.prplmesh', method: 'status', reject: true });

return baseclass.extend({
	status,

	roles: {
		'Multi-AP-Agent': _('Agent'),
		'Multi-AP-Controller-and-Agent': _('Controller and agent'),
		'Multi-AP-Controller': _('Controller')
	},

	modes: {
		off: _('Off'),
		observe: _('Observe'),
		suggest: _('Suggest')
	},

	notice(state) {
		const active = state.enabled || Object.values(state.processes || {}).some(p => p !== 'stopped');
		return E('div', { 'class': active ? 'alert-message warning' : 'alert-message notice' }, [
			active
				? _('Applying local changes can restart prplMesh and reconfigure live Wi-Fi networks. Review the profiles before applying.')
				: _('prplMesh is disabled. Saving changes prepares this device without starting the service.')
		]);
	}
});
