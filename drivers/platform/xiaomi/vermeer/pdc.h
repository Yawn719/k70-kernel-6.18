/* SPDX-License-Identifier: GPL-2.0 */
/* Copyright (c) 2017-2019, The Linux Foundation. All rights reserved. */
#ifndef VERMEER_PDC_H
#define VERMEER_PDC_H

#include <linux/vermeer_diag.h>

/* Shares the PDC driver's raw lock, pin ranges and register accessors. */
/* Kalama's second PDC resource mirrors the GIC SPI sense for firmware.
 * One bit per SPI, indexed from INTID 32, not from the PDC pin.
 */
#define VERMEER_SPI_BYTES 0x64
static void __iomem *vermeer_spi;

static void vermeer_spi_type(irq_hw_number_t intid, unsigned int type)
{
	unsigned long flags;
	void __iomem *reg;
	u32 bit, old, val;

	if (!vermeer_spi || intid < 32 || intid - 32 >= VERMEER_SPI_BYTES * 8)
		return;
	intid -= 32;
	reg = vermeer_spi + (intid / 32) * sizeof(u32);
	bit = BIT(intid % 32);
	raw_spin_lock_irqsave(&pdc_lock, flags);
	old = readl(reg);
	val = type & IRQ_TYPE_LEVEL_MASK ? old | bit : old & ~bit;
	if (old != val) {
		writel(val, reg);
		/* Drain the firmware mirror write before programming the GIC. */
		(void)readl(reg);
	}
	raw_spin_unlock_irqrestore(&pdc_lock, flags);
}

static void vermeer_pdc_restore(struct irq_data *d, u32 old_pdc_type)
{
	u32 old = old_pdc_type & IRQ_i_CFG_TYPE_MASK;

	if (!vermeer_spi || !d->parent_data)
		return;

	pdc_reg_write(IRQ_i_CFG, d->hwirq, old_pdc_type);
	vermeer_spi_type(d->parent_data->hwirq,
			 old == PDC_LEVEL_HIGH || old == PDC_LEVEL_LOW ?
			 IRQ_TYPE_LEVEL_HIGH : IRQ_TYPE_EDGE_RISING);
}

static void vermeer_pdc_map(struct platform_device *pdev, struct device_node *node,
			    const struct resource *res)
{
	if (of_machine_is_compatible("xiaomi,vermeer") &&
	    of_device_is_compatible(node, "qcom,sm8550-pdc") &&
	    res->start == 0xb220000 && !of_property_present(node, "qcom,scm-spi-cfg")) {
		struct resource spi;

		if (!of_address_to_resource(node, 1, &spi) && spi.start == 0x174000f0 &&
		    resource_size(&spi) == VERMEER_SPI_BYTES)
			vermeer_spi = devm_ioremap(&pdev->dev, spi.start, resource_size(&spi));
		dev_info(&pdev->dev, "K70PDC: version=%#x spi_mirror=%d\n",
			 pdc_version, !!vermeer_spi);
	}
}

#if defined(CONFIG_XIAOMI_VERMEER_DEBUG) && defined(CONFIG_QCOM_PDC)
static struct pdc_pin_region *get_pin_region(int pin);

/* The Vermeer PMIC arbiter uses pin 1, GIC SPI 481. Sample after the
 * noirq mask change and before it is undone. Never ack pending IRQs.
 */
static struct irq_domain *vermeer_wake_domain;

/* Check the firmware mirror for enabled, Linux-mapped Kalama routes.
 * Sample only known pin ranges. Never clear pending state to test a route.
 */
static void vermeer_pdc_routes(bool entering)
{
	unsigned int i, j, active = 0, bad = 0, first = 0;
	u32 bank = U32_MAX, enabled = 0;

	if (pdc_version != 0x30000)
		return;
	for (i = 0; i < pdc_region_cnt; i++) {
		const struct pdc_pin_region *r = &pdc_region[i];

		for (j = 0; j < r->cnt; j++) {
			u32 pin = r->pin_base + j, spi = r->parent_base + j;
			u32 type, mirror;

			if (pin >= PDC_MAX_GPIO_IRQS || spi >= VERMEER_SPI_BYTES * 8)
				continue;
			if (bank != pin / 32) {
				bank = pin / 32;
				enabled = pdc_reg_read(IRQ_ENABLE_BANK, bank);
			}
			if (!(enabled & BIT(pin % 32)) ||
			    !irq_find_mapping(vermeer_wake_domain, pin))
				continue;
			active++;
			type = pdc_reg_read(IRQ_i_CFG, pin) & IRQ_i_CFG_TYPE_MASK;
			mirror = readl(vermeer_spi + 4 * (spi / 32)) & BIT(spi % 32);
			if (!!mirror != (type == PDC_LEVEL_HIGH || type == PDC_LEVEL_LOW)) {
				if (!bad)
					first = pin;
				bad++;
			}
		}
	}
	pr_info("K70PDCRoutes: phase=%s enabled=%u mismatch=%u first_pin=%u\n",
		entering ? "enter" : "exit", active, bad, first);
}

void vermeer_pdc_snapshot(bool entering)
{
	struct pdc_pin_region *r;
	u32 cfg, enabled, mirror;
	unsigned int irq;
	bool pending;
	int ret;

	if (!vermeer_spi || !vermeer_wake_domain)
		return;
	vermeer_pdc_routes(entering);
	r = get_pin_region(1);
	if (!r || pin_to_hwirq(r, 1) != 481)
		return;
	cfg = pdc_reg_read(IRQ_i_CFG, 1);
	if (pdc_version < PDC_VERSION_3_2)
		enabled = !!(pdc_reg_read(IRQ_ENABLE_BANK, 0) & BIT(1));
	else
		enabled = !!(cfg & BIT(IRQ_i_CFG_IRQ_ENABLE));
	mirror = !!(readl(vermeer_spi + 4 * (481 / 32)) & BIT(481 % 32));
	irq = irq_find_mapping(vermeer_wake_domain, 1);
	ret = irq ? irq_get_irqchip_state(irq, IRQCHIP_STATE_PENDING, &pending) : -ENXIO;
	pr_info("K70PDCWake: phase=%s pin=1 spi=481 enabled=%u type=%u level=%u irq=%u pending=%d\n",
		entering ? "enter" : "exit", enabled, (u32)(cfg & IRQ_i_CFG_TYPE_MASK), mirror,
		irq, ret ? ret : (int)pending);
}
#endif

#endif
