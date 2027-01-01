#!/bin/sh
# run.sh LOG PROGRAM ARGS...: runs one test (target/PROGRAM, or PROGRAM itself if it has a slash), appends its output, the memory before and after, and the driver's kernel messages to
# docs/evidence/LOG. Fails when the test does, or when the driver or the kernel reports trouble.
cd "$(dirname "$0")"
log=../../docs/evidence/$1; shift
mem() { vm_stat | awk '/page size/{p=$8} /Pages free/{f=$3} /wired down/{w=$4} END{printf "free %.0f MiB, wired %.0f MiB", f*p/1048576, w*p/1048576}'; }
case $1 in */*) ;; *) program=target/$1; shift; set -- "./$program" "$@" ;; esac
since=$(date '+%Y-%m-%d %H:%M:%S')
before=$(mem)
out=$("$@" 2>&1); rc=$?
after=$(mem)
sleep 1
kernel=$(/usr/bin/log show --start "$since" --style compact --predicate 'process == "kernel" AND eventMessage CONTAINS "Sm8750Gunyah"' 2>/dev/null | grep -v '^Timestamp' | sed -E 's/^.*\(Sm8750Gunyah\) //')
bad=$(echo "$kernel" | grep -vE '^$|MiB in [0-9]+ runs$')
{
  echo "=== $since  program=$(basename "$1")"
  echo "$out"
  echo "rc=$rc | before: $before | after: $after"
  echo "kernel: $(echo "$kernel" | grep -c 'MiB in') machines; other driver messages: ${bad:-none}"
  echo
} | tee -a "$log"
[ -z "$bad" ] || { echo "STOP: $bad"; exit 3; }
exit $rc
