#!/bin/sh
# Check the actual packaged service without starting daemons or using live UCI.
set -eu
. "$1"

uci() { echo 0; }
procd_open_instance() { :; }
procd_close_instance() { :; }
procd_set_param() {
    if [ "$1" = file ]; then
        shift
        files="$*"
    fi
}
procd_append_param() {
    if [ "$1" = file ]; then
        shift
        files="$files $*"
    fi
}

check_files() {
    files=
    register_process "$1" /bin/true
    if [ "$files" != "$2" ]; then
        echo "Unexpected procd files for $1: $files" >&2
        exit 1
    fi
}

check_files agent '/etc/config/prplmesh /etc/config/wireless /etc/config/network'
check_files controller /etc/config/prplmesh
check_files transport '/etc/config/prplmesh /etc/prplmesh/dpp/key /etc/prplmesh/dpp/peers'
