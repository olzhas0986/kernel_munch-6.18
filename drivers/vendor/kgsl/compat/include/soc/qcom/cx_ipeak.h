/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _SPECTRA_CX_IPEAK_H
#define _SPECTRA_CX_IPEAK_H
struct cx_ipeak_client;
struct device_node;
static inline struct cx_ipeak_client *cx_ipeak_register(struct device_node *np, const char *name)
{
	return NULL;
}
static inline int cx_ipeak_update(struct cx_ipeak_client *c, bool vote)
{
	return 0;
}
static inline struct cx_ipeak_client *cx_ipeak_victim_register(const char *name, void (*cb)(int), void *data)
{
	return NULL;
}
static inline void cx_ipeak_victim_unregister(struct cx_ipeak_client *c) { }
static inline void cx_ipeak_unregister(struct cx_ipeak_client *c) { }
#endif
