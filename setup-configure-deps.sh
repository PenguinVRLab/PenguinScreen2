#!/usr/bin/env bash

set -euo pipefail

BIOS_DIR="$HOME/PS2-BIOS"
GAMES_DIR="$HOME/PS2-Games"
DEPS_OK=1

mkdir -p "$BIOS_DIR" "$GAMES_DIR"

if [ ! -f "$BIOS_DIR/README.txt" ]; then
	cat > "$BIOS_DIR/README.txt" <<'EOF'
Drop your PS2 BIOS file in this folder. Any filename works: it is
recognized by its content. Dump it from a PS2 console you own; it is
never included or downloaded for you.
EOF
fi

if [ ! -f "$GAMES_DIR/README.txt" ]; then
	cat > "$GAMES_DIR/README.txt" <<'EOF'
Drop your PS2 game images in this folder (.iso, .bin, .chd, .cso, .zso,
.gz, .mdf). Any filename works: games are identified by their contents.
They appear in the library at the next launch. Dump them from discs you
own.
EOF
fi

if command -v flatpak >/dev/null; then
	flatpak remote-add --user --if-not-exists flathub \
		https://flathub.org/repo/flathub.flatpakrepo || {
		echo "WARN: could not add the Flathub remote (network?): WiVRn not installed."
		DEPS_OK=0
	}
	if [ "$DEPS_OK" = "1" ]; then
		flatpak install --user -y flathub io.github.wivrn.wivrn || {
			echo "WARN: WiVRn install failed: install it manually:"
			echo "      flatpak install --user flathub io.github.wivrn.wivrn"
			DEPS_OK=0
		}
	fi
else
	echo "WARN: flatpak not found: install flatpak first, then re-run this script."
	DEPS_OK=0
fi

ADB_DIR="$HOME/.local/share/penguinscreen2/platform-tools"
if [ "${SETUP_USB:-auto}" != "off" ] && ! command -v adb >/dev/null 2>&1 && [ ! -x "$ADB_DIR/adb" ]; then
	PT_ZIP="$(mktemp -u).zip"
	echo "Fetching adb (USB headset tether support, ~13 MB, no root needed)..."
	if curl -fsSL -o "$PT_ZIP" \
			https://dl.google.com/android/repository/platform-tools-latest-linux.zip 2>/dev/null; then
		mkdir -p "$(dirname "$ADB_DIR")"
		if python3 -c "
import zipfile,sys,os,stat
zipfile.ZipFile('$PT_ZIP').extractall('$(dirname "$ADB_DIR")')
p=os.path.join('$ADB_DIR','adb'); os.chmod(p, os.stat(p).st_mode | stat.S_IXUSR | stat.S_IXGRP | stat.S_IXOTH)
" 2>/dev/null && [ -x "$ADB_DIR/adb" ]; then
			echo "adb installed to $ADB_DIR (the launcher finds it there automatically)."
		else
			echo "WARN: adb unpack failed: USB tether unavailable (Wi-Fi still works)."
		fi
		rm -f "$PT_ZIP"
	else
		echo "WARN: could not download adb (offline?): USB tether unavailable for now."
		echo "      Re-run this script online, or install 'android-tools' yourself."
	fi
fi

echo
echo "Two folders are ready in your home directory:"
echo "  $BIOS_DIR   (your PS2 BIOS goes here)"
echo "  $GAMES_DIR  (your game images go here)"
if [ "$DEPS_OK" = "1" ]; then
	echo "WiVRn (the VR link) is installed."
	echo "Drop your files in, then run:  bash launch-vr-session.sh"
	echo "It starts the VR link and walks you through connecting the headset"
	echo "(first time: a one-off PIN pairing; on SteamOS you'll connect by IP;"
	echo "the launcher prints it)."
	USB_NOTE=0
	if command -v nmcli >/dev/null 2>&1; then
		USB_NOTE=1
		echo
		echo "USB-C cable using the headset's USB networking? Run this once first"
		echo "(it asks for your password):"
		echo "      bash enable-vr-discovery.sh"
		echo "  USB networking is in the headset's WiVRn app (Settings > System)."
		echo "  Without this step this PC keeps dropping the cable link. Safe to run again."
	fi
	if grep -qsE '^[[:space:]]*disable-user-service-publishing[[:space:]]*=[[:space:]]*yes' \
			/etc/avahi/avahi-daemon.conf; then
		echo
		echo "Optional: headset AUTO-DISCOVERY (so you never type an IP):"
		echo "  This OS ships with the network announcement disabled, so the headset"
		if [ "$USB_NOTE" = "1" ]; then
			echo "  can't find this PC by itself. The same command as above"
			echo "  (enable-vr-discovery.sh) turns it on."
		else
			echo "  can't find this PC by itself. To turn it on (asks for your password):"
			echo "      bash enable-vr-discovery.sh"
		fi
		echo "  Re-run that once after a SteamOS update. Happy typing the IP? Skip it."
	fi
else
	echo "!! WiVRn is NOT installed yet (see the warning above): fix that and"
	echo "!! re-run this script before launching. The drop folders are ready."
fi
