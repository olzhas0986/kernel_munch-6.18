/* SPDX-License-Identifier: GPL-2.0 */
#undef TRACE_SYSTEM
#define TRACE_SYSTEM qrtr

#if !defined(_TRACE_QRTR_H) || defined(TRACE_HEADER_MULTI_READ)
#define _TRACE_QRTR_H

#include <linux/qrtr.h>
#include <linux/tracepoint.h>

TRACE_EVENT(qrtr_ns_service_announce_new,

	TP_PROTO(unsigned int service, unsigned int instance,
		 unsigned int node, unsigned int port),

	TP_ARGS(service, instance, node, port),

	TP_STRUCT__entry(
		__field(unsigned int, service)
		__field(unsigned int, instance)
		__field(unsigned int, node)
		__field(unsigned int, port)
	),

	TP_fast_assign(
		__entry->service = service;
		__entry->instance = instance;
		__entry->node = node;
		__entry->port = port;
	),

	TP_printk("advertising new server [%d:%x]@[%d:%d]",
		  __entry->service, __entry->instance, __entry->node,
		  __entry->port
	)
);

TRACE_EVENT(qrtr_ns_service_announce_del,

	TP_PROTO(unsigned int service, unsigned int instance,
		 unsigned int node, unsigned int port),

	TP_ARGS(service, instance, node, port),

	TP_STRUCT__entry(
		__field(unsigned int, service)
		__field(unsigned int, instance)
		__field(unsigned int, node)
		__field(unsigned int, port)
	),

	TP_fast_assign(
		__entry->service = service;
		__entry->instance = instance;
		__entry->node = node;
		__entry->port = port;
	),

	TP_printk("advertising removal of server [%d:%x]@[%d:%d]",
		  __entry->service, __entry->instance, __entry->node,
		  __entry->port
	)
);

TRACE_EVENT(qrtr_ns_server_add,

	TP_PROTO(unsigned int service, unsigned int instance,
		 unsigned int node, unsigned int port),

	TP_ARGS(service, instance, node, port),

	TP_STRUCT__entry(
		__field(unsigned int, service)
		__field(unsigned int, instance)
		__field(unsigned int, node)
		__field(unsigned int, port)
	),

	TP_fast_assign(
		__entry->service = service;
		__entry->instance = instance;
		__entry->node = node;
		__entry->port = port;
	),

	TP_printk("add server [%d:%x]@[%d:%d]",
		  __entry->service, __entry->instance, __entry->node,
		  __entry->port
	)
);

TRACE_EVENT(qrtr_ns_message,

	TP_PROTO(const char * const ctrl_pkt_str, __u32 sq_node, __u32 sq_port),

	TP_ARGS(ctrl_pkt_str, sq_node, sq_port),

	TP_STRUCT__entry(
		__string(ctrl_pkt_str, ctrl_pkt_str)
		__field(__u32, sq_node)
		__field(__u32, sq_port)
	),

	TP_fast_assign(
		__assign_str(ctrl_pkt_str);
		__entry->sq_node = sq_node;
		__entry->sq_port = sq_port;
	),

	TP_printk("%s from %d:%d",
		  __get_str(ctrl_pkt_str), __entry->sq_node, __entry->sq_port
	)
);

/*
 * One packet on a QRTR endpoint: received (rx), sent (tx) or received and dropped
 * (drop: no such port or a full socket). For data packets the first bytes of the
 * payload are the QMI header: type, transaction id, message id, length.
 */
TRACE_EVENT(qrtr_pkt,

	TP_PROTO(char dir, unsigned int type, unsigned int src_node, unsigned int src_port,
		 unsigned int dst_node, unsigned int dst_port, unsigned int size,
		 bool confirm_rx, const void *payload, unsigned int plen),

	TP_ARGS(dir, type, src_node, src_port, dst_node, dst_port, size, confirm_rx,
		payload, plen),

	TP_STRUCT__entry(
		__field(char, dir)
		__field(unsigned int, type)
		__field(unsigned int, src_node)
		__field(unsigned int, src_port)
		__field(unsigned int, dst_node)
		__field(unsigned int, dst_port)
		__field(unsigned int, size)
		__field(bool, confirm_rx)
		__field(u8, qmi_type)
		__field(u16, qmi_txn)
		__field(u16, qmi_msg)
		/* the QMI TLVs too, to see what the stock daemons ask the modem */
		__dynamic_array(u8, data, min(plen, 160U))
	),

	TP_fast_assign(
		const u8 *p = payload;

		__entry->dir = dir;
		__entry->type = type;
		__entry->src_node = src_node;
		__entry->src_port = src_port;
		__entry->dst_node = dst_node;
		__entry->dst_port = dst_port;
		__entry->size = size;
		__entry->confirm_rx = confirm_rx;
		__entry->qmi_type = plen >= 7 ? p[0] : 0xff;
		__entry->qmi_txn = plen >= 7 ? p[1] | p[2] << 8 : 0;
		__entry->qmi_msg = plen >= 7 ? p[3] | p[4] << 8 : 0;
		memcpy(__get_dynamic_array(data), payload, __get_dynamic_array_len(data));
	),

	TP_printk("%s type=%u %u:%x->%u:%x size=%u%s qmi=%u/%u/0x%04x %s",
		  __entry->dir == 'r' ? "rx" : __entry->dir == 't' ? "tx" : "DROP",
		  __entry->type, __entry->src_node, __entry->src_port,
		  __entry->dst_node, __entry->dst_port, __entry->size,
		  __entry->confirm_rx ? " confirm" : "",
		  __entry->qmi_type, __entry->qmi_txn, __entry->qmi_msg,
		  __print_hex_str(__get_dynamic_array(data), __get_dynamic_array_len(data))
	)
);

#endif /* _TRACE_QRTR_H */

/* This part must be outside protection */
#include <trace/define_trace.h>
