/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _VERMEER_MILLET_WIRE_H
#define _VERMEER_MILLET_WIRE_H

#include <linux/build_bug.h>
#include <linux/stddef.h>
#include <linux/types.h>

#define VERMEER_MILLET_NETLINK 31
#define VERMEER_MILLET_MAGIC_SOURCE ((__u64)0x12341234)
#define VERMEER_MILLET_MAGIC_DEST ((__u64)0xabcddcba)

#define VERMEER_MILLET_MODULE_SIG 1
#define VERMEER_MILLET_MODULE_BINDER 2
#define VERMEER_MILLET_MODULE_BINDER_STAT 3
#define VERMEER_MILLET_MODULE_PKG 5
#define VERMEER_MILLET_MODULE_HS 6

#define VERMEER_MILLET_MSG_REGISTER 1
#define VERMEER_MILLET_MSG_REPORT 2
#define VERMEER_MILLET_MSG_COMMAND 3

/* The 80-byte registration message sent by libmillet_comm.so. */
struct vermeer_millet_user_msg {
	__le32 module;
	__le32 msg;
	__le64 dest;
	__le64 source;
	__u8 reserved[48];
	__le32 arg0;
	__le32 arg1;
} __packed;

/* The monitor selects loopback or event using the third word. */
struct vermeer_millet_report {
	__le32 module;
	__le32 route;
	__le32 msg;
	__le32 reserved0;
	__le64 source;
	__le64 dest;
	__le32 target_uid;
	__le32 reserved1;
	__le64 mono_sec;
	__le64 mono_nsec;
	__le64 subtype;
	__u8 reserved2[40];
	__le32 packet_uid;
	__u8 reserved_packet[4];
	union {
		struct {
			__le32 stat_pid;
			__le32 stat_tid;
			__le32 stat_busy;
		};
		struct {
			__u8 reserved_trans[8];
			__le32 caller_uid;
		};
	};
	__le32 caller_tgid;
	__le32 caller_tid;
	__le32 target_tgid;
	__u8 oneway;
	__u8 reserved3[3];
	__le32 code;
} __packed;

static_assert(sizeof(struct vermeer_millet_user_msg) == 80);
static_assert(offsetof(struct vermeer_millet_user_msg, arg0) == 72);
static_assert(offsetof(struct vermeer_millet_report, stat_pid) == 112);
static_assert(offsetof(struct vermeer_millet_report, stat_busy) == 120);
static_assert(sizeof(struct vermeer_millet_report) == 144);
static_assert(offsetof(struct vermeer_millet_report, msg) == 8);
static_assert(offsetof(struct vermeer_millet_report, source) == 16);
static_assert(offsetof(struct vermeer_millet_report, target_uid) == 32);
static_assert(offsetof(struct vermeer_millet_report, mono_sec) == 40);
static_assert(offsetof(struct vermeer_millet_report, subtype) == 56);
static_assert(offsetof(struct vermeer_millet_report, packet_uid) == 104);
static_assert(offsetof(struct vermeer_millet_report, caller_uid) == 120);
static_assert(offsetof(struct vermeer_millet_report, caller_tid) == 128);
static_assert(offsetof(struct vermeer_millet_report, target_tgid) == 132);
static_assert(offsetof(struct vermeer_millet_report, oneway) == 136);
static_assert(offsetof(struct vermeer_millet_report, code) == 140);

#endif
