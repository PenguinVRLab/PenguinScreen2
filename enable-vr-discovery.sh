#!/usr/bin/env bash
set -euo pipefail

CONF=/etc/avahi/avahi-daemon.conf
KEY=disable-user-service-publishing
MASTER=disable-publishing

say() { printf '>> %s\n' "$*"; }
warn() { printf '!! %s\n' "$*" >&2; }
die() { printf '!! %s\n' "$*" >&2; exit 1; }

if [ "$(id -u)" -ne 0 ]; then
	command -v sudo >/dev/null 2>&1 || die "this needs admin rights and 'sudo' isn't available: run it as root"
	say "Editing the system Avahi config needs admin rights: re-running with sudo."
	sudo -- bash "$0" "$@" && exit 0
	die "sudo did not succeed. On a fresh Steam Deck the 'deck' account has NO
!! password, so sudo can't authenticate: open Desktop Mode, run  passwd  once to
!! set one, then re-run this script. (Don't want to? You don't need discovery:
!! the VR launcher connects by IP without any of this.)"
fi

[ -f "$CONF" ] || die "$CONF not found: is Avahi installed? (headset discovery needs it)"

RELOCK=0
if command -v steamos-readonly >/dev/null 2>&1; then
	if [ "$(steamos-readonly status 2>/dev/null || true)" = "enabled" ]; then
		say "SteamOS: unlocking the read-only filesystem for one edit..."
		steamos-readonly disable || die "could not unlock the filesystem (steamos-readonly disable failed)"
		RELOCK=1
	fi
fi
relock() {
	[ "$RELOCK" -eq 1 ] || return 0
	steamos-readonly enable >/dev/null 2>&1 \
		|| warn "WARNING: could not re-lock the SteamOS filesystem. Run:  sudo steamos-readonly enable"
}
trap relock EXIT

BAK="$CONF.penguinvr.bak"
[ -f "$BAK" ] || cp -a "$CONF" "$BAK"
PREV=$(mktemp); cp -a "$CONF" "$PREV"
cleanup_tmp() { rm -f "$PREV" "${NEW:-}" 2>/dev/null || true; }
trap 'cleanup_tmp; relock' EXIT

rewrite() {
	awk -v key="$1" -v insert="$2" '
	BEGIN { sec=""; done=0 }
	{
		line = $0
		if (line ~ /^[[:space:]]*\[/) {                       # a group header
			if (sec == "publish" && done == 0 && insert == 1) { print key "=no"; done = 1 }
			sec = (line ~ /^[[:space:]]*\[publish\][[:space:]]*\r?$/) ? "publish" : "other"
			print line; next
		}
		if (line ~ ("^[[:space:]]*#?[[:space:]]*" key "[[:space:]]*=")) {
			if (sec == "publish") {
				if (done == 0) { print key "=no"; done = 1 }   # first one wins
				next                                           # drop duplicates
			}
			# outside [publish]: an ACTIVE assignment here is fatal to avahi,
			# comment it out. A comment there is harmless; leave it alone.
			if (line ~ ("^[[:space:]]*" key "[[:space:]]*=")) {
				print "#" line "   # disabled by enable-vr-discovery.sh (wrong section)"
				next
			}
			print line; next
		}
		print line
	}
	END {
		if (insert == 1 && done == 0) {
			if (sec == "publish") { print key "=no" }
			else { print ""; print "[publish]"; print key "=no" }
		}
	}'
}

NEW=$(mktemp)
rewrite "$KEY" 1 < "$CONF" > "$NEW"

MASTER_FLIPPED=0
if grep -qE "^[[:space:]]*${MASTER}[[:space:]]*=[[:space:]]*yes" "$NEW"; then
	rewrite "$MASTER" 0 < "$NEW" > "$NEW.2" && mv "$NEW.2" "$NEW"
	MASTER_FLIPPED=1
fi

cat "$NEW" > "$CONF"

in_publish() { sed -n '/^[[:space:]]*\[publish\]/,/^[[:space:]]*\[[^]]*\]/p' "$CONF"; }
restore() { cat "$PREV" > "$CONF"; }

if ! in_publish | grep -qE "^[[:space:]]*${KEY}[[:space:]]*=[[:space:]]*no[[:space:]]*\r?$"; then
	restore
	die "could not place ${KEY} inside [publish]: your config is unchanged (backup: $BAK)"
fi
if grep -vE "^[[:space:]]*#" "$CONF" | grep -qE "^[[:space:]]*${MASTER}[[:space:]]*=[[:space:]]*yes"; then
	restore
	die "'${MASTER}=yes' is set: that master switch blocks ALL advertising and we
!! could not safely change it. Your config is unchanged (backup: $BAK)."
fi
say "Avahi: user-service publishing ENABLED (${KEY}=no)."
[ "$MASTER_FLIPPED" = "1" ] && say "Also cleared the '${MASTER}=yes' master switch (it blocks all advertising)."

if command -v systemctl >/dev/null 2>&1 && [ -d /run/systemd/system ]; then
	if systemctl is-enabled avahi-daemon.service 2>/dev/null | grep -q masked; then
		say "Note: avahi-daemon was masked (disabled system-wide): unmasking it so discovery can work."
		systemctl unmask avahi-daemon.service avahi-daemon.socket >/dev/null 2>&1 || true
	fi
	systemctl enable avahi-daemon.service >/dev/null 2>&1 || true
	systemctl restart avahi-daemon.service >/dev/null 2>&1 \
		|| systemctl start avahi-daemon.service >/dev/null 2>&1 || true
	sleep 1
	if ! systemctl is-active --quiet avahi-daemon.service; then
		restore
		systemctl restart avahi-daemon.service >/dev/null 2>&1 || true
		die "Avahi refused to start with the new setting, so your ORIGINAL config was
!! restored (backup also at $BAK). Nothing is broken: VR still works by IP.
!! Details:  journalctl -u avahi-daemon -n 20"
	fi
	say "Avahi restarted and running."
else
	say "No systemd here: restart Avahi yourself for the change to take effect."
fi

USBNET_CON="PenguinVR USB headset"
USBNET_RULE=/etc/udev/rules.d/90-penguinvr-quest-usb.rules
if command -v nmcli >/dev/null 2>&1; then
	if nmcli -t -f NAME con show 2>/dev/null | grep -qx "$USBNET_CON" \
			&& nmcli -t -f match.driver con show "$USBNET_CON" 2>/dev/null | grep -q cdc_ncm; then
		nmcli con delete "$USBNET_CON" >/dev/null 2>&1 \
			&& say "NetworkManager: removed the old '$USBNET_CON' profile (it matched EVERY cdc_ncm device, Ethernet adapters too)."
	fi
	printf '%s\n' '# PenguinScreen2 (enable-vr-discovery.sh): a Meta headset in WiVRn "USB networking" mode is a USB network' \
		'# adapter; name it so the NetworkManager profile "PenguinVR USB headset" applies to it and to nothing else.' \
		'SUBSYSTEM=="net", ACTION=="add", ATTRS{idVendor}=="2833", NAME="questusb0"' > "$USBNET_RULE" \
		&& say "udev: $USBNET_RULE names a Meta headset's USB network interface questusb0 (vendor 2833 only)."
	if command -v udevadm >/dev/null 2>&1; then udevadm control --reload >/dev/null 2>&1 || true; fi
	if nmcli -t -f NAME con show 2>/dev/null | grep -qx "$USBNET_CON"; then
		say "NetworkManager: the '$USBNET_CON' profile (questusb0, IPv6 link-local) is already there."
	elif nmcli con add type ethernet con-name "$USBNET_CON" match.interface-name questusb0 ipv4.method disabled \
			ipv6.method link-local connection.autoconnect yes >/dev/null 2>&1; then
		say "NetworkManager: added '$USBNET_CON' for questusb0 only (IPv6 link-local, auto-connect)."
		say "  Unplug and replug the headset's cable so it comes up under the new name."
	else
		warn "NetworkManager refused the '$USBNET_CON' profile; the USB networking mode of the headset's WiVRn app
!! will not hold a link on this PC until one exists (the cable still works through adb)."
	fi
fi
if command -v firewall-cmd >/dev/null 2>&1 && firewall-cmd --state >/dev/null 2>&1; then
	firewall-cmd --permanent --add-port=5353/udp >/dev/null 2>&1 || true
	firewall-cmd --permanent --add-port=9757/tcp >/dev/null 2>&1 || true
	firewall-cmd --permanent --add-port=9757/udp >/dev/null 2>&1 || true
	firewall-cmd --reload >/dev/null 2>&1 || true
	say "firewalld: opened 5353/udp + 9757/tcp+udp."
elif command -v ufw >/dev/null 2>&1 && ufw status 2>/dev/null | grep -qi '^Status: active'; then
	ufw allow 5353/udp >/dev/null 2>&1 || true
	ufw allow 9757/tcp >/dev/null 2>&1 || true
	ufw allow 9757/udp >/dev/null 2>&1 || true
	say "ufw: opened 5353/udp + 9757/tcp+udp."
fi

echo
say "Done: headset auto-discovery is ON."
say "Relaunch your VR session; the headset's WiVRn app will now list this PC by itself."
if command -v steamos-readonly >/dev/null 2>&1; then
	say "Reminder: after a future SteamOS *update*, run this once more (updates reset system files)."
fi
