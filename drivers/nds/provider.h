/* SPDX-License-Identifier: GPL-2.0 */
#ifndef P2P_PROVIDER_H_
#define P2P_PROVIDER_H_

#include <linux/mutex.h>
#include <linux/xarray.h>

struct p2p_page_info;

struct dev_pagemap;
struct pci_dev;

/* One provider: the PCI device whose HBM BAR is a PCI P2PDMA provider. */
struct p2p_provider {
	struct pci_dev *pdev;
	/* HBM window [start, end) in CPU physical address space. */
	u64 start;
	u64 end;
	int bar;
	unsigned int vmemmap_shift;
	struct mutex map_lock;
	struct xarray busy_blocks;
};

#define P2P_MAX_DEVS 32U

int p2p_providers_init(void);
void p2p_providers_exit(void);

/* Find the provider whose HBM window contains all of [@pa, @pa + @len). */
struct p2p_provider *p2p_provider_find(u64 pa, u64 len);

struct dev_pagemap *p2p_provider_map_region(struct p2p_provider *provider,
					    const struct p2p_page_info *pages,
					    u32 count, u32 page_size, void *owner);
void p2p_provider_unmap_region(struct p2p_provider *provider, struct dev_pagemap *pgmap,
			       const struct p2p_page_info *pages, u32 count, u32 page_size);

static inline bool p2p_provider_contains(const struct p2p_provider *provider,
					 u64 pa, u64 len)
{
	return pa >= provider->start && pa < provider->end &&
	       len <= provider->end - pa;
}

#endif
