#!/bin/sh
# Register the installed C++ collector for this login account.
set -eu
umask 077
: "${TRAFFIC_STORAGE:?Set TRAFFIC_STORAGE to the same absolute directory as Compose}"
bin=${1:?Pass the absolute path to the compiled collector}
port=${TRAFFIC_PORT:-19791}
case "$bin:$TRAFFIC_STORAGE" in /*:/*) ;; *) echo "Use absolute paths" >&2; exit 2;; esac
test -x "$bin" && test -r "$TRAFFIC_STORAGE/ingest.key" || { echo "Collector or key missing" >&2; exit 2; }
label=io.github.qinbatista.traffic-monitor
domain=gui/$(id -u)
plist="$HOME/Library/LaunchAgents/$label.plist"
if [ -e "$plist" ] || launchctl print "$domain/$label" >/dev/null 2>&1; then
  echo "An agent is already configured. Stop it before replacing its settings." >&2
  exit 1
fi
agent="$HOME/Library/Application Support/TrafficMonitor"
mkdir -p "$HOME/Library/LaunchAgents" "$agent"
chmod 700 "$agent"
install -m 700 "$bin" "$agent/collector"
install -m 600 "$TRAFFIC_STORAGE/ingest.key" "$agent/ingest.key"
plutil -create xml1 "$plist"
plutil -insert Label -string "$label" "$plist"
plutil -insert ProgramArguments -array "$plist"
plutil -insert ProgramArguments.0 -string "$agent/collector" "$plist"
plutil -insert ProgramArguments.1 -string "$port" "$plist"
plutil -insert ProgramArguments.2 -string "$agent/ingest.key" "$plist"
plutil -insert RunAtLoad -bool YES "$plist"
plutil -insert KeepAlive -bool YES "$plist"
plutil -insert ThrottleInterval -integer 15 "$plist"
plutil -lint "$plist"
launchctl bootstrap "$domain" "$plist"
launchctl print "$domain/$label" | grep 'state =' | head -1
