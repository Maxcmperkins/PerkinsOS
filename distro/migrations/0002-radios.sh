# Bluetooth, and what the cockpit's switches need.
set -eu

# Images made before 15 Dec 2026 have no Bluetooth software. Installing it
# also starts its service, and has it start at every boot. The sound goes
# through PipeWire, whose Bluetooth part is a package of its own.
sudo apt-get update -q
sudo DEBIAN_FRONTEND=noninteractive apt-get install -y -q \
	bluez libspa-0.2-bluetooth python3-gi rfkill
echo "Bluetooth is installed. Log out and in to use the cockpit's switches."
