// SPDX-License-Identifier: BSD-2-Clause-Patent
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { test } from 'node:test';

const app = new URL('../../applications/luci-app-prplmesh/', import.meta.url);
const read = path => readFileSync(new URL(path, app), 'utf8');
const json = path => JSON.parse(read('root/usr/share/' + path + '/luci-app-prplmesh.json'));

// LuCI injects modules and expects the script body to return a view.
function view(name, overrides = {}) {
    const bindings = {
        view: { extend: obj => obj },
        rpc: { declare: () => () => Promise.reject(new Error('unexpected RPC')) },
        _: s => s,
        E: (tag, attrs, children) => ({ tag, attrs, children }),
        L: { hasViewPermission: () => false },
        baseclass: { extend: obj => obj },
        ...overrides
    };
    bindings.L.url ??= (...parts) => parts.join('/');
    const lib = read('htdocs/luci-static/resources/prplmesh.js');
    bindings.mesh = new Function(...Object.keys(bindings), lib)(...Object.values(bindings));
    const source = read('htdocs/luci-static/resources/view/prplmesh/' + name + '.js');
    return new Function(...Object.keys(bindings), source)(...Object.values(bindings));
}

test('all views load and read access is limited to telemetry and writes are scoped to prplmesh', async () => {
    const policy = json('rpcd/acl.d')['luci-app-prplmesh'];
    assert.deepEqual(Object.keys(policy.read), ['ubus']);
    assert.deepEqual(policy.read.ubus, {
        'luci.prplmesh': ['status', 'topology', 'decisions'],
        iwinfo: ['devices', 'info', 'assoclist'],
        'hostapd.*': ['get_clients'],
        'luci-rpc': ['getHostHints']
    });
    assert.deepEqual(policy.write, {
        uci: { prplmesh: ['read', 'write'] },
        ubus: { 'luci.prplmesh': ['pairing', 'createIdentity', 'updatePeer'] }
    });
    for (const [path, { action, depends }] of Object.entries(json('luci/menu.d'))) {
        if (action.type !== 'view') continue;
        const name = path.split('/').pop();
        assert.equal(action.path, 'prplmesh/' + name);
        const page = view(name);
        if (['settings', 'steering', 'pairing'].includes(name))
            assert.deepEqual(depends.acl, ['luci-app-prplmesh']);
        if (name === 'settings' || name === 'steering') {
            const state = { steering_enabled: false, controller: false };
            await page.render(name === 'settings' ? [state, null] : state);
        }
        assert.equal(page.handleSave, null);
        assert.equal(page.handleSaveApply, null);
        assert.equal(page.handleReset, null);
    }
});

async function formOptions(page, values, controller = true, state = {}, aps = null) {
    const options = {};
    const form = {
        Flag: Symbol.for('Flag'),
        DynamicList: Symbol.for('DynamicList'),
        Map: class {
            section() { return this; }
            tab() {}
            taboption(tab, ...args) { return this.option(...args); }
            cfgsections() { return ['radio0', 'radio1']; }
            option(type, name) {
                return options[name] = { type,
                    value(key, label) { this.choices.push(key); this.labels.push(label); },
                    choices: [], labels: [],
                    depends(key, value) { this.dependency = [key, value]; },
                    formvalue: sid => values[sid + '.' + name],
                    cfgvalue: sid => values[sid + '.' + name]
                };
            }
            render() {}
        }
    };
    const uci = {
        get: (config, sid, key) => values[sid + '.' + key],
        set(config, sid, key, value) {
            assert.equal(config, 'prplmesh');
            values[sid + '.' + key] = value;
        }
    };
    const ui = { Table: class { render() {} } };
    const L = { hasViewPermission: () => true, url: (...parts) => parts.join('/') };
    const v = view(page, {
        form, uci, ui, poll: { add() {} }, L,
        _: s => s === '%.3f GHz' ? { format: v => v.toFixed(3) + ' GHz' } : s
    });
    const data = { controller, role: 'Multi-AP-Agent', ...state };
    const dom = await v.render(page === 'settings' ? [data, aps] : data);
    if (page === 'settings')
        assert.equal(JSON.stringify(dom).includes('admin/network/wireless'), !!options.hostap_iface);
    return options;
}

test('steering keeps scoring on controllers and requires both metrics policies', async () => {
    const agent = await formOptions('steering', { 'config.steering_enabled': '1' }, true);
    assert.deepEqual(Object.keys(agent), ['steering_enabled']);
    assert.equal(agent.steering_enabled.type, Symbol.for('Flag'));
    assert.equal(agent.steering_enabled.default, '0');
    assert.equal(agent.steering_enabled.rmempty, false);
    assert.equal(agent.steering_enabled.validate('config', '1'), true);
    const role = 'Multi-AP-Controller-and-Agent';
    for (const [link_metrics, traffic_stats] of [[false, false], [true, false], [false, true], [true, true]]) {
        // LuCI passes the checkbox's HTML value even when the box is unchecked.
        const values = { 'config.steering_enabled': '0' };
        const state = { role, traffic_stats, link_metrics };
        const options = await formOptions('steering', values, true, state);
        assert.equal(options.steering_enabled.validate('config', '1'), true);
        values['config.steering_enabled'] = '1';
        assert.equal(options.steering_enabled.validate('config', '1') === true, traffic_stats && link_metrics);
    }
    const values = {};
    const settings = await formOptions('settings', values, true, { role, steering_enabled: true });
    for (const name of ['assoc_sta_link_metrics_inclusion_policy', 'assoc_sta_traffic_stats_inclusion_policy']) {
        const metric = settings[name];
        assert.equal(metric.default, '1');
        assert.equal(metric.retain, true);
        assert.deepEqual(metric.dependency, ['management_mode', role]);
        values['config.' + name] = '0';
        assert.notEqual(metric.validate('config', '1'), true);
        values['config.' + name] = '1';
        assert.equal(metric.validate('config', '1'), true);
    }
});

test('scoring defaults, bounds and relative weights match the controller', async () => {
    const values = {};
    const options = await formOptions('steering', values, true, { role: 'Multi-AP-Controller-and-Agent' });
    const defaults = {
        steering_min_gain: 5,
        steering_preference_2g: 20, steering_preference_5g: 60, steering_preference_6g: 100,
        steering_weight_capacity: 30, steering_weight_airtime: 25, steering_weight_signal: 15,
        steering_weight_band: 15, steering_weight_backhaul: 10, steering_weight_history: 5
    };
    for (const [key, value] of Object.entries(defaults)) {
        const field = options[key];
        assert.equal(field.default, String(value));
        assert.equal(field.rmempty, false);
        assert.equal(field.validate('config', '100'), true);
        for (const invalid of ['-1', '101', '1.1', '', '1e1', '10px'])
            assert.notEqual(field.validate('config', invalid), true);
    }
    assert.notEqual(options.steering_min_gain.validate('config', '0'), true);
    assert.equal(options.steering_preference_6g.validate('config', '0'), true);
    const weights = Object.keys(defaults).filter(key => key.includes('_weight_'));
    for (const key of weights) values['config.' + key] = '0';
    assert.notEqual(options.steering_weight_band.validate('config', '0'), true);
    values['config.steering_weight_band'] = '7';
    assert.equal(options.steering_weight_history.validate('config', '0'), true);
    assert.equal(options.steering_weight_history.validate('config', '100'), true);
});

test('read-only steering displays the local setting and only polls on a controller', async () => {
    for (const role of ['Multi-AP-Agent', 'Multi-AP-Controller', 'Multi-AP-Controller-and-Agent']) {
        let polls = 0;
        const page = view('steering', {
            ui: { Table: class { render() {} } },
            poll: { add() { polls++; } }
        });
        const result = await page.render({ controller: true, role, steering_enabled: true, traffic_stats: true, link_metrics: true });
        if (role === 'Multi-AP-Controller')
            assert.match(JSON.stringify(result), /admin\/network\/prplmesh\/settings/);
        else
            assert.match(JSON.stringify(result), /Band steering.*Yes/);
        assert.equal(page.handleSaveApply, null);
        assert.equal(polls, role === 'Multi-AP-Agent' ? 0 : 1);
    }
});

test('decision history shows score components and hides unavailable measurements', async () => {
    let refresh, rows;
    const event = {
        time: 12345, sta: '02:00:00:00:00:01', target: '02:00:00:00:00:02', from: '2.4', to: '5',
        current: 60, score: 67, capacity: 75, airtime: 80, signal: 70, band: 60, backhaul: 0,
        history: 100, hits: 2, result: 'better'
    };
    const events = [
        { time: 12344, sta: event.sta, result: 'no longer associated' },
        { time: 12345, sta: event.sta, result: 'could not send steering request' },
        { ...event, result: 'missing' }, { ...event, current: 70, result: 'stay' }, event
    ];
    const page = view('steering', {
        poll: { add(fn) { refresh = fn; } },
        rpc: { declare: () => async () => ({ events }) },
        L: { hasViewPermission: () => false, resolveDefault: p => p },
        ui: { Table: class { update(data) { rows = data; } render() {} } }
    });
    await page.render({ controller: true, role: 'Multi-AP-Controller-and-Agent' });
    await refresh();
    assert.equal(rows[0][2], '2.4 → 5 GHz');
    assert.equal(rows[0][3].children[0], event.target);
    assert.equal(rows[0][5].tag, 'details');
    assert.equal(rows[0][5].children.length, 7);
    assert.match(JSON.stringify(rows[0][5]), /Available airtime.*80/);
    assert.deepEqual(rows[0].slice(6), ['+7', '2 / 3', 'Gain confirmed this round']);
    assert.equal(rows[1][6], '-3');
    assert.deepEqual(rows[2].slice(4, 7), ['–', '–', '–']);
    assert.equal(rows[2][8], 'Incomplete measurements');
    assert.equal(rows[3][8], 'Request failed');
    assert.equal(rows[4][8], 'Client left the source access point');
    assert.deepEqual(rows[3].slice(4, 8), ['–', '–', '–', '–']);
});

test('roles and radio renames keep related prplMesh options consistent', async () => {
    const values = {
        'config.gateway': '0',
        'config.mandatory_interfaces': 'phy0-ap0,phy1-ap0',
        'radio0.hostap_iface': 'phy0-ap0',
        'radio0.hostap_iface_monitor_vaps': 'phy0-ap0,phy0-ap1,phy0-ap2',
        'radio0.hostap_iface_steer_vaps': 'phy0-ap0',
        'radio1.hostap_iface': 'phy1-ap0'
    };
    const agent = await formOptions('settings', values, false);
    assert.deepEqual(agent.management_mode.choices, ['Multi-AP-Agent']);
    assert.equal(agent.gateway, undefined);
    assert.equal(agent.radio_stats_enable, undefined);
    assert.equal(agent.backhaul_wire_iface.validate('config', 'br-lan'), true);
    assert.notEqual(agent.backhaul_wire_iface.validate('config', 'eth0,eth1'), true);
    assert.notEqual(agent.backhaul_wire_iface.validate('config', 'bridge0123456789'), true);
    const { management_mode: role, hostap_iface: ap } = await formOptions('settings', values);
    assert.deepEqual(role.choices, ['Multi-AP-Agent', 'Multi-AP-Controller-and-Agent']);
    assert.equal(role.forcewrite, true);
    assert.notEqual(role.validate('config', 'Multi-AP-Controller'), true);
    assert.notEqual(agent.management_mode.validate('config', 'Multi-AP-Controller-and-Agent'), true);
    role.write('config', 'Multi-AP-Controller-and-Agent');
    assert.equal(values['config.master'], '1');
    assert.equal(values['config.gateway'], '0');
    values['config.gateway'] = '1';
    role.write('config', 'Multi-AP-Agent');
    assert.equal(values['config.master'], '0');
    assert.equal(values['config.gateway'], '1');
    values['config.master'] = '1';
    role.write('config', 'Multi-AP-Agent');
    assert.equal(values['config.master'], '0');
    assert.notEqual(ap.validate('radio0', 'phy1-ap0'), true);
    assert.notEqual(ap.validate('radio0', '../other'), true);
    assert.equal(ap.validate('radio0', 'phy0-ap2'), true);
    ap.write('radio0', 'phy0-ap2');
    assert.equal(values['config.mandatory_interfaces'], 'phy0-ap2,phy1-ap0');
    assert.equal(values['radio0.hostap_iface_monitor_vaps'], 'phy0-ap2,phy0-ap1');
    assert.equal(values['radio0.hostap_iface_steer_vaps'], 'phy0-ap2');
    assert.equal(values['radio1.hostap_iface'], 'phy1-ap0');
});

test('radio bindings show live APs only and work when iwinfo is offline', async () => {
    const calls = {
        'luci.prplmesh.status': { role: 'Multi-AP-Agent' },
        'iwinfo.devices': { devices: ['phy1-ap0', 'sta0', 'phy0-ap0', 'unknown'] },
        'iwinfo.info': dev => ({
            'phy0-ap0': { mode: 'Master', frequency: 2412 },
            'phy1-ap0': { mode: 'ap', frequency: 5220 },
            sta0: { mode: 'Client', frequency: 5975 }
        })[dev]
    };
    const rpc = { declare: ({ object, method }) => async arg => {
        const response = calls[object + '.' + method];
        if (!response) throw new Error('RPC unavailable');
        return typeof response === 'function' ? response(arg) : response;
    } };
    const L = {
        hasViewPermission: () => true,
        resolveDefault: (p, fallback) => p.catch(() => fallback),
        naturalCompare: (a, b) => a.localeCompare(b)
    };
    const settings = view('settings', { rpc, L });
    const [state, aps] = await settings.load();
    const options = await formOptions('settings', {}, false, state, aps);
    assert.deepEqual(options.hostap_iface.choices, ['phy0-ap0', 'phy1-ap0']);
    assert.deepEqual(options.hostap_iface.labels, ['phy0-ap0 · 2.412 GHz', 'phy1-ap0 · 5.220 GHz']);
    assert.deepEqual(Object.keys(options), [
        'management_mode', 'backhaul_wire_iface', 'clients_measurement_mode', 'hostap_iface', 'hostap_iface_steer_vaps'
    ]);
    delete calls['iwinfo.devices'];
    const [, offline] = await settings.load();
    assert.equal(offline, null);
    const manual = await formOptions('settings', {}, false, state, offline);
    assert.equal(manual.hostap_iface.validate('radio0', 'phy1-ap0'), true);
});

test('steering interface selection is explicit and scoped to one local radio', async () => {
    const values = {
        'radio0.hostap_iface': 'phy0-ap0',
        'radio1.hostap_iface_steer_vaps': 'phy1-ap0'
    };
    const { hostap_iface_steer_vaps: eligible } = await formOptions('settings', values, false, {}, [
        { device: 'phy0-ap0', info: { mode: 'Master' } },
        { device: 'phy0-ap1', info: { mode: 'Master' } }
    ]);
    assert.equal(eligible.type, Symbol.for('DynamicList'));
    assert.deepEqual(eligible.choices, ['phy0-ap0', 'phy0-ap1']);
    assert.deepEqual(eligible.load('radio0'), []);
    assert.equal(eligible.validate('radio0', ''), true);
    assert.equal(eligible.validate('radio0', 'phy0-ap1'), true);
    assert.notEqual(eligible.validate('radio0', 'phy0-ap0,phy0-ap1'), true);
    eligible.write('radio0', ['phy0-ap0', 'phy0-ap1']);
    assert.equal(values['radio0.hostap_iface_steer_vaps'], 'phy0-ap0,phy0-ap1');
    assert.deepEqual(eligible.load('radio0'), ['phy0-ap0', 'phy0-ap1']);
    assert.equal(values['radio1.hostap_iface_steer_vaps'], 'phy1-ap0');
});

test('local APs distinguish missing capabilities from negative reports', async () => {
    const mac = '02:00:00:00:00:AB';
    const calls = {
        'luci.prplmesh.status': { role: 'Multi-AP-Agent', controller: true },
        'luci-rpc.getHostHints': {
            [mac.toLowerCase()]: { name: '<b>phone</b>', ipaddrs: ['192.0.2.42'] },
            '02:00:00:00:00:02': { ip6addrs: ['2001:db8::2'] }
        },
        'iwinfo.devices': { devices: ['ap', 'sta'] },
        'iwinfo.info': dev => ({ mode: dev === 'ap' ? 'Master' : 'Client', ssid: '<b>test</b>' }),
        'iwinfo.assoclist': { results: [{ mac }, { mac: '02:00:00:00:00:02' }] },
        'hostapd.ap.get_clients': { [mac.toLowerCase()]: { rrm: [32], extended_capabilities: [0, 0, 0] } }
    };
    const rpc = { declare: ({ object, method }) => async arg => {
        const response = calls[object + '.' + method];
        if (!response) throw new Error('RPC unavailable');
        return typeof response === 'function' ? response(arg) : response;
    } };
    const L = {
        resolveDefault: (p, fallback) => p.catch(() => fallback),
        naturalCompare: (a, b) => a.localeCompare(b)
    };
    let rows, headers;
    const ui = { Table: class {
        constructor(columns) { headers = columns; }
        update(data) { rows = data; }
        render() {}
    } };
    const v = view('clients', {
        rpc, L, ui, poll: { add() {} },
        _: s => s.includes('%s') ? { format: v => s.replace('%s', v) } : s
    });
    const data = await v.load();
    assert.equal(data.aps.length, 1);
    assert.equal(data.aps[0].device, 'ap');
    v.render(data);
    assert.deepEqual(headers.slice(5), ['802.11k active', '802.11k passive', '802.11v']);
    assert.deepEqual(rows[0].slice(5), ['Unknown', 'Unknown', 'Unknown']);
    assert.deepEqual(rows[1].slice(5), ['Yes', 'No', 'No']);
    for (const [rrm, active, passive] of [[16, 'No', 'Yes'], [0, 'No', 'No'], [48, 'Yes', 'Yes']]) {
        calls['hostapd.ap.get_clients'][mac.toLowerCase()] = { rrm: [rrm], extended_capabilities: [0, 0, 8] };
        v.render(await v.load());
        assert.deepEqual(rows[1].slice(5), [active, passive, 'Yes']);
    }
    assert.equal(rows[1][1].children[0], '<b>test</b>');
    assert.match(visible(rows[0][0]), /2001:db8::2.*02:00:00:00:00:02/);
    assert.equal(rows[1][0].children[0], '<b>phone</b>');
    assert.match(visible(rows[1][0]), /192\.0\.2\.42.*02:00:00:00:00:AB/);
    delete calls['luci-rpc.getHostHints'];
    v.render(await v.load());
    assert.equal(visible(rows[1][0]), mac);
    delete calls['iwinfo.assoclist'];
    assert.equal((await v.load()).aps[0].unavailable, true);
});

test('an installed controller package never gives an agent controller settings or history', async () => {
    const state = { role: 'Multi-AP-Agent', controller: true, steering_enabled: true };
    const settings = await formOptions('settings', {}, true, state);
    assert.ok(settings.hostap_iface);
    assert.ok(settings.clients_measurement_mode);
    assert.equal(settings.assoc_sta_link_metrics_inclusion_policy, undefined);
    assert.equal(settings.assoc_sta_traffic_stats_inclusion_policy, undefined);
    for (const controller of [false, true]) {
        const steering = await formOptions('steering', {}, controller, { ...state, controller });
        assert.deepEqual(Object.keys(steering), ['steering_enabled']);
    }
    const page = view('steering', { poll: { add() { assert.fail('an agent cannot poll controller logs'); } } });
    const output = JSON.stringify(await page.render(state));
    assert.doesNotMatch(output, /Recent controller decisions|Score weights|Include client/);
    assert.match(output, /Open the controller/);
});

test('unsupported roles have a repair path without local radio or steering controls', async () => {
    for (const state of [
        { role: 'Multi-AP-Controller', controller: true },
        { role: 'Multi-AP-Controller-and-Agent', controller: false },
        { role: 'Multi-AP-Controller', controller: false },
        { role: 'unknown', controller: true },
        { role: undefined, controller: false }
    ]) {
        const settings = await formOptions('settings', {}, state.controller, state);
        assert.deepEqual(Object.keys(settings), ['management_mode']);
        const role = settings.management_mode;
        assert.notEqual(role.validate('config', ''), true);
        assert.equal(role.validate('config', 'Multi-AP-Agent'), true);
        assert.equal(role.choices.includes('Multi-AP-Controller-and-Agent'), state.controller);
        assert.equal(role.choices.includes('Multi-AP-Controller'), false);
        assert.deepEqual(await formOptions('steering', {}, state.controller, state), {});

        for (const name of ['settings', 'clients']) {
            const calls = [];
            const page = view(name, {
                L: { hasViewPermission: () => true },
                rpc: { declare: ({ object, method }) => async () => {
                    calls.push(object + '.' + method);
                    return state;
                } },
                poll: { add() { assert.fail('no local polling on unsupported devices'); } }
            });
            const data = await page.load();
            assert.deepEqual(calls, ['luci.prplmesh.status']);
            if (name === 'clients') {
                const output = JSON.stringify(page.render(data));
                assert.match(output, /admin\/network\/prplmesh\/settings/);
                assert.doesNotMatch(output, /Local Wi-Fi clients/);
            }
        }
    }
});

test('read-only settings never load UCI or scan radios', async () => {
    const page = view('settings', {
        rpc: { declare: ({ method }) => async () => {
            assert.equal(method, 'status');
            return { role: 'Multi-AP-Agent', bridge: 'br-lan', controller: true };
        } }
    });
    const output = JSON.stringify(await page.render(await page.load()));
    assert.match(output, /Agent.*br-lan.*Administrator access/);
    assert.equal(page.handleSave, null);
    assert.equal(page.handleSaveApply, null);
    assert.equal(page.handleReset, null);
});

test('saving edited steering interfaces with a renamed primary avoids stale names and duplicates', async () => {
    const values = { 'radio0.hostap_iface': 'phy0-ap0' };
    const options = await formOptions('settings', values);
    options.hostap_iface.cfgvalue = () => 'phy0-ap0';
    options.hostap_iface.formvalue = () => 'phy0-ap1';
    options.hostap_iface.write('radio0', 'phy0-ap1');
    options.hostap_iface_steer_vaps.write('radio0', ['phy0-ap0', 'phy0-ap2', 'phy0-ap1']);
    assert.equal(values['radio0.hostap_iface_steer_vaps'], 'phy0-ap1,phy0-ap2');
});

test('client empty states distinguish unavailable radios from no APs and no stations', async () => {
    for (const role of ['Multi-AP-Agent', 'Multi-AP-Controller-and-Agent']) {
        const calls = [];
        let empty;
        const state = { role, controller: true };
        const rpc = { declare: ({ method }) => async () => {
            calls.push(method);
            if (method === 'status') return state;
            if (method === 'devices') return { devices: [] };
            assert.fail('an empty AP list needs no additional queries');
        } };
        const page = view('clients', {
            rpc,
            ui: { Table: class { update(rows, node) { empty = node.children[0]; } render() {} } },
            poll: { add() {} },
            L: { resolveDefault: (p, fallback) => p.catch(() => fallback) },
            _: s => s.includes('%s') ? { format: v => s.replace('%s', v) } : s
        });
        page.render(await page.load());
        assert.deepEqual(calls, ['status', 'devices']);
        assert.match(empty, /No local access points/);
        page.render({ state, aps: null });
        assert.equal(empty, 'Client data unavailable');
        page.render({ state, aps: [{ device: 'phy0-ap0', stations: [] }] });
        assert.match(empty, /No clients/);
    }
});

function widget(tag, attrs, children = []) {
    return {
        tag, attrs, children, value: tag === 'textarea' ? children.join('') : '',
        focus() {}, select() { this.selected = true; },
        replaceChildren(...items) { this.children = items; }
    };
}

function findWidget(node, predicate) {
    if (!node || typeof node !== 'object') return;
    if (predicate(node)) return node;
    for (const child of Array.isArray(node) ? node : node.children || []) {
        const match = findWidget(child, predicate);
        if (match) return match;
    }
}

// Ignore tooltips and sort keys when checking what the user sees.
function visible(node) {
    if (node?.hidden) return '';
    if (Array.isArray(node)) return node.map(visible).join(' ');
    return node && typeof node === 'object' ? node.textContent ?? visible(node.children) : node;
}

const hints = {
    '02:00:00:00:00:A0': { name: 'Upstairs', ipaddrs: ['192.0.2.2'] },
    '02:00:00:00:00:AB': { name: '<b>phone</b>', ipaddrs: ['192.0.2.42'] }
};

async function pairingView({ write = true, controller = false, peers = [], identity = true, failedRestart = false } = {}) {
    const state = {
        role: controller ? 'Multi-AP-Controller-and-Agent' : 'Multi-AP-Agent',
        controller: true, address: '02:00:00:00:00:01', canPair: true, enabled: true,
        pairing: { peers, identity }
    };
    const calls = [], notifications = [];
    let modal;
    const page = view('pairing', {
        E: widget, navigator: {},
        L: { hasViewPermission: () => write, resolveDefault: (p, fallback) => p.catch(() => fallback) },
        _: s => s.includes('%d') ? { format: n => s.replace('%d', n) } : s,
        ui: {
            createHandlerFn: (_, fn) => fn,
            showModal: (_, items) => { modal = items; }, hideModal: () => { modal = null; },
            addNotification: (_, item) => notifications.push(item),
            Table: class {
                render() { return this.dom = widget('table'); }
                update(rows) { this.dom.replaceChildren(...rows); }
            }
        },
        rpc: { declare: ({ method }) => async (...args) => {
            calls.push([method, ...args]);
            switch (method) {
            case 'status': return state;
            case 'getHostHints': return hints;
            case 'createIdentity': state.pairing.identity = true; break;
            case 'updatePeer': return { saved: true, restarted: !failedRestart };
            case 'pairing': break;
            default: throw new Error(method);
            }
            return { state, uri: state.pairing.identity ? 'DPP:V:2;K:local;;' : undefined };
        } }
    });
    const dom = page.render(await page.load());
    const button = name => findWidget(modal || dom, n => n.tag === 'button' && n.children.includes(name));
    return { dom, state, calls, notifications, button, click: name => button(name).attrs.click(),
        get modal() { return modal; },
        checkbox: () => findWidget(modal, n => n.tag === 'input' && n.attrs.type === 'checkbox'),
        code: () => findWidget(modal || dom, n => n.tag === 'textarea') };
}

test('read-only pairing shows authenticated traffic, never calls privileged methods', async () => {
    const ui = await pairingView({ write: false, peers: [{ mac: '02:00:00:00:00:a0', age: 0 }] });
    await ui.click('Refresh');
    assert.deepEqual(ui.calls, [['status'], ['getHostHints'], ['status'], ['getHostHints']]);
    assert.match(visible(ui.dom), /Upstairs.*192\.0\.2\.2.*02:00:00:00:00:a0/);
    assert.match(JSON.stringify(ui.dom), /Authenticated/);
    assert.equal(ui.code(), undefined);
    assert.equal(ui.button('Remove'), undefined);
    assert.equal(ui.button('Edit'), undefined);
});

test('public code creation is explicit, HTTP fallback selects the whole code', async () => {
    const ui = await pairingView({ identity: false });
    assert.deepEqual(ui.calls, [['pairing']]);
    assert.equal(ui.button('Add controller'), undefined);
    await ui.click('Create public code');
    await ui.click('Copy public code');
    assert.equal(ui.code().value, 'DPP:V:2;K:local;;');
    assert.equal(ui.code().selected, true);
    assert.equal(ui.button('Add agent'), undefined);
});

test('agent checks the remote code before saving the controller and reports a failed restart', async () => {
    const ui = await pairingView({ failedRestart: true });
    await ui.click('Add controller');
    assert.equal(ui.checkbox().checked, false);
    for (const code of ['truncated', 'DPP:V:2;K:local;;', '02:00:00:00:00:02 DPP:K:test;;',
        'DPP:K:test;; extra', 'DPP:K:test;;\nDPP:K:other;;', 'DPP:K:' + 'a'.repeat(1024) + ';;']) {
        ui.code().value = code;
        await ui.click('Add controller');
    }
    assert.deepEqual(ui.calls, [['pairing']]);
    ui.code().value = ' \nDPP:K:test;; ';
    await ui.click('Add controller');
    assert.deepEqual(ui.calls.slice(1), [
        ['updatePeer', ui.state.role, 'add', 'DPP:K:test;;', '-', false],
        ['pairing']
    ]);
    assert.match(JSON.stringify(ui.notifications), /Saved. Restart/);
});

test('MAC changes require an explicit choice when adding a peer or changing its policy', async () => {
    const ui = await pairingView({ controller: true });
    await ui.click('Add agent');
    const uri = 'DPP:K:registered;;';
    ui.code().value = uri;
    assert.match(visible(ui.modal), /Allow MAC address changes/);
    assert.equal(ui.checkbox().checked, false);
    ui.checkbox().checked = true;
    await ui.click('Add agent');
    assert.deepEqual(ui.calls[1], ['updatePeer', ui.state.role, 'add', uri, '-', true]);
    const peer = { mac: null, uri, dynamic: true, age: null };
    ui.state.pairing.peers.push(peer, { ...peer, uri: 'DPP:K:other;;' });
    await ui.click('Refresh');
    assert.match(visible(ui.dom), /Waiting.*Changes allowed/);
    assert.match(visible(ui.dom), /registered.*other/);
    assert.doesNotMatch(visible(ui.dom), /null|undefined/);
    await ui.click('Edit');
    assert.equal(ui.checkbox().checked, true);
    assert.match(visible(ui.modal), /registered/);
    await ui.click('Save');
    assert.equal(ui.calls.filter(([method]) => method === 'updatePeer').length, 1);
    await ui.click('Edit');
    ui.checkbox().checked = false;
    await ui.click('Save');
    assert.deepEqual(ui.calls.at(-2), ['updatePeer', ui.state.role, 'policy', uri, '-', false]);
    assert.equal(ui.calls.some(([method]) => method === 'getHostHints'), false);
});

test('a pinned peer can opt into MAC changes without a new key', async () => {
    const peer = { mac: null, pinned: '02:00:00:00:00:a0', uri: 'DPP:K:peer;;', age: null, dynamic: false };
    const ui = await pairingView({ peers: [peer] });
    assert.match(visible(ui.dom), /02:00:00:00:00:a0.*Waiting.*Fixed/);
    assert.doesNotMatch(visible(ui.dom), /Upstairs|Authenticated/);
    await ui.click('Edit');
    assert.equal(ui.checkbox().checked, false);
    ui.checkbox().checked = true;
    await ui.click('Save');
    assert.deepEqual(ui.calls[1], ['updatePeer', ui.state.role, 'policy', peer.uri, '-', true]);
});

test('controllers allow multiple agents and replace or remove a specific pin after confirmation', async () => {
    const peer = { mac: '02:00:00:00:00:a0', uri: 'DPP:K:old;;', age: 8, dynamic: true };
    const ui = await pairingView({ controller: true, peers: [peer] });
    assert.ok(ui.button('Add agent'));
    assert.equal((await pairingView({ peers: [peer] })).button('Add controller'), undefined);
    await ui.click('Remove');
    assert.ok(visible(ui.modal).includes(peer.mac));
    assert.match(visible(ui.modal), /Upstairs/);
    await ui.click('Cancel');
    await ui.click('Replace code');
    assert.equal(ui.checkbox().checked, true);
    ui.code().value = '02:00:00:00:00:03 DPP:K:new;;';
    await ui.click('Replace public code');
    ui.code().value = peer.uri;
    await ui.click('Replace public code');
    assert.deepEqual(ui.calls, [['pairing'], ['getHostHints']]);
    ui.code().value = 'DPP:K:new;;';
    await ui.click('Replace public code');
    await ui.click('Remove');
    await ui.click('Remove device');
    assert.deepEqual(ui.calls.filter(([method]) => method === 'updatePeer'), [
        ['updatePeer', ui.state.role, 'replace', 'DPP:K:new;;', peer.uri, true],
        ['updatePeer', ui.state.role, 'remove', peer.uri, '-', true]
    ]);
});

test('activation is opt-in and requires a registered peer on the matching native build', async () => {
    const values = { 'config.enabled': '1', 'config.management_mode': 'Multi-AP-Agent',
        'config.backhaul_wire_iface': 'br-lan' };
    const state = { dpp: true, canPair: true, bridge: 'br-lan', pairing: { identity: true, peers: [] } };
    assert.equal((await formOptions('settings', values, false)).enabled, undefined);
    const { enabled } = await formOptions('settings', values, false, state);
    assert.equal(enabled.default, '0');
    assert.notEqual(enabled.validate('config'), true);
    state.pairing.peers.push({});
    assert.equal(enabled.validate('config'), true);
    values['config.backhaul_wire_iface'] = 'br-guest';
    assert.notEqual(enabled.validate('config'), true);
    values['config.backhaul_wire_iface'] = 'br-lan';
    state.pairing.peers.push({});
    assert.notEqual(enabled.validate('config'), true);
    const combined = await formOptions('settings', values, true,
        { ...state, role: 'Multi-AP-Controller-and-Agent' });
    assert.notEqual(combined.enabled.validate('config'), true);
    values['config.management_mode'] = 'Multi-AP-Controller-and-Agent';
    assert.equal(combined.enabled.validate('config'), true);
    values['config.enabled'] = '0';
    assert.equal(enabled.validate('config'), true);
});

// A nested wired agent precedes the gateway's own radio in bml_conn_map.
const lines = [
    'GW_BRIDGE: name: <b>station</b>, AL-MAC: 02:00:00:00:00:01, ipv4: 192.0.2.1, Status: Active',
    '    ETHERNET: mac: 02:00:00:00:00:10',
    '        Eth_BACKHAUL: mac: 02:00:00:00:00:a0',
    '            IRE_BRIDGE: AL-MAC: 02:00:00:00:00:a0, ipv4: 0.0.0.0, Status: Active',
    '                ETHERNET: mac: 02:00:00:00:00:a2',
    '                    CLIENT: mac: 02:00:00:00:00:a3, ipv4: 192.0.2.7',
    '                RADIO: phy1-ap0 mac: 02:00:00:00:00:a1, ch: 44, bw: 80L, freq: 5220MHz',
    '                    fVAP[0]: phy1-ap0.0 bssid: 02:00:00:00:00:a1, ssid: Home, office',
    '                        CLIENT: mac: 02:00:00:00:00:ab, ipv4: 0.0.0.0, ch: 44, bw: 80L, rx_rssi: -45',
    '    RADIO mac: 02:00:00:00:00:02, ch: 5, bw: 80L, freq: 5975MHz',
    '        fVAP[0]:  bssid: 02:00:00:00:00:02, ssid: Home, office',
    '            CLIENT: mac: 02:00:00:00:00:03, ipv4: 192.0.2.3, name: Notebook, ch: 5, bw: 80L, rx_rssi: -127'
];

function controllerView(name, events) {
    const tables = {}, calls = [], history = { events };
    const state = { role: 'Multi-AP-Controller-and-Agent', controller: true, cli: true,
        radios: [], address: '02:00:00:00:00:01', processes: { controller: 'running' }, pairing: { peers: [] } };
    let refresh;
    const page = view(name, {
        E: widget, poll: { add(fn) { refresh = fn; } },
        _: s => s.includes('%d') ? { format: n => s.replace('%d', n) } : s,
        L: { hasViewPermission: () => false, resolveDefault: (p, fallback) => p.catch(() => fallback) },
        ui: {
            createHandlerFn: (_, fn) => fn,
            Table: class {
                constructor(headers, { id }) { this.id = id; }
                render() { return this.dom = widget('table'); }
                update(rows, empty) {
                    tables[this.id] = rows;
                    this.dom.replaceChildren(...(rows.length ? rows : [empty]));
                }
            }
        },
        rpc: { declare: ({ method }) => async () => {
            calls.push(method);
            switch (method) {
            case 'status': return state;
            case 'getHostHints': return hints;
            case 'topology': return { lines };
            case 'devices': return { devices: ['phy0-ap0'] };
            case 'info': return { mode: 'Master', bssid: '02:00:00:00:00:02', ssid: 'Local', frequency: 5975 };
            case 'decisions': return history;
            default: throw new Error(method);
            }
        } }
    });
    return { page, state, tables, calls, history, poll: () => refresh() };
}

test('steering can hide only incomplete measurements across refreshes', async () => {
    const sta = '02:00:00:00:00:ab', target = '02:00:00:00:00:a1';
    const missing = { time: 1, sta, target, result: 'missing', score: 0, current: 0 };
    const { page, state, tables, history, poll } = controllerView('steering', [
        missing, { ...missing, result: 'better', current: 60, score: 67 },
        { time: 2, sta, target, result: 'offered' }, { time: 3, sta, result: 'declined' }, missing
    ]);
    state.steering_enabled = true;
    const output = await page.render(await page.load());
    await poll();
    const rows = () => tables['prplmesh-decisions'];
    assert.equal(rows().length, 5);
    const label = findWidget(output, n => n.tag === 'label' && visible(n).includes('Hide incomplete measurements'));
    assert.ok(label);
    assert.match(visible(output), /Hide incomplete measurements\D+\b2\b/);
    const filter = findWidget(label, n => n.tag === 'input' && n.attrs.type === 'checkbox');
    filter.checked = true;
    filter.attrs.change.call(filter, { target: filter });
    assert.deepEqual(rows().map(r => r[8]), ['Declined', 'Transition offered', 'Gain confirmed this round']);
    assert.equal(rows()[2][6], '+7');
    history.events = [missing];
    await poll();
    assert.equal(rows().length, 0);
    assert.match(visible(output), /Hide incomplete measurements\D+\b1\b/);
    assert.match(visible(output), /All recent decisions have incomplete measurements/);
    delete history.events;
    await poll();
    assert.match(visible(output), /Decision history unavailable/);
    assert.doesNotMatch(visible(output), /Hide incomplete measurements/);
    history.events = [missing];
    await poll();
    filter.checked = false;
    filter.attrs.change.call(filter, { target: filter });
    assert.equal(rows()[0][8], 'Incomplete measurements');
});

test('overview scopes topology to the controller and pairs clients with the right radio', async () => {
    const { page, state, tables, calls, poll } = controllerView('overview');
    state.role = 'Multi-AP-Agent';
    const agent = JSON.stringify(page.render(await page.load()));
    assert.match(agent, /Access point overview/);
    assert.doesNotMatch(agent, /Mesh topology|Query controller/);
    state.role = 'Multi-AP-Controller-and-Agent';
    const output = page.render(await page.load());
    assert.ok(!calls.includes('topology'));
    await findWidget(output, n => n.tag === 'button').attrs.click();
    await poll();
    assert.equal(calls.filter(method => method === 'topology').length, 1);
    assert.match(visible(tables['prplmesh-topology']), /Upstairs/);
    assert.ok(findWidget(output, n => n.tag === 'span' && n.children.includes('<b>station</b>')));
    const clients = tables['prplmesh-topology-clients'].map(visible);
    assert.equal(clients.length, 3);
    assert.match(clients.find(row => row.includes('192.0.2.7')), /Upstairs.*Ethernet/);
    assert.match(clients.find(row => row.includes('<b>phone</b>')), /Upstairs.*Home, office.*5 GHz.*-45 dBm/);
    assert.match(clients.find(row => row.includes('Notebook')), /<b>station<\/b>.*Home, office.*6 GHz/);
    assert.doesNotMatch(clients.join(' '), /0\.0\.0\.0|-127/);
    assert.equal(visible(findWidget(output, n => n.tag === 'pre')), lines.join('\n'));
});

test('steering identifies local BSSIDs and resolves remote ones only on demand', async () => {
    const offer = { time: 12345, sta: '02:00:00:00:00:ab', target: '02:00:00:00:00:A1', result: 'offered' };
    const { page, tables, calls, poll } = controllerView('steering', [
        { ...offer, sta: '02:00:00:00:00:03', target: '02:00:00:00:00:a0' },
        { ...offer, target: '02:00:00:00:00:02' }, offer,
        { time: 12346, sta: offer.sta, result: 'associated and traffic resumed' }
    ]);
    const output = await page.render(await page.load());
    await poll();
    const rows = () => tables['prplmesh-decisions'];
    assert.equal(rows()[1][1].children[0], '<b>phone</b>');
    assert.match(visible(rows()[2][3]), /Local.*6 GHz/);
    assert.equal(visible(rows()[1][3]), offer.target);
    assert.ok(!calls.includes('topology'));
    await findWidget(output, n => n.tag === 'button').attrs.click();
    assert.match(visible(rows()[1][3]), /Upstairs.*Home, office.*5 GHz.*02:00:00:00:00:A1/);
    await poll();
    assert.equal(calls.filter(method => method === 'topology').length, 1);
    assert.match(visible(rows()[1][3]), /Upstairs/);
    assert.equal(visible(rows()[0][3]), '–');
    assert.match(visible(rows()[3][1]), /Notebook.*192\.0\.2\.3/);
    assert.equal(visible(rows()[3][3]), '02:00:00:00:00:a0', 'a bridge MAC is not a BSSID');
});
