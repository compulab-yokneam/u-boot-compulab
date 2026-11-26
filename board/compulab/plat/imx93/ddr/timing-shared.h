/* SPDX-License-Identifier: GPL-2.0+ */
#ifndef COMPU_LAB_IMX93_TIMING_SHARED_H
#define COMPU_LAB_IMX93_TIMING_SHARED_H

#include <asm/arch/ddr.h>

/* Share only tables whose ordered register/value pairs are identical. */
#define IMX93_DDRPHY_MULTI_FSP_CSR_COUNT	976
#define IMX93_DDRPHY_LEGACY_CSR_COUNT	719
#define IMX93_DDRPHY_PIE_3733_COUNT	559

extern struct dram_cfg_param imx93_ddrphy_trained_csr[];
extern struct dram_cfg_param imx93_ddrphy_trained_csr_719[];
extern struct dram_cfg_param imx93_ddrphy_pie_3733[];

#endif
