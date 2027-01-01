#!/bin/sh
# repeat.sh LOG TIMES MIB "VCPUS...": boots to user space TIMES times each with poweroff (smc) and reboot (hvc); stops at the first
# failure, except that memory the driver could not get, before any machine existed, is counted and tried again 20 s later.
short=0
for vcpus in $4; do
  for end in "smc poweroff" "hvc reboot"; do
    n=0
    while [ $n -lt "$2" ]; do
      if out=$("$(dirname "$0")/run.sh" "$1" linux target/linux-files "$3" "$vcpus" $end quiet disk); then
        n=$((n + 1))
      elif echo "$out" | grep -q 'cannot allocate guest memory' && [ $short -lt 20 ]; then
        short=$((short + 1))
        sleep 20
      else
        echo "failed: $vcpus vCPUs, $end, run $((n + 1)); allocations refused so far: $short"
        exit 1
      fi
    done
    echo "$vcpus vCPUs, $end: $n of $n; allocations refused so far: $short"
  done
done
