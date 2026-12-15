# Shared helpers for the linux3ds-enhanced init scripts (busybox ash).
SD=/mnt/sd
SDL=$SD/linux
STATE=/run/linux3ds
mkdir -p "$STATE"
[ -r "$STATE/tz.env" ] && . "$STATE/tz.env"

# Log dir of this boot (set by S05sd), falls back to RAM if no SD card.
LOGDIR=$(cat "$STATE/logdir" 2>/dev/null || echo /run/linux3ds/nolog)
mkdir -p "$LOGDIR" 2>/dev/null

ts()  { cut -d' ' -f1 /proc/uptime; }
log() { echo "[$(ts)] $*" >> "$LOGDIR/wifi.log"; }
# say: log + show on the top screen
say() { log "$*"; echo "[3ds-wifi] $*" > /dev/console; }
# run a command, log it and its output (stdout+stderr), keep its exit code
run() {
	log "\$ $*"
	"$@" >> "$LOGDIR/wifi.log" 2>&1
	local rc=$?
	[ $rc = 0 ] || log "  -> exit $rc"
	return $rc
}
# section header in the log
sect() { echo "" >> "$LOGDIR/wifi.log"; log "===== $* ====="; }

# Read KEY=VALUE settings from /linux/config.txt (CRLF safe, no eval).
cfg() {
	local key=$1 def=$2 v=""
	if [ -f "$SDL/config.txt" ]; then
		v=$(tr -d '\r' < "$SDL/config.txt" | sed -n "s/^[[:space:]]*$key[[:space:]]*=[[:space:]]*//p" | tail -n1)
		v=${v%%#*}				# inline comment
		v=$(echo "$v" | sed 's/[[:space:]]*$//')	# trailing blanks
		v=${v%\"}; v=${v#\"}
	fi
	echo "${v:-$def}"
}

result() { echo "$1=$2" >> "$STATE/results"; log "RESULT $1=$2"; }
