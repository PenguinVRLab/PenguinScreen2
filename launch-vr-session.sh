#!/usr/bin/env bash

set -u

APP_ID="com.penguinvrlabs.penguinscreen2"
OLD_APP_ID="org.penguinvr.penguinscreen2"
GPU_MODE="${PSCREEN2_GPU:-auto}"

usage() {
	echo "Usage: bash launch-vr-session.sh [--runtime NAME] [--seats N] [--mode cast|separate] [--game PATH ...]"
	echo "  --runtime NAME   player 1's headset: wivrn (default), monado-psvr2 (PS VR2) or penguinlens"
	echo "                   (PenguinLens glasses); players 2-4 always wear WiVRn headsets"
	echo "  --seats N        players, 1-4 (asked when run from a terminal; 1 otherwise)"
	echo "  --mode cast      everyone in one game, split screen (2 players)"
	echo "  --mode separate  one game per player; --game PATH once per player, in order"
	echo "  --pads auto|LIST each player's controller, checked before anything starts (2-4 players: always):"
	echo "                   auto = the order the system lists them; LIST = one per player, in order,"
	echo "                   each an eventN or part of the controller's name (e.g. --pads dualsense,8bitdo)"
	echo "  --install-desktop  write ~/Desktop/PenguinScreen2-VR[-NAME][-Nplayer(s)].sh (with --runtime NAME"
	echo "                   and --seats N, kept in the shortcut) and exit"
	echo "  --audio both|pc|headset  where the game's sound plays: the PC and the headset (both, the default),"
	echo "                   the PC only, or the headset only; without it, the VR settings page's choice"
	echo "  --audio-sink NAME  player 1's headset audio output by PipeWire node name (a headset whose"
	echo "                   audio is not WiVRn's: PS VR2, glasses)"
	echo "  --vr-seat-audio  one game for 2-4 players (--mode cast): each player's headset gets that player's own"
	echo "                   output of the game (AudioXR per-player sound); the PC keeps the whole game. Off unless"
	echo "                   given; a player without a known headset output turns it off for the session"
	echo "  --headset-only   start WiVRn and connect your headset (over the USB-C cable when one is plugged in:"
	echo "                   the WiVRn app opens on the headset by itself), then stop: no game starts"
	echo "  --glasses-pitch DEG  the glasses' pitch, -90 to 90 (not with the head tracker's route,"
	echo "                   PSCREEN2_PENGUINLENS_ROUTE=tracker); left out, the glasses driver's default"
	echo "  --glasses-fov DEG    the glasses' diagonal field of view, 1 to 179 (the same route); left out, its default"
}
SEATS=""
MODE=""
AUDIO_FLAG=""
AUDIO_SINK=""
SEAT_AUDIO=""
GAMES=()
RUNTIME=""
INSTALL_DESKTOP=""
HEADSET_ONLY=""
PADS=""
PAD_PROFILE=""
GL_PITCH=""; GL_PITCH_SET=""
GL_FOV=""; GL_FOV_SET=""
while [ $# -gt 0 ]; do
	case "$1" in
		--install-desktop) INSTALL_DESKTOP=1; shift ;;
		--glasses-pitch|--glasses-fov)
			if [ $# -lt 2 ]; then
				echo "!! $1 needs a value (degrees)."; usage; exit 2
			fi
			if [ "$1" = --glasses-pitch ]; then GL_PITCH="$2"; GL_PITCH_SET=1; else GL_FOV="$2"; GL_FOV_SET=1; fi
			shift 2 ;;
		--glasses-pitch=*) GL_PITCH="${1#*=}"; GL_PITCH_SET=1; shift ;;
		--glasses-fov=*) GL_FOV="${1#*=}"; GL_FOV_SET=1; shift ;;
		--headset-only) HEADSET_ONLY=1; shift ;;
		--vr-seat-audio) SEAT_AUDIO=1; shift ;;
		--pads|--pads=*)
			if [ "$1" = --pads ]; then PADS="${2:-}"; [ $# -gt 1 ] && shift; else PADS="${1#*=}"; fi
			shift
			[ -n "$PADS" ] || { echo "!! --pads wants 'auto' or a list of controllers."; usage; exit 2; } ;;
		--seats|--mode|--game|--runtime|--pad-profile|--audio|--audio-sink)
			if [ $# -lt 2 ]; then
				echo "!! $1 needs a value."; usage; exit 2
			fi
			case "$1" in
				--pad-profile) PAD_PROFILE="$2" ;;
				--seats) SEATS="$2" ;;
				--mode) MODE="$2" ;;
				--game) GAMES+=("$2") ;;
				--runtime) RUNTIME="$2" ;;
				--audio) AUDIO_FLAG="$2" ;;
				--audio-sink) AUDIO_SINK="$2" ;;
			esac
			shift 2 ;;
		--seats=*) SEATS="${1#*=}"; shift ;;
		--mode=*) MODE="${1#*=}"; shift ;;
		--game=*) GAMES+=("${1#*=}"); shift ;;
		--runtime=*) RUNTIME="${1#*=}"; shift ;;
		--audio=*) AUDIO_FLAG="${1#*=}"; shift ;;
		--audio-sink=*) AUDIO_SINK="${1#*=}"; shift ;;
		-h|--help) usage; exit 0 ;;
		*) echo "!! Unknown option: $1"; usage; exit 2 ;;
	esac
done
case "$SEATS" in
	""|[1-4]) ;;
	*) echo "!! --seats wants a number from 1 to 4 (got: $SEATS)."; exit 2 ;;
esac
case "$MODE" in
	""|cast|separate) ;;
	*) echo "!! --mode wants 'cast' or 'separate' (got: $MODE)."; exit 2 ;;
esac
case "$RUNTIME" in
	""|wivrn|monado-psvr2|penguinlens) ;;
	glasses) RUNTIME="penguinlens" ;;
	*) echo "!! --runtime wants wivrn, monado-psvr2 or penguinlens (got: $RUNTIME)."; exit 2 ;;
esac
case "$AUDIO_FLAG" in
	""|both|pc|headset) ;;
	*) echo "!! --audio wants both, pc or headset (got: $AUDIO_FLAG)."; exit 2 ;;
esac
case "$AUDIO_SINK" in
	*[[:space:]\"\']*) echo "!! --audio-sink wants a PipeWire node name (got: $AUDIO_SINK)."; exit 2 ;;
esac
PENGUINLENS_ROUTE="${PSCREEN2_PENGUINLENS_ROUTE:-direct}"
case "$PENGUINLENS_ROUTE" in
	tracker|direct) ;;
	*) echo "!! PSCREEN2_PENGUINLENS_ROUTE wants tracker or direct (got: $PENGUINLENS_ROUTE). Nothing was launched."; exit 2 ;;
esac
glasses_opt_check() {
	local re='^[+-]?[0-9]+([.][0-9]+)?$'
	if ! [[ "$2" =~ $re ]] || ! awk -v v="$2" -v lo="$3" -v hi="$4" 'BEGIN { exit !(v + 0 >= lo && v + 0 <= hi) }'; then
		echo "!! $1 wants a number of degrees from $3 to $4 (got: '$2'). Nothing was launched."
		exit 2
	fi
	if [ "$RUNTIME" != penguinlens ]; then
		echo "!! $1 is for the PenguinLens glasses: give it with --runtime penguinlens. Nothing was launched."
		exit 2
	fi
	if [ "$PENGUINLENS_ROUTE" != direct ]; then
		echo "!! $1 is for the glasses through the flatpak's own Monado; the head tracker's route"
		echo "!! (PSCREEN2_PENGUINLENS_ROUTE=tracker) keeps its own settings. Nothing was launched."
		exit 2
	fi
}
[ -n "$GL_PITCH_SET" ] && glasses_opt_check --glasses-pitch "$GL_PITCH" -90 90
[ -n "$GL_FOV_SET" ] && glasses_opt_check --glasses-fov "$GL_FOV" 1 179
if [ -n "$HEADSET_ONLY" ]; then
	case "$RUNTIME" in ""|wivrn) RUNTIME=wivrn ;; *) echo "!! --headset-only connects a WiVRn headset (not --runtime $RUNTIME)."; exit 2 ;; esac
	case "$SEATS" in ""|1) SEATS=1 ;; *) echo "!! --headset-only connects one headset (not --seats $SEATS)."; exit 2 ;; esac
	[ -z "$MODE" ] && [ ${#GAMES[@]} -eq 0 ] || { echo "!! --headset-only starts no game: drop --mode and --game."; exit 2; }
fi
if [ -n "$MODE" ] && [ -z "$SEATS" ] && [ ! -t 0 ]; then
	echo "!! --mode $MODE needs --seats N as well (for example: --seats 2 --mode $MODE)."
	exit 2
fi

if [ -n "$INSTALL_DESKTOP" ]; then
	self=$(readlink -f -- "$0")
	seats_tag=""
	case "$SEATS" in 1) seats_tag="-1player" ;; [2-4]) seats_tag="-${SEATS}players" ;; esac
	route_tag=""
	[ "$RUNTIME" = penguinlens ] && route_tag="${PSCREEN2_PENGUINLENS_ROUTE:+-$PENGUINLENS_ROUTE}"
	out="$HOME/Desktop/PenguinScreen2-VR${RUNTIME:+-$RUNTIME}${route_tag}${seats_tag}.sh"
	mkdir -p "$HOME/Desktop" || exit 1
	{
		printf '#!/usr/bin/env bash\n'
		printf '# Written by launch-vr-session.sh --install-desktop on %s.\n' "$(date -Is)"
		printf '# Double-click: opens a terminal and runs the launcher%s.\n' "${RUNTIME:+ for the $RUNTIME runtime}"
		printf 'if [ ! -t 1 ] && [ -z "${PS2VR_IN_TERM:-}" ]; then\n'
		printf '\tme="$(readlink -f "$0")"\n'
		printf '\tif command -v konsole >/dev/null 2>&1; then PS2VR_IN_TERM=1 exec konsole --hold -e "$me" "$@"; fi\n'
		printf '\tcommand -v notify-send >/dev/null 2>&1 && notify-send "PenguinScreen2 VR" "konsole not found: run $me from a terminal"\n'
		printf '\texit 1\n'
		printf 'fi\n'
		for v in PSCREEN2_EXE PSCREEN2_PENGUINLENS_PREFIX PSCREEN2_GLASSES_PREFIX PSCREEN2_MONADO_PREFIX PSCREEN2_PENGUINLENS_DAEMON PSCREEN2_PENGUINLENS_KEEP_TRACKER PSCREEN2_PENGUINLENS_ROUTE PSCREEN2_GPU PSCREEN2_MESA PSCREEN2_POSE_RECORD; do
			[ -n "${!v:-}" ] && printf 'export %s=%q\n' "$v" "${!v}"
		done
		printf 'exec bash %q' "$self"
		[ -n "$RUNTIME" ] && printf ' --runtime %q' "$RUNTIME"
		[ -n "$SEATS" ] && printf ' --seats %q' "$SEATS"
		[ -n "$GL_PITCH_SET" ] && printf ' --glasses-pitch %q' "$GL_PITCH"
		[ -n "$GL_FOV_SET" ] && printf ' --glasses-fov %q' "$GL_FOV"
		printf ' "$@"\n'
	} > "$out" && chmod +x "$out" || { echo "!! Could not write $out."; exit 1; }
	bash -n "$out" || { echo "!! $out does not parse; not installed."; rm -f -- "$out"; exit 1; }
	echo ">> Desktop shortcut written: $out"
	echo ">>   runs: bash $self${RUNTIME:+ --runtime $RUNTIME}${SEATS:+ --seats $SEATS}${GL_PITCH_SET:+ --glasses-pitch $GL_PITCH}${GL_FOV_SET:+ --glasses-fov $GL_FOV}"
	for v in PSCREEN2_EXE PSCREEN2_PENGUINLENS_PREFIX PSCREEN2_GLASSES_PREFIX PSCREEN2_MONADO_PREFIX PSCREEN2_PENGUINLENS_DAEMON PSCREEN2_PENGUINLENS_KEEP_TRACKER PSCREEN2_PENGUINLENS_ROUTE PSCREEN2_GPU PSCREEN2_MESA PSCREEN2_POSE_RECORD; do
		[ -n "${!v:-}" ] && echo ">>   with $v=${!v}"
	done
	exit 0
fi

LAUNCH_LOG=""
LAUNCH_LOG_TEE=""
launch_log_open() {
	local want="${PSCREEN2_LAUNCH_LOG:-$HOME/launch-vr-session.log}" i
	[ "$want" = off ] && return 0
	command -v tee >/dev/null 2>&1 || return 0
	for i in 3 2 1; do
		[ -e "$want.$i" ] && mv -f -- "$want.$i" "$want.$((i + 1))" 2>/dev/null
	done
	[ -e "$want" ] && mv -f -- "$want" "$want.1" 2>/dev/null
	( : > "$want" ) 2>/dev/null || return 0
	LAUNCH_LOG="$want"
	exec > >(trap '' HUP INT TERM; exec tee -i -a -- "$LAUNCH_LOG") 2>&1
	LAUNCH_LOG_TEE=$!
	printf '>> This launch'\''s messages are also kept in %s (%(%F %T)T).\n' "$LAUNCH_LOG" -1
}
launch_log_close() {
	local i
	[ -n "$LAUNCH_LOG_TEE" ] || return 0
	exec >&- 2>&-
	for i in 1 2 3 4 5 6 7 8 9 10; do
		kill -0 "$LAUNCH_LOG_TEE" 2>/dev/null || return 0
		sleep 0.1
	done
	return 0
}
launch_log_open

LAUNCH_LOCK="${XDG_RUNTIME_DIR:-/run/user/$(id -u)}/penguinscreen2-launch.lock"
LAUNCH_LOCK_HOLDER=""
lock_refuse() {
	echo "!! The launch lock cannot be taken ($1): $LAUNCH_LOCK."
	echo "!! Without it a second launch could reuse this one's servers under a headset in"
	echo "!! use. Fix that, then re-run. Nothing was started."
	exit 1
}
command -v flock >/dev/null 2>&1 || lock_refuse "flock is not installed (util-linux)"
( : >> "$LAUNCH_LOCK" ) 2>/dev/null || lock_refuse "the file cannot be opened"
exec 9>>"$LAUNCH_LOCK"
if ! flock -n 9; then
	echo "!! Another VR launch is running, or a game it started is still open."
	echo "!! Close that game (or let that launch finish), then re-run. Nothing was started."
	exit 1
fi
: > "$LAUNCH_LOCK"
bash -c 'trap "" INT HUP
	while :; do
		alive=0
		kill -0 "$0" 2>/dev/null && alive=1
		# read in this shell: a command substitution is a fork that holds fd 9 too
		while read -r p; do kill -0 "$p" 2>/dev/null && alive=1; done < "$1" 2>/dev/null
		[ "$alive" = 1 ] || exit 0
		sleep 0.2 9>&-
	done' "$$" "$LAUNCH_LOCK" < /dev/null > /dev/null 2>&1 &
LAUNCH_LOCK_HOLDER=$!
exec 9>&-
launch_lock_release() {
	local p
	[ -n "${USB_KEEPER:-}" ] && kill "$USB_KEEPER" 2>/dev/null
	[ -n "${LAUNCH_LOG_TEE:-}" ] && launch_log_close
	for p in $(cat "$LAUNCH_LOCK" 2>/dev/null); do kill -0 "$p" 2>/dev/null && return 0; done
	kill "$LAUNCH_LOCK_HOLDER" 2>/dev/null
	wait "$LAUNCH_LOCK_HOLDER" 2>/dev/null
	return 0
}
trap 'launch_lock_release' EXIT

ASK=""
ask() {
	ASK=""
	printf '%s' "$1"
	read -r -t 300 ASK || { ASK=""; echo; }
}

INPUT_DEVICES="${PSCREEN2_INPUT_DEVICES:-/proc/bus/input/devices}"
pads_scan() {
	local _s bus ev name
	PAD_NAME=(); PAD_INFO=()
	while IFS=$'\t' read -r _s bus ev name; do
		case "$bus" in 0003) bus=USB ;; 0005) bus=Bluetooth ;; *) bus="bus $bus" ;; esac
		PAD_NAME+=("$name"); PAD_INFO+=("$bus, $ev")
	done < <(awk '
		function out() { if (js && ev != "") printf "%s\t%s\t%s\t%s\n", sys, bus, ev, name; js = 0; bus = ev = name = sys = "" }
		/^I:/ { out(); for (i = 2; i <= NF; i++) if ($i ~ /^Bus=/) bus = substr($i, 5) }
		/^N: Name=/ { name = $0; sub(/^N: Name="/, "", name); sub(/"[[:space:]]*$/, "", name) }
		/^S: Sysfs=/ { sys = substr($0, 11) }
		/^H: Handlers=/ { for (i = 2; i <= NF; i++) { h = $i; sub(/^Handlers=/, "", h); if (h ~ /^js[0-9]+$/) js = 1; if (h ~ /^event[0-9]+$/) ev = h } }
		END { out() }
	' "$INPUT_DEVICES" 2>/dev/null | LC_ALL=C sort -t $'\t' -k1,1)
}
pads_list() {
	local i
	[ "${#PAD_NAME[@]}" -gt 0 ] || { echo "!!   (no controllers found)"; return 0; }
	for i in "${!PAD_NAME[@]}"; do echo "!!   $((i + 1)) = ${PAD_NAME[$i]} (${PAD_INFO[$i]})"; done
}
pads_assign() {
	local n i k spec list=()
	PAD_OF=()
	for n in $(seq 1 "$SEATS"); do PAD_OF[n]=$((n - 1)); done
	{ [ -z "$PADS" ] || [ "$PADS" = auto ]; } && return 0
	IFS=, read -r -a list <<< "$PADS"
	if [ "${#list[@]}" -ne "$SEATS" ]; then
		echo "!! --pads names ${#list[@]} controller(s) for $SEATS player(s): one per player, in order."
		return 1
	fi
	for n in $(seq 1 "$SEATS"); do
		spec="${list[$((n - 1))]}"; k=""
		for i in "${!PAD_NAME[@]}"; do
			if [ "${PAD_INFO[$i]##*, }" = "$spec" ] || [[ "${PAD_NAME[$i],,}" == *"${spec,,}"* ]]; then
				if [ -n "$k" ]; then
					echo "!! --pads: '$spec' (player $n) names more than one controller; use its eventN:"
					pads_list
					return 1
				fi
				k=$i
			fi
		done
		if [ -z "$spec" ] || [ -z "$k" ]; then
			echo "!! --pads: no controller matches '$spec' (player $n). The controllers found:"
			pads_list
			return 1
		fi
		for i in $(seq 1 $((n - 1))); do
			[ "${PAD_OF[i]}" = "$k" ] && { echo "!! --pads: players $i and $n both name ${PAD_NAME[$k]}."; return 1; }
		done
		if { [ "$MODE" != separate ] || [ "$n" -eq 1 ]; } && [ "$k" -ne $((n - 1)) ]; then
			echo "!! --pads: player $n gets the system's controller number $n, not ${PAD_NAME[$k]}"
			echo "!!   (the emulator follows the system's order; swap the controllers instead):"
			pads_list
			return 1
		fi
		PAD_OF[n]=$k
	done
}
pads_check() {
	local n k missing="" s=""
	pads_scan
	pads_assign || return 1
	for n in $(seq 1 "$SEATS"); do [ "${PAD_OF[n]}" -lt "${#PAD_NAME[@]}" ] || missing=1; done
	[ -z "$missing" ] && [ "${1:-}" != loud ] && return 0
	[ "$SEATS" -gt 1 ] && s=s
	echo "====================== CONTROLLERS ======================"
	echo ">> $SEATS player$s, ${#PAD_NAME[@]} controller$([ "${#PAD_NAME[@]}" -ne 1 ] && echo s) found:"
	for n in $(seq 1 "$SEATS"); do
		k=${PAD_OF[n]}
		if [ "$k" -lt "${#PAD_NAME[@]}" ]; then
			echo ">>   Player $n:  ${PAD_NAME[$k]} (${PAD_INFO[$k]})"
		else
			echo "!!   Player $n:  NO CONTROLLER"
		fi
	done
	if [ -n "$missing" ]; then
		echo "!! Every player needs a controller: turn the missing one on or plug it in, then start again."
		return 1
	fi
	echo ">> Holding the wrong one? Swap controllers with the player who has yours."
	echo "========================================================="
}

MON_RUN="${XDG_RUNTIME_DIR:-/run/user/$(id -u)}"
MSOCK="$MON_RUN/monado_comp_ipc"
MON_LOG="$HOME/monado.log"
MON_BOX="monado"
MON_BOX_HOME="$HOME/distrobox/$MON_BOX"
MON_FP_SOCK_DIR="penguinscreen2-monado"
MON_FP_JSON="/app/share/openxr/1/openxr_monado.json"
MON_FP_ICD="/app/share/vulkan/icd.d/radeon_icd.x86_64.json"
MESA_MODE="${PSCREEN2_MESA:-auto}"
USB_SYSFS="${PSCREEN2_USB_SYSFS:-/sys/bus/usb/devices}"
DRM_SYSFS="${PSCREEN2_DRM_SYSFS:-/sys/class/drm}"
NVIDIA_VERSION_FILE="${PSCREEN2_NVIDIA_VERSION_FILE:-/sys/module/nvidia/version}"
POSE_RECORD="${PSCREEN2_POSE_RECORD:-/dev/shm/penguin_pose_v1}"

abs_path() {
	local p="$1"
	case "$p" in
		"~") p="$HOME" ;;
		"~/"*) p="$HOME/${p#"~/"}" ;;
	esac
	case "$p" in
		/*) ;;
		*) p="$PWD/$p" ;;
	esac
	printf '%s\n' "${p%/}"
}
runtime_prefix() {
	local c fp set_by=""
	case "$1" in
		monado-psvr2)
			set_by="${PSCREEN2_MONADO_PREFIX:-}"
			set -- "$HOME/opt/monado-psvr2" "$MON_BOX_HOME/opt/monado-psvr2"
			[ "${EMU:-}" = "flatpak" ] && fp=$(flatpak_files) && set -- "$fp" "$@" ;;
		penguinlens)
			set_by="${PSCREEN2_PENGUINLENS_PREFIX:-${PSCREEN2_GLASSES_PREFIX:-}}"
			set -- "$HOME/opt/monado-penguinlens" "$HOME/opt/monado-glasses" \
				"$MON_BOX_HOME/opt/monado-penguinlens" "$MON_BOX_HOME/opt/monado-glasses" ;;
		*) return 1 ;;
	esac
	[ -n "$set_by" ] && set -- "$(abs_path "$set_by")"
	for c in "$@"; do
		if [ -x "$c/bin/monado-service" ] && [ -f "$c/share/openxr/1/openxr_monado.json" ]; then
			printf '%s\n' "$c"
			return 0
		fi
	done
	return 1
}
runtime_label() {
	case "$1" in
		monado-psvr2) echo "PS VR2 (Monado)" ;;
		penguinlens) echo "PenguinLens (Monado)" ;;
		*) echo "WiVRn" ;;
	esac
}
flatpak_files() {
	local d
	for d in "$HOME/.local/share/flatpak" /var/lib/flatpak; do
		if [ -d "$d/app/$APP_ID/current/active/files" ]; then
			printf '%s\n' "$d/app/$APP_ID/current/active/files"
			return 0
		fi
	done
	return 1
}
mon_in_flatpak() {
	case "$1" in */app/"$APP_ID"/current/active/files) return 0 ;; esac
	return 1
}
mon_sock_for() {
	if mon_in_flatpak "$1"; then printf '%s\n' "$MON_RUN/$MON_FP_SOCK_DIR/comp_ipc"
	else printf '%s\n' "$MON_RUN/monado_comp_ipc"; fi
}
mon_stop_at_end() {
	[ -n "$MON_STARTED" ] || return 1
	[ "${RUNTIME:-}" = "penguinlens" ] && return 0
	mon_in_flatpak "${MON_PREFIX:-}"
}
psvr2_detected() {
	local d
	for d in "$USB_SYSFS"/*/; do
		[ "$(cat "${d}idVendor" 2>/dev/null)" = "054c" ] || continue
		[ "$(cat "${d}idProduct" 2>/dev/null)" = "0cde" ] && return 0
	done
	return 1
}
glasses_detected() {
	local d
	for d in "$USB_SYSFS"/*/; do
		[ "$(cat "${d}idVendor" 2>/dev/null)" = "1bbb" ] || continue
		[ "$(cat "${d}idProduct" 2>/dev/null)" = "af50" ] && return 0
	done
	return 1
}
GLASSES_REC="$MON_RUN/$MON_FP_SOCK_DIR/penguin_pose_v1"
GLASSES_REC_T0=""
DIRECT_SVC=""
direct_on() { [ "${RUNTIME:-}" = penguinlens ] && [ "${PENGUINLENS_ROUTE:-direct}" = direct ]; }
direct_files_ok() {
	[ -s "$1/share/penguinscreen2/penguinlens.commit" ] && [ -x "$1/bin/monado-service" ] && [ -x "$1/bin/penguinlens-2d" ]
}
direct_installed() {
	local fp
	[ "${EMU:-}" = flatpak ] || return 1
	fp=$(flatpak_files) || return 1
	direct_files_ok "$fp"
}
host_trackers() {
	local n p
	for n in xrDriver penguinlens; do
		for p in $(pgrep -x -u "$(id -u)" "$n"); do echo "$n $p"; done
	done
}
rec_is_pose() {
	[ "$(head -c 4 "$1" 2>/dev/null)" = "PPOS" ] && [ "$(od -An -tu2 -j4 -N2 "$1" 2>/dev/null | tr -d ' ')" = "1" ]
}
rec_flags() { local f; f=$(od -An -tu4 -j12 -N4 "$1" 2>/dev/null | tr -d ' '); echo "${f:-0}"; }
rec_host_time() { local t; t=$(od -An -tu8 -j16 -N8 "$1" 2>/dev/null | tr -d ' '); echo "${t:-none}"; }
rec_counter() { od -An -tu8 -j24 -N8 "$1" 2>/dev/null | tr -d ' '; }
direct_rec_foreign() {
	local c1 c2
	rec_is_pose "$GLASSES_REC" || return 1
	echo ">> A glasses status record is already there: checking for 1 s that no other program is writing it..."
	c1=$(rec_counter "$GLASSES_REC")
	sleep 1
	rec_is_pose "$GLASSES_REC" || return 1
	c2=$(rec_counter "$GLASSES_REC")
	counter_rose "$c1" "$c2"
}
rec_holders() {
	local rec p
	rec=$(readlink -f -- "$1" 2>/dev/null) || rec="$1"
	{
		find /proc/[0-9]*/fd -maxdepth 1 -lname "$rec" 2>/dev/null | cut -d/ -f3
		grep -F -- "$rec" /proc/[0-9]*/maps 2>/dev/null | awk '$2 ~ /^.w/ { split($1, a, "/"); print a[3] }'
	} | sort -un | while read -r p; do
		[ "$p" = "$$" ] && continue
		echo "$(cat "/proc/$p/comm" 2>/dev/null || echo unknown) (pid $p)"
	done
}
proc_live() {
	local s
	s=$(cat "/proc/$1/stat" 2>/dev/null) || return 1
	s=${s##*) }
	[ "${s%% *}" != "Z" ]
}
direct_refuse() {
	local fp t name pid pids="" unit units=""
	if [ "${EMU:-}" != "flatpak" ]; then
		echo "!! The glasses run on the PenguinScreen2 flatpak's own Monado,"
		echo "!! so the emulator must be the flatpak; this launch's is ${PSCREEN2_EXE:-pscreen2-qt on PATH}."
		echo "!! Unset PSCREEN2_EXE (or install the flatpak), or set PSCREEN2_PENGUINLENS_ROUTE=tracker for the head tracker's route."
		echo "!! Nothing was launched."
		return 1
	fi
	if [ -n "${PSCREEN2_PENGUINLENS_PREFIX:-}${PSCREEN2_GLASSES_PREFIX:-}" ]; then
		echo "!! PSCREEN2_PENGUINLENS_PREFIX or PSCREEN2_GLASSES_PREFIX names a Monado build for the head tracker's"
		echo "!! route; the direct route uses the flatpak's own Monado only. Unset it, or set"
		echo "!! PSCREEN2_PENGUINLENS_ROUTE=tracker for the head tracker's route. Nothing was launched."
		return 1
	fi
	if ! fp=$(flatpak_files) || ! direct_files_ok "$fp"; then
		echo "!! This PenguinScreen2 flatpak has no glasses driver in its Monado (an older build): update it"
		echo "!! (flatpak update), or set PSCREEN2_PENGUINLENS_ROUTE=tracker for the head tracker's route."
		echo "!! Nothing was launched."
		return 1
	fi
	if ! glasses_detected; then
		echo "!! No PenguinLens glasses on USB: plug them in (USB-C), wait a few seconds, re-run."
		echo "!! Nothing was launched."
		return 1
	fi
	t=$(host_trackers)
	if [ -n "$t" ]; then
		echo "!! A glasses head-tracking service is running, and the direct route drives the glasses itself:"
		while read -r name pid; do
			echo "!!    $name (pid $pid)"
			pids="$pids $pid"
		done <<<"$t"
		if command -v systemctl >/dev/null 2>&1; then
			for unit in xr-driver penguinlens; do
				[ "$(systemctl --user is-active "$unit" 2>/dev/null)" = "active" ] && units="$units $unit"
			done
		fi
		if [ -n "$units" ]; then
			echo "!! Stop it, then re-run:  systemctl --user stop${units}"
		else
			echo "!! Stop it, then re-run:  kill${pids}"
		fi
		echo "!! This launcher stops nothing of it. Nothing was launched."
		return 1
	fi
	if [ -n "$(monado_pids)" ]; then
		echo "!! A Monado service is already running (pid $(monado_pids | tr '\n' ' ' | sed 's/ $//')). The direct route starts its"
		echo "!! own, with the glasses driver switched on, and never reuses one: a running service cannot take"
		echo "!! this session's settings. With its headset idle, stop it, then re-run. This launcher did not"
		echo "!! start it and will not stop it. Nothing was launched."
		return 1
	fi
	if direct_rec_foreign; then
		echo "!! Another program is writing the glasses' status record ($GLASSES_REC):"
		echo "!! its counter rose while nothing of this launch was running, so it would pass for this session's head tracking."
		t=$(rec_holders "$GLASSES_REC")
		if [ -n "$t" ]; then
			echo "!! Open in:"
			printf '%s\n' "$t" | sed 's/^/!!    /'
		else
			echo "!! No process this user can see has it open. A program inside a flatpak may be writing it:"
			echo "!! flatpak ps lists the running ones (inside a flatpak every process shows pid 2 in the record)."
		fi
		echo "!! Close it, then re-run. This launcher stops nothing of it. Nothing was launched."
		return 1
	fi
	[ -n "${PSCREEN2_PENGUINLENS_DAEMON:-}" ] && echo ">> PSCREEN2_PENGUINLENS_DAEMON is set: the direct route does not use it."
	[ -n "${PSCREEN2_PENGUINLENS_KEEP_TRACKER:-}" ] && echo ">> PSCREEN2_PENGUINLENS_KEEP_TRACKER is set: the direct route does not use it."
	return 0
}
DIRECT_OPTS=()
direct_service_opts() {
	local n
	DIRECT_OPTS=("--env=PENGUIN_RAYNEO_ENABLE=1" "--env=PENGUIN_RAYNEO_STATUS=$GLASSES_REC")
	[ -n "${GL_PITCH_SET:-}" ] && DIRECT_OPTS+=("--env=PENGUIN_RAYNEO_PITCH_DEG=$GL_PITCH")
	[ -n "${GL_FOV_SET:-}" ] && DIRECT_OPTS+=("--env=PENGUIN_RAYNEO_FOV_DIAG_DEG=$GL_FOV")
	for n in $(compgen -e | LC_ALL=C sort); do
		case "$n" in
			PENGUIN_RAYNEO_ENABLE|PENGUIN_RAYNEO_STATUS) continue ;;
			PENGUIN_RAYNEO_PITCH_DEG) [ -n "${GL_PITCH_SET:-}" ] && continue ;;
			PENGUIN_RAYNEO_FOV_DIAG_DEG) [ -n "${GL_FOV_SET:-}" ] && continue ;;
			PENGUIN_RAYNEO_*|PENGUIN_IMU_FULL|PENGUIN_IMU_LOG) ;;
			*) continue ;;
		esac
		DIRECT_OPTS+=("--env=$n=${!n}")
		echo ">> Passed to the glasses' service: $n=${!n}"
	done
	return 0
}
glasses_direct_ready() {
	local flags
	for _ in $(seq 1 50); do rec_is_pose "$GLASSES_REC" && break; sleep 0.1; done
	if ! rec_is_pose "$GLASSES_REC"; then
		echo "!! The flatpak's Monado started but its glasses driver did not write its record ($GLASSES_REC):"
		echo "!! it was not enabled, or another writer's record was fresh. Its log is $MON_LOG (look for penguin_rayneo)."
		return 1
	fi
	if ! POSE_RECORD="$GLASSES_REC" glasses_wait_live 15; then
		flags=$(rec_flags "$GLASSES_REC")
		if [ $(( flags & 128 )) -ne 0 ]; then
			echo "!! The glasses are on USB but could not be opened: another program may hold them (close it),"
			echo "!! or this user may not open them (see the setup notes)."
		else
			echo "!! The glasses' driver sees no glasses: unplug them for 5 seconds, plug them back in, re-run."
		fi
		return 1
	fi
	flags=$(rec_flags "$GLASSES_REC")
	if [ $(( flags & 2 )) -eq 0 ]; then
		echo ">> The glasses are calibrating: keep them still (on a flat surface) for a moment..."
		for _ in $(seq 1 40); do
			sleep 0.5
			flags=$(rec_flags "$GLASSES_REC")
			[ $(( flags & 2 )) -ne 0 ] && break
		done
		if [ $(( flags & 2 )) -eq 0 ]; then
			echo "!! The glasses are still calibrating after 20 s. Leave them still until"
			echo "!! calibration ends, then re-run."
			return 1
		fi
		echo ">> Calibrated."
	fi
	echo ">> Glasses head tracking is live (the PenguinScreen2 flatpak's own Monado)."
	return 0
}
glasses_direct_release() {
	local alive="$1" rc="$2" flags out trc cmd
	[ -n "$DIRECT_SVC" ] || return 0
	DIRECT_SVC=""
	case "$rc" in
		""|0) ;;
		139) echo ">> The glasses' service ended with exit 139: its own shutdown crashed while the game was still connected (expected when it is stopped before the game closed)." ;;
		*) echo ">> The glasses' service ended with exit $rc." ;;
	esac
	if [ -n "$alive" ]; then
		echo "!! The glasses' service (pid $alive) is still running: not touching the glasses while it runs."
		return 0
	fi
	rec_is_pose "$GLASSES_REC" || return 0
	[ "$(rec_host_time "$GLASSES_REC")" != "$GLASSES_REC_T0" ] || return 0
	flags=$(rec_flags "$GLASSES_REC")
	[ $(( flags & 16 )) -ne 0 ] || [ $(( flags & 1 )) -ne 0 ] || return 0
	echo ">> The glasses' service ended without putting them back in 2D: asking them now..."
	cmd=(env -u PENGUIN_RAYNEO_ENABLE flatpak run --command=penguinlens-2d "$APP_ID")
	command -v timeout >/dev/null 2>&1 && cmd=(timeout 20 "${cmd[@]}")
	out=$("${cmd[@]}" < /dev/null 2>&1); trc=$?
	[ -n "$out" ] && printf '%s\n' "$out" >> "$MON_LOG"
	if [ "$trc" -eq 0 ]; then
		echo ">> 2D check: $(printf '%s\n' "$out" | tail -n 1)"
	else
		echo "!! The glasses could not be put back in 2D ($(printf '%s\n' "$out" | tail -n 1)): unplug them and plug them back in; they start in 2D."
	fi
	return 0
}
usb_quest_dir() {
	local d
	for d in "$USB_SYSFS"/*/; do
		[ "$(cat "${d}idVendor" 2>/dev/null)" = "2833" ] && { printf '%s\n' "$d"; return 0; }
	done
	return 1
}
usb_adb_iface() {
	local i
	for i in "$1"*:*/; do
		[ "$(cat "${i}bInterfaceClass" 2>/dev/null)" = "ff" ] && [ "$(cat "${i}bInterfaceSubClass" 2>/dev/null)" = "42" ] && return 0
	done
	return 1
}
usb_net_iface() {
	local n
	for n in "$1"*:*/net/*/; do
		[ -d "$n" ] && { basename "$n"; return 0; }
	done
	return 1
}
headset_transport() {
	local peer
	have_ss || return 1
	peer=$(ss -tn state established "( sport = :9757 )" 2>/dev/null | tail -n +2 | awk '{print $4}' | head -1)
	[ -n "$peer" ] || { echo ""; return 0; }
	case "$peer" in
		*%questusb*|*%enp*u*i*|*%usb*|127.0.0.1:*|"[::1]":*|::1:*) echo "cable $peer" ;;
		*) echo "wifi $peer" ;;
	esac
}
usb_cable_fault() {
	command -v journalctl >/dev/null 2>&1 || return 1
	journalctl -k --since "-15min" --no-pager 2>/dev/null | grep -F "Maybe the USB cable is bad" | tail -1 | grep .
}
edid_maker() {
	local b1 b2 w a="@ABCDEFGHIJKLMNOPQRSTUVWXYZ"
	read -r b1 b2 < <(od -An -tu1 -j8 -N2 "$1" 2>/dev/null) || return 1
	[ -n "${b2:-}" ] || return 1
	w=$((b1 * 256 + b2))
	printf '%s%s%s\n' "${a:$((w >> 10 & 31)):1}" "${a:$((w >> 5 & 31)):1}" "${a:$((w & 31)):1}"
}
gpu_vendor() {
	local v
	v=$(cat "$1/device/vendor" 2>/dev/null) || return 1
	printf '%s\n' "${v#0x}"
}
headset_gpu_vendor() {
	local c card v first="" amd=""
	for c in "$DRM_SYSFS"/card*-DP-*; do
		[ "$(cat "$c/status" 2>/dev/null)" = "connected" ] || continue
		[ "$(edid_maker "$c/edid")" = "SNY" ] || continue
		card=${c##*/}; card=${card%%-*}
		v=$(gpu_vendor "$DRM_SYSFS/$card") && { printf '%s\n' "$v"; return 0; }
	done
	for c in "$DRM_SYSFS"/card*; do
		case "${c##*/}" in *-*) continue ;; esac
		v=$(gpu_vendor "$c") || continue
		[ -z "$first" ] && first="$v"
		[ "$v" = "1002" ] && amd="$v"
	done
	[ -n "$amd" ] && { printf '%s\n' "$amd"; return 0; }
	[ -n "$first" ] && { printf '%s\n' "$first"; return 0; }
	return 1
}
MESA_USE=""; MESA_GPU=""; MESA_WHY=""
MESA_HS="the PS VR2"; MESA_HS_GPU="the PS VR2's GPU"
mesa_resolve() {
	MESA_GPU=$(headset_gpu_vendor) || MESA_GPU=""
	if [ ! -f "$1/share/vulkan/icd.d/radeon_icd.x86_64.json" ]; then
		MESA_USE=runtime; MESA_WHY="this flatpak carries no RADV of its own"
		return 0
	fi
	case "$MESA_MODE" in
		bundled) MESA_USE=bundled; MESA_WHY="PSCREEN2_MESA=bundled" ;;
		runtime) MESA_USE=runtime; MESA_WHY="PSCREEN2_MESA=runtime" ;;
		*)
			case "$MESA_GPU" in
				1002) MESA_USE=bundled; MESA_WHY="$MESA_HS_GPU is AMD" ;;
				"") MESA_USE=bundled; MESA_WHY="no GPU found in $DRM_SYSFS; the flatpak's own driver is the default" ;;
				10de) MESA_USE=runtime; MESA_WHY="$MESA_HS_GPU is NVIDIA: our RADV cannot drive it" ;;
				*) MESA_USE=runtime; MESA_WHY="$MESA_HS_GPU (vendor $MESA_GPU) is not AMD: our RADV cannot drive it" ;;
			esac ;;
	esac
	return 0
}
MESA_OPTS=()
mesa_opts() {
	MESA_OPTS=()
	mon_in_flatpak "$1" || return 0
	[ -n "$MESA_USE" ] || mesa_resolve "$1"
	[ "$MESA_USE" = "bundled" ] || return 0
	MESA_OPTS=("--env=VK_DRIVER_FILES=$MON_FP_ICD")
}
nvidia_ext_check() {
	local hv ext
	hv=$(cat "$NVIDIA_VERSION_FILE" 2>/dev/null) || { echo ">>   (the host's NVIDIA driver version could not be read from $NVIDIA_VERSION_FILE)"; return 0; }
	ext="org.freedesktop.Platform.GL.nvidia-${hv//./-}"
	if flatpak info "$ext" >/dev/null 2>&1; then
		echo ">>   NVIDIA driver $hv on the host; its flatpak extension $ext is installed."
		return 0
	fi
	echo "!! MISMATCH: the host runs NVIDIA driver $hv but the flatpak extension for it is not installed,"
	echo "!!   so inside the sandbox there is no driver for this GPU. Install it, then re-run:"
	echo "!!     flatpak install flathub $ext"
	echo "!! Nothing was launched."
	return 1
}
gl_ext_branch() {
	local rt
	rt=$(flatpak info --show-metadata "$APP_ID" 2>/dev/null | sed -n 's/^runtime=//p' | head -n 1)
	[ -n "$rt" ] || return 1
	flatpak info --show-metadata "$rt" 2>/dev/null | awk -F= '
		/^\[/ { s = $0; next }
		s == "[Extension org.freedesktop.Platform.GL]" {
			if ($1 == "versions") { split($2, a, ";"); print a[1]; p = 1; exit }
			if ($1 == "version") v = $2
		}
		END { if (!p && v != "") print v }'
}
gl_ext_mesa_version() {
	[ -n "$1" ] || return 1
	flatpak info "org.freedesktop.Platform.GL.default//$1" 2>/dev/null | sed -n 's/^[[:space:]]*Version:[[:space:]]*//p' | head -n 1
}
mesa_at_least() {
	local maj min
	maj=${1%%.*}; min=${1#*.}; min=${min%%.*}
	case "$maj$min" in *[!0-9]*|"") return 1 ;; esac
	[ "$maj" -gt "$2" ] || { [ "$maj" -eq "$2" ] && [ "$min" -ge "$3" ]; }
}
mesa_report() {
	local v br
	mon_in_flatpak "$1" || return 0
	mesa_resolve "$1"
	if [ "$MESA_USE" = "bundled" ]; then
		v=$(cat "$1/share/penguinscreen2/mesa-radv.version" 2>/dev/null)
		echo ">> Vulkan driver under $MESA_HS: the flatpak's own RADV ${v:-(version unknown)}, for the service and the game both ($MESA_WHY)."
		echo ">>   PSCREEN2_MESA=runtime uses the flatpak runtime's drivers instead: an NVIDIA GPU, or an AMD GPU newer than that build knows."
		if [ "$MESA_GPU" = "10de" ]; then
			echo "!! ${MESA_HS_GPU^} is NVIDIA and RADV cannot drive it: expect the service not to come up (PSCREEN2_MESA=bundled was asked for)."
		fi
		return 0
	fi
	echo ">> Vulkan driver under $MESA_HS: the flatpak runtime's, for the service and the game both ($MESA_WHY)."
	if [ "$MESA_GPU" = "10de" ]; then
		echo ">>   An NVIDIA GPU: the sandbox's driver is flatpak's NVIDIA extension. We have not run a PS VR2 on NVIDIA ourselves yet: tell us how it goes."
		nvidia_ext_check || return 1
		return 0
	fi
	br=$(gl_ext_branch)
	v=$(gl_ext_mesa_version "$br")
	echo ">>   Mesa: org.freedesktop.Platform.GL.default//${br:-?} = Mesa ${v:-unknown} (flatpak update keeps it current)."
	if [ -n "$v" ] && ! mesa_at_least "$v" 25 3; then
		echo "!! Mesa $v is older than 25.3: the PS VR2 picture is wrong on it (flat, blocky)."
		echo "!!    flatpak update    then re-run; or leave PSCREEN2_MESA unset for the flatpak's own RADV."
		echo "!! Nothing was launched."
		return 1
	fi
	[ -n "$v" ] || echo ">>   (its version could not be read; the picture needs Mesa 25.3 or newer)"
	return 0
}

monado_pids() { pgrep -x -u "$(id -u)" monado-service; }
monado_up() { [ -n "$(monado_pids)" ] && [ -S "$MSOCK" ]; }
mon_listening() {
	command -v ss >/dev/null 2>&1 || return 2
	ss -xl 2>/dev/null | SOCK_AT=" $MSOCK " awk 'index($0 " ", ENVIRON["SOCK_AT"]) { f = 1 } END { exit !f }'
}
mon_is_prefix() {
	local want real exe a0 w
	want="$2/bin/monado-service"
	real=$(realpath -e -- "$want" 2>/dev/null)
	exe=$(readlink "/proc/$1/exe" 2>/dev/null)
	a0=$(tr '\0' '\n' < "/proc/$1/cmdline" 2>/dev/null | head -n 1)
	for w in "$want" "$real"; do
		[ -n "$w" ] || continue
		{ [ "$exe" = "$w" ] || [ "$a0" = "$w" ]; } && return 0
	done
	if mon_in_flatpak "$2"; then
		case "$exe|$a0" in
			"/app/bin/monado-service|"*|*"|/app/bin/monado-service"|*"|monado-service")
				grep -qx "name=$APP_ID" "/proc/$1/root/.flatpak-info" 2>/dev/null && return 0 ;;
		esac
	fi
	return 1
}
mon_known_prefixes() {
	local v fp
	printf '%s\n' "$HOME/opt/monado-psvr2" "$MON_BOX_HOME/opt/monado-psvr2" \
		"$HOME/opt/monado-penguinlens" "$HOME/opt/monado-glasses" \
		"$MON_BOX_HOME/opt/monado-penguinlens" "$MON_BOX_HOME/opt/monado-glasses"
	fp=$(flatpak_files) && [ -x "$fp/bin/monado-service" ] && printf '%s\n' "$fp"
	for v in PSCREEN2_MONADO_PREFIX PSCREEN2_PENGUINLENS_PREFIX PSCREEN2_GLASSES_PREFIX; do
		[ -n "${!v:-}" ] && abs_path "${!v}"
	done
}
mon_identify() {
	local c IFS=$'\n'
	mon_is_prefix "$1" "$2" && return 0
	for c in $(mon_known_prefixes); do
		[ "$c" = "$2" ] && continue
		mon_is_prefix "$1" "$c" && return 1
	done
	return 2
}
mon_refuse_other() {
	local p bad="" anon="" rc
	for p in $(monado_pids); do
		mon_identify "$p" "$1"; rc=$?
		if [ "$rc" -eq 1 ]; then
			bad="$bad $p"
		elif [ "$rc" -eq 2 ]; then
			if in_box "$1"; then
				echo ">> A Monado service is running that could not be matched to $1 (pid $p):"
				echo ">>    $(tr '\0' ' ' < "/proc/$p/cmdline" 2>/dev/null)"
				echo ">> Inside the $MON_BOX distrobox a service may show the box's own view of its path: it is used."
			else
				anon="$anon $p"
			fi
		fi
	done
	[ -z "$bad$anon" ] && return 0
	for p in $bad; do
		echo "!! A Monado service from another build is running (pid $p):"
		echo "!!    $(tr '\0' ' ' < "/proc/$p/cmdline" 2>/dev/null)"
	done
	for p in $anon; do
		echo "!! A Monado service is running that this launcher cannot match to any build it knows (pid $p):"
		echo "!!    executable: $(readlink "/proc/$p/exe" 2>/dev/null || echo unknown)"
		echo "!!    command:    $(tr '\0' ' ' < "/proc/$p/cmdline" 2>/dev/null)"
	done
	echo "!! $2 needs $1/bin/monado-service. This launcher did not"
	echo "!! start that service and will not stop it. With that headset idle, stop it:"
	echo "!!    kill$bad$anon"
	echo "!! then re-run. Nothing was launched."
	return 1
}

monado_guard() {
	local pids who rc
	pids=$(monado_pids | tr '\n' ' '); pids=${pids% }
	if [ -z "$pids" ]; then
		[ -e "$MSOCK" ] || return 0
		mon_listening; rc=$?
		if [ "$rc" = 0 ]; then
			who=$(ss -xlp 2>/dev/null | grep -F " $MSOCK " | grep -oE 'users:\(\(.*\)\)' | head -n 1)
			echo "!! $MSOCK is being served${who:+ by $who}, but no Monado service of"
			echo "!! yours is running: most likely systemd socket activation (monado.socket)."
			echo "!! Which Monado build would answer cannot be told, so it is not used, and"
			echo "!! it is left alone. To launch through this launcher, stop it first:"
			echo "!!    systemctl --user stop monado.socket monado.service"
			return 2
		fi
		rm -f -- "$MSOCK" && echo ">> Cleared a dead Monado socket (no Monado service was running)."
		return 0
	fi
	for _ in $(seq 1 10); do
		[ -S "$MSOCK" ] && return 0
		sleep 0.5
	done
	echo "!! A Monado service is running (pid $pids) but is not serving apps (no $MSOCK)."
	echo "!! This launcher did not start it and will not stop it. Close it yourself"
	echo "!! (with the headset idle), then re-run."
	return 2
}

MON_RT=""
MON_PASS_VARS="XRT_COMPOSITOR_DESIRED_MODE XRT_COMPOSITOR_PRINT_MODES XRT_COMPOSITOR_LOG RADV_DEBUG PSVR2_LOG"
monado_env() {
	local w v
	MON_ENV=()
	if [ "${XDG_SESSION_TYPE:-}" = "x11" ]; then
		if [ -n "${DISPLAY:-}" ]; then
			MON_ENV+=("DISPLAY=$DISPLAY")
			[ -n "${XAUTHORITY:-}" ] && MON_ENV+=("XAUTHORITY=$XAUTHORITY")
			[ "$MON_RT" = "monado-psvr2" ] && MON_ENV+=("XRT_COMPOSITOR_FORCE_RANDR=true")
		fi
	elif [ -n "${WAYLAND_DISPLAY:-}" ]; then
		MON_ENV+=("WAYLAND_DISPLAY=$WAYLAND_DISPLAY")
	else
		for w in "$MON_RUN"/wayland-[0-9]*; do
			[ -S "$w" ] && { MON_ENV+=("WAYLAND_DISPLAY=${w##*/}"); break; }
		done
	fi
	for v in $MON_PASS_VARS; do
		[ -n "${!v:-}" ] && MON_ENV+=("$v=${!v}")
	done
	return 0
}
in_box() {
	command -v distrobox >/dev/null 2>&1 || return 1
	case "$1/" in
		"$MON_BOX_HOME"/*) return 0 ;;
	esac
	return 1
}
host_run() { in_box "$1" && [ -n "${PSCREEN2_MONADO_HOST:-}" ]; }
monado_command() {
	local svc pfx e front=() opts=()
	pfx="$(abs_path "$1")"
	svc="$pfx/bin/monado-service"
	monado_env
	if mon_in_flatpak "$pfx"; then
		for e in "${MON_ENV[@]}"; do
			case "$e" in
				DISPLAY=*|XAUTHORITY=*|WAYLAND_DISPLAY=*) front+=("$e") ;;
				*) opts+=("--env=$e") ;;
			esac
		done
		mesa_opts "$pfx"
		if direct_on; then
			direct_service_opts
			opts+=("${DIRECT_OPTS[@]}")
		fi
		MON_CMD=(env "${front[@]}" flatpak run --command=monado-service)
		[ "${XDG_SESSION_TYPE:-}" = "x11" ] && [ -n "${DISPLAY:-}" ] && MON_CMD+=(--socket=x11)
		MON_CMD+=("${MESA_OPTS[@]}" "${opts[@]}" "$APP_ID")
	elif host_run "$1"; then
		MON_ENV+=("LD_LIBRARY_PATH=$pfx/lib:$pfx/hostlibs${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}")
		MON_CMD=(env "${MON_ENV[@]}" "$svc")
	elif in_box "$1"; then
		MON_CMD=(distrobox enter "$MON_BOX" -- env "${MON_ENV[@]}" "$svc")
	else
		MON_CMD=(env "${MON_ENV[@]}" "$svc")
	fi
	if direct_on && mon_in_flatpak "$pfx"; then
		MON_CMD=(env -u XRT_NO_STDIN "${MON_CMD[@]}")
	else
		[ -n "${PENGUIN_RAYNEO_ENABLE:-}${PENGUIN_RAYNEO_REPLAY:-}" ] \
			&& echo ">> PENGUIN_RAYNEO_ENABLE / PENGUIN_RAYNEO_REPLAY are not passed to this Monado service (they are the glasses' direct route's)."
		MON_CMD=(env -u PENGUIN_RAYNEO_ENABLE -u PENGUIN_RAYNEO_REPLAY "${MON_CMD[@]}")
	fi
}
MON_STARTED=""
MON_PRE=""
box_warm() {
	local st
	st=$(podman container inspect -f '{{.State.Running}}' "$MON_BOX" 2>/dev/null)
	[ "$st" = "true" ] && return 0
	echo ">> Starting the $MON_BOX distrobox (the first time after a reboot this can take a minute)..."
	if command -v timeout >/dev/null 2>&1; then
		timeout 180 distrobox enter "$MON_BOX" -- true < /dev/null > /dev/null 2>&1
	else
		distrobox enter "$MON_BOX" -- true < /dev/null > /dev/null 2>&1
	fi || echo ">> (The distrobox did not answer cleanly; trying the service anyway.)"
}
MON_START_PREFIX=""
monado_start() {
	local p
	MON_PRE=" $(monado_pids | tr '\n' ' ')"
	MON_START_PREFIX="$1"
	in_box "$1" && ! host_run "$1" && box_warm
	mon_in_flatpak "$1" && mkdir -p "$MON_RUN/$MON_FP_SOCK_DIR"
	monado_command "$1"
	setsid nohup bash -c 'sleep infinity | "$@"' monado-feeder "${MON_CMD[@]}" \
		> "$MON_LOG" 2>&1 < /dev/null &
	MON_STARTED=$!
	STARTED+=("$MON_STARTED:monado:1")
	for _ in $(seq 1 60); do
		if monado_up; then
			for p in $(monado_pids); do
				mon_identify "$p" "$1"; [ $? -eq 1 ] && return 2
			done
			[ -n "$(monado_mine)" ] && return 0
			if in_box "$1"; then
				for p in $(monado_pids); do
					case "$MON_PRE " in *" $p "*) continue ;; esac
					mon_identify "$p" "$1"; [ $? -eq 2 ] || continue
					echo ">> The Monado service now serving (pid $p) could not be matched to $1;"
					echo ">> it appeared after this launch started the service, so it is taken as that one."
					return 0
				done
			fi
		fi
		sleep 0.5
	done
	return 1
}
monado_mine() {
	local p st
	[ -n "$MON_STARTED" ] || return 0
	for p in $(monado_pids); do
		case "$MON_PRE " in *" $p "*) continue ;; esac
		if mon_is_prefix "$p" "$MON_START_PREFIX"; then
			echo "$p"
			continue
		fi
		in_box "$MON_START_PREFIX" && continue
		st=$(cat "/proc/$p/stat" 2>/dev/null) || continue
		st=${st##*) }
		# shellcheck disable=SC2086
		set -- $st
		[ "${3:-}" = "$MON_STARTED" ] && echo "$p"
	done
}
monado_stop_started() {
	local p mine left="" src=""
	[ -n "$MON_STARTED" ] || return 0
	mine=$(monado_mine | tr '\n' ' ')
	pkill -P "$MON_STARTED" -x sleep 2>/dev/null
	for _ in $(seq 1 10); do
		kill -0 "$MON_STARTED" 2>/dev/null || break
		sleep 0.5
	done
	kill -TERM -- "-$MON_STARTED" 2>/dev/null
	# shellcheck disable=SC2086
	[ -n "$mine" ] && kill -TERM $mine 2>/dev/null
	sleep 1
	for p in $mine; do kill -0 "$p" 2>/dev/null && kill -KILL "$p" 2>/dev/null; done
	kill -KILL -- "-$MON_STARTED" 2>/dev/null
	if [ -n "$DIRECT_SVC" ]; then
		for _ in $(seq 1 20); do
			left=""
			for p in $mine $MON_STARTED; do proc_live "$p" && left="$left $p"; done
			[ -z "$left" ] && break
			sleep 0.1
		done
		if ! proc_live "$MON_STARTED"; then
			wait "$MON_STARTED" 2>/dev/null; src=$?
			[ "$src" = 127 ] && src=""
		fi
	fi
	MON_STARTED=""
	glasses_direct_release "${left# }" "$src"
	return 0
}
monado_interrupted() {
	trap '' INT HUP TERM
	echo
	if [ -n "$MON_STARTED" ]; then
		monado_stop_started
		echo "!! Interrupted: stopped the Monado service (started by this run)."
	fi
	exit "$1"
}

glasses_ready() {
	local st="" magic ver flags c1 c2
	command -v systemctl >/dev/null 2>&1 && st=$(systemctl --user is-active xr-driver 2>/dev/null)
	if [ ! -f "$POSE_RECORD" ]; then
		echo "!! The glasses' head tracking is not running: no $POSE_RECORD."
		glasses_fix "$st"
		return 1
	fi
	magic=$(head -c 4 "$POSE_RECORD" 2>/dev/null)
	ver=$(od -An -tu2 -j4 -N2 "$POSE_RECORD" 2>/dev/null | tr -d ' ')
	if [ "$magic" != "PPOS" ] || [ "$ver" != "1" ]; then
		echo "!! $POSE_RECORD is not a head-pose record this launcher can read"
		echo "!! (expected PPOS version 1). Update the glasses service and this launcher together."
		return 1
	fi
	flags=$(od -An -tu4 -j12 -N4 "$POSE_RECORD" 2>/dev/null | tr -d ' ')
	flags=${flags:-0}
	if [ $(( flags & 4 )) -ne 0 ]; then
		echo "!! The glasses service is switched off. Turn it on with:"
		echo "!!    xr_driver_cli -e"
		return 1
	fi
	c1=$(od -An -tu8 -j24 -N8 "$POSE_RECORD" 2>/dev/null | tr -d ' ')
	sleep 0.4
	c2=$(od -An -tu8 -j24 -N8 "$POSE_RECORD" 2>/dev/null | tr -d ' ')
	if [ $(( flags & 1 )) -eq 0 ] || ! counter_rose "$c1" "$c2"; then
		if [ $(( flags & 1 )) -eq 0 ]; then
			echo "!! The glasses service sees no glasses: plug them in (USB-C), wait a few seconds."
		else
			echo "!! The glasses' head tracking is stale: $POSE_RECORD stopped updating."
		fi
		glasses_fix "$st"
		return 1
	fi
	if [ $(( flags & 2 )) -eq 0 ]; then
		echo ">> The glasses are calibrating: keep them still (on a flat surface) for a moment..."
		for _ in $(seq 1 40); do
			sleep 0.5
			flags=$(od -An -tu4 -j12 -N4 "$POSE_RECORD" 2>/dev/null | tr -d ' ')
			[ $(( ${flags:-0} & 2 )) -ne 0 ] && break
		done
		if [ $(( ${flags:-0} & 2 )) -eq 0 ]; then
			echo "!! The glasses are still calibrating after 20 s. Leave them still until"
			echo "!! calibration ends, then re-run. Nothing was launched."
			return 1
		fi
		echo ">> Calibrated."
	fi
	return 0
}
glasses_daemon_start() {
	local d="${PSCREEN2_PENGUINLENS_DAEMON:-}" c1 c2 flags
	[ -n "$d" ] || return 0
	d=$(abs_path "$d")
	if [ -f "$POSE_RECORD" ]; then
		c1=$(od -An -tu8 -j24 -N8 "$POSE_RECORD" 2>/dev/null | tr -d ' ')
		sleep 0.4
		c2=$(od -An -tu8 -j24 -N8 "$POSE_RECORD" 2>/dev/null | tr -d ' ')
		counter_rose "$c1" "$c2" && return 0
	fi
	if pgrep -x -u "$(id -u)" xrDriver >/dev/null 2>&1; then
		echo "!! A glasses service (xrDriver) is already running but $POSE_RECORD is not live."
		echo "!! Not starting another; stop it (kill $(pgrep -x -u "$(id -u)" xrDriver | tr '\n' ' ')) and re-run."
		return 1
	fi
	if [ ! -x "$d/xr_driver/bin/xrDriver" ]; then
		echo "!! PSCREEN2_PENGUINLENS_DAEMON=$d has no xr_driver/bin/xrDriver."
		return 1
	fi
	echo ">> Starting the glasses' head-tracking service from $d (log: $d/daemon.log)..."
	setsid nohup env XDG_CONFIG_HOME="$d/config" XDG_STATE_HOME="$d/state" XDG_DATA_HOME="$d/data" \
		LD_LIBRARY_PATH="$d/xr_driver_lib" "$d/xr_driver/bin/xrDriver" > "$d/daemon.log" 2>&1 < /dev/null &
	glasses_wait_live 15 && return 0
	echo ">> (The service is up but reports no glasses yet; checking the record now.)"
	return 0
}
glasses_record_live() {
	local flags c1 c2
	[ -f "$POSE_RECORD" ] || return 1
	c1=$(od -An -tu8 -j24 -N8 "$POSE_RECORD" 2>/dev/null | tr -d ' ')
	sleep 0.4
	c2=$(od -An -tu8 -j24 -N8 "$POSE_RECORD" 2>/dev/null | tr -d ' ')
	counter_rose "$c1" "$c2" || return 1
	flags=$(od -An -tu4 -j12 -N4 "$POSE_RECORD" 2>/dev/null | tr -d ' ')
	[ $(( ${flags:-0} & 1 )) -ne 0 ]
}
counter_rose() {
	[ -n "$1" ] && [ -n "$2" ] && [ "$2" -gt "$1" ] 2>/dev/null
}
glasses_wait_live() {
	local end=$((SECONDS + $1))
	while [ "$SECONDS" -lt "$end" ]; do
		glasses_record_live && return 0
		sleep 0.1
	done
	return 1
}
glasses_record_readers() {
	local rec maps st
	rec=$(readlink -f -- "$POSE_RECORD" 2>/dev/null) || rec="$POSE_RECORD"
	printf -v maps '%s\n' /proc/[0-9]*/maps
	xargs -d '\n' grep -F -H -- "$rec" 2>/dev/null <<< "${maps%$'\n'}" |
		awk -v self="$$" '{
			f = $0; sub(/:.*/, "", f); pid = f; sub(/^\/proc\//, "", pid); sub(/\/maps$/, "", pid)
			if (pid != self && $2 ~ /^r-/ && !seen[pid]++) print pid
		}'
	st="${PIPESTATUS[0]} ${PIPESTATUS[1]}"
	case "$st" in "0 0"|"123 0") return 0 ;; esac
	echo "!! The glasses' process scan could not run (xargs and awk status: $st)." >&2
	return 1
}
glasses_fresh_tracker() {
	local d="${PSCREEN2_PENGUINLENS_DAEMON:-}" flags readers pids st=""
	[ "${PSCREEN2_PENGUINLENS_KEEP_TRACKER:-}" = 1 ] && return 0
	glasses_record_live || return 0
	flags=$(od -An -tu4 -j12 -N4 "$POSE_RECORD" 2>/dev/null | tr -d ' ')
	[ $(( ${flags:-0} & 2 )) -ne 0 ] || return 0
	if ! readers=$(glasses_record_readers); then
		echo ">> Could not check whether anyone is using the glasses' head tracking: keeping it as it is."
		return 0
	fi
	readers=${readers//$'\n'/ }
	if [ -n "$readers" ]; then
		echo ">> The glasses' head tracking is in use (pid ${readers% }): keeping it as it is."
		return 0
	fi
	command -v systemctl >/dev/null 2>&1 && st=$(systemctl --user is-active xr-driver 2>/dev/null)
	if [ "$st" = active ]; then
		echo ">> Restarting the glasses' head tracking for a fresh start..."
		if ! systemctl --user restart xr-driver >/dev/null 2>&1; then
			echo "!! It could not be restarted (systemctl); going on with the running one."
			return 0
		fi
		glasses_wait_live 20 || echo ">> (It is back up but reports no glasses yet; checking the record now.)"
		return 0
	fi
	pids=$(pgrep -x -u "$(id -u)" xrDriver | tr '\n' ' ')
	if [ -n "$d" ] && [ -n "$pids" ]; then
		echo ">> Restarting the glasses' head tracking for a fresh start (pid ${pids% })..."
		kill -TERM $pids 2>/dev/null
		for _ in $(seq 1 25); do
			pgrep -x -u "$(id -u)" xrDriver >/dev/null 2>&1 || return 0
			sleep 0.2
		done
		kill -KILL $pids 2>/dev/null
		sleep 0.5
		return 0
	fi
	[ -n "$pids" ] && echo ">> The glasses' head tracking (pid ${pids% }) was not started by this launcher or its service: keeping it as it is."
	return 0
}
glasses_fix() {
	local d="${PSCREEN2_PENGUINLENS_DAEMON:-}"
	if [ -n "$d" ]; then
		d=$(abs_path "$d")
		echo "!! The head tracker is the test layout's ($d), not the xr-driver service."
		echo "!! Its log: $d/state/xr_driver/driver.log (its output: $d/daemon.log)."
		echo "!! Check the glasses are plugged in (USB-C): unplug them for about 5 seconds,"
		echo "!! plug them back in, then re-run. Nothing was launched: without head tracking"
		echo "!! the game would show in the glasses with a frozen view."
		[ -n "$LAUNCH_LOG" ] && echo "!! This launch's messages: $LAUNCH_LOG"
		return 0
	fi
	if [ -n "$1" ] && [ "$1" != "active" ]; then
		echo "!! The glasses service (xr-driver) is not running (systemctl: $1). Start it with:"
		echo "!!    systemctl --user enable --now xr-driver"
	fi
	echo "!! The service starts switched off after install; turn it on with:"
	echo "!!    xr_driver_cli -e"
	echo "!! Then re-run. Nothing was launched: without head tracking the game would"
	echo "!! show in the glasses with a frozen view."
}
glasses_installed() {
	local d="${PSCREEN2_PENGUINLENS_DAEMON:-}"
	[ -f "$POSE_RECORD" ] && return 0
	[ -n "$d" ] && [ -x "$(abs_path "$d")/xr_driver/bin/xrDriver" ] && return 0
	command -v systemctl >/dev/null 2>&1 || return 1
	[ "$(systemctl --user show -p LoadState --value xr-driver 2>/dev/null)" = "loaded" ]
}

MON_PREFIX=""
MON_JSON=""
monado_prepare() {
	local rt="$1" prefix json rc
	MON_RT="$rt"
	echo "===================== $(runtime_label "$rt") ====================="
	case "$MESA_MODE" in
		auto|bundled|runtime) ;;
		*) echo "!! PSCREEN2_MESA wants auto, bundled or runtime (got: $MESA_MODE). Nothing was launched."; exit 2 ;;
	esac
	if direct_on; then
		direct_refuse || exit 1
		prefix=$(flatpak_files)
		MESA_HS="the glasses"; MESA_HS_GPU="the glasses' GPU"
	elif ! prefix=$(runtime_prefix "$rt"); then
		echo "!! $(runtime_label "$rt") is not installed: no bin/monado-service in"
		if [ "$rt" = "penguinlens" ]; then
			echo "!!    ${PSCREEN2_PENGUINLENS_PREFIX:-${PSCREEN2_GLASSES_PREFIX:-~/opt/monado-penguinlens, ~/opt/monado-glasses or the same under ~/distrobox/monado}}"
			echo "!! Set PSCREEN2_PENGUINLENS_PREFIX (the older PSCREEN2_GLASSES_PREFIX still works) to the Monado build for PenguinLens."
		else
			if [ "${EMU:-}" = "flatpak" ] && [ -z "${PSCREEN2_MONADO_PREFIX:-}" ]; then
				echo "!!    the PenguinScreen2 flatpak (one from before 2026-10-15 has no Monado of its own: update it), nor in"
			fi
			echo "!!    ${PSCREEN2_MONADO_PREFIX:-~/opt/monado-psvr2 or ~/distrobox/monado/opt/monado-psvr2}"
			echo "!! Set PSCREEN2_MONADO_PREFIX to the Monado build with the PS VR2 driver."
		fi
		exit 1
	fi
	MSOCK=$(mon_sock_for "$prefix")
	if mon_in_flatpak "$prefix"; then
		json="$MON_FP_JSON"
		echo ">> Monado: the flatpak's own (commit $(cut -c1-10 "$prefix/share/penguinscreen2/monado.commit" 2>/dev/null || echo unknown)); its service is a second instance of the app, socket $MSOCK."
		mesa_report "$prefix" || exit 1
		if [ "$rt" = "monado-psvr2" ] && ! psvr2_detected; then
			echo ">> No PS VR2 seen on USB yet: plug its PC adapter in before the game starts."
		fi
	else
		json="$prefix/share/openxr/1/openxr_monado.json"
		echo ">> Monado: $prefix"
	fi
	if [ "$rt" = "penguinlens" ] && ! direct_on; then
		glasses_fresh_tracker
		glasses_daemon_start
		glasses_ready || exit 1
		echo ">> Glasses head tracking is live."
	fi
	if [ "${SEATS:-1}" -le 1 ]; then
		case "$GPU_MODE" in
			auto|off) ;;
			*) echo ">> PSCREEN2_GPU=$GPU_MODE is for WiVRn only; not used for $(runtime_label "$rt")." ;;
		esac
	fi
	[ -n "$(monado_pids)" ] && { mon_refuse_other "$prefix" "$(runtime_label "$rt")" || exit 1; }
	if monado_up; then
		echo ">> Monado service already running (pid $(monado_pids | tr '\n' ' ' | sed 's/ $//'); log: $MON_LOG)."
	else
		monado_guard || exit 1
		if monado_up; then
			mon_refuse_other "$prefix" "$(runtime_label "$rt")" || exit 1
			echo ">> Monado service came up (pid $(monado_pids | tr '\n' ' ' | sed 's/ $//'))."
		else
			echo ">> Starting the Monado service (log: $MON_LOG)..."
			if direct_on; then
				GLASSES_REC_T0=$(rec_host_time "$GLASSES_REC")
				DIRECT_SVC=1
			fi
			monado_start "$prefix"; rc=$?
			if [ "$rc" -eq 2 ]; then
				mon_refuse_other "$prefix" "$(runtime_label "$rt")"
				monado_stop_started
				echo "!! Stopped the Monado service this run started."
				exit 1
			elif [ "$rc" -ne 0 ]; then
				echo "!! The Monado service did not come up: last lines of $MON_LOG:"
				tail -n 8 "$MON_LOG" 2>/dev/null | sed 's/^/!!   /'
				monado_stop_started
				echo "!! Stopped the Monado service this run started. Nothing was launched."
				exit 1
			fi
			echo ">> Monado service running (pid $(monado_mine | tr '\n' ' ' | sed 's/ $//'))."
		fi
	fi
	if [ -n "$DIRECT_SVC" ] && ! glasses_direct_ready; then
		monado_stop_started
		echo "!! Stopped the Monado service this run started. Nothing was launched."
		exit 1
	fi
	if [ -n "${XR_RUNTIME_JSON:-}" ] && [ "$XR_RUNTIME_JSON" != "$json" ]; then
		echo ">> Replacing XR_RUNTIME_JSON=$XR_RUNTIME_JSON for this launch."
	fi
	MON_PREFIX="$prefix"
	MON_JSON="$json"
	if [ -n "$MON_STARTED" ]; then
		echo "--- last lines of $MON_LOG ---"
		tail -n 3 "$MON_LOG" 2>/dev/null | sed 's/^/    /'
	fi
	if mon_stop_at_end; then
		echo ">> The Monado service this launch started is stopped when the game closes."
	else
		echo ">> The Monado service keeps running after the game closes; the next launch reuses it."
	fi
	if [ "${SEATS:-1}" -gt 1 ]; then
		echo ">> Player 1 wears the $(runtime_label "$rt"): put it on before the game starts."
	else
		echo ">> Put the headset on before the game starts: VR begins at game boot."
	fi
	return 0
}
EMU=""
EMU_CMD=()
find_emu() {
	if [ -n "${PSCREEN2_EXE:-}" ]; then
		if [ ! -x "$PSCREEN2_EXE" ] || [ ! -f "$PSCREEN2_EXE" ]; then
			echo "!! PSCREEN2_EXE=$PSCREEN2_EXE is not an executable file. Nothing was launched."
			return 1
		fi
		EMU=exe; EMU_CMD=("$PSCREEN2_EXE")
	elif flatpak info "$APP_ID" >/dev/null 2>&1; then
		EMU=flatpak; EMU_CMD=(flatpak run "$APP_ID")
	elif [ -n "${OLD_APP_ID:-}" ] && flatpak info "$OLD_APP_ID" >/dev/null 2>&1; then
		echo ">> Using the older PenguinScreen2 install ($OLD_APP_ID): $APP_ID is not installed."
		APP_ID="$OLD_APP_ID"
		EMU=flatpak; EMU_CMD=(flatpak run "$APP_ID")
	elif command -v pscreen2-qt >/dev/null 2>&1; then
		EMU=native; EMU_CMD=(pscreen2-qt)
	else
		echo "!! Emulator not found (PSCREEN2_EXE, flatpak $APP_ID or pscreen2-qt on PATH)."
		return 1
	fi
	return 0
}
wivrn_server_version() {
	local v
	v=$(flatpak info io.github.wivrn.wivrn 2>/dev/null | sed -n 's/^[[:space:]]*Version:[[:space:]]*//p' | head -1)
	printf '%s\n' "${v:-unknown}"
}
wivrn_update_hint() {
	echo ">> WiVRn server $1 installed. The headset's WiVRn app must be the same version."
	echo ">>   If the headset says the versions are incompatible, update the PC side too:"
	echo ">>     flatpak update --user io.github.wivrn.wivrn"
	echo ">>   then headset off, pkill -f wivrn-server, and launch again (a running server keeps the old code)."
}
wivrn_manifest() {
	local d j
	for d in "$HOME/.local/share/flatpak" /var/lib/flatpak; do
		j="$d/app/io.github.wivrn.wivrn/current/active/files/share/openxr/1/openxr_wivrn.json"
		if [ -f "$j" ]; then printf '%s\n' "$j"; return 0; fi
	done
	j=$(find "$HOME/.local/share/flatpak/app/io.github.wivrn.wivrn" \
		/var/lib/flatpak/app/io.github.wivrn.wivrn \
		-name openxr_wivrn.json 2>/dev/null | head -1)
	[ -n "$j" ] && printf '%s\n' "$j"
}

AUDIO_MODE="${AUDIO_MODE:-}"
AUDIO_DIR="${XDG_RUNTIME_DIR:-/run/user/$(id -u)}/penguinscreen2-audio"
AUDIO_LOG="$HOME/penguinscreen2-audio.log"
AUDIO_VS_PREFIX="penguinscreen2.vr-audio"
AUDIO_TOOLS="pw-loopback pw-cli pw-metadata"
audio_say() {
	echo ">> Headset audio: $*"
	printf '%s %s\n' "$(date '+%F %T')" "$*" >> "$AUDIO_LOG" 2>/dev/null
}
audio_ini_mode() {
	awk '
		{ sub(/\r$/, "") }
		/^[[:space:]]*\[/ { vr = ($0 ~ /^[[:space:]]*\[VR\][[:space:]]*$/); next }
		vr && /^[[:space:]]*HeadsetAudio[[:space:]]*=/ {
			v = $0; sub(/^[^=]*=[[:space:]]*/, "", v); sub(/[[:space:]]+$/, "", v)
			print tolower(v); exit
		}' "$1" 2>/dev/null
}
audio_resolve_mode() {
	local v
	if [ -n "$AUDIO_FLAG" ]; then AUDIO_MODE="$AUDIO_FLAG"; return 0; fi
	v=$(audio_ini_mode "$1")
	case "$v" in
		both|pc|headset) AUDIO_MODE="$v" ;;
		"") AUDIO_MODE=both ;;
		*) AUDIO_MODE=both; echo ">> Headset audio: [VR] HeadsetAudio = $v is not both, pc or headset; using both." ;;
	esac
}
audio_settings_ini() {
	local d
	if [ "$EMU" = "flatpak" ]; then
		echo "$HOME/.var/app/$APP_ID/config/PenguinScreen2/inis/PenguinScreen2.ini"
		return
	fi
	d=$(dirname -- "$(readlink -f -- "$(command -v "${EMU_CMD[0]}")")" 2>/dev/null)
	if [ -n "$d" ] && { [ -e "$d/portable.ini" ] || [ -e "$d/portable.txt" ]; }; then
		echo "$d/inis/PenguinScreen2.ini"
	else
		echo "${XDG_CONFIG_HOME:-$HOME/.config}/PenguinScreen2/inis/PenguinScreen2.ini"
	fi
}
audio_graph() {
	local o; o=$(pw-cli ls 2>/dev/null) && [ -n "$o" ] || return 1; printf '%s\n' "$o" | awk '
		function flush() {
			if (t == "Node" && nm != "") print "N", (ser == "" ? "-" : ser), (cl == "" ? "-" : cl), (mc == "" ? "-" : mc), nm
			else if (t == "Client") print "C", id, (pid == "" ? "-" : pid)
			t = ""
		}
		/^[[:space:]]*id [0-9]+, type / {
			flush()
			id = $2; sub(/,$/, "", id)
			t = $4; sub(/^PipeWire:Interface:/, "", t); sub(/\/.*/, "", t)
			ser = cl = nm = mc = pid = ""
			next
		}
		{
			l = $0; sub(/^[[:space:]]+/, "", l)
			k = l; sub(/ = .*/, "", k)
			v = l; sub(/^[^=]*= /, "", v); gsub(/^"|"$/, "", v)
			if (k == "object.serial") ser = v
			else if (k == "client.id") cl = v
			else if (k == "node.name") nm = v
			else if (k == "media.class") mc = v
			else if (k == "pipewire.sec.pid") pid = v
		}
		END { flush(); if (NR) exit 0; exit 1 }'
}
audio_default_sink() {
	pw-metadata 0 default.audio.sink 2>/dev/null \
		| sed -n "s/.*key:'default\.audio\.sink' value:'{\"name\":\"\([^\"]*\)\"}'.*/\1/p" | head -1
}
audio_headset_name() {
	if [ "$1" = 1 ] && [ -n "$AUDIO_SINK" ]; then echo "$AUDIO_SINK"
	elif [ "$1" = 1 ] && [ "${RUNTIME:-wivrn}" != "wivrn" ]; then :
	else echo "wivrn.sink"; fi
}
audio_headsets() {
	local g="$1" p name ser cl mc nm pid; shift
	for p in "$@"; do
		name=$(audio_headset_name "$p")
		[ -n "$name" ] || continue
		while read -r _ ser cl mc nm; do
			[ "$nm" = "$name" ] && [ "$mc" = "Audio/Sink" ] || continue
			if [ "$name" = "wivrn.sink" ]; then
				pid=$(awk -v c="$cl" '$1 == "C" && $2 == c { print $3; exit }' <<<"$g")
				case "$pid" in ''|-|*[!0-9]*) pid=0 ;; esac
				[ "$(seat_of_pid "$pid")" = "$p" ] || continue
			fi
			echo "$ser $p"
		done < <(grep '^N ' <<<"$g")
	done
}
audio_pc_sink() {
	local g="$1" def="$2" cfg ser cl mc nm p skip first=""; shift 2
	cfg=$(pw-metadata 0 default.configured.audio.sink 2>/dev/null \
		| sed -n "s/.*key:'default\.configured\.audio\.sink' value:'{\"name\":\"\([^\"]*\)\"}'.*/\1/p" | head -1)
	while read -r _ ser cl mc nm; do
		[ "$mc" = "Audio/Sink" ] && [ "$nm" != "$def" ] || continue
		case "$nm" in "$AUDIO_VS_PREFIX"*) continue ;; esac
		skip=0
		for p in "$@"; do [ "$nm" = "$(audio_headset_name "$p")" ] && skip=1; done
		[ "$skip" = 0 ] || continue
		if [ -n "$cfg" ] && [ "$nm" = "$cfg" ]; then echo "$ser $nm"; return 0; fi
		[ -n "$first" ] || first="$ser $nm"
	done < <(grep '^N ' <<<"$g")
	[ -n "$first" ] && echo "$first"
	return 0
}
audio_vs_start() {
	local vs="$1" g
	AUDIO_VS_PID=""
	setsid pw-loopback -n "$vs" \
		--capture-props="{ media.class = \"Audio/Sink\" node.name = \"$vs\" node.description = \"PenguinScreen2 game audio$2\" audio.position = [ FL FR ] priority.session = 0 priority.driver = 0 node.virtual = true }" \
		--playback-props="{ node.name = \"$vs.idle\" node.autoconnect = false audio.position = [ FL FR ] }" \
		>> "$AUDIO_LOG" 2>&1 < /dev/null &
	AUDIO_VS_PID=$!
	mkdir -p "$AUDIO_DIR" 2>/dev/null && echo "$AUDIO_VS_PID" > "$AUDIO_DIR/$vs.pids"
	for _ in $(seq 1 30); do
		kill -0 "$AUDIO_VS_PID" 2>/dev/null || break
		g=$(audio_graph) && grep -q "^N [^ ]* [^ ]* Audio/Sink $vs\$" <<<"$g" && return 0
		sleep 0.1
	done
	audio_stop "$AUDIO_VS_PID"
	rm -f -- "$AUDIO_DIR/$vs.pids"
	AUDIO_VS_PID=""
	return 1
}
audio_copy_start() {
	local vs="$1" tag="$2" tgt=""
	[ -n "${3:-}" ] && tgt="target.object = \"$3\" node.dont-reconnect = true node.dont-fallback = true"
	pw-loopback -n "$vs.$tag" \
		--capture-props="{ node.name = \"$vs.$tag.in\" stream.capture.sink = true target.object = \"$vs\" node.dont-reconnect = true audio.position = [ FL FR ] }" \
		--playback-props="{ node.name = \"$vs.$tag\" node.description = \"PenguinScreen2 game audio ($tag)\" audio.position = [ FL FR ] $tgt }" \
		>> "$AUDIO_LOG" 2>&1 < /dev/null &
	echo $!
}
audio_stop() {
	local p alive
	[ $# -gt 0 ] || return 0
	kill -TERM "$@" 2>/dev/null
	for _ in $(seq 1 20); do
		alive=0
		for p in "$@"; do kill -0 "$p" 2>/dev/null && alive=1; done
		[ "$alive" = 0 ] && return 0
		sleep 0.1
	done
	kill -KILL "$@" 2>/dev/null
}
audio_sweep() {
	local f p
	for f in "$AUDIO_DIR"/*.pids; do
		[ -f "$f" ] || continue
		for p in $(cat "$f"); do
			[ "$(cat "/proc/$p/comm" 2>/dev/null)" = "pw-loopback" ] && audio_stop "$p"
		done
		rm -f -- "$f"
	done
	rm -f -- "$AUDIO_DIR"/*.game 2>/dev/null
}
audio_follow() {
	local vs="$1" vspid="$2" lpid="$3" pidf="$4"; shift 4
	local players="$*" g hs def want_pc pc="" pc_tgt="" tgt pcs hsdef s p have running=() pc_note=""
	local ever_hs=0 said_wait=0 said_pc=0
	declare -A copy=() dead=()
	audio_follow_end() {
		local k pids=()
		for k in "${!copy[@]}"; do pids+=("${copy[$k]}"); done
		[ -n "$pc" ] && pids+=("$pc")
		audio_stop "${pids[@]}" "$vspid"
		rm -f -- "$AUDIO_DIR/$vs.pids"
		audio_say "$vs stopped (the game closed)."
	}
	trap 'audio_follow_end; exit 0' INT HUP TERM
	while :; do
		if [ -s "$pidf" ]; then
			kill -0 "$(cat "$pidf")" 2>/dev/null || break
		else
			kill -0 "$lpid" 2>/dev/null || break
		fi
		if ! kill -0 "$vspid" 2>/dev/null; then
			audio_say "$vs went away; the game plays on the PC's default output."
			break
		fi
		if g=$(audio_graph); then
			hs=$(audio_headsets "$g" $players)
			def=$(audio_default_sink)
			for s in "${!copy[@]}"; do
				if ! grep -q "^$s " <<<"$hs"; then
					audio_stop "${copy[$s]}"; unset "copy[$s]" "dead[$s]"
					audio_say "$vs: headset output $s is gone (headset disconnected)."
				fi
			done
			if [ "$AUDIO_MODE" != "pc" ] && [ "${AUDIO_NO_HS:-0}" != 1 ]; then
				while read -r s p; do
					[ -n "$s" ] || continue
					if [ -n "${copy[$s]:-}" ] && ! kill -0 "${copy[$s]}" 2>/dev/null; then
						dead[$s]=$(( ${dead[$s]:-0} + 1 ))
						[ "${dead[$s]}" -gt "${AUDIO_REDO:-3}" ] || continue
					fi
					if [ -z "${copy[$s]:-}" ] || ! kill -0 "${copy[$s]}" 2>/dev/null; then
						copy[$s]=$(audio_copy_start "$vs" "headset$p" "$s"); unset "dead[$s]"; ever_hs=1
						audio_say "$vs: copying to player $p's headset (output $s)."
					fi
				done <<<"$hs"
			fi
			have=0; [ -n "$hs" ] && have=1
			want_pc=0; tgt=""
			case "$AUDIO_MODE" in both) want_pc=1 ;; headset) [ "$have" = 0 ] && want_pc=1 ;; esac
			[ "${AUDIO_SEAT_ONLY:-0}" = 1 ] && want_pc=0
			if [ "$want_pc" = 1 ]; then
				case "$def" in
					"") want_pc=0; [ "$pc_note" = none ] || { pc_note=none; audio_say "$vs: no default output to copy to (the PC copy waits for one)."; } ;;
					"$AUDIO_VS_PREFIX"*) want_pc=0; [ "$pc_note" = ours ] || { pc_note=ours; audio_say "$vs: the default output is a game output ($def); no PC copy."; } ;;
					*)
						hsdef=0
						for p in $players; do [ "$def" = "$(audio_headset_name "$p")" ] && hsdef=1; done
						if [ "$hsdef" = 0 ]; then
							pc_note=""
						else
							pcs=$(audio_pc_sink "$g" "$def" $players)
							if [ -z "$pcs" ]; then
								want_pc=0
								[ "$pc_note" = hsonly ] || { pc_note=hsonly; audio_say "$vs: the desktop's default output is the headset ($def) and the PC has no other output; no PC copy."; }
							else
								tgt=${pcs%% *}
								[ "$pc_note" = "hs ${pcs#* }" ] || { pc_note="hs ${pcs#* }"; audio_say "$vs: the desktop's default output is the headset ($def); the PC copy plays on ${pcs#* } (output $tgt)."; }
							fi
						fi ;;
				esac
			fi
			if [ -n "$pc" ] && [ "$pc_tgt" != "$tgt" ]; then audio_stop "$pc"; pc=""; pc_tgt=""; fi
			if [ "$want_pc" = 1 ] && { [ -z "$pc" ] || ! kill -0 "$pc" 2>/dev/null; }; then
				pc=$(audio_copy_start "$vs" pc "$tgt"); pc_tgt="$tgt"
				if [ "$AUDIO_MODE" = headset ] && [ "$said_pc" = 0 ] && [ "$ever_hs" = 0 ]; then
					said_pc=1; audio_say "$vs: no headset output; the game plays on the PC until one appears."
				fi
			elif [ "$want_pc" = 0 ] && [ -n "$pc" ]; then
				audio_stop "$pc"; pc=""; pc_tgt=""
			fi
			if [ "$AUDIO_MODE" = both ] && [ "$said_wait" = 0 ] && [ "$ever_hs" = 0 ] && [ "${#copy[@]}" = 0 ] && [ -n "$pc" ]; then
				said_wait=1; audio_say "$vs: no headset output yet; the PC plays the game, the headset joins when it connects."
			fi
			running=("$vspid"); [ -n "$pc" ] && running+=("$pc")
			for s in "${!copy[@]}"; do running+=("${copy[$s]}"); done
			printf '%s\n' "${running[@]}" > "$AUDIO_DIR/$vs.pids" 2>/dev/null
		fi
		sleep "${AUDIO_POLL:-1}"
	done
	audio_follow_end
}
AUDIO_ENV=()
audio_game_start() {
	local tag="$1" lpid="$2" pidf="$3" vs; shift 3
	AUDIO_ENV=()
	[ "$AUDIO_MODE" = "pc" ] && return 0
	vs="$AUDIO_VS_PREFIX.$tag"
	if ! audio_vs_start "$vs" " ($tag)"; then
		audio_say "the game's audio output could not be made (PipeWire); the game plays on the PC only."
		return 1
	fi
	audio_watch_spawn "$vs" "$AUDIO_VS_PID" "$lpid" "$pidf" "$@"
	AUDIO_ENV=("PULSE_SINK=$vs")
	return 0
}
audio_watch_spawn() {
	setsid bash -c "$(declare -f audio_say audio_graph audio_default_sink audio_headset_name audio_headsets \
			audio_pc_sink audio_copy_start audio_stop audio_follow seat_of_pid pid_rt same_rt); $(declare -p AUDIO_MODE \
			AUDIO_SINK AUDIO_DIR AUDIO_LOG AUDIO_VS_PREFIX SEAT_BASE RUN_BASE RUNTIME AUDIO_NO_HS AUDIO_SEAT_ONLY 2>/dev/null); audio_follow \"\$@\"" \
		audio-follow "$@" < /dev/null > /dev/null 2>&1 &
}
audio_opts() {
	local a
	AUDIO_OPTS=(); AUDIO_PRE=()
	for a in "${AUDIO_ENV[@]}"; do AUDIO_OPTS+=("--env=$a"); done
	[ ${#AUDIO_ENV[@]} -gt 0 ] && AUDIO_PRE=(env "${AUDIO_ENV[@]}")
	return 0
}
audio_check() {
	local t
	[ "$AUDIO_MODE" = "pc" ] && return 1
	for t in $AUDIO_TOOLS; do
		if ! command -v "$t" >/dev/null 2>&1; then
			echo ">> Headset audio: $t is not installed (PipeWire); the game plays on the PC only."
			return 1
		fi
	done
	if ! audio_graph > /dev/null; then
		echo ">> Headset audio: PipeWire is not running; the game plays on the PC only."
		return 1
	fi
	return 0
}
AUDIO_SEAT_PREFIX="$AUDIO_VS_PREFIX.seat"
SEAT_AUDIO_ON=0
SEAT_VS_PIDS=()
seat_audio_say() {
	echo ">> Per-player sound: $*"
	[ "${AUDIO_ON:-0}" = 1 ] && printf '%s %s\n' "$(date '+%F %T')" "per-player sound: $*" >> "$AUDIO_LOG" 2>/dev/null
	return 0
}
seat_audio_arm() {
	local n="$1" i vs
	SEAT_AUDIO_ON=0; SEAT_VS_PIDS=()
	if [ "${AUDIO_ON:-0}" != 1 ]; then
		seat_audio_say "off for this session: the game's sound is not routed here (--audio pc, or PipeWire cannot do it); everyone hears the whole game."
		return 1
	fi
	local outs=() missing
	for i in $(seq 1 "$n"); do outs+=("$(audio_headset_name "$i")"); done
	if ! missing=$(sk_seat_audio_ready "$n" "${outs[@]}"); then
		seat_audio_say "off for this session: player $missing's headset has no known audio output (--audio-sink NAME names player 1's); everyone hears the whole game."
		return 1
	fi
	for i in $(seq 1 "$n"); do
		vs="$AUDIO_SEAT_PREFIX$i"
		if ! audio_vs_start "$vs" " (player $i)"; then
			seat_audio_disarm
			seat_audio_say "off for this session: player $i's output could not be made (PipeWire); everyone hears the whole game."
			return 1
		fi
		SEAT_VS_PIDS+=("$AUDIO_VS_PID")
	done
	SEAT_AUDIO_ON=1
	return 0
}
seat_audio_names() { sk_seat_audio_sinks "$AUDIO_SEAT_PREFIX" "$1"; }
seat_audio_write_ini() {
	local ini="$1" v="$2" tmp
	tmp=$(mktemp "${ini%/*}/.seataudio.XXXXXX") || return 1
	if awk -v v="$v" '
		{ sub(/\r$/, "") }
		/^[[:space:]]*\[/ {
			if (vr && !done) { print "SeatAudioSinks = " v; done = 1 }
			vr = ($0 ~ /^[[:space:]]*\[VR\][[:space:]]*$/)
			print; next
		}
		vr && /^[[:space:]]*SeatAudioSinks[[:space:]]*=/ { next }
		{ print }
		END {
			if (vr && !done) { print "SeatAudioSinks = " v; done = 1 }
			if (!done) { print ""; print "[VR]"; print "SeatAudioSinks = " v }
		}' "$ini" > "$tmp" && mv -f -- "$tmp" "$ini"; then
		return 0
	fi
	rm -f -- "$tmp"
	return 1
}
seat_audio_disarm() {
	local i
	[ ${#SEAT_VS_PIDS[@]} -gt 0 ] && audio_stop "${SEAT_VS_PIDS[@]}"
	for i in 1 2 3 4; do rm -f -- "$AUDIO_DIR/$AUDIO_SEAT_PREFIX$i.pids"; done
	SEAT_VS_PIDS=(); SEAT_AUDIO_ON=0
}
seat_audio_watch() {
	local i
	for i in $(seq 1 "$1"); do
		AUDIO_SEAT_ONLY=1 audio_watch_spawn "$AUDIO_SEAT_PREFIX$i" "${SEAT_VS_PIDS[$((i - 1))]}" "$2" "" "$i"
	done
}

find_emu || exit 1
[ "$EMU" = "exe" ] && echo ">> Emulator: $PSCREEN2_EXE (PSCREEN2_EXE)"
audio_resolve_mode "$(audio_settings_ini)"

if [ -z "$SEATS" ] && [ -t 0 ]; then
	echo "======================== PLAYERS ========================"
	for _ in 1 2 3; do
		ask ">> How many players? [1-4, Enter = 1]: "
		case "${ASK:-1}" in
			[1-4]) SEATS="${ASK:-1}"; break ;;
			*) echo ">> Please type a number from 1 to 4." ;;
		esac
	done
fi
[ -z "$SEATS" ] && SEATS=1

if [ -z "$RUNTIME" ] && [ -t 0 ]; then
	RT_CHOICES=()
	wivrn_manifest >/dev/null && RT_CHOICES+=(wivrn)
	runtime_prefix monado-psvr2 >/dev/null && psvr2_detected && RT_CHOICES+=(monado-psvr2)
	if [ "$PENGUINLENS_ROUTE" = direct ]; then
		direct_installed && glasses_detected && RT_CHOICES+=(penguinlens)
	else
		runtime_prefix penguinlens >/dev/null && glasses_installed && RT_CHOICES+=(penguinlens)
	fi
	if [ "${#RT_CHOICES[@]}" -eq 1 ] && [ "${RT_CHOICES[0]}" != "wivrn" ]; then
		RUNTIME="${RT_CHOICES[0]}"
		echo ">> The only headset installed is the $(runtime_label "$RUNTIME"): player 1 wears it."
	elif [ "${#RT_CHOICES[@]}" -gt 1 ]; then
		echo "======================== HEADSET ========================"
		if [ "$SEATS" -eq 2 ]; then
			echo ">> Player 1's headset (player 2 wears a Quest or another WiVRn headset):"
		elif [ "$SEATS" -gt 2 ]; then
			echo ">> Player 1's headset (players 2-$SEATS wear Quest or other WiVRn headsets):"
		fi
		i=1
		for rt in "${RT_CHOICES[@]}"; do
			case "$rt" in
				wivrn) echo ">> $i = Quest or another WiVRn headset (Wi-Fi or USB cable)" ;;
				*) echo ">> $i = $(runtime_label "$rt")" ;;
			esac
			i=$((i + 1))
		done
		for _ in 1 2 3; do
			if [ "$SEATS" -gt 1 ]; then
				ask ">> Player 1's headset? [1-${#RT_CHOICES[@]}, Enter = 1]: "
			else
				ask ">> Which headset? [1-${#RT_CHOICES[@]}, Enter = 1]: "
			fi
			case "${ASK:-1}" in
				[1-9])
					if [ "${ASK:-1}" -le "${#RT_CHOICES[@]}" ]; then
						RUNTIME="${RT_CHOICES[$(( ${ASK:-1} - 1 ))]}"
						break
					fi ;;
			esac
			echo ">> Please type a number from 1 to ${#RT_CHOICES[@]}."
		done
		if [ -z "$RUNTIME" ] && [ "${RT_CHOICES[0]}" = "wivrn" ]; then
			echo ">> Using 1: Quest or another WiVRn headset."
		elif [ -z "$RUNTIME" ]; then
			echo "!! No headset was chosen. Nothing was started."
			exit 2
		fi
	fi
fi
[ -z "$RUNTIME" ] && RUNTIME=wivrn
# SPDX-License-Identifier: MIT
SK_ORCH_VERSION=1

SK_NVENC_PER_HEADSET=3
SK_NVENC_CAP=12
SK_NVENC_SOURCE="from an encoder test in October 2026 with the GPU otherwise idle; a busy GPU may fit fewer"
sk_codec_realtime_seats() { case "$1" in h264|av1) echo 4 ;; hevc|h265) echo 3 ;; *) echo "" ;; esac; }

sk_cast_seats() {
	local n="$1" k out=""
	for k in $(seq 2 "$n"); do out="$out${out:+,}$k"; done
	printf '%s\n' "$out"
}
sk_join_repeat() {
	local w="$1" c="$2" k out=""
	for k in $(seq 1 "$c"); do out="$out${out:+:}$w"; done
	printf '%s\n' "$out"
}
sk_layout_fits() {
	local n="$1" r
	shift
	[ "$n" -le 2 ] && return 0
	for r in "$@"; do [ "$r" = "$n" ] && return 0; done
	return 1
}
sk_layout_refusal() {
	echo "!! this game's VR profile declares no $1-player split layout ($2): one game for $1 players needs a"
	echo "!!   split.layouts row with players: $1 (the screen rectangles of that player count). Nothing was started."
}
sk_session_root() { printf '%s/session\n' "$1"; }
sk_nvenc_other() {
	local o=$(( ${1:-0} - ${2:-0} * SK_NVENC_PER_HEADSET ))
	[ "$o" -lt 0 ] && o=0
	printf '%s\n' "$o"
}
sk_encoder_budget() {
	local h="$1" other="${2:-0}" need fit
	need=$(( h * SK_NVENC_PER_HEADSET ))
	[ $(( need + other )) -le "$SK_NVENC_CAP" ] && return 0
	fit=$(( (SK_NVENC_CAP - other) / SK_NVENC_PER_HEADSET ))
	[ "$fit" -lt 0 ] && fit=0
	echo "!! Encoder budget: $h WiVRn headsets need $need video-encoder (NVENC) sessions, $SK_NVENC_PER_HEADSET each; other programs hold $other, and the GPU allows $SK_NVENC_CAP."
	echo "!!   ($SK_NVENC_SOURCE.) $fit headset(s) fit now: close the program using the GPU's video encoder (recording,"
	echo "!!   streaming), or play with fewer players. Nothing was started."
	return 1
}
sk_seat_audio_sinks() {
	local p="$1" n="$2" k out=""
	for k in $(seq 1 "$n"); do out="$out${out:+:}$p$k"; done
	printf '%s\n' "$out"
}
sk_seat_audio_ready() {
	local n="$1" k
	shift
	for k in $(seq 1 "$n"); do
		[ -n "${1:-}" ] || { printf '%s\n' "$k"; return 1; }
		shift
	done
	return 0
}
emu_layout_rows() {
	sed -e 's/#.*$//' -- "$1" | grep -Eo '(^|[{,[:space:]])players:[[:space:]]*[2-4]([[:space:]]*[,}]|[[:space:]]*$)' | grep -Eo '[2-4]'
}
if [ "$RUNTIME" = "wivrn" ]; then
	WIVRN_SEATS=$SEATS; FIRST_WIVRN=1
else
	WIVRN_SEATS=$((SEATS - 1)); FIRST_WIVRN=2
fi

if [ "$SEATS" -gt 1 ] && [ -z "$MODE" ]; then
	if [ "$SEATS" -gt 2 ]; then
		MODE=separate
		echo ">> $SEATS players: each player runs their own game."
	elif [ -t 0 ]; then
		echo ">> 1 = same game for both (split screen; player 2 sees the other half)"
		echo ">> 2 = each player runs their own game"
		ask ">> Which? [1/2, Enter = 1]: "
		case "$ASK" in
			2) MODE=separate ;;
			*) MODE=cast ;;
		esac
	else
		MODE=cast
		echo ">> $SEATS players, no --mode given: both play one game (--mode cast)."
	fi
fi
if [ "$SEATS" -eq 1 ]; then
	MODE=""
elif [ "$MODE" = "cast" ] && [ "$SEATS" -gt 2 ]; then
	if [ -z "$PAD_PROFILE" ]; then
		echo "!! --mode cast with $SEATS players needs the game's VR profile (--pad-profile FILE): the launcher checks"
		echo "!!   that it declares a $SEATS-player split layout. Nothing was started."
		exit 2
	fi
	if [ ! -f "$PAD_PROFILE" ]; then
		echo "!! --pad-profile: no such file: $PAD_PROFILE"; exit 2
	fi
	# shellcheck disable=SC2046 # one word per declared player count
	if ! sk_layout_fits "$SEATS" $(emu_layout_rows "$PAD_PROFILE"); then
		sk_layout_refusal "$SEATS" "$(basename -- "$PAD_PROFILE")"
		exit 2
	fi
fi
if [ -n "$SEAT_AUDIO" ] && [ "$MODE" != "cast" ]; then
	echo "!! --vr-seat-audio is for one game with 2-4 players (--seats N --mode cast); each player's own game already"
	echo "!!   plays in that player's headset. Nothing was started."
	exit 2
fi
refuse_portable_build() {
	local d l
	[ "$EMU" = "flatpak" ] && return 0
	d=$(dirname -- "$(readlink -f -- "$(command -v "${EMU_CMD[0]}")")")
	if [ -e "$d/portable.ini" ] || [ -e "$d/portable.txt" ]; then
		echo "!! This emulator build is portable ($d/portable.ini or portable.txt): $1"
		shift
		for l in "$@"; do echo "!! $l"; done
		echo "!! Nothing was started."
		exit 2
	fi
}
pad_profile_taps() {
	[ -n "$PAD_PROFILE" ] || return 1
	grep -Eq "^[[:space:]]*multitap:[[:space:]]*(port1|\"port1\"|'port1')[[:space:]]*(#.*)?\$" "$PAD_PROFILE" ||
		grep -Eq "^[[:space:]]*padxr:[[:space:]]*\\{([^#}]*[,[:space:]])?multitap:[[:space:]]*(port1|\"port1\"|'port1')[[:space:]]*[,}]" "$PAD_PROFILE"
}
user_conf() {
	if [ "$EMU" = "flatpak" ]; then
		printf '%s\n' "$HOME/.var/app/$APP_ID/config"
	else
		case "${XDG_CONFIG_HOME:-}" in /*) printf '%s\n' "$XDG_CONFIG_HOME" ;; *) printf '%s\n' "$HOME/.config" ;; esac
	fi
}
user_multitap_on() {
	local ini
	ini="$(user_conf)/PenguinScreen2/inis/PenguinScreen2.ini"
	[ -f "$ini" ] || return 1
	awk '/^[[:space:]]*\[/ { inpad = (tolower($0) ~ /^[[:space:]]*\[pad\][[:space:]]*$/); next }
		inpad && !seen && tolower($0) ~ /^[[:space:]]*multitapport1[[:space:]]*=/ {
			seen = 1; v = $0; sub(/^[^=]*=[[:space:]]*/, "", v); sub(/[[:space:]\r]+$/, "", v); v = tolower(v)
			n = split("true yes on 1 enabled", w, " ")
			for (i = 1; i <= n; i++) if (substr(w[i], 1, length(v)) == v) on = 1
		}
		END { exit(on ? 0 : 1) }' "$ini"
}
if [ -n "$PAD_PROFILE" ]; then
	if [ "$MODE" != "cast" ]; then
		echo "!! --pad-profile is for --mode cast (one game, several players)."; exit 2
	fi
	if [ ! -f "$PAD_PROFILE" ]; then
		echo "!! --pad-profile: no such file: $PAD_PROFILE"; exit 2
	fi
	if grep -Eq '^[[:space:]]*seatPorts:' "$PAD_PROFILE"; then
		echo "!! --pad-profile: this profile pins seatPorts; the launcher writes only the multitap table (1A-1D)."
		echo "!! Nothing was started."; exit 2
	fi
	if pad_profile_taps; then
		refuse_portable_build "it keeps its settings" \
			"beside the program whatever -datapath says, so this session's own pad settings (the players on" \
			"pads 1A-1$(printf '%s' ABCD | cut -c"$SEATS")) would be ignored. A multitap game for several players needs the installed" \
			"(non-portable) emulator."
	elif [ "$SEATS" -ge 3 ]; then
		refuse_portable_build "it keeps its settings" \
			"beside the program whatever -datapath says, so this session's own settings for $SEATS players in one game" \
			"would be ignored. One game for 3-4 players needs the installed (non-portable) emulator."
	fi
fi
if [ "$MODE" != "separate" ] && [ "${#GAMES[@]}" -gt 0 ]; then
	echo "!! --game is for --mode separate."
	exit 2
fi

clean_path() {
	local p="$1"
	p="${p#"${p%%[![:space:]]*}"}"
	p="${p%"${p##*[![:space:]]}"}"
	case "$p" in
		\'*\'|\"*\") p="${p:1:${#p}-2}" ;;
	esac
	p="${p#file://}"
	printf '%s\n' "$p"
}
if [ "$MODE" = "separate" ]; then
	if [ "${#GAMES[@]}" -gt "$SEATS" ]; then
		echo "!! $SEATS players but ${#GAMES[@]} --game paths."
		exit 2
	fi
	n=$(( ${#GAMES[@]} + 1 ))
	tries=0
	while [ "$n" -le "$SEATS" ]; do
		if [ ! -t 0 ]; then
			echo "!! --mode separate needs --game PATH once per player ($SEATS players, ${#GAMES[@]} given)."
			exit 2
		fi
		ask ">> Player $n's game (drag the file here, or type its path): "
		g=$(clean_path "$ASK")
		if [ -f "$g" ]; then
			GAMES+=("$g"); n=$((n + 1)); tries=0
		else
			echo ">> Not a file: ${g:-<nothing typed>}"
			tries=$((tries + 1))
			[ "$tries" -ge 3 ] && { echo "!! No game for player $n: nothing was started."; exit 2; }
		fi
	done
	SEEN=""
	for g in "${GAMES[@]}"; do
		if [ ! -f "$g" ]; then
			echo "!! Not a file: $g"
			exit 2
		fi
		r=$(realpath -- "$g" 2>/dev/null || printf '%s' "$g")
		case "$SEEN" in
			*"|$r|"*)
				echo "!! The same game twice: $g"
				echo "!! Two copies of one game would write the same save data at once. Give each player a different game."
				exit 2 ;;
		esac
		SEEN="$SEEN|$r|"
		if [ "$EMU" = "flatpak" ]; then
			case "$g" in
				"$HOME/PS2-Games/"*) ;;
				*)
					case "${g,,}" in
						*.cue|*.m3u|*.gdi|*.ccd|*.mds)
							echo "!! $g is made of several files: move them into ~/PS2-Games and use that path."
							exit 2 ;;
					esac ;;
			esac
		fi
	done
	if [ "$EMU" = "flatpak" ]; then
		P1_CONF="$HOME/.var/app/$APP_ID/config"
	else
		refuse_portable_build "every" \
			"copy of it shares one set of memory cards, and two games writing them at once" \
			"corrupt them. One game per player needs the installed (non-portable) emulator."
		case "${XDG_CONFIG_HOME:-}" in
			/*) P1_CONF="$XDG_CONFIG_HOME" ;;
			*) P1_CONF="$HOME/.config" ;;
		esac
	fi
	P1_ROOT="$P1_CONF/PenguinScreen2"
	PLAYERS_BASE="$P1_CONF/PenguinScreen2-players"
	if [ ! -f "$P1_ROOT/inis/PenguinScreen2.ini" ]; then
		echo "!! Player 1's emulator settings were not found ($P1_ROOT/inis/PenguinScreen2.ini)."
		echo "!! The other players' settings are copied from them: start PenguinScreen2 once"
		echo "!! and finish its setup (the BIOS), then re-run. Nothing was started."
		exit 2
	fi
	echo ">> Every player keeps their own memory cards and saves (players 2-$SEATS: in $PLAYERS_BASE)."
fi
if [ -z "$HEADSET_ONLY" ] && { [ "$SEATS" -gt 1 ] || [ -n "$PADS" ]; }; then
	pads_check || { echo "!! Nothing was started."; exit 2; }
fi

WIVRN_ENV=()
describe_gpus() { lspci -nn 2>/dev/null | grep -Ei 'VGA compatible controller|3D controller'; }

GPUS="$(describe_gpus)"
NGPU=$(printf '%s\n' "$GPUS" | grep -c . || true)

if [ "$WIVRN_SEATS" -le 0 ]; then
	:
elif [ "$GPU_MODE" = "off" ]; then
	echo ">> GPU forcing disabled (PSCREEN2_GPU=off)."
elif [[ "$GPU_MODE" =~ ^[0-9a-fA-F]{4}:[0-9a-fA-F]{4}$ ]]; then
	echo ">> GPU forced by user: $GPU_MODE (Mesa device-select)."
	WIVRN_ENV+=("--env=MESA_VK_DEVICE_SELECT=${GPU_MODE}!")
elif [ "$NGPU" -le 1 ]; then
	echo ">> Single GPU: no forcing needed."
else
	echo ">> Hybrid graphics detected:"
	printf '%s\n' "$GPUS" | sed 's/^/     /'
	if printf '%s\n' "$GPUS" | grep -qi 'nvidia'; then
		NV_ICD=/usr/lib/x86_64-linux-gnu/GL/vulkan/icd.d/nvidia_icd.json
		WIVRN_ENV+=("--env=VK_DRIVER_FILES=$NV_ICD"
			"--env=VK_ICD_FILENAMES=$NV_ICD"
			"--env=__NV_PRIME_RENDER_OFFLOAD=1"
			"--env=__GLX_VENDOR_LIBRARY_NAME=nvidia")
		echo ">> Forcing WiVRn onto the NVIDIA discrete GPU (hardware video encode)."
	else
		DID=$(printf '%s\n' "$GPUS" | grep -i '3D controller' | grep -oE '\[[0-9a-f]{4}:[0-9a-f]{4}\]' | tr -d '[]' | head -1)
		[ -z "$DID" ] && DID=$(printf '%s\n' "$GPUS" | grep -vi 'intel' | grep -oE '\[[0-9a-f]{4}:[0-9a-f]{4}\]' | tr -d '[]' | head -1)
		if [ -n "$DID" ]; then
			WIVRN_ENV+=("--env=MESA_VK_DEVICE_SELECT=${DID}!")
			echo ">> Forcing WiVRn onto discrete GPU $DID (Mesa device-select)."
		else
			echo ">> Could not identify the discrete GPU: leaving selection to WiVRn."
		fi
	fi
fi

PUBLISH_ARGS=()
PUBLISH_BLOCKED=0
if grep -qsE '^[[:space:]]*disable-user-service-publishing[[:space:]]*=[[:space:]]*yes' \
		/etc/avahi/avahi-daemon.conf; then
	PUBLISH_BLOCKED=1
	PUBLISH_ARGS+=(--no-publish-service)
fi

SOCK="${XDG_RUNTIME_DIR:-/run/user/$(id -u)}/wivrn/comp_ipc"

RUN_BASE="${XDG_RUNTIME_DIR:-/run/user/$(id -u)}"
SEAT_BASE="$RUN_BASE/penguinscreen2-seats"
seat_rt() { if [ "$1" -le 1 ]; then echo "$RUN_BASE"; else echo "$SEAT_BASE/seat$1"; fi; }
seat_sock() { echo "$(seat_rt "$1")/wivrn/comp_ipc"; }
seat_port() { echo $((9757 + $1 - 1)); }
seat_log() { if [ "$1" -le 1 ]; then echo "$HOME/wivrn.log"; else echo "$HOME/wivrn-seat$1.log"; fi; }
seat_bus() { echo "$(seat_rt "$1")/bus"; }

pid_rt() { tr '\0' '\n' < "/proc/$1/environ" 2>/dev/null | sed -n 's/^XDG_RUNTIME_DIR=//p' | head -1; }
same_rt() { [ "$(realpath -m -- "$1" 2>/dev/null)" = "$(realpath -m -- "$2" 2>/dev/null)" ]; }
seat_of_pid() {
	local rt n
	rt=$(pid_rt "$1")
	[ -n "$rt" ] || { echo foreign; return 0; }
	same_rt "$rt" "$RUN_BASE" && { echo 1; return 0; }
	[ "$rt" = "/run/user/$(id -u)" ] && [ -e "/proc/$1/root/.flatpak-info" ] && { echo 1; return 0; }
	for n in 2 3 4; do same_rt "$rt" "$SEAT_BASE/seat$n" && { echo "$n"; return 0; }; done
	echo foreign
}
foreign_note() {
	local p
	for p in $(pgrep -x wivrn-server); do
		[ "$(seat_of_pid "$p")" = foreign ] || continue
		echo "!! Left alone: WiVRn server pid $p (runtime dir $(pid_rt "$p" | sed 's/^$/unreadable/')) is not a seat of this launcher; it is never touched."
	done
}
seat_pids() {
	local p s
	for p in $(pgrep -x wivrn-server); do
		s=$(seat_of_pid "$p")
		if [ "$s" = "$1" ] || { [ "$1" = 1 ] && [ "$s" = foreign ]; }; then echo "$p"; fi
	done
}
seat_own_pids() {
	local p
	for p in $(pgrep -x wivrn-server); do
		[ "$(seat_of_pid "$p")" = "$1" ] && echo "$p"
	done
	return 0
}

have_ss() { command -v ss >/dev/null 2>&1; }
ss_broken() { have_ss && ! ss -xl >/dev/null 2>&1; }
ss_refuse() {
	echo "!! Cannot look at the sockets: \`ss -xl\` fails here ($(ss -xl 2>&1 >/dev/null | head -1))."
	echo "!! Player $1's server is not checked, cleared or stopped: could not look is not the same as dead."
	stop_started
	echo "!! Nothing was launched."
	exit 2
}
sock_listening() {
	ss -xl 2>/dev/null | SOCK_AT=" $1 " awk 'index($0 " ", ENVIRON["SOCK_AT"]) { f = 1 } END { exit !f }'
}
seat_up() {
	local s
	s=$(seat_sock "$1")
	[ -S "$s" ] || return 1
	if have_ss; then
		ss_broken && ss_refuse "$1"
		sock_listening "$s"
	else
		[ -n "$(seat_pids "$1")" ]
	fi
}
port_sockets() { ss -Htunap 2>/dev/null | awk -v p="$1" '$5 ~ ("[:.]" p "$")'; }
port_wivrn_holders() {
	local p
	for p in $(port_sockets "$1" | grep -oE 'pid=[0-9]+' | cut -d= -f2 | sort -u); do
		[ "$(cat "/proc/$p/comm" 2>/dev/null)" = "wivrn-server" ] && echo "$p"
	done
}
port_held() { port_sockets "$1" | grep -q .; }

seat_guard() {
	local n="$1" s port debris p
	s=$(seat_sock "$n"); port=$(seat_port "$n")
	seat_up "$n" && return 0
	foreign_note
	if ! have_ss; then
		[ -z "$(seat_pids "$n")" ] && rm -f -- "$s"
		return 0
	fi
	if [ -e "$s" ]; then
		rm -f -- "$s" && echo ">> Player $n: cleared a dead server socket (nothing was listening)."
	fi
	for p in $(port_wivrn_holders "$port"); do
		if [ "$(seat_of_pid "$p")" != "$n" ]; then
			echo "!! Player $n: port $port is in use by another WiVRn server (pid $p) that this"
			echo "!! launcher did not start. Close that server (with no headset connected to it),"
			echo "!! then re-run."
			return 2
		fi
	done
	debris=$(seat_own_pids "$n" | tr '\n' ' ')
	if [ -n "${debris// /}" ]; then
		echo ">> Player $n: stopping leftover server process(es) with no live socket: $debris"
		# shellcheck disable=SC2086
		kill -TERM $debris 2>/dev/null
		sleep 2
		for p in $debris; do kill -0 "$p" 2>/dev/null && kill -KILL "$p" 2>/dev/null; done
		echo ">> (If that headset's picture looks smeared after it reconnects, restart"
		echo ">>  the WiVRn app ON THE HEADSET first.)"
	fi
	for _ in $(seq 1 45); do
		port_held "$port" || return 0
		sleep 2
	done
	echo "!! Player $n: port $port is still in use after 90 s: not starting a server on it."
	port_sockets "$port" | sed 's/^/!!   /'
	return 2
}

seat_config() {
	local base="$HOME/.var/app/io.github.wivrn.wivrn/config/wivrn/config.json"
	if command -v python3 >/dev/null 2>&1; then
		python3 - "$base" "$(seat_port "$1")" <<'PY'
import json, sys
try:
    c = json.load(open(sys.argv[1]))
    if not isinstance(c, dict):
        c = {}
except Exception:
    c = {}
c.pop("application", None)   # never start player 1's auto-launch app twice
c["port"] = int(sys.argv[2])
print(json.dumps(c, indent=1))
PY
	else
		printf '{ "port": %s }\n' "$(seat_port "$1")"
	fi
}

seat_cfg() { echo "$(seat_rt "$1")/config.json"; }
seat_write_config() {
	local cfg tmp
	cfg=$(seat_cfg "$1")
	tmp=$(mktemp "$(seat_rt "$1")/.config.XXXXXX") || return 1
	if seat_config "$1" > "$tmp" && mv -f -- "$tmp" "$cfg"; then
		return 0
	fi
	rm -f -- "$tmp"
	return 1
}

have_drs() { command -v dbus-run-session >/dev/null 2>&1; }

SEAT_START_PID=""
seat_start() {
	local n="$1" rt log ep rc
	SEAT_START_PID=""
	if ! have_drs; then
		echo "!! Player $n needs dbus-run-session, which is not installed on this computer"
		echo "!! (Ubuntu/Debian package: dbus-daemon). Install it, then re-run."
		return 3
	fi
	rt=$(seat_rt "$n"); log=$(seat_log "$n")
	mkdir -p "$rt/wivrn" || return 1
	chmod 700 "$SEAT_BASE" "$rt" 2>/dev/null
	for ep in pipewire-0 pipewire-0.lock pipewire-0-manager pipewire-0-manager.lock pulse; do
		[ -e "$RUN_BASE/$ep" ] && ln -sfn "$RUN_BASE/$ep" "$rt/$ep"
	done
	seat_write_config "$n" || return 1
	seat_guard "$n"; rc=$?
	[ "$rc" -eq 0 ] || return 2
	rm -f -- "$(seat_bus "$n")"
	setsid nohup dbus-run-session -- bash -c 'printf "%s\n" "${DBUS_SESSION_BUS_ADDRESS:-}" > "$0"; exec "$@"' \
		"$(seat_bus "$n")" flatpak run "${WIVRN_ENV[@]}" \
		--env=XDG_RUNTIME_DIR="$rt" --filesystem="xdg-run/${rt#"$RUN_BASE"/}" \
		--command=wivrn-server io.github.wivrn.wivrn \
		-f "$(seat_cfg "$n")" --no-publish-service \
		> "$log" 2>&1 < /dev/null &
	SEAT_START_PID=$!
	STARTED+=("$SEAT_START_PID:server:$n")
	for _ in $(seq 1 40); do seat_up "$n" && return 0; sleep 0.5; done
	return 1
}
seat_pairing_pin() {
	local addr out
	addr=$(head -n 1 -- "$(seat_bus "$1")" 2>/dev/null)
	[ -n "$addr" ] || return 1
	command -v busctl >/dev/null 2>&1 || return 1
	out=$(busctl --address="$addr" call io.github.wivrn.Server /io/github/wivrn/Server \
		io.github.wivrn.Server EnablePairing i "$2" 2>/dev/null) || return 1
	printf '%s\n' "$out" | sed -n 's/^s "\(.*\)"$/\1/p' | head -n 1 | grep .
}

STARTED=()
stop_pids() {
	local p alive
	for p in "$@"; do kill -TERM -- "-$p" 2>/dev/null || kill -TERM "$p" 2>/dev/null; done
	for _ in $(seq 1 10); do
		alive=0
		for p in "$@"; do kill -0 "$p" 2>/dev/null && alive=1; done
		[ "$alive" = 0 ] && return 0
		sleep 0.5
	done
	for p in "$@"; do kill -KILL -- "-$p" 2>/dev/null; kill -KILL "$p" 2>/dev/null; done
	return 0
}
stop_started() {
	local i e pid what n port
	trap '' INT HUP TERM
	for (( i = ${#STARTED[@]} - 1; i >= 0; i-- )); do
		e=${STARTED[$i]}; pid=${e%%:*}; e=${e#*:}; what=${e%%:*}; n=${e#*:}
		if [ "$what" = "server" ]; then
			port=$(seat_port "$n")
			if ss_broken; then
				echo "!! Left player $n's server running: \`ss\` fails, so a connected headset cannot be ruled out."
				continue
			fi
			if ss -tn state established "( sport = :$port )" 2>/dev/null | tail -n +2 | grep -q .; then
				echo "!! Left player $n's server running: a headset is connected to it."
				continue
			fi
			# shellcheck disable=SC2046
			stop_pids "$pid" $(seat_own_pids "$n")
			echo "!! Stopped player $n's server (started by this run)."
			foreign_note
		elif [ "$what" = "monado" ]; then
			monado_stop_started
			echo "!! Stopped the Monado service (started by this run)."
		else
			kill -0 "$pid" 2>/dev/null || continue
			stop_pids "$pid"
			echo "!! Stopped player $n's emulator (started by this run, pid $pid)."
		fi
	done
	STARTED=()
}
seat_watch() {
	local game="$1" n pid e down=" "
	while kill -0 "$game" 2>/dev/null; do
		for n in $(seq 2 "$SEATS"); do
			case "$down" in *" $n "*) continue ;; esac
			ss_broken && continue
			pid=""
			for e in "${STARTED[@]}"; do [ "${e#*:}" = "server:$n" ] && pid=${e%%:*}; done
			if seat_up "$n" && { [ -z "$pid" ] || kill -0 "$pid" 2>/dev/null; }; then continue; fi
			kill -0 "$game" 2>/dev/null || break
			down="$down$n "
			echo "!! ================================================================"
			echo "!! PLAYER $n's WiVRn server stopped during the game: seat $n FAILED."
			echo "!!   runtime dir: $(seat_rt "$n")   server log: $(seat_log "$n")"
			echo "!!   It is NOT restarted. Player 1's game goes on; to bring player $n back,"
			echo "!!   quit the game and run this launcher again."
			echo "!! ================================================================"
		done
		sleep "${PSCREEN2_SEAT_WATCH_SECS:-2}"
	done
}
launch_interrupted() {
	trap '' INT HUP TERM
	echo
	echo "!! Interrupted."
	stop_started
	echo "!! Nothing more was launched."
	exit "$1"
}

server_proc() { [ -n "$(seat_pids 1)" ]; }
server_up() { seat_up 1; }

start_server() {
	if have_ss; then
		sock_listening "$SOCK" || rm -f "$SOCK"
	else
		server_proc || rm -f "$SOCK"
	fi
	setsid nohup flatpak run "${WIVRN_ENV[@]}" --command=wivrn-server \
		io.github.wivrn.wivrn "$@" \
		> "$HOME/wivrn.log" 2>&1 < /dev/null &
	for _ in $(seq 1 40); do server_up && return 0; sleep 0.5; done
	return 1
}

WIVRN_JSON=""
if [ "$WIVRN_SEATS" -gt 0 ] && { [ -z "${XR_RUNTIME_JSON:-}" ] || [ "$SEATS" -gt 1 ]; }; then
	WIVRN_JSON=$(wivrn_manifest)
fi
if [ "$SEATS" -gt 1 ] && [ -z "$WIVRN_JSON" ]; then
	if [ "$SEATS" -eq 2 ]; then
		echo "!! WiVRn OpenXR runtime manifest not found: player 2 cannot enter VR."
	else
		echo "!! WiVRn OpenXR runtime manifest not found: players 2-$SEATS cannot enter VR."
	fi
	echo "!! Check that WiVRn is installed (flatpak io.github.wivrn.wivrn), then re-run."
	echo "!! Nothing was started."
	exit 1
fi
if [ "$SEATS" -ge 3 ] && [ "$WIVRN_SEATS" -gt 0 ] && command -v nvidia-smi >/dev/null 2>&1; then
	NV_IN_USE=$(nvidia-smi --query-gpu=encoder.stats.sessionCount --format=csv,noheader,nounits 2>/dev/null | awk '$1 ~ /^[0-9]+$/ { s += $1 } END { print s + 0 }')
	NV_OWN=0
	for n in $(seq "$FIRST_WIVRN" "$SEATS"); do seat_up "$n" && NV_OWN=$((NV_OWN + 1)); done
	sk_encoder_budget "$WIVRN_SEATS" "$(sk_nvenc_other "$NV_IN_USE" "$NV_OWN")" || exit 2
fi

trap 'launch_interrupted 130' INT
trap 'launch_interrupted 129' HUP
trap 'launch_interrupted 143' TERM

if [ "$RUNTIME" != "wivrn" ]; then
	monado_prepare "$RUNTIME"
fi

STARTED_BY_US=0
if [ "$RUNTIME" != "wivrn" ]; then
	:
elif server_up; then
	if [ "$GPU_MODE" != "auto" ] && [ "$GPU_MODE" != "off" ]; then
		echo "!! PSCREEN2_GPU=$GPU_MODE cannot apply: a WiVRn server is ALREADY running"
		echo "!! and GPU selection happens at server start. To apply the override:"
		echo "!!   1. Disconnect the headset (take it off / close its WiVRn app)."
		echo "!!   2. Stop the server:  pkill -f wivrn-server"
		echo "!!      (never stop it while the headset is connected: known crash)"
		echo "!!   3. Re-run:  PSCREEN2_GPU=$GPU_MODE bash $0"
		exit 1
	fi
	echo ">> WiVRn server already running (GPU forcing not re-applied)."
	wivrn_update_hint "$(wivrn_server_version)"
else
	wivrn_update_hint "$(wivrn_server_version)"
	if [ "$PUBLISH_BLOCKED" = "1" ]; then
		echo ">> Starting WiVRn server (headless; mDNS publishing off: this OS blocks it, connect by IP)."
	else
		echo ">> Starting WiVRn server (headless; mDNS auto-discovery on)."
	fi
	STARTED_BY_US=1
	if ! start_server "${PUBLISH_ARGS[@]}"; then
		if [ "$PUBLISH_BLOCKED" != "1" ]; then
			echo ">> Server did not start: retrying with mDNS publishing off..."
			PUBLISH_BLOCKED=1
			start_server --no-publish-service || true
		fi
	fi
	if ! server_up; then
		echo "!! WiVRn server did not come up: last lines of ~/wivrn.log:"
		tail -n 8 "$HOME/wivrn.log" 2>/dev/null | sed 's/^/!!   /'
		echo "!! Nothing above about Avahi? Then check that WiVRn is installed and"
		echo "!! working:  flatpak run io.github.wivrn.wivrn"
		exit 1
	fi
	sleep 2
	if [ "${#WIVRN_ENV[@]}" -gt 0 ]; then
		echo "--- GPU selection forced by this script ---"
		printf '    %s\n' "${WIVRN_ENV[@]}"
	fi
	GPU_LINES=$(grep -iE "physical device|GPU|NVIDIA|Radeon|Intel|nvenc|vaapi" "$HOME/wivrn.log" 2>/dev/null | head -6)
	if [ -n "$GPU_LINES" ]; then
		echo "--- WiVRn GPU (from its log) ---"
		printf '%s\n' "$GPU_LINES"
	else
		echo ">> (WiVRn logs its GPU/encoder details when the headset connects: see ~/wivrn.log then.)"
	fi
fi

KNOWN_KEYS_CANDIDATES=(
	"$HOME/.var/app/io.github.wivrn.wivrn/config/wivrn/known_keys.json"
	"${XDG_CONFIG_HOME:-$HOME/.config}/wivrn/known_keys.json"
)
paired_now() {
	local k
	for k in "${KNOWN_KEYS_CANDIDATES[@]}"; do
		[ -s "$k" ] && grep -q '"key"' "$k" 2>/dev/null && return 0
	done
	return 1
}
paired_count() {
	local k c best=0
	for k in "${KNOWN_KEYS_CANDIDATES[@]}"; do
		[ -s "$k" ] || continue
		c=$(grep -o '"key"' "$k" 2>/dev/null | wc -l)
		[ "$c" -gt "$best" ] && best=$c
	done
	echo "$best"
}
paired_enough() {
	if [ "$WIVRN_SEATS" -le 1 ]; then
		paired_now
	else
		[ "$(paired_count)" -ge "$WIVRN_SEATS" ]
	fi
}

WIVRN_PKG=org.meumeu.wivrn
find_adb() {
	command -v adb 2>/dev/null && return 0
	local a="$HOME/.local/share/penguinscreen2/platform-tools/adb"
	[ -x "$a" ] && { echo "$a"; return 0; }
	return 1
}
USB_ACTIVE=0
USB_OPENED=0
USB_PIN=""
usb_pairing_pin() {
	flatpak run --command=wivrnctl io.github.wivrn.wivrn pair -d 10 2>/dev/null | sed -n 's/^PIN: *\([0-9]\{4,8\}\).*/\1/p' | head -n 1 | grep .
}
USB_KEEPER=""
usb_keep() {
	local s="" state list am lost=0 secs="${PSCREEN2_USB_KEEP_SECS:-2}"
	[[ "$secs" =~ ^[0-9]+(\.[0-9]+)?$ ]] && [[ "$secs" =~ [1-9] ]] || secs=2
	trap 'kill "$s" 2>/dev/null; exit 0' TERM
	while kill -0 "$1" 2>/dev/null; do
		sleep "$secs" < /dev/null > /dev/null 2>&1 &
		s=$!
		wait "$s"
		kill -0 "$1" 2>/dev/null || break
		state=$("$ADB" get-state 2>/dev/null) || state=""
		[ "$state" = "device" ] || continue
		list=$("$ADB" reverse --list 2>/dev/null) || list=""
		awk '$2 == "tcp:9757" { f = 1 } END { exit !f }' <<<"$list" && { lost=0; continue; }
		if ! "$ADB" reverse tcp:9757 tcp:9757 > /dev/null 2>&1; then
			[ "$lost" = 1 ] || printf '!! USB tether lost at %(%T)T: the cable reset dropped it and adb cannot put it back yet; trying every %s s.\n' -1 "$secs"
			lost=1
			continue
		fi
		lost=0
		if "$ADB" shell pm path "$WIVRN_PKG" 2>/dev/null | grep -q '^package:' \
			&& am=$("$ADB" shell am start -a android.intent.action.VIEW \
				-d "wivrn+tcp://localhost" "$WIVRN_PKG" 2>&1) \
			&& ! printf '%s\n' "$am" | grep -qi 'error'; then
			printf '>> USB tether restored at %(%T)T: the cable reset dropped it; the headset'\''s WiVRn app was pointed at it again.\n' -1
		else
			printf '>> USB tether restored at %(%T)T: the cable reset dropped it; reopen the WiVRn app on the headset (localhost).\n' -1
		fi
	done
}
USB_NET=""
if [ "$RUNTIME" = "wivrn" ] && [ "${PSCREEN2_USB:-auto}" != "off" ] && QUEST_DIR=$(usb_quest_dir) && USB_NET=$(usb_net_iface "$QUEST_DIR"); then
	if [ "$(cat "$QUEST_DIR"*:*/net/"$USB_NET"/operstate 2>/dev/null | head -1)" != "up" ]; then
		echo "!! USB NETWORK link on the cable ($USB_NET) is DOWN: NetworkManager dropped it (no IPv4 there, by design)."
		echo "!!   One time: run  bash enable-vr-discovery.sh  (it adds the profile that keeps this link up), then"
		echo "!!   unplug and replug the cable and run this again."
	else
		echo ">> USB NETWORK link up on the cable ($USB_NET): the headset connects over it, no adb needed."
	fi
	if [ "$PUBLISH_BLOCKED" = "1" ]; then
		echo ">>   It finds this PC by discovery, which this OS blocks until 'bash enable-vr-discovery.sh' has run"
		echo ">>   once (it also adds the network profile the link needs). Without it: connect by this PC's address."
	fi
elif [ "$RUNTIME" = "wivrn" ] && [ "${PSCREEN2_USB:-auto}" != "off" ] && ADB=$(find_adb); then
	USB_STATE=$("$ADB" get-state 2>/dev/null || true)
	if [ "$USB_STATE" = "unauthorized" ]; then
		echo ">> USB headset found on the cable, waiting for you to allow it (first time only):"
		echo ">>    put the headset ON, find the 'Allow USB debugging?' box, tick 'Always allow', press OK."
		USB_AUTH_WAIT=${PSCREEN2_USB_AUTH_WAIT:-180}
		for i in $(seq 1 $(( (USB_AUTH_WAIT + 1) / 2 ))); do
			sleep 2
			USB_STATE=$("$ADB" get-state 2>/dev/null || true)
			[ "$USB_STATE" = "device" ] && { echo ">> Allowed. Thanks."; break; }
			[ $((i % 15)) -eq 0 ] && echo ">>    still waiting for 'Allow USB debugging?' on the headset ($((i * 2)) s of $USB_AUTH_WAIT)..."
		done
	fi
	if [ "$USB_STATE" = "device" ]; then
		if "$ADB" reverse tcp:9757 tcp:9757 >/dev/null 2>&1; then
			USB_ACTIVE=1
			echo ">> USB tether ACTIVE: headset localhost:9757 now reaches this PC over the cable."
			if ! paired_now; then
				USB_PIN=$(usb_pairing_pin || true)
				[ -z "$USB_PIN" ] && [ "$STARTED_BY_US" = "1" ] && \
					USB_PIN=$(grep -a "PIN code" "$HOME/wivrn.log" 2>/dev/null | tail -1 | grep -oE '[0-9]{4,8}' | tail -1)
				echo ">>"
				echo ">> ===================  FIRST CONNECT: YOUR PAIRING PIN IS  ${USB_PIN:-<see below>}  ==================="
				echo ">>    The headset's WiVRn app opens by itself now. When it asks for a PIN, type:  ${USB_PIN:-<see below>}"
				echo ">>    (one time only; after that the headset is paired for good)"
				echo ">> ======================================================================================="
				echo ">>"
			fi
			if server_up && "$ADB" shell pm path "$WIVRN_PKG" 2>/dev/null | grep -q '^package:' \
				&& AM_OUT=$("$ADB" shell am start -a android.intent.action.VIEW \
					-d "wivrn+tcp://localhost" "$WIVRN_PKG" 2>&1) \
				&& ! printf '%s\n' "$AM_OUT" | grep -qi 'error'; then
				USB_OPENED=1
				echo ">> Opened the WiVRn app on the headset: it connects over the cable (TCP only)."
			else
				echo ">> Could not open the WiVRn app on the headset; connect it by hand (steps below)."
			fi
			if [ "${PSCREEN2_USB_KEEP:-on}" != "off" ]; then
				usb_keep "$$" < /dev/null &
				USB_KEEPER=$!
			fi
		else
			echo ">> USB headset detected but 'adb reverse' failed: falling back to Wi-Fi."
		fi
	elif [ "$USB_STATE" = "unauthorized" ]; then
		echo ">> The headset never allowed USB debugging ($USB_AUTH_WAIT s). Wi-Fi steps follow; or accept the"
		echo ">>   'Allow USB debugging?' box on the headset and run this again."
	elif FAULT=$(usb_cable_fault); then
		echo "!! No headset on USB, and the kernel says why: $FAULT"
		echo "!!   The cable (or its plug) failed: reseat it or use another data-capable USB-C cable; if the headset"
		echo "!!   still does not appear, switch 'USB networking' off and on in its WiVRn app or restart it."
		echo "!!   Until then the headset connects over Wi-Fi, which dips and drops on a Deck."
	elif QUEST_DIR=$(usb_quest_dir); then
		if usb_adb_iface "$QUEST_DIR"; then
			echo "!! A Quest is on the USB cable and offers USB debugging, but adb cannot open it."
			echo "!!   Unplug and replug the cable and run this again. If it keeps happening, this PC is"
			echo "!!   refusing adb access to the device (a udev rule for vendor 2833 fixes that)."
		else
			echo "!! A Quest is on the USB cable, but it is not offering a connection over it yet. Two ways, one time:"
			echo "!!   EASIEST (no developer account): in the headset's WiVRn app (26.9 or newer, Horizon OS 2.6+):"
			echo "!!     Settings > System > 'USB networking' > ON, and run 'bash enable-vr-discovery.sh' once here."
			echo "!!   OR (older app or headset software): USB debugging, which needs Developer Mode on the headset:"
			echo "!!     phone's Meta Horizon app > Menu > Devices > your headset > Headset settings > Developer Mode"
			echo "!!     (a free developer account), then accept 'Allow USB debugging?' on the headset."
			echo "!!   Then unplug and replug the cable and run this again."
		fi
		echo ">> Wi-Fi steps follow meanwhile."
	fi
fi

LAN_IP=$(ip route get 1.1.1.1 2>/dev/null | grep -oE 'src [0-9.]+' | awk '{print $2}')
[ -z "$LAN_IP" ] && LAN_IP=$(ip -4 -o addr show scope global 2>/dev/null | awk '{print $4}' | cut -d/ -f1 | head -1)
[ -z "$LAN_IP" ] && LAN_IP=$(hostname -I 2>/dev/null | awk '{print $1}')

if [ "$PUBLISH_BLOCKED" = "1" ]; then
	DISCOVERY="will NOT appear automatically: this OS blocks mDNS (run 'sudo ./enable-vr-discovery.sh' once to turn discovery on)"
elif [ "$STARTED_BY_US" = "1" ]; then
	DISCOVERY="should appear in the list automatically"
else
	DISCOVERY="may or may not appear in the list (server was already running)"
fi

pairing_wait() {
	local k
	if [ -t 0 ]; then
		echo ">>    (or type s and press Enter to skip waiting; advanced)"
		for _ in $(seq 1 64); do
			read -r -t 0 2>/dev/null || break
			read -r -t 0.05 _ 2>/dev/null || break
		done
	fi
	WAITED=0
	while ! paired_enough && [ "$WAITED" -lt 600 ]; do
		if [ -t 0 ]; then
			if read -r -t 2 SKIP 2>/dev/null; then
				case "$SKIP" in
					s|S)
						echo ">> Skipping the pairing wait."
						break ;;
					*) echo ">>    (to skip the wait, type s and press Enter)" ;;
				esac
			fi
		else
			sleep 2
		fi
		WAITED=$((WAITED + 2))
		if [ $((WAITED % 20)) -eq 0 ] && [ "$WIVRN_SEATS" -gt 1 ]; then
			echo ">>    still waiting (${WAITED}s of 600): $(paired_count) of $WIVRN_SEATS headsets paired so far."
		elif [ $((WAITED % 20)) -eq 0 ]; then
			echo ">>    still waiting (${WAITED}s of 600): polling known_keys.json every 2 s:"
			for k in "${KNOWN_KEYS_CANDIDATES[@]}"; do
				if [ -s "$k" ]; then
					echo ">>      $k: present, no \"key\" entry yet (PIN not accepted yet)"
				elif [ -e "$k" ]; then
					echo ">>      $k: created but still empty"
				else
					echo ">>      $k: not created yet (enter the PIN on the headset)"
				fi
			done
		fi
	done
	if paired_enough && [ "$WIVRN_SEATS" -gt 1 ]; then
		echo ">> $(paired_count) headsets paired."
	elif paired_enough; then
		echo ">> Headset paired."
	elif [ "$WAITED" -ge 600 ]; then
		echo ">> Still not paired after 10 minutes: continuing anyway."
		echo ">> (The game will run flat until the headset pairs and connects.)"
	fi
}
PAIRED=0
paired_enough && PAIRED=1

if [ "$RUNTIME" = "wivrn" ]; then
echo
echo "================== HEADSET CONNECTION =================="
if [ "$USB_ACTIVE" = "1" ]; then
	echo ">> USB-C TETHER (recommended: no Wi-Fi involved):"
	if [ "$USB_OPENED" = "1" ]; then
		echo ">>    The WiVRn app on the headset was opened and is connecting over the cable:"
		echo ">>    put the headset on. If it shows its server list instead, connect by hand:"
	fi
	echo ">>    In the headset's WiVRn app: Add server / Connect by IP: 127.0.0.1"
	echo ">>    port 9757, and turn ON 'TCP only' (the cable carries TCP only; without it the"
	echo ">>    connection times out). One-time: it stays in the list as 'localhost'."
	echo ">>    The cable carries the stream. Do not unplug mid-session."
	echo ">>"
	echo ">> Wi-Fi fallback if you unplug:"
else
	echo ">> Wi-Fi connection:"
fi
echo ">> This PC's address: ${LAN_IP:-<could not detect: check your network>}"
echo ">> In the headset's WiVRn app, this PC $DISCOVERY."
echo ">>    Not listed? Choose 'Add server' / 'Connect by IP' and type: ${LAN_IP:-<PC IP>}"
echo ">>    Connected before but failing now? The PC's address may have CHANGED:"
echo ">>    compare with the address above and re-add the server if it differs."
if [ "$PAIRED" = "0" ]; then
	PIN=""
	[ "$STARTED_BY_US" = "1" ] && \
		PIN=$(grep -a "PIN code" "$HOME/wivrn.log" 2>/dev/null | tail -1 | grep -oE '[0-9]{4,8}' | tail -1)
	[ -z "$PIN" ] && [ "$SEATS" -le 1 ] && PIN=$(usb_pairing_pin || true)
	echo ">>"
	if [ "$SEATS" -gt 1 ]; then
		KNOWN=$(paired_count)
		echo ">> PAIR EVERY PLAYER'S HEADSET (once per headset, never again):"
		echo ">>    This PC knows $KNOWN headset(s); this session has $SEATS players."
		echo ">>    Pair them one at a time, all at the address above (port 9757)."
		echo ">>    For each player's headset that has never connected to this PC:"
		echo ">>      0. Install the free WiVRn app on it first if you haven't."
		echo ">>      1. In its WiVRn app, connect to this PC (by IP if not listed)."
		if [ -n "$PIN" ] && [ "$KNOWN" -eq 0 ]; then
			echo ">>      2. The first headset's PIN is:   $PIN"
			echo ">>         Each headset after it needs a new PIN, from:"
		else
			echo ">>      2. When it asks for a PIN, get one with:"
		fi
		echo ">>           flatpak run --command=wivrnctl io.github.wivrn.wivrn pair"
		echo ">>      3. It drops into a WiVRn waiting room: paired. Close that headset's"
		echo ">>         WiVRn app before pairing the next one (one headset at a time)."
	elif [ "$USB_ACTIVE" = "1" ]; then
		[ -n "$USB_PIN" ] && PIN="$USB_PIN"
		echo ">> FIRST CONNECT over the cable: pair the headset once (never again):"
		if [ "$USB_OPENED" = "1" ]; then
			echo ">>    1. Put the headset on: its WiVRn app is open and connecting to this PC."
		else
			echo ">>    1. Put the headset on and open its WiVRn app (install the free app first if you haven't):"
			echo ">>       Add server / Connect by IP: 127.0.0.1, port 9757, 'TCP only' ON."
		fi
		if [ -n "$PIN" ]; then
			echo ">>    2. When it asks for a PIN, type:   $PIN"
		else
			echo ">>    2. When it asks for a PIN, get one with:"
			echo ">>         flatpak run --command=wivrnctl io.github.wivrn.wivrn pair"
		fi
		echo ">>    3. It drops into WiVRn's waiting room: paired and connected."
		echo ">>    Not connecting? Turn the headset's Wi-Fi OFF while on the cable (WiVRn's own advice)."
	else
		echo ">> FIRST RUN: pair the headset once (takes a minute, never again):"
		echo ">>    0. On the headset: install the free WiVRn app first if you haven't."
		echo ">>    1. In the headset's WiVRn app, connect to this PC (by IP if not listed)."
		if [ -n "$PIN" ]; then
			echo ">>    2. When it asks for a PIN, enter:   $PIN"
		else
			echo ">>    2. When it asks for a PIN, get one with:"
			echo ">>         flatpak run --command=wivrnctl io.github.wivrn.wivrn pair"
		fi
		echo ">>    3. The headset drops into a WiVRn waiting room: paired forever."
	fi
	echo ">>"
	echo ">> Waiting for pairing to complete (this continues automatically)..."
	pairing_wait
fi
echo ">>"
echo ">> Adding ANOTHER headset, or one that was reset? Ask for a new PIN with:"
echo ">>    flatpak run --command=wivrnctl io.github.wivrn.wivrn pair"
echo ">> (WiVRn's own window for settings, codec and unpairing is: flatpak run io.github.wivrn.wivrn"
echo ">>  it attaches to the running server; it does not start a second one.)"
echo ">> Keep the headset ON and connected while a game starts: VR initializes"
echo ">> at game boot, and a dozing headset means a flat first boot."
echo "========================================================"
fi

SEAT_DIRS=""
if [ "$SEATS" -gt 1 ]; then
	echo
	echo "======================= PLAYERS ======================="
	for n in $(seq 2 "$SEATS"); do
		if seat_up "$n"; then
			echo ">> Player $n: server already running (port $(seat_port "$n"))."
		else
			echo ">> Player $n: starting a server on port $(seat_port "$n")..."
			seat_start "$n"; rc=$?
			if [ "$rc" -eq 2 ] || [ "$rc" -eq 3 ]; then
				[ "$rc" -eq 2 ] && echo "!! Player $n's server was not started: its port or seat is in use (see above)."
				stop_started
				echo "!! Nothing was launched."
				exit 1
			elif [ "$rc" -ne 0 ]; then
				echo "!! Player $n's server did not come up: last lines of $(seat_log "$n"):"
				tail -n 8 "$(seat_log "$n")" 2>/dev/null | sed 's/^/!!   /'
				stop_started
				echo "!! Nothing was launched. Re-run to try again (leftovers are cleaned up first)."
				exit 1
			fi
		fi
		SEAT_DIRS="$SEAT_DIRS${SEAT_DIRS:+:}$(seat_rt "$n")"
	done
	if [ "$RUNTIME" != "wivrn" ]; then
		echo ">> Player 1 wears the $(runtime_label "$RUNTIME"): plug it in, put it on before the game starts."
		echo ">> Every other player connects their own headset to this PC, each on their own"
	else
		echo ">> Each player connects their own headset to this PC, each on their own"
	fi
	echo ">> port. In that headset's WiVRn app: 'Add server' / 'Connect by IP',"
	echo ">> type the address and set the port:"
	for n in $(seq "$FIRST_WIVRN" "$SEATS"); do
		echo ">>    Player $n:  ${LAN_IP:-<PC IP>}  port $(seat_port "$n")"
	done
	echo ">> The app keeps each entry, so next time every player just picks theirs."
	if [ "$USB_ACTIVE" = "1" ]; then
		echo ">> The USB-C cable carries player 1 only (one cable at a time); the others use Wi-Fi."
	elif [ "$RUNTIME" != "wivrn" ]; then
		if [ "$SEATS" -eq 2 ]; then
			echo ">> (A USB-C cable to a headset is for a WiVRn player 1 only; player 2 uses Wi-Fi.)"
		else
			echo ">> (A USB-C cable to a headset is for a WiVRn player 1 only; players 2-$SEATS use Wi-Fi.)"
		fi
	fi
	if [ "$MODE" = "cast" ] && [ "$SEATS" -gt 2 ]; then
		echo ">> Same game: choose $SEATS-player split screen in the game. Player 1 sees the"
		echo ">> split screen as usual; players 2-$SEATS each see their own part of it."
	elif [ "$MODE" = "cast" ]; then
		echo ">> Same game: choose 2-player split screen in the game. Player 1 sees the"
		echo ">> split screen as usual; player 2's headset shows player 2's half."
	else
		echo ">> Own game each: every player's game opens in its own emulator window."
	fi
	if [ "$RUNTIME" != "wivrn" ] && [ "$PAIRED" = "0" ]; then
		KNOWN=$(paired_count)
		echo ">>"
		echo ">> PAIR EVERY WiVRn PLAYER'S HEADSET (once per headset, never again):"
		if [ "$SEATS" -eq 2 ]; then
			echo ">>    This PC knows $KNOWN headset(s); player 2 brings 1 WiVRn headset."
		else
			echo ">>    This PC knows $KNOWN headset(s); players 2-$SEATS bring $WIVRN_SEATS WiVRn headsets."
		fi
		echo ">>    Each pairs on its own player's server, one headset at a time. For each"
		echo ">>    headset that has never connected to this PC:"
		echo ">>      0. Install the free WiVRn app on it first if you haven't."
		echo ">>      1. In its WiVRn app, 'Add server' / 'Connect by IP': the address and"
		echo ">>         that player's port, from the list above."
		echo ">>      2. When it asks for a PIN, enter that player's:"
		for n in $(seq 2 "$SEATS"); do
			if pin=$(seat_pairing_pin "$n" 600); then
				echo ">>           Player $n (port $(seat_port "$n")):   $pin"
			else
				echo ">>           Player $n (port $(seat_port "$n")):   no PIN: pairing could not be opened"
				echo ">>             on this player's server. Pair that headset once in a one-player"
				echo ">>             WiVRn session (bash launch-vr-session.sh), then re-run. This"
				echo ">>             launch still waits below (10 minutes at most), then starts anyway."
			fi
		done
		echo ">>      3. It drops into a WiVRn waiting room: paired."
		echo ">>"
		echo ">> Waiting for pairing to complete (this continues automatically)..."
		pairing_wait
	fi
	echo "========================================================"
fi

if [ -n "$HEADSET_ONLY" ]; then
	CONNECTED=0
	CONNECT_WAIT=${PSCREEN2_CONNECT_WAIT:-90}
	if have_ss; then
		for _ in $(seq 1 $(( (CONNECT_WAIT + 1) / 2 ))); do
			if ss -tn state established "( sport = :9757 )" 2>/dev/null | tail -n +2 | grep -q .; then CONNECTED=1; break; fi
			sleep 2
		done
	fi
	if [ "$CONNECTED" = "1" ]; then
		TRANSPORT=$(headset_transport)
		case "$TRANSPORT" in
			cable*) echo ">> CONNECTED over the USB CABLE (peer ${TRANSPORT#cable }): the headset is streaming from this PC. No game was started." ;;
			*)
				echo ">> CONNECTED over Wi-Fi (peer ${TRANSPORT#wifi }), NOT the cable: on a Deck expect dips and drops."
				echo ">>   For the cable: plug it in, turn 'USB networking' on in the headset's WiVRn app, and run this again." ;;
		esac
		echo ">> Start a game whenever you like: bash launch-vr-session.sh (it finds this server running)."
		exit 0
	fi
	if have_ss; then
		echo "!! NOT CONNECTED after $CONNECT_WAIT s: WiVRn is running but no headset has connected to it."
		if [ "$USB_ACTIVE" = "1" ]; then
			echo "!!   On the headset: open the WiVRn app, pick 'localhost' (127.0.0.1, port 9757, TCP only),"
			echo "!!   enter the PIN above if asked, and turn the headset's Wi-Fi OFF while on the cable."
		else
			echo "!!   On the headset: open the WiVRn app and connect to ${LAN_IP:-<this PC IP>} (port 9757)."
		fi
		echo "!!   Then run this again; it will say CONNECTED."
		exit 1
	fi
	echo ">> --headset-only: WiVRn is running and the headset steps are done (no 'ss' here to confirm the"
	echo ">> connection). Start a game whenever you like: bash launch-vr-session.sh."
	exit 0
fi

if [ "$RUNTIME" = "wivrn" ]; then
	TRANSPORT=$(headset_transport 2>/dev/null || true)
	case "$TRANSPORT" in
		cable*) echo ">> Headset: connected over the USB cable." ;;
		wifi*)
			if grep -qs '^ID=steamos' /etc/os-release; then
				echo "!! Headset: connected over Wi-Fi, NOT the cable (peer ${TRANSPORT#wifi }). On a Deck expect dips, drops and"
				echo "!!   stalls at boot. For the cable: plug it in and turn 'USB networking' on in the headset's WiVRn app."
			else
				echo ">> Headset: connected over Wi-Fi (peer ${TRANSPORT#wifi })."
			fi ;;
	esac
fi

if [ -z "$HEADSET_ONLY" ] && { [ "$SEATS" -gt 1 ] || [ -n "$PADS" ]; }; then
	if ! pads_check loud; then
		stop_started
		echo "!! Player 1's game was not started."
		exit 1
	fi
fi

if [ "$RUNTIME" = "wivrn" ] && [ "$SEATS" -gt 1 ] && [ -n "${XR_RUNTIME_JSON:-}" ] \
	&& [ -n "$WIVRN_JSON" ] && [ "$XR_RUNTIME_JSON" != "$WIVRN_JSON" ]; then
	if [ "$SEATS" -eq 2 ]; then
		echo ">> XR_RUNTIME_JSON=$XR_RUNTIME_JSON is for player 1 only: player 2 uses the WiVRn runtime its server runs ($WIVRN_JSON)."
	else
		echo ">> XR_RUNTIME_JSON=$XR_RUNTIME_JSON is for player 1 only: players 2-$SEATS use the WiVRn runtime their servers run ($WIVRN_JSON)."
	fi
fi
if [ "$RUNTIME" = "wivrn" ] && [ -z "${XR_RUNTIME_JSON:-}" ]; then
	if [ -n "$WIVRN_JSON" ]; then
		export XR_RUNTIME_JSON="$WIVRN_JSON"
	else
		echo "!! WiVRn OpenXR runtime manifest not found: VR will NOT start this session"
		echo "!! (the emulator only enters VR when a runtime is explicitly selected, so it"
		echo "!! never grabs a stray system runtime by accident). Check that WiVRn is"
		echo "!! installed, then re-run. The game will otherwise run flat."
	fi
fi
[ "$RUNTIME" != "wivrn" ] && export XR_RUNTIME_JSON="$MON_JSON"

echo ">> Launching..."
AUDIO_ON=0
if [ "$AUDIO_MODE" != "pc" ] && audio_check; then
	audio_sweep
	AUDIO_ON=1
	case "$AUDIO_MODE" in
		both) audio_say "the game plays on the PC and in the headset (--audio pc or headset to change; log $AUDIO_LOG)." ;;
		headset) audio_say "the game plays in the headset only (the PC while no headset is connected; log $AUDIO_LOG)." ;;
	esac
fi
P1_OPTS=()
PN_OPTS=()
PN_ENV=()
if [ "$RUNTIME" != "wivrn" ]; then
	if mon_in_flatpak "$MON_PREFIX"; then
		mesa_opts "$MON_PREFIX"
		P1_OPTS+=(--env=XR_RUNTIME_JSON="$MON_JSON" "${MESA_OPTS[@]}")
	else
		P1_OPTS+=(--filesystem="$MON_PREFIX:ro" --env=XR_RUNTIME_JSON="$MON_JSON")
	fi
elif [ -n "${XR_RUNTIME_JSON:-}" ]; then
	P1_OPTS+=("--env=XR_RUNTIME_JSON=$XR_RUNTIME_JSON")
fi
if [ -n "$WIVRN_JSON" ]; then
	PN_OPTS+=("--env=XR_RUNTIME_JSON=$WIVRN_JSON")
	PN_ENV+=(env "XR_RUNTIME_JSON=$WIVRN_JSON")
fi
EMU_ARGS=(--vr)
P1_GLASSES=()
[ "${RUNTIME:-}" = penguinlens ] && P1_GLASSES=(--vr-glasses)
EMU_ARGS+=("${P1_GLASSES[@]}")
session_pad_root() {
	local conf root tmp secs="" n keep=0
	[ "$SEAT_AUDIO_ON" = 1 ] || pad_profile_taps || [ "$SEATS" -ge 3 ] || return 0
	conf=$(user_conf)
	[ -f "$conf/PenguinScreen2/inis/PenguinScreen2.ini" ] || { echo "!! Player 1's settings were not found ($conf/PenguinScreen2/inis/PenguinScreen2.ini)." >&2; return 1; }
	root=$(sk_session_root "$conf/PenguinScreen2-players")
	mkdir -p "$root/PenguinScreen2/inis" || return 1
	if [ -z "$PAD_PROFILE" ]; then
		keep=1
	elif pad_profile_taps && user_multitap_on; then
		for n in $(seq 2 "$SEATS"); do secs="$secs $((n + 1)):${PAD_OF[$n]:-$((n - 1))}"; done
	else
		secs=" 2:${PAD_OF[2]:-1}"
	fi
	tmp=$(mktemp "$root/PenguinScreen2/inis/.PenguinScreen2.ini.XXXXXX") || return 1
	if awk -v p1="$conf/PenguinScreen2" -v secs="$secs" -v sdl1="${PAD_OF[1]:-0}" -v keep="$keep" '
		BEGIN {
			n = split("Bios:bios Cheats:cheats Patches:patches Covers:covers GameSettings:gamesettings UserResources:resources Textures:textures InputProfiles:inputprofiles VRProfiles:vrprofiles MemoryCards:memcards Cache:cache Savestates:sstates Snapshots:snaps Logs:logs Videos:videos", a, " ")
			for (i = 1; i <= n; i++) { split(a[i], kv, ":"); dir[kv[1]] = kv[2]; order[i] = kv[1] }
			no = n
		}
		function rest(   i, k) { for (i = 1; i <= no; i++) { k = order[i]; if (!(k in seen)) print k " = " p1 "/" dir[k] } }
		/^[[:space:]]*\[/ {
			if (inf) rest()
			inf = ($0 ~ /^[[:space:]]*\[Folders\][[:space:]]*$/)
			inp1 = ($0 ~ /^[[:space:]]*\[Pad1\][[:space:]]*$/)
			skip = !keep && ($0 ~ /^[[:space:]]*\[Pad[2-8]\][[:space:]]*$/)
			if (inf) hadf = 1
			if (!skip) print
			next
		}
		skip { next }
		inf && /=/ {
			k = $0; sub(/[[:space:]]*=.*/, "", k); sub(/^[[:space:]]+/, "", k)
			v = $0; sub(/^[^=]*=[[:space:]]*/, "", v); sub(/[[:space:]]+$/, "", v)
			if (k in dir) { if (v == "") v = dir[k]; if (v !~ /^\//) v = p1 "/" v; print k " = " v; seen[k] = 1; next }
		}
		inp1 && !keep && /=/ { if ($0 !~ /Keyboard\/|Pointer\//) pad1[++np] = $0; line = $0; gsub(/SDL-0\//, "SDL-" sdl1 "/", line); print line; next }
		{ print }
		END {
			if (inf) rest()
			if (!hadf) { print ""; print "[Folders]"; rest() }
			m = split(secs, s, " ")
			for (i = 1; i <= m; i++) {
				split(s[i], sk, ":")
				print ""; print "[Pad" sk[1] "]"
				for (j = 1; j <= np; j++) { line = pad1[j]; gsub(/SDL-0\//, "SDL-" sk[2] "/", line); print line }
			}
		}
	' "$conf/PenguinScreen2/inis/PenguinScreen2.ini" > "$tmp" && mv -f -- "$tmp" "$root/PenguinScreen2/inis/PenguinScreen2.ini"; then
		printf '%s\n' "$root"
		return 0
	fi
	rm -f -- "$tmp"
	return 1
}
if [ "$MODE" = "cast" ]; then
	EMU_ARGS+=(--vr-cast "$(sk_cast_seats "$SEATS")" --vr-seat-dirs "$SEAT_DIRS")
	if [ -n "$SEAT_AUDIO" ]; then
		if [ "$EMU" != "flatpak" ] && SA_D=$(dirname -- "$(readlink -f -- "$(command -v "${EMU_CMD[0]}")")" 2>/dev/null) \
			&& { [ -e "$SA_D/portable.ini" ] || [ -e "$SA_D/portable.txt" ]; }; then
			seat_audio_say "off for this session: a portable build keeps its settings beside the program, so this session's own settings would not reach it; everyone hears the whole game."
		else
			seat_audio_arm "$SEATS"
		fi
	fi
	if [ -n "$PAD_PROFILE" ] || [ "$SEAT_AUDIO_ON" = 1 ]; then
		if ! SESSION_ROOT=$(session_pad_root); then
			if [ -z "$PAD_PROFILE" ]; then
				SESSION_ROOT=""
				seat_audio_disarm
				seat_audio_say "off for this session: the session's own settings could not be made; everyone hears the whole game."
			else
				[ "$SEAT_AUDIO_ON" = 1 ] && seat_audio_disarm
				echo "!! The session's data root could not be prepared; nothing was started."
				stop_started 2>/dev/null
				exit 1
			fi
		fi
		if [ -n "$SESSION_ROOT" ] && [ "$SEAT_AUDIO_ON" = 1 ]; then
			if seat_audio_write_ini "$SESSION_ROOT/PenguinScreen2/inis/PenguinScreen2.ini" "$(seat_audio_names "$SEATS")"; then
				seat_audio_say "on: player 1-$SEATS each hear their own output of the game in their own headset; the PC plays the whole game (log $AUDIO_LOG)."
			else
				seat_audio_disarm
				seat_audio_say "off for this session: the session's settings could not be written; everyone hears the whole game."
			fi
		elif [ "$SEAT_AUDIO_ON" = 1 ]; then
			seat_audio_disarm
			seat_audio_say "off for this session: the session's own settings could not be made; everyone hears the whole game."
		fi
		if [ -n "$SESSION_ROOT" ]; then
			EMU_ARGS+=(-datapath "$SESSION_ROOT")
			if [ -z "$PAD_PROFILE" ]; then
				echo ">> $SEATS players in one game, from this session's own settings ($SESSION_ROOT); yours are not changed."
			elif ! pad_profile_taps; then
				echo ">> $SEATS players in one game, from this session's own settings ($SESSION_ROOT); yours are not changed. $(basename -- "$PAD_PROFILE") declares no multitap: player 2 is on pad 2A, players 3-$SEATS have no pad."
			elif user_multitap_on; then
				echo ">> $(basename -- "$PAD_PROFILE") declares a multitap on port 1: players 1-$SEATS are on pads 1A-1$(printf '%s' ABCD | cut -c"$SEATS"), from this session's own settings ($SESSION_ROOT); yours are not changed."
			else
				echo ">> $(basename -- "$PAD_PROFILE") declares a multitap on port 1, but your multitap setting is off: players 1-2 are on pads 1A and 2A$([ "$SEATS" -gt 2 ] && printf '; players 3-%s have no pad' "$SEATS"), from this session's own settings ($SESSION_ROOT); yours are not changed. Turn on the multitap on port 1 in the controller settings for up to 4 players."
			fi
		fi
	fi
	[ -n "$WIVRN_JSON" ] && EMU_ARGS+=(--vr-seat-jsons "$(sk_join_repeat "$WIVRN_JSON" $((SEATS - 1)))")
	if [ "$NGPU" -gt 1 ] && [ "${#WIVRN_ENV[@]}" -gt 0 ]; then
		if [ "$RUNTIME" != "wivrn" ]; then
			echo ">> GPU: the game is not pinned (player 1's $(runtime_label "$RUNTIME") headset shares its process); player 2's runtime picks its own GPU."
		elif [ "$EMU" != "flatpak" ]; then
			echo ">> GPU: the game is not pinned (PSCREEN2_EXE runs outside the flatpak, where the servers' driver path does not apply)."
		else
			P1_OPTS+=("${WIVRN_ENV[@]}")
			echo ">> GPU: the game is pinned to the WiVRn servers' GPU (cast: it drives player 2's seat too)."
		fi
	fi
fi
launch_player1() {
	local rc
	if mon_stop_at_end; then
		trap 'monado_interrupted 130' INT
		trap 'monado_interrupted 129' HUP
		trap 'monado_interrupted 143' TERM
		"$@"
		rc=$?
		echo ">> The game closed (exit $rc); stopping the Monado service this launch started."
		monado_stop_started
		exit "$rc"
	fi
	exec "$@"
}

if [ "$MODE" = "separate" ]; then
	seed_player() {
		local root tmp
		root="$PLAYERS_BASE/player$1/PenguinScreen2"
		mkdir -p "$root/inis" || return 1
		tmp=$(mktemp "$root/inis/.PenguinScreen2.ini.XXXXXX") || return 1
		if awk -v p1="$P1_ROOT" -v sdl="${PAD_OF[$1]:-}" '
			BEGIN {
				n = split("Bios:bios Cheats:cheats Patches:patches Covers:covers GameSettings:gamesettings UserResources:resources Textures:textures InputProfiles:inputprofiles VRProfiles:vrprofiles", a, " ")
				for (i = 1; i <= n; i++) { split(a[i], kv, ":"); share[kv[1]] = kv[2]; order[++no] = kv[1] }
				n = split("MemoryCards:memcards Cache:cache Savestates:sstates Snapshots:snaps Logs:logs Videos:videos", a, " ")
				for (i = 1; i <= n; i++) { split(a[i], kv, ":"); own[kv[1]] = kv[2]; order[++no] = kv[1] }
			}
			function rest(   i, k) {
				for (i = 1; i <= no; i++) {
					k = order[i]
					if (k in seen) continue
					if (k in own) print k " = " own[k]; else print k " = " p1 "/" share[k]
				}
			}
			/^[[:space:]]*\[/ {
				if (inf) rest()
				inf = ($0 ~ /^[[:space:]]*\[Folders\][[:space:]]*$/)
				inp = ($0 ~ /^[[:space:]]*\[Pad1\][[:space:]]*$/)
				if (inf) hadf = 1
				print; next
			}
			inf && /=/ {
				k = $0; sub(/[[:space:]]*=.*/, "", k); sub(/^[[:space:]]+/, "", k)
				v = $0; sub(/^[^=]*=[[:space:]]*/, "", v); sub(/[[:space:]]+$/, "", v)
				if (k in own) { print k " = " own[k]; seen[k] = 1; next }
				if (k in share) {
					if (v == "") v = share[k]
					if (v !~ /^\//) v = p1 "/" v
					print k " = " v; seen[k] = 1; next
				}
			}
			inp && sdl != "" { gsub(/SDL-0\//, "SDL-" sdl "/") }   # port 1: the controller of this player
			{ print }
			END { if (inf) rest(); if (!hadf) { print ""; print "[Folders]"; rest() } }
		' "$P1_ROOT/inis/PenguinScreen2.ini" > "$tmp" && mv -f -- "$tmp" "$root/inis/PenguinScreen2.ini"; then
			return 0
		fi
		rm -f -- "$tmp"
		return 1
	}
	game_args() {
		GAME_PRE=()
		GAME_ARGS=(-- "$1")
		if [ "$EMU" = "flatpak" ]; then
			case "$1" in
				"$HOME/PS2-Games/"*) ;;
				*) GAME_PRE=(--file-forwarding); GAME_ARGS=(-- @@ "$1" @@) ;;
			esac
		fi
	}
	for n in $(seq "$SEATS" -1 2); do
		game_args "${GAMES[$((n - 1))]}"
		log="$HOME/penguinscreen2-seat$n.log"
		echo ">> Player $n: starting $(basename "${GAMES[$((n - 1))]}")..."
		if ! seed_player "$n"; then
			echo "!! Player $n's data root could not be prepared ($PLAYERS_BASE/player$n)."
			stop_started
			echo "!! Player 1's game was not started."
			exit 1
		fi
		AUDIO_ENV=()
		[ "$AUDIO_ON" = 1 ] && audio_game_start "p$n" "$$" "$AUDIO_DIR/p$n.game" "$n"
		audio_opts
		if [ "$EMU" = "flatpak" ]; then
			setsid nohup flatpak run "${PN_OPTS[@]}" "${AUDIO_OPTS[@]}" "${GAME_PRE[@]}" "$APP_ID" \
				-datapath "$PLAYERS_BASE/player$n" \
				--vr-seat "$n" --vr-seat-dirs "$SEAT_DIRS" "${GAME_ARGS[@]}" \
				> "$log" 2>&1 < /dev/null &
		else
			setsid nohup "${PN_ENV[@]}" "${AUDIO_PRE[@]}" "${EMU_CMD[@]}" -datapath "$PLAYERS_BASE/player$n" \
				--vr-seat "$n" --vr-seat-dirs "$SEAT_DIRS" "${GAME_ARGS[@]}" \
				> "$log" 2>&1 < /dev/null &
		fi
		pid=$!
		[ "$AUDIO_ON" = 1 ] && echo "$pid" > "$AUDIO_DIR/p$n.game"
		STARTED+=("$pid:emulator:$n")
		echo "$pid" >> "$LAUNCH_LOCK"
		for _ in 1 2 3 4 5 6; do
			kill -0 "$pid" 2>/dev/null || break
			sleep 0.5
		done
		if ! kill -0 "$pid" 2>/dev/null; then
			echo "!! Player $n's emulator stopped right away: last lines of $log:"
			tail -n 8 "$log" 2>/dev/null | sed 's/^/!!   /'
			stop_started
			echo "!! Player 1's game was not started."
			exit 1
		fi
		echo ">> Player $n: running (pid $pid; log $log)."
	done
	game_args "${GAMES[0]}"
	echo ">> Player 1: starting $(basename "${GAMES[0]}")..."
	AUDIO_ENV=()
	[ "$AUDIO_ON" = 1 ] && audio_game_start p1 "$$" "" 1
	audio_opts
	if [ "$EMU" = "flatpak" ]; then
		launch_player1 flatpak run "${P1_OPTS[@]}" "${AUDIO_OPTS[@]}" "${GAME_PRE[@]}" "$APP_ID" --vr "${P1_GLASSES[@]}" "${GAME_ARGS[@]}"
	else
		launch_player1 "${AUDIO_PRE[@]}" "${EMU_CMD[@]}" --vr "${P1_GLASSES[@]}" "${GAME_ARGS[@]}"
	fi
fi

if [ "$MODE" = "cast" ]; then seat_watch "$$" < /dev/null & fi
AUDIO_ENV=()
if [ "$AUDIO_ON" = 1 ]; then
	# shellcheck disable=SC2046 # one word per player
	if [ "$MODE" = "cast" ] && [ "$SEAT_AUDIO_ON" = 1 ]; then
		AUDIO_NO_HS=1 audio_game_start p1 "$$" "" $(seq 1 "$SEATS")
		seat_audio_watch "$SEATS" "$$"
	elif [ "$MODE" = "cast" ]; then audio_game_start p1 "$$" "" $(seq 1 "$SEATS"); else audio_game_start p1 "$$" "" 1; fi
fi
audio_opts
if [ "$EMU" = "flatpak" ]; then
	launch_player1 flatpak run "${P1_OPTS[@]}" "${AUDIO_OPTS[@]}" "$APP_ID" "${EMU_ARGS[@]}"
else
	launch_player1 "${AUDIO_PRE[@]}" "${EMU_CMD[@]}" "${EMU_ARGS[@]}"
fi
