/*
 * (C) Copyright 2023 CompuLab, Ltd. <www.compulab.co.il>
 * SPDX-License-Identifier:	GPL-2.0+
 */
#include <log.h>
#include <sysreset.h>
#include <spl.h>
#include <errno.h>
#include "ddr.h"
#include <asm/io.h>
#include <asm/mach-imx/iomux-v3.h>
#include <asm-generic/gpio.h>
#include <asm/arch/ddr.h>
#include <asm/arch/sys_proto.h>
#include <asm/arch/clock.h>
#include <asm/arch/imx-regs.h>
#include <asm/mach-imx/gpio.h>
#include <linux/delay.h>

#define DDRINFO_SRC_GPR_DDRINFO	1
#define DDRINFO_SRC_GPR_SUBIND	2
#define SRC_DDRC_SW_CTRL		0x44461020
#define SRC_DDRPHY_SINGLE_RESET_SW_CTRL	0x44461424
#define IMX93_DDR_ND_MAX_MT_S	2880

u32 cl_eeprom_get_ddrinfo(void);
u8 cl_eeprom_get_subind(void);

static u32 src_gpr_get(u32 index) {
	struct src_general_regs *src = (struct src_general_regs *)SRC_GLOBAL_RBASE;

	return readl(&src->gpr[index]);
}

static void src_gpr_set(u32 index, u32 value) {
	struct src_general_regs *src = (struct src_general_regs *)SRC_GLOBAL_RBASE;

	writel(value, &src->gpr[index]);
}

static inline void lpddr4_data_get(struct lpddr4_tcm_desc* lpddr4_tcm_desc) {
	memset(lpddr4_tcm_desc, 0, sizeof(struct lpddr4_tcm_desc));
}

static inline void lpddr4_data_set(struct lpddr4_tcm_desc* lpddr4_tcm_desc) {
	memset(lpddr4_tcm_desc, 0, sizeof(struct lpddr4_tcm_desc));
}

static struct lpddr4_tcm_desc spl_tcm_data;
#define SPL_TCM_DATA &spl_tcm_data

u32 lpddr4_get_mr(void) {
	int i = 0, attempts = 5;
	u32 ddr_info;
	u32 regs[] = { 5, 6, 7, 8 };

	do
	{
		ddr_info = 0;
		for (i = 0; i < ARRAY_SIZE(regs); i++)
		{
			u32 data = lpddr4_mr_read(0xF, regs[i]);
			ddr_info <<= 8;
			ddr_info += (data & 0xFF);
		}
		if ((ddr_info != 0xFFFFFFFF) && (ddr_info != 0))
			break; // The attempt was successfull
	} while (--attempts);
	assert_noisy((ddr_info != 0xFFFFFFFF) && (ddr_info != 0));
	return ddr_info;
}

static void write_ddr_info_to_src_gpr(u32 id_in) {
	u32 id_out = 0xdeadbeef;

	src_gpr_set(DDRINFO_SRC_GPR_DDRINFO, id_in);
	mdelay(10);
	id_out = src_gpr_get(DDRINFO_SRC_GPR_DDRINFO);
	mdelay(10);
	if (id_in != id_out)
	{
		printf("DDRINFO: info mismatch expected 0x%x, actual 0x%x\n", id_in, id_out);
	}
}

static void write_subind_to_src_gpr(unsigned char subind_in) {
	unsigned char subind_out = 0;

	src_gpr_set(DDRINFO_SRC_GPR_SUBIND, subind_in);
	mdelay(10);
	subind_out = src_gpr_get(DDRINFO_SRC_GPR_SUBIND);
	if (subind_in != subind_out)
	{
		printf("DDRINFO: %s subind mismatch wrote 0x%x, read back 0x%x\n", __func__, subind_in, subind_out);
	}
}

static unsigned char get_valid_ddr_timing_index(u32 ddr_info, unsigned char subind) {
	for (unsigned char i = 1; i < ARRAY_SIZE(lpddr4_array); i++)
	{
		if ((lpddr4_array[i].id == ddr_info) && (lpddr4_array[i].subind == subind))
		{
			return i;
		}
	}
	printf("DDRINFO: cfg not found for ddr_info 0x%x and subind 0x%x\n", ddr_info, subind);
	return 0;
}

static unsigned char get_next_subind(u32 ddr_info, unsigned char subind) {//test this by trying to init with non working timing first
	unsigned char i = 1;
	while (i < ARRAY_SIZE(lpddr4_array)) {
		if ((lpddr4_array[i].id == ddr_info) && (lpddr4_array[i].subind == subind)) {
			break;
		}
		i++;
	}
	i++;
	while (i < ARRAY_SIZE(lpddr4_array)) {
		if (lpddr4_array[i].id == ddr_info) {
			return lpddr4_array[i].subind;
		}
		i++;
	}
	printf("DDRINFO: didn't find another cfg for ddr info 0x%x\n", ddr_info);
	return 0;
}

static unsigned char get_ddr_timing_index(u32 ddr_info) {
	for (unsigned char i = 1; i < ARRAY_SIZE(lpddr4_array); i++)
	{
		if (lpddr4_array[i].id == ddr_info)
		{
			return i;
		}
	}
	printf("DDRINFO: no cfg found for ddr_info 0x%x\n", ddr_info);
	return 0;
}

static inline void share_ddr_info_on_ocram(void) {
#ifdef SHARED_DDR_INFO
	struct lpddr4_tcm_desc* lpddr4_tcm_desc = (void*)SHARED_DDR_INFO;
	memcpy(lpddr4_tcm_desc, SPL_TCM_DATA, sizeof(struct lpddr4_tcm_desc));
#endif
}

static bool initialize_ddr(const struct lpddr4_desc *ddr_desc,
			   struct dram_timing_info *timing)
{
	unsigned int boot_rate = timing->fsp_msg[0].drate;

	if (boot_rate > IMX93_DDR_ND_MAX_MT_S &&
	    !is_voltage_mode(VOLT_OVER_DRIVE))
		panic("DDRINFO: %u MT/s requires i.MX93 Over Drive", boot_rate);

	if (ddr_init(timing)) {
		printf("DDRINFO: failed applying cfg: %s %dMB @ %d MHz\n",
		       ddr_desc->name, ddr_desc->size, timing->fsp_table[0]);
		return false;
	}

	printf("DDRINFO: applied cfg: %s %dMB @ %d MHz", ddr_desc->name,
	       ddr_desc->size, timing->fsp_table[0]);
	if (ddr_desc != &lpddr4_array[0])
		printf(" (id 0x%08x subind 0x%x)", ddr_desc->id, ddr_desc->subind);
	putc('\n');
	return true;
}

static const struct lpddr4_desc* get_ddr_desc(unsigned char i) {
	return &lpddr4_array[i];
}

/*
testing:
after ddr came up check current SRC GPR state:
inspect the SRC GPR registers used for DDR info and subind

sabotage subind to check recovery after reset:
set the SRC GPR used for subind to an invalid value

sabotage ddrinfo to check recovery after reset:
set the SRC GPR used for ddrinfo to an invalid value
*/

static int initialize_ddr_info(void) {
	u32 ddr_info = lpddr4_get_mr();
	int index = get_ddr_timing_index(ddr_info);
	const struct lpddr4_desc *ddr_desc = get_ddr_desc(index);

	if (ddr_desc->id == 0xdeadbeef) {
		return -EINVAL;
	}
	write_ddr_info_to_src_gpr(ddr_info);
	write_subind_to_src_gpr(ddr_desc->subind);

	return index;
}

static void reset_ddr_mix(void)
{
	/* Follow the i.MX93 2026 FRDM DDR timing retry sequence. */
	setbits_32(SRC_DDRPHY_SINGLE_RESET_SW_CTRL, BIT(0));
	setbits_32(SRC_DDRC_SW_CTRL, BIT(31));
	udelay(50);
	clrbits_32(SRC_DDRC_SW_CTRL, BIT(31));
	setbits_32(SRC_DDRC_SW_CTRL, BIT(0));
	udelay(10);
	clrbits_32(SRC_DDRC_SW_CTRL, BIT(0));
	udelay(10);
}

static const struct lpddr4_desc *initialize_samsung_1g(void)
{
	const struct lpddr4_desc *desc;

	desc = get_ddr_desc(get_valid_ddr_timing_index(SAMSUNG_DDR_ID,
						      SAMSUNG_1G_DDR_SUBIND));
	if (!initialize_ddr(desc, &lp4_timing_samsung_01061010_5) ||
	    lpddr4_get_mr() != SAMSUNG_DDR_ID)
		panic("DDRINFO: Samsung 1 GiB training or ID check failed");

	return desc;
}

static const struct lpddr4_desc *initialize_legacy_ddr(void)
{
	const struct lpddr4_desc* ddr_desc;
	u32 ddr_info = src_gpr_get(DDRINFO_SRC_GPR_DDRINFO);
	unsigned char subind = src_gpr_get(DDRINFO_SRC_GPR_SUBIND);
	int i = get_valid_ddr_timing_index(ddr_info, subind);
	if (i == 0) {
		printf("DDRINFO: set dummy cfg to enable reading mr[5-8]\n");
	}
	ddr_desc = get_ddr_desc(i);
	if (!initialize_ddr(ddr_desc, ddr_desc->timing)) {
		write_subind_to_src_gpr(get_next_subind(ddr_info, subind));
		reset_cpu();
	}
	if (i == 0) {
		i = initialize_ddr_info();
		if (i < 1) {
			printf("DDRINFO: unsupported device, unable to select timing\n");
			reset_cpu();
		}

		reset_ddr_mix();
		ddr_desc = get_ddr_desc(i);
		if (!initialize_ddr(ddr_desc, ddr_desc->timing)) {
			printf("DDRINFO: detected timing initialization failed\n");
			reset_cpu();
		}
	}
	return ddr_desc;
}

void spl_dram_init(void)
{
	const struct lpddr4_desc *ddr_desc;

	lpddr4_data_get(SPL_TCM_DATA);

	/*
	 * The two Samsung geometries share an MR ID. Use the EEPROM to
	 * select the 1 GiB LPDDR4 timing before training.
	 */
	if (cl_eeprom_get_ddrinfo() == SAMSUNG_DDR_ID &&
	    cl_eeprom_get_subind() == SAMSUNG_1G_DDR_SUBIND)
		ddr_desc = initialize_samsung_1g();
	else
		ddr_desc = initialize_legacy_ddr();

	spl_tcm_data.size = ddr_desc->size;
	share_ddr_info_on_ocram();
}
