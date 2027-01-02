#!/bin/bash
# Launch the player on the headset from claude-admin, always from a clean start
# (singleTask would otherwise swallow new settings).
#   android/tools/run.sh                       # use vrkey.conf on the headset
#   android/tools/run.sh -e tol 55 -e fill 6   # override anything for one run
set -euo pipefail
DEV=${VRKEY_DEV:-192.168.1.139:5555}
adb connect "$DEV" >/dev/null 2>&1 || true
adb -s "$DEV" shell am force-stop com.walkerpad.vrkey
adb -s "$DEV" logcat -c
adb -s "$DEV" shell am start -n com.walkerpad.vrkey/.MainActivity "$@" >/dev/null
echo "started; following log (ctrl-c to stop)"
exec adb -s "$DEV" logcat -s vrkey
