#!/bin/sh
# run.sh LOG PROGRAM ARGS...: runs one test (target/PROGRAM, or PROGRAM itself if it has a slash), appends its output, the memory before and after, and the driver's kernel messages to
# docs/evidence/LOG. Fails when the test does, or when the driver or the kernel reports trouble.
cd "$(dirname "$0")"
log=../../docs/evidence/$1; shift
mem() { vm_stat | awk '/page size/{p=$8} /Pages free/{f=$3} /wired down/{w=$4} END{printf "free %.0f MiB, wired %.0f MiB", f*p/1048576, w*p/1048576}'; }
case $1 in */*) ;; *) program=target/$1; shift; set -- "./$program" "$@" ;; esac
since=$(date '+%Y-%m-%d %H:%M:%S')
before=$(mem)
# Read while the test runs: these messages stay in memory only, and after some minutes log show no longer finds them.
live=$(mktemp) || exit 1
/usr/bin/log stream --style compact --predicate 'process == "kernel" AND (eventMessage CONTAINS "Sm8750Gunyah" OR eventMessage CONTAINS "vm_page_find_contiguous")' >"$live" 2>/dev/null & stream=$!
trap 'kill $stream 2>/dev/null; rm -f "$live"' EXIT
sleep 1
out=$("$@" 2>&1); rc=$?
after=$(mem)
sleep 2
{ kill $stream; wait $stream; } 2>/dev/null
kernel=$(grep -E '^[0-9]{4}-' "$live" | grep 'Sm8750Gunyah: ' | sed -E 's/^.*Sm8750Gunyah: //')
search=$(grep -o 'vm_page_find_contiguous(num.*' "$live")
bad=$(echo "$kernel" | grep -vE '^$|MiB in [0-9]+ runs$|^memory: 14 ')   # 14 is KERN_ABORTED: a signal, and the program asks again
{
  echo "=== $since  program=$(basename "$1")"
  echo "$out"
  echo "uptime $(( $(date +%s) - $(sysctl -n kern.boottime | sed -E 's/^.* sec = ([0-9]+),.*/\1/') )) s | rc=$rc | before: $before | after: $after"
  [ -z "$search" ] || echo "$search" | awk '{n++; if (n <= 3) print "xnu: " $0; else {l[n % 12] = $0}} END {for (i = (n > 15 ? n - 11 : 4); i <= n; i++) print "xnu: " l[i % 12]; print "xnu: " n " such lines"}'
  echo "kernel: machines: $(echo "$kernel" | grep -E 'MiB in|^memory: 14 ' | tr '\n' ',' | sed 's/,$//'); other driver messages: ${bad:-none}"
  echo
} | tee -a "$log"
[ -z "$bad" ] || { echo "STOP: $bad"; exit 3; }
exit $rc
