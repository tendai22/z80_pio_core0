#ifndef BOOT_MONITOR_H
#define BOOT_MONITOR_H

// Core1 only. Z80 held in RESET, clock stopped.
// Core0 must continuously poll CDC and floppy services.
// Returns after successfully loading LBA 0 into mem[0x0000].
void boot_monitor_run(void);

#endif // BOOT_MONITOR_H
