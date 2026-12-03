// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2023, Linaro Ltd. All rights reserved.
 */

#ifndef __QCOM_PMIC_TYPEC_H__
#define __QCOM_PMIC_TYPEC_H__

struct extcon_dev;
struct power_supply;

struct pmic_typec {
	struct device		*dev;
	struct tcpm_port	*tcpm_port;
	struct tcpc_dev		tcpc;
	struct pmic_typec_pdphy	*pmic_typec_pdphy;
	struct pmic_typec_port	*pmic_typec_port;
	struct power_supply	*charger;

	struct extcon_dev	*extcon;
	int (*phy_set_roles)(struct tcpc_dev *tcpc, bool attached,
			     enum typec_role power, enum typec_data_role data);
	bool			pbs_wa;
	bool			cc2_detach_wa;

	int (*pdphy_start)(struct pmic_typec *tcpm,
				   struct tcpm_port *tcpm_port);
	void (*pdphy_quiesce)(struct pmic_typec *tcpm);
	void (*pdphy_stop)(struct pmic_typec *tcpm);

	int (*port_start)(struct pmic_typec *tcpm,
				  struct tcpm_port *tcpm_port);
	void (*port_quiesce)(struct pmic_typec *tcpm);
	void (*port_stop)(struct pmic_typec *tcpm);
};

#define tcpc_to_tcpm(_tcpc_) container_of(_tcpc_, struct pmic_typec, tcpc)

#endif
