// SPDX-License-Identifier: BSD-2-Clause-Patent
'use strict';
'require view';
'require rpc';
'require ui';
'require prplmesh as mesh';

const pairing = rpc.declare({ object: 'luci.prplmesh', method: 'pairing', reject: true });
const create = rpc.declare({ object: 'luci.prplmesh', method: 'createIdentity', reject: true });
const update = rpc.declare({ object: 'luci.prplmesh', method: 'updatePeer',
	params: [ 'role', 'action', 'uri', 'previous', 'dynamic' ], reject: true });

function button(title, fn, kind = 'action') {
	return E('button', { 'class': 'btn cbi-button cbi-button-' + kind,
		'type': 'button', 'click': ui.createHandlerFn(null, fn) }, [ title ]);
}

function reason(error) {
	switch (error) {
	case 'upgrade': return _('Update the native prplMesh packages on this device to use DPP pairing.');
	case 'busy': return _('Another operation is in progress. Try again shortly.');
	case 'setup': return _('Check the role and wired bridge, then refresh this page.');
	case 'invalid': case 'rejected': return _('Check the public code and refresh the list before trying again.');
	case 'identity': return _('Unable to read the public identity. Check the transport installation.');
	default: return _('Pairing is unavailable. Refresh this page to check the current state.');
	}
}

function notify(message, type = 'error') {
	ui.addNotification(null, E('p', {}, [ message ]), type);
}

function localCode(uri) {
	const code = E('textarea', { 'readonly': true, 'rows': 5, 'wrap': 'soft', 'dir': 'ltr',
		'aria-label': _('Public code'), 'style': 'width:100%;font-family:monospace;field-sizing:content;min-height:4em;max-height:12em;margin-bottom:.5em' }, [ uri ]);
	const feedback = E('span', { 'role': 'status' });
	return E('div', {}, [ code, E('div', {}, [ button(_('Copy public code'), async () => {
		try {
			await navigator.clipboard.writeText(code.value);
			feedback.textContent = _('Copied');
		} catch {
			code.focus();
			code.select();
			feedback.textContent = _('Copy the selected code manually.');
		}
	}), ' ', feedback ]) ]);
}

function peerLabel(peer) {
	const mac = peer.mac || peer.pinned;
	if (mac)
		return mesh.identity(mac, peer.name, peer.ip);
	if (!peer.uri)
		return _('Awaiting authentication');
	// The start of a DPP URI is common to many devices. Show the end of
	// the key and let an administrator check the full code before editing.
	return E('details', {}, [
		E('summary', {}, [ _('Public code'), ' …', peer.uri.slice(-14, -2) ]),
		E('code', { 'style': 'overflow-wrap:anywhere' }, [ peer.uri ])
	]);
}

function edit(state, uri, peer, action, refresh) {
	const add = action === 'add', remove = action === 'remove', policy = action === 'policy';
	const title = add ? (mesh.role(state).controller ? _('Add agent') : _('Add controller'))
		: remove ? _('Remove device') : policy ? _('Edit pairing') : _('Replace public code');
	const field = E('textarea', { 'rows': 4, 'dir': 'ltr', 'maxlength': 1024, 'aria-label': _('Public code'),
		'style': 'width:100%;font-family:monospace;field-sizing:content;min-height:4em;max-height:12em;margin-bottom:.5em' });
	const dynamic = E('input', { 'type': 'checkbox', 'class': 'cbi-input-checkbox' });
	dynamic.checked = !!peer?.dynamic;
	const error = E('p', { 'role': 'alert', 'class': 'text-danger' });
	const cancel = button(_('Cancel'), () => ui.hideModal(), 'neutral');
	const submit = button(policy ? _('Save') : title, async () => {
		if (policy && dynamic.checked === peer.dynamic)
			return ui.hideModal();
		const key = remove || policy ? peer.uri : field.value.trim();
		if (!/^DPP:(V:2;)?K:[a-zA-Z0-9+\/]+=*;;$/.test(key) || key.length > 1024) {
			error.textContent = _('Paste only the public code beginning with DPP.');
			return;
		}
		if (!remove && !policy && (key === uri || state.pairing.peers.some(p => p.uri === key))) {
			error.textContent = add ? _('Use a different device that is not already registered.')
				: _('Use a new code from the same device.');
			return;
		}

		cancel.disabled = true;
		const result = await L.resolveDefault(update(state.role, action, key,
			action === 'replace' ? peer.uri : '-', dynamic.checked), null);
		cancel.disabled = false;
		if (!result?.saved) {
			error.textContent = reason(result?.error);
			return;
		}
		ui.hideModal();
		if (result.uncertain)
			notify(_('The device list changed but could not be synced to storage. Verify the list before rebooting.'), 'warning');
		if (result.restarted === false)
			notify(_('Saved. Restart prplMesh on this device to apply the change.'), 'warning');
		await refresh();
	}, remove ? 'negative' : 'positive');
	ui.showModal(title, [
		...(add ? [] : [ peerLabel(peer) ]),
		...(remove ? [ E('p', {}, [ _('This device will no longer be trusted. Remove the pairing at the other end too.') ]) ]
			: policy ? [] : [ E('p', {}, [ _('Paste the public code copied directly from the other device.') ]), field ]),
		...(remove ? [] : [
			E('label', {}, [ dynamic, ' ', _('Allow MAC address changes') ]),
			E('p', { 'class': 'cbi-value-description' }, [
				_('By default, prplMesh keeps the first authenticated MAC address. Enable this option to accept a new address after the device authenticates with the same key.')
			])
		]),
		E('p', {}, [ _('Changes take effect immediately and restart prplMesh if enabled. Wi-Fi settings stay unchanged.') ]),
		error, E('div', { 'class': 'right' }, [ cancel, ' ', submit ])
	]);
	if (policy)
		dynamic.focus();
	else if (!remove)
		field.focus();
}

async function loadPairing() {
	let data;
	if (L.hasViewPermission()) {
		data = await L.resolveDefault(pairing(), null);
		if (!data?.state)
			data = { state: await mesh.status(), error: data?.error || 'unavailable' };
	}
	else
		data = { state: await mesh.status() };
	if (data.state.pairing.peers.some(p => p.mac))
		data.hints = await mesh.hints();
	return data;
}

return view.extend({
	handleSaveApply: null,
	handleSave: null,
	handleReset: null,
	load: loadPairing,

	render(data) {
		const content = E('div', { 'class': 'cbi-map' });

		async function refresh() {
			const snapshot = await L.resolveDefault(loadPairing(), null);
			if (snapshot)
				draw(snapshot);
			else
				notify(_('Refresh failed. Showing the last known local state.'));
		}

		function draw({ state, uri, error, hints }) {
			const role = mesh.role(state);
			const peers = state.pairing.peers.map(p => ({ ...p, ...mesh.host(hints, p.mac) }));
			const nodes = [ E('h2', {}, [ _('Wired DPP pairing') ]) ];
			const admin = L.hasViewPermission() && !error && !state.pairing.error && state.canPair;
			if (!role.supported || !state.canPair)
				nodes.push(E('p', { 'class': 'alert-message warning' }, [ reason('setup'), ' ',
					E('a', { 'href': mesh.page('settings') }, [ _('Settings') ]) ]));
			else if (state.pairing.error || error)
				nodes.push(E('p', { 'class': 'alert-message warning' }, [
					state.pairing.error ? _('Cannot read the paired devices file. Check it on this device.') : reason(error) ]));
			if (admin) {
				nodes.push(E('h3', {}, [ role.controller ? _('This controller') : _('This agent') ]),
					E('p', {}, [ role.controller
						? _('On each remote agent, add this controller using the code below. Then add each agent here. The local agent is already included.')
						: _('Add this code on the controller, then add the controller here. Only exchange codes with devices you trust.') ]));
				if (uri)
					nodes.push(localCode(uri));
				else
					nodes.push(button(_('Create public code'), async () => {
						const response = await L.resolveDefault(create(), null);
						if (response?.uri)
							draw({ ...response, hints });
						else
							notify(reason(response?.error));
					}, 'positive'));
			}
			nodes.push(E('h3', {}, [ role.controller ? _('Remote agents') : _('Controller') ]));
			if (!role.controller && peers.length > 1)
				nodes.push(E('p', { 'class': 'alert-message warning' }, [ _('Keep only one controller on this agent.') ]));
			if (peers.length) {
				const actions = admin && uri;
				const table = new ui.Table([ _('Device'), _('Link'), _('Last authenticated traffic'), _('MAC policy'),
					...(actions ? [ _('Actions') ] : []) ], { id: 'prplmesh-peers' });
				nodes.push(table.render());
				table.update(peers.map(p => [
					peerLabel(p),
					p.age == null ? _('Waiting') : E('span', { 'class': 'label success' }, [ _('Authenticated') ]),
					p.age == null ? '–' : _('%d s ago').format(p.age),
					p.dynamic ? _('Changes allowed') : _('Fixed'),
					...(actions ? [ E('div', {}, [
						button(_('Edit'), () => edit(state, uri, p, 'policy', refresh)),
						' ', button(_('Replace code'), () => edit(state, uri, p, 'replace', refresh)),
						' ', button(_('Remove'), () => edit(state, uri, p, 'remove', refresh), 'negative')
					]) ] : [])
				]));
			} else if (!state.pairing.error)
				nodes.push(E('p', {}, [ role.controller ? _('No remote agents registered.') : _('No controller registered.') ]));
			if (admin && uri && (role.controller || !peers.length))
				nodes.push(button(role.controller ? _('Add agent') : _('Add controller'),
					() => edit(state, uri, null, 'add', refresh), 'positive'), ' ');
			nodes.push(button(_('Refresh'), refresh));
			if (peers.length && !state.enabled)
				nodes.push(E('p', {}, [ _('Pairing is saved locally. Enable prplMesh on both devices to authenticate the link.'), ' ',
					E('a', { 'href': mesh.page('settings') }, [ _('Settings') ]) ]));
			content.replaceChildren(...nodes);
		}
		draw(data);
		return content;
	}
});
