#!/usr/bin/env bash
# Start script to automate website and motor control daemon startup on BeagleY-AI
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"
PWM_DIR="/dev/hat/pwm/GPIO13"

mkdir -p "$PROJECT_DIR/logs"

if [[ ! -e "$PWM_DIR/period" ]]; then
    echo "Exporting PWM on HAT pin 33 (GPIO13)..."
    beagle-pwm-export --pin hat-33
fi

echo 0 > "$PWM_DIR/enable"
echo 1000000 > "$PWM_DIR/period"
echo 0 > "$PWM_DIR/duty_cycle"

"$PROJECT_DIR/proj351" &
DAEMON_PID=$!
trap 'kill "$DAEMON_PID" 2>/dev/null || true' EXIT

sleep 0.5
cd "$PROJECT_DIR"
exec python3 server.py