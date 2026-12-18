#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause-Patent
# Exercise the rpcd code with ucode and in-memory stand-ins for router APIs.
set -eu
cd "$(dirname "$0")/../.."
rpc=applications/luci-app-prplmesh/root/usr/share/rpcd/ucode/luci.prplmesh
{
    cat <<'UCODE'
'use strict';
const local = '02:00:00:00:00:01', first = '02:00:00:00:00:02', next = '02:00:00:00:00:03';
const uri = 'DPP:V:2;K:test;;', header = '42 ' + local + ' 10\n';
let pins = first + ' ' + uri, live = header + first + ' 999 ' + uri;
const directory = '', agentRole = 'Multi-AP-Agent';
function stat() { return { type: 'file', size: length(pins), inode: 10 }; }
function readfile(file) {
    if (file == 'peers') return pins;
    if (file == '/proc/uptime') return '1000.20 980.00';
    if (file == '/var/run/prplmesh-dpp.state') return live;
    die(file);
}
function status() {
    return { canPair: true, role: agentRole, pairing: {},
             enabled: true, processes: { transport: 'stopped' } };
}
function execute(req, args, change) { return { args, change }; }
UCODE
    sed -n '/^function \(validMac\|publicURI\|peerState\|updatePeer\)(/,/^}/p' "$rpc"
    cat <<'UCODE'
function peer(details) { return peerState(local, 42, details).peers[0]; }
assert(peer().mac == first && peer().age == 1 && peer().dynamic === false);
assert(peer().uri == null && peer().pinned == null);
assert(peer(true).uri == uri && peer(true).pinned == first);
live = header + next + ' 998 ' + uri;
assert(peer().mac == null && peer().age == null);
pins = 'dynamic ' + uri;
assert(peer().mac == next && peer().age == 2 && peer().dynamic === true);
assert(peerState(local, 43, false).peers[0].age == null);
assert(peerState(next, 42, false).peers[0].age == null);
for (let stale in [
    '42 ' + local + ' 11\n' + next + ' 998 ' + uri,
    header + next + ' 998 DPP:K:other;;',
    header + next + ' 998',
    header + next + ' 820 ' + uri,
    header + next + ' 1001 ' + uri
]) {
    live = stale;
    assert(peer().mac == null && peer().age == null);
}
pins = 'fixed ' + uri;
assert(peer(true).pinned == null && peer().dynamic === false);
const args = { action: 'policy', role: agentRole, uri, previous: '-', dynamic: true };
const change = updatePeer({ args });
assert(join(' ', change.args) == '--dpp-peer agent policy ' + uri + ' - dynamic');
assert(change.change.restart);
args.dynamic = false;
args.action = 'add';
assert(join(' ', updatePeer({ args }).args) == '--dpp-peer agent add ' + uri + ' - fixed');
args.dynamic = 'true';
assert(updatePeer({ args }).error == 'invalid');
pins = 'invalid ' + uri;
assert(peerState(local, 42, false).error == 'inventory');
UCODE
} | ucode -
