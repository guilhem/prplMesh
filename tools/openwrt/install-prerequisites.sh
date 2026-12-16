#!/bin/bash
# Use the runner's signed Ubuntu mirrors without refreshing unrelated third-party feeds.
set -euo pipefail

sources=/etc/apt/sources.list.d/ubuntu.sources
if [[ ! -s $sources ]]; then
    echo "Missing Ubuntu runner sources at $sources" >&2
    exit 1
fi

apt=(sudo apt-get -o "Dir::Etc::sourcelist=$sources" -o Dir::Etc::sourceparts=-)
"${apt[@]}" update --no-list-cleanup
"${apt[@]}" install -y --no-install-recommends "$@"
