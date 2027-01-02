/* SPDX-License-Identifier: GPL-2.0-only */
#undef TRACE_SYSTEM
#define TRACE_SYSTEM vermeer_uevent

#if !defined(_TRACE_VERMEER_UEVENT_H) || defined(TRACE_HEADER_MULTI_READ)
#define _TRACE_VERMEER_UEVENT_H

#include <linux/tracepoint.h>

DECLARE_TRACE(vermeer_uevent,
	TP_PROTO(const char *subsys, const char *action, const char *path, unsigned long ip),
	TP_ARGS(subsys, action, path, ip));

#endif

#include <trace/define_trace.h>
