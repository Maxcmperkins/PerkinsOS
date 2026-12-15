# Reach the login screen sooner, and open apps faster after a boot.
set -eu

# Measured 15 Dec 2026 on the USB image in QEMU: with no network at boot,
# the login screen came up after 2 minutes. The chain was
#   login screen -> remote-fs.target -> open-iscsi -> network-online.target
#   -> systemd-networkd-wait-online, which gives up after 2 minutes.
#
# NetworkManager runs the network here, so systemd-networkd never sees one
# come online. Mask, not disable: netplan can switch it back on.
sudo systemctl mask systemd-networkd-wait-online.service

# iSCSI (disks over a network, for servers). It makes the login screen wait
# for the network, so without this it would still wait for the Wi-Fi.
for unit in iscsid.socket open-iscsi.service iscsid.service; do
	systemctl cat "$unit" > /dev/null 2>&1 || continue
	sudo systemctl disable "$unit"
done

# Docker: start it when it is first used, not at every boot.
# docker.socket listens, and starts docker.service on the first command.
if systemctl cat docker.socket > /dev/null 2>&1; then
	sudo systemctl disable docker.service containerd.service
	sudo systemctl enable docker.socket
fi

# Read the apps you use into memory at boot (perkinsos-preload).
sudo systemctl daemon-reload
sudo systemctl enable perkinsos-preload.service
echo "The next boot is quicker, and apps open faster from the one after."
