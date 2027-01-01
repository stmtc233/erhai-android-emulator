// What host and guest share, at 0x80200000. src/bin/irq.rs has the same layout.
typedef unsigned long u64;
typedef unsigned int u32;
struct shared {
  u64 mode, dist, redist, vcpus, hvc, action;   // the host's, before the start
  u64 irqs;                                     // enabled: INTIDs 32 .. 32 + irqs
  u64 ready, stop;
  u64 cmd, cmd_arg, cmd_done;                   // the host raises cmd, the guest answers with the same number in cmd_done
  u64 hold, held, release;                      // an ISR waits between IAR and EOIR
  u64 posted, seen;                             // one doorbell's sequence
  u64 taken[128];                               // ISRs for each INTID
  u64 on_cpu[8];
  u64 dev_posted[16], dev_handled[16];
  u64 passes, empty;                            // of the INTx handler
  u64 routes;                                   // changes of the affinity
  u64 echoes, echo_errors;
  u64 psci_version, cpu_on;
};
