// SPDX-License-Identifier: GPL-2.0-only
/*
 * munch 6.18: 4.19 subsystem_get/subsys_notif API implemented on upstream
 * remoteproc (qcom_q6v5_pas) and qcom_common SSR notifiers.
 */
#include <linux/module.h>
#include <linux/of.h>
#include <linux/slab.h>
#include <linux/remoteproc.h>
#include <linux/remoteproc/qcom_rproc.h>
#include <soc/qcom/subsystem_restart.h>

static const char *subsys_compat(const char *name)
{
	if (!strcmp(name, "adsp"))
		return "qcom,sm8250-adsp-pas";
	if (!strcmp(name, "modem"))
		return "qcom,sm8250-mpss-pas";
	if (!strcmp(name, "cdsp"))
		return "qcom,sm8250-cdsp-pas";
	return NULL;
}

static const char *subsys_ssr_name(const char *name)
{
	if (!strcmp(name, "adsp"))
		return "lpass";
	if (!strcmp(name, "modem"))
		return "mpss";
	return name;
}

static struct rproc *subsys_rproc(const char *name)
{
	const char *compat = subsys_compat(name);
	struct device_node *np;
	struct rproc *rproc;

	if (!compat)
		return ERR_PTR(-ENODEV);
	np = of_find_compatible_node(NULL, NULL, compat);
	if (!np)
		return ERR_PTR(-ENODEV);
	if (!of_device_is_available(np)) {
		of_node_put(np);
		return ERR_PTR(-ENODEV);
	}
	rproc = rproc_get_by_phandle(np->phandle);
	of_node_put(np);
	return rproc ? rproc : ERR_PTR(-EPROBE_DEFER);
}

void *subsystem_get_with_fwname(const char *name, const char *fw_name)
{
	struct rproc *rproc = subsys_rproc(name);
	int ret;

	if (IS_ERR(rproc))
		return rproc;
	if (fw_name && *fw_name) {
		char fw[64];

		snprintf(fw, sizeof(fw), "%s.mdt", fw_name);
		rproc_set_firmware(rproc, fw);
	}
	ret = rproc_boot(rproc);
	if (ret) {
		rproc_put(rproc);
		return ERR_PTR(ret);
	}
	return rproc;
}
EXPORT_SYMBOL(subsystem_get_with_fwname);

void *subsystem_get(const char *name)
{
	return subsystem_get_with_fwname(name, NULL);
}
EXPORT_SYMBOL(subsystem_get);

void subsystem_put(void *subsystem)
{
	struct rproc *rproc = subsystem;

	if (IS_ERR_OR_NULL(rproc))
		return;
	rproc_shutdown(rproc);
	rproc_put(rproc);
}
EXPORT_SYMBOL(subsystem_put);

int subsystem_restart_dev(struct subsys_device *dev)
{
	struct rproc *rproc = (struct rproc *)dev;

	if (IS_ERR_OR_NULL(rproc))
		return -EINVAL;
	rproc_report_crash(rproc, RPROC_FATAL_ERROR);
	return 0;
}
EXPORT_SYMBOL(subsystem_restart_dev);

int subsystem_restart(const char *name)
{
	struct rproc *rproc = subsys_rproc(name);

	if (IS_ERR(rproc))
		return PTR_ERR(rproc);
	rproc_report_crash(rproc, RPROC_FATAL_ERROR);
	rproc_put(rproc);
	return 0;
}
EXPORT_SYMBOL(subsystem_restart);

/* ---- SSR notifier translation ---- */
struct subsys_notif_wrap {
	struct notifier_block nb;
	struct notifier_block *client;
	void *handle;
	struct list_head list;
};

static LIST_HEAD(wraps);
static DEFINE_MUTEX(wraps_lock);

static int subsys_notif_tramp(struct notifier_block *nb, unsigned long code,
			      void *data)
{
	struct subsys_notif_wrap *w = container_of(nb, struct subsys_notif_wrap, nb);
	struct qcom_ssr_notify_data *ssr = data;
	struct notif_data nd = { .crashed = ssr ? ssr->crashed : false };
	unsigned long ev;

	switch (code) {
	case QCOM_SSR_BEFORE_POWERUP:
		ev = SUBSYS_BEFORE_POWERUP;
		break;
	case QCOM_SSR_AFTER_POWERUP:
		ev = SUBSYS_AFTER_POWERUP;
		break;
	case QCOM_SSR_BEFORE_SHUTDOWN:
		ev = SUBSYS_BEFORE_SHUTDOWN;
		break;
	case QCOM_SSR_AFTER_SHUTDOWN:
		ev = SUBSYS_AFTER_SHUTDOWN;
		break;
	default:
		return NOTIFY_DONE;
	}
	return w->client->notifier_call(w->client, ev, &nd);
}

void *subsys_notif_register_notifier(const char *subsys_name,
				     struct notifier_block *nb)
{
	struct subsys_notif_wrap *w = kzalloc(sizeof(*w), GFP_KERNEL);
	void *h;

	if (!w)
		return ERR_PTR(-ENOMEM);
	w->client = nb;
	w->nb.notifier_call = subsys_notif_tramp;
	w->nb.priority = nb->priority;
	h = qcom_register_ssr_notifier(subsys_ssr_name(subsys_name), &w->nb);
	if (IS_ERR(h)) {
		kfree(w);
		return h;
	}
	w->handle = h;
	mutex_lock(&wraps_lock);
	list_add(&w->list, &wraps);
	mutex_unlock(&wraps_lock);
	return h;
}
EXPORT_SYMBOL(subsys_notif_register_notifier);

int subsys_notif_unregister_notifier(void *subsys_handle,
				     struct notifier_block *nb)
{
	struct subsys_notif_wrap *w, *t;
	int ret = -ENOENT;

	mutex_lock(&wraps_lock);
	list_for_each_entry_safe(w, t, &wraps, list) {
		if (w->client == nb && w->handle == subsys_handle) {
			list_del(&w->list);
			ret = qcom_unregister_ssr_notifier(w->handle, &w->nb);
			kfree(w);
			break;
		}
	}
	mutex_unlock(&wraps_lock);
	return ret;
}
EXPORT_SYMBOL(subsys_notif_unregister_notifier);

void *subsys_notif_add_subsys(const char *n) { return NULL; }
int subsys_notif_queue_notification(void *h, enum subsys_notif_type t, void *d) { return 0; }
void *subsys_get_early_notif_info(const char *n) { return NULL; }
int subsys_register_early_notifier(const char *n, enum early_subsys_notif_type t,
				   void (*cb)(void *), void *d) { return -EOPNOTSUPP; }
int subsys_unregister_early_notifier(const char *n, enum early_subsys_notif_type t) { return -EOPNOTSUPP; }
void send_early_notifications(void *h) { }
