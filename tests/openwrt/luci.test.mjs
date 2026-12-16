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
    assert.deepEqual(policy.write, { uci: { prplmesh: ['read', 'write'] } });
    for (const [path, { action, depends }] of Object.entries(json('luci/menu.d'))) {
        if (action.type !== 'view') continue;
        const name = path.split('/').pop();
        assert.equal(action.path, 'prplmesh/' + name);
        const page = view(name);
        if (name === 'settings' || name === 'steering') {
            assert.deepEqual(depends.acl, ['luci-app-prplmesh']);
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
                    depends() {},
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
        assert.match(JSON.stringify(dom), /admin\/network\/wireless/);
    return options;
}

test('steering keeps scoring on controllers and requires both metrics policies', async () => {
    const agent = await formOptions('steering', { 'config.steering_enabled': '1' }, true);
    assert.deepEqual(Object.keys(agent), ['steering_enabled']);
    assert.equal(agent.steering_enabled.type, Symbol.for('Flag'));
    assert.equal(agent.steering_enabled.default, '0');
    assert.equal(agent.steering_enabled.rmempty, false);
    assert.equal(agent.steering_enabled.validate('config', '1'), true);
    for (const role of ['Multi-AP-Controller', 'Multi-AP-Controller-and-Agent']) {
        for (const [link_metrics, traffic_stats] of [[false, false], [true, false], [false, true], [true, true]]) {
            // LuCI passes the checkbox's HTML value even when the box is unchecked.
            const values = { 'config.steering_enabled': '0' };
            const state = { role, traffic_stats, link_metrics };
            const options = await formOptions('steering', values, true, state);
            assert.equal(options.steering_enabled.validate('config', '1'), true);
            values['config.steering_enabled'] = '1';
            assert.equal(options.steering_enabled.validate('config', '1') === true, traffic_stats && link_metrics);
            const settings = await formOptions('settings', values, true, state);
            assert.equal(settings.assoc_sta_link_metrics_inclusion_policy.default, '1');
            assert.equal(settings.assoc_sta_traffic_stats_inclusion_policy.default, '1');
        }
    }
});

test('scoring defaults, bounds and relative weights match the controller', async () => {
    const values = {};
    const options = await formOptions('steering', values, true, { role: 'Multi-AP-Controller' });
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
    const events = [{ ...event, result: 'missing' }, { ...event, current: 70, result: 'stay' }, event];
    const page = view('steering', {
        poll: { add(fn) { refresh = fn; } },
        rpc: { declare: () => async () => ({ events }) },
        L: { hasViewPermission: () => false, resolveDefault: p => p },
        ui: { Table: class { update(data) { rows = data; } render() {} } }
    });
    await page.render({ controller: true, role: 'Multi-AP-Controller' });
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
});

test('roles and radio renames keep related prplMesh options consistent', async () => {
    const values = {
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
    role.write('config', 'Multi-AP-Controller');
    assert.equal(values['config.master'], '1');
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
    let rows;
    const ui = { Table: class { update(data) { rows = data; } render() {} } };
    const v = view('clients', {
        rpc, L, ui, poll: { add() {} },
        _: s => s.includes('%s') ? { format: v => s.replace('%s', v) } : s
    });
    const data = await v.load();
    assert.equal(data.aps.length, 1);
    assert.equal(data.aps[0].device, 'ap');
    v.render(data);
    assert.deepEqual(rows[0].slice(5), ['Unknown', 'Unknown']);
    assert.deepEqual(rows[1].slice(5), ['Yes', 'No']);
    assert.equal(rows[1][1].children[0], '<b>test</b>');
    delete calls['iwinfo.assoclist'];
    assert.equal((await v.load()).aps[0].unavailable, true);
});
