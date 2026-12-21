/* munch 6.18: minimal 4.19 subsystem_restart API on top of remoteproc */
#ifndef __SUBSYS_RESTART_H
#define __SUBSYS_RESTART_H
#include <linux/types.h>
#include <soc/qcom/subsystem_notif.h>

struct subsys_device;

struct notif_data {
	bool crashed;
	int enable_ramdump;
	int enable_mini_ramdumps;
	bool no_auth;
	void *pdev;
};

void *subsystem_get(const char *name);
void *subsystem_get_with_fwname(const char *name, const char *fw_name);
void subsystem_put(void *subsystem);
int subsystem_restart(const char *name);
int subsystem_restart_dev(struct subsys_device *dev);
#endif
