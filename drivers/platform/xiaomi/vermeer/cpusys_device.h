/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef VERMEER_CPUSYS_DEVICE_H
#define VERMEER_CPUSYS_DEVICE_H

int cpusys_device_register(void);
int cpusys_prepare(void);
void cpusys_abandon(void);
int cpusys_wait_run(void);
void cpusys_boot_complete(int rc);
void cpusys_guest_exited(void);

#endif
