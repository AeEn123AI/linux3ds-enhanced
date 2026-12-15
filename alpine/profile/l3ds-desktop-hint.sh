# linux3ds-enhanced: show desktop install hint on interactive ash logins
# while no graphical desktop is installed.
case "$-" in
	*i*)
		if [ ! -f /etc/linux3ds-desktop ] &&
		   ! command -v xfwm4 >/dev/null 2>&1 &&
		   ! command -v icewm >/dev/null 2>&1; then
			printf '\nWant a desktop? Run: l3ds-desktop xfce   (or: l3ds-desktop icewm)\n\n'
		fi
		;;
esac
