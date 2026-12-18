/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef SFP_TELEM_ODI_HW_H
#define SFP_TELEM_ODI_HW_H

#include <stdint.h>

#define ODI_SW_DEV_PATH "/dev/odi_sw"

struct odi_sw_mib {
	uint32_t port;
	uint32_t counter;
	uint64_t value;
};

struct odi_sw_ddm {
	uint32_t type;
	uint8_t raw[24];
};

/* Hand-composed MIPS o32 ioctl numbers matching kernel odi_reg.h. */
#define ODI_SW_IOC_MIB_GET 0xC0105304U
#define ODI_SW_IOC_DDM_GET 0xC01C5305U

enum sfp_ddm_sel {
	DDM_VENDOR_NAME = 0,
	DDM_PART_NUMBER = 1,
	DDM_TEMPERATURE = 2,
	DDM_VOLTAGE = 3,
	DDM_BIAS_CURRENT = 4,
	DDM_TX_POWER = 5,
	DDM_RX_POWER = 6,
	DDM_ALARM_STATUS = 7,
	DDM_MONITOR_TYPE = 8,
	DDM_LIMITS_A = 9,
	DDM_LIMITS_B = 10
};

/* MIB counter indices matching kernel odi_switch_mib.c (mib_names[]). */
enum sfp_mib_idx {
	MIB_IF_IN_OCTETS = 0,
	MIB_IF_IN_UCAST = 1,
	MIB_IF_IN_MCAST = 2,
	MIB_IF_IN_BCAST = 3,
	MIB_IF_IN_DISCARDS = 4,
	MIB_IF_OUT_OCTETS = 5,
	MIB_IF_OUT_DISCARDS = 6,
	MIB_IF_OUT_UCAST = 7,
	MIB_IF_OUT_MCAST = 8,
	MIB_IF_OUT_BCAST = 9,
	MIB_TP_IN_DISCARDS = 11,
	MIB_IN_PAUSE = 13,
	MIB_OUT_PAUSE = 14,
	MIB_SYMBOL_ERR = 24,
	MIB_DROP_EVENTS = 26,
	MIB_CRC_ALIGN_ERR = 35,
	MIB_TX_OVERSIZE = 44,
	MIB_RX_OVERSIZE = 59,
	MIB_IN_OAM_PDU = 67,
	MIB_OUT_OAM_PDU = 68
};

#endif
