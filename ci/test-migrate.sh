#!/bin/bash
# Test distro/perkinsos-migrate with pretend migrations, in a temporary
# folder: order, once each, stop at a failure and try it again, skip.
set -eu
[ "$(id -u)" != 0 ] || exec setpriv --reuid=65534 --regid=65534 --clear-groups bash "$0"
script=$(cd "$(dirname "$0")/.." && pwd)/distro/perkinsos-migrate
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
export HOME=$work PERKINSOS_MIGRATIONS=$work/m XDG_STATE_HOME=$work/state
mkdir "$work/m"
echo "echo one >> $work/ran" > "$work/m/0001-a.sh"
echo "echo two >> $work/ran; [ -e $work/ready ]" > "$work/m/0002-b.sh"
echo "echo three >> $work/ran" > "$work/m/0003-c.sh"
expect() { # WHAT WANTED
	got=$(tr '\n' ' ' < "$work/ran")
	[ "$got" = "$2 " ] || { echo "FAILED: $1: ran '$got', wanted '$2'"; exit 1; }
	echo "ok: $1"
}
! bash "$script" > /dev/null || { echo "FAILED: a failure must be reported"; exit 1; }
expect "stops at the one that fails" "one two"
[ "$(bash "$script" --pending | tr '\n' ' ')" = "0002-b 0003-c " ]
touch "$work/ready"
bash "$script" > /dev/null
expect "tries it again, then goes on" "one two two three"
bash "$script"
expect "never runs one twice" "one two two three"
echo "exit 1" > "$work/m/0004-d.sh"
bash "$script" --skip 0004-d
bash "$script"
echo "ok: skip"
