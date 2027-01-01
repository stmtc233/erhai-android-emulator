#!/bin/sh
# cold.sh LOG NAME TIMES EMULATOR [EMULATOR OPTIONS...]: TIMES cold boots, each with the app test and a power off; stops at the first failure.
# Every boot is its own run.sh entry, with the free and wired memory around it and the driver's number of runs.
cd "$(dirname "$0")"
log=$1 name=$2 times=$3 emulator=$4; shift 4
panics=$(ls /Library/Logs/DiagnosticReports 2>/dev/null | grep -c -i panic)
n=1
while [ $n -le "$times" ]; do
  out=$(./run.sh "$log" ./avd.py "$name$n" --plain --cold --check --secs 200 --emulator "$emulator" -- "$@") || { echo "$out" | tail -12; echo "FAIL at boot $n of $times"; exit 1; }
  echo "$n: $(echo "$out" | awk '/ s  boot completed/{b=$1} /power off: rc/{o=$7" "$8} /^uptime/{u=$0} /^kernel/{k=$3" "$4" "$5" "$6" "$7" "$8} END{print "boot " b " s, power off " o "| " u " | " k}')"
  n=$((n + 1))
done
echo "PASS: $times boots; new panics: $(($(ls /Library/Logs/DiagnosticReports 2>/dev/null | grep -c -i panic) - panics))"
