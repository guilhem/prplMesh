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
        mesh: { roles: { 'Multi-AP-Agent': 'Agent', 'Multi-AP-Controller': 'Controller' }, modes: {}, notice() {} },
        ...overrides
    };
    const source = read('htdocs/luci-static/resources/view/prplmesh/' + name + '.js');
    return new Function(...Object.keys(bindings), source)(...Object.values(bindings));
}

test('all views load and read access cannot retrieve UCI profiles or execute commands', async () => {
    const policy = json('rpcd/acl.d')['luci-app-prplmesh'];
    assert.deepEqual(Object.keys(policy.read), ['ubus']);
    assert.deepEqual(Object.keys(policy.read.ubus).sort(), ['hostapd.*', 'iwinfo', 'luci-rpc', 'luci.prplmesh']);
    assert.deepEqual(policy.write, { uci: { prplmesh: ['read', 'write'] } });
    for (const [path, { action, depends }] of Object.entries(json('luci/menu.d'))) {
        if (action.type !== 'view') continue;
        const name = path.split('/').pop();
        assert.equal(action.path, 'prplmesh/' + name);
        const page = view(name);
        if (name === 'settings' || name === 'steering') {
            assert.deepEqual(depends.acl, ['luci-app-prplmesh']);
            await page.render({ mode: 'off', controller: false });
        }
        assert.equal(page.handleSave, null);
        assert.equal(page.handleSaveApply, null);
        assert.equal(page.handleReset, null);
    }
});

async function formOptions(page, values, controller = true, profiles = [], rows = []) {
    const options = {};
    const form = {
        Map: class {
            section() { return this; }
            cfgsections() { return ['radio0', 'radio1']; }
            option(type, name) {
                return options[name] = {
                    value(key) { this.choices.push(key); }, choices: [],
                    depends() {},
                    formvalue: sid => values[sid + '.' + name],
                    cfgvalue: sid => values[sid + '.' + name]
                };
            }
            render() {}
        }
    };
    const uci = {
        sections: () => profiles,
        get: (config, sid, key) => values[sid + '.' + key],
        set(config, sid, key, value) {
            assert.equal(config, 'prplmesh');
            values[sid + '.' + key] = value;
        }
    };
    const ui = { Table: class { update(data) { rows.push(...data); } render() {} } };
    const v = view(page, { form, uci, ui, L: { hasViewPermission: () => true } });
    const state = { controller, role: 'Multi-AP-Agent' };
    await v.render(state);
    return options;
}

test('trial rejects multicast, zero and case-insensitive duplicate addresses', async () => {
    const options = await formOptions('steering', {
        'config.six_ghz_sta': '02:00:00:00:00:AB',
        'config.six_ghz_source': '02:00:00:00:00:02'
    }, false);
    const target = options.six_ghz_target;
    assert.equal(target.retain, true);
    for (const invalid of ['01:00:00:00:00:01', '00:00:00:00:00:00', '02:00:00:00:00:ab', '02:00:00:00:00:02'])
        assert.notEqual(target.validate('config', invalid), true);
    assert.equal(target.validate('config', '02:00:00:00:00:03'), true);
});

test('roles and radio renames keep related prplMesh options consistent', async () => {
    const values = {
        'config.mandatory_interfaces': 'phy0-ap0,phy1-ap0',
        'radio0.hostap_iface': 'phy0-ap0',
        'radio0.hostap_iface_monitor_vaps': 'phy0-ap0,phy0-ap1',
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

test('profile summaries follow OpenWrt boolean defaults and omit key material', async () => {
    const rows = [];
    await formOptions('settings', {}, true, [
        { ssid: 'Lab', key: 'secret' },
        { fronthaul: 'OFF', backhaul: 'yes' },
        { fronthaul: '1', backhaul: 'true' }
    ], rows);
    assert.deepEqual(rows.map(row => row[3].children[0]), ['Clients', 'Backhaul', 'Clients, Backhaul']);
    assert.ok(!JSON.stringify(rows).includes('secret'));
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
