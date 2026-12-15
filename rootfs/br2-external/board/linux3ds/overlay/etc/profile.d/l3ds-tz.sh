# Apply configured timezone for interactive & login shells.
# Linux keeps UTC internally; TZ controls local display time in musl.
if [ -r /run/linux3ds/tz.env ]; then
	. /run/linux3ds/tz.env
elif [ -r /etc/linux3ds-tz ]; then
	TZ=$(tr -d '\r\n' < /etc/linux3ds-tz)
	[ -n "$TZ" ] && export TZ
fi
