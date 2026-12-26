// SPDX-License-Identifier: GPL-2.0
#define pr_fmt(fmt) "p2p: " fmt

#include <linux/device.h>
#include <linux/kernel.h>
#include <linux/log2.h>
#include <linux/memremap.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/pci.h>
#include <linux/pci-p2pdma.h>
#include <linux/pfn.h>
#include <linux/range.h>
#include <linux/sort.h>

#include "mem_abi.h"
#include "provider.h"

/* The PCI BAR that holds HBM: BAR 4 on the PCI device. */
static int hbm_bar = 4;
module_param(hbm_bar, int, 0444);
MODULE_PARM_DESC(hbm_bar, "PCI BAR of the PCI device that holds HBM (default 4)");

static unsigned long pagemap_align;
module_param(pagemap_align, ulong, 0444);
MODULE_PARM_DESC(pagemap_align, "PCI P2PDMA pagemap alignment: 0=auto, PAGE_SIZE or 2M");

static struct p2p_provider providers[P2P_MAX_DEVS];
static unsigned int nr_providers;

static int p2p_provider_cmp(const void *a, const void *b)
{
	const struct p2p_provider *pa = a;
	const struct p2p_provider *pb = b;

	if (pa->start < pb->start)
		return -1;
	return pa->start > pb->start;
}

struct p2p_provider *p2p_provider_find(u64 pa, u64 len)
{
	unsigned int lo = 0;
	unsigned int hi = nr_providers;

	while (lo < hi) {
		unsigned int mid = lo + (hi - lo) / 2;
		struct p2p_provider *provider = &providers[mid];

		if (pa < provider->start)
			hi = mid;
		else if (pa >= provider->end)
			lo = mid + 1;
		else
			return p2p_provider_contains(provider, pa, len) ? provider : NULL;
	}
	return NULL;
}

static const struct pci_device_id p2p_npu_device_ids[] = {
	{ PCI_DEVICE(PCI_VENDOR_ID_HUAWEI, 0xd802) },
	{ PCI_DEVICE(PCI_VENDOR_ID_HUAWEI, 0xd806) },
	{ }
};

static bool p2p_provider_can_dedup(const struct p2p_provider *provider)
{
	return hbm_bar == 4 && pci_match_id(p2p_npu_device_ids, provider->pdev);
}

static void p2p_provider_page_free(struct page *page)
{
	/* The registration holds the mapping until all BVEC users drain. */
}

static const struct dev_pagemap_ops p2p_provider_pgmap_ops = {
	.page_free = p2p_provider_page_free,
};

static int p2p_provider_ensure_init(struct p2p_provider *provider)
{
	struct pci_dev *pdev = provider->pdev;
	int err;

	/*
	 * The PCI helper checks and initializes devres once per binding.
	 * An unbind can clear it between any two registrations.
	 */
	device_lock(&pdev->dev);
	err = pcim_p2pdma_init(pdev);
	device_unlock(&pdev->dev);
	return err;
}

static int p2p_block_cmp(const void *a, const void *b)
{
	unsigned long x = *(const unsigned long *)a;
	unsigned long y = *(const unsigned long *)b;

	return (x > y) - (x < y);
}

static int p2p_coalesce_blocks(const unsigned long *blocks, size_t nr, struct range *ranges)
{
	int n = 0;
	size_t i;

	for (i = 0; i < nr; i++) {
		if (i && blocks[i] == blocks[i - 1]) {
			pr_err_ratelimited("duplicate physical 2 MiB block %#lx\n", blocks[i]);
			return -EBUSY;
		}
		if (!i || blocks[i] != blocks[i - 1] + 1)
			ranges[n++].start = (u64)blocks[i] * SZ_2M;
		ranges[n - 1].end = (u64)blocks[i] * SZ_2M + SZ_2M - 1;
	}
	return n;
}

/* Use absolute 2 MiB indices so BAR alignment cannot shift a block. */
struct dev_pagemap *p2p_provider_map_region(struct p2p_provider *provider,
					    const struct p2p_page_info *pages,
					    u32 count, u32 page_size, void *owner)
{
	u32 per_page = page_size / SZ_2M;
	size_t nr = (size_t)count * per_page;
	struct dev_pagemap *pgmap;
	unsigned long *blocks;
	struct range *ranges;
	int n, err;
	size_t i;

	if (nr > INT_MAX)
		return ERR_PTR(-E2BIG);
	err = p2p_provider_ensure_init(provider);
	if (err) {
		dev_err_ratelimited(&provider->pdev->dev, "P2PDMA init failed: %d\n", err);
		return ERR_PTR(err);
	}

	blocks = kvmalloc_array(nr, sizeof(*blocks), GFP_KERNEL);
	if (!blocks)
		return ERR_PTR(-ENOMEM);
	/* One HAL page can contribute at most one contiguous range. */
	ranges = kvmalloc_array(count, sizeof(*ranges), GFP_KERNEL);
	if (!ranges) {
		kvfree(blocks);
		return ERR_PTR(-ENOMEM);
	}
	for (i = 0; i < nr; i++)
		blocks[i] = pages[i / per_page].pa / SZ_2M + i % per_page;
	sort(blocks, nr, sizeof(*blocks), p2p_block_cmp, NULL);
	n = p2p_coalesce_blocks(blocks, nr, ranges);
	if (n < 0) {
		pgmap = ERR_PTR(n);
		goto out;
	}

	mutex_lock(&provider->map_lock);
	for (i = 0; i < nr; i++) {
		err = xa_insert(&provider->busy_blocks, blocks[i], owner, GFP_KERNEL);
		if (err) {
			if (err == -EBUSY)
				pr_err_ratelimited("2 MiB block %#lx (PA %#llx) is busy\n",
						   blocks[i], (u64)blocks[i] * SZ_2M);
			pgmap = ERR_PTR(err);
			goto rollback;
		}
	}
	mutex_unlock(&provider->map_lock);

	pgmap = pci_p2pdma_alloc_pagemap(provider->pdev, provider->bar, ranges, n,
					 provider->vmemmap_shift, &p2p_provider_pgmap_ops);
	if (!IS_ERR(pgmap))
		goto out;
	dev_err_ratelimited(&provider->pdev->dev, "BAR %d pagemap for %d ranges failed: %pe\n",
			    provider->bar, n, pgmap);

	mutex_lock(&provider->map_lock);
rollback:
	while (i)
		xa_erase(&provider->busy_blocks, blocks[--i]);
	mutex_unlock(&provider->map_lock);
out:
	kvfree(ranges);
	kvfree(blocks);
	return pgmap;
}

void p2p_provider_unmap_region(struct p2p_provider *provider, struct dev_pagemap *pgmap,
			       const struct p2p_page_info *pages, u32 count, u32 page_size)
{
	u32 i, j;

	/* Keep all reservations until the kernel has removed the PFNs. */
	pci_p2pdma_free_pagemap(pgmap);
	mutex_lock(&provider->map_lock);
	for (i = 0; i < count; i++)
		for (j = 0; j < page_size / SZ_2M; j++)
			xa_erase(&provider->busy_blocks, pages[i].pa / SZ_2M + j);
	mutex_unlock(&provider->map_lock);
}

int p2p_providers_init(void)
{
	struct pci_dev *pdev = NULL;
	unsigned int found = 0, i;

	if (hbm_bar < 0 || hbm_bar >= PCI_STD_NUM_BARS) {
		pr_err("invalid hbm_bar %d\n", hbm_bar);
		return -EINVAL;
	}
	if (pagemap_align && pagemap_align != PAGE_SIZE &&
	    (pagemap_align != SZ_2M || PMD_SIZE != SZ_2M))
		return -EINVAL;

	for_each_pci_dev(pdev) {
		struct p2p_provider *provider;

		if (!pci_match_id(p2p_npu_device_ids, pdev))
			continue;
		if (!(pci_resource_flags(pdev, hbm_bar) & IORESOURCE_MEM) ||
		    !pci_resource_len(pdev, hbm_bar)) {
			pci_warn(pdev, "no memory BAR %d, skipped\n", hbm_bar);
			continue;
		}
		if (found == P2P_MAX_DEVS) {
			pci_warn(pdev, "provider limit %u reached, skipped\n", P2P_MAX_DEVS);
			continue;
		}

		provider = &providers[found++];
		/* Hold a reference after for_each_pci_dev() drops its own. */
		provider->pdev = pci_dev_get(pdev);
		provider->start = pci_resource_start(pdev, hbm_bar);
		provider->end = provider->start + pci_resource_len(pdev, hbm_bar);
	}

	sort(providers, found, sizeof(*providers), p2p_provider_cmp, NULL);
	for (i = 0; i < found; i++) {
		struct p2p_provider *provider = &providers[i];
		size_t align = PAGE_SIZE;

		provider->bar = hbm_bar;
		if (IS_ALIGNED(SZ_2M, PMD_SIZE) && p2p_provider_can_dedup(provider))
			align = pci_p2pdma_max_pagemap_align(provider->pdev, hbm_bar, SZ_2M, 0);
		align = min_t(size_t, align, SZ_2M);
		if (pagemap_align > align) {
			pci_err(provider->pdev, "BAR %d pagemap alignment %lu exceeds %zu\n",
				hbm_bar, pagemap_align, align);
			while (i < found)
				pci_dev_put(providers[i++].pdev);
			p2p_providers_exit();
			return -EOPNOTSUPP;
		}
		provider->vmemmap_shift = ilog2(pagemap_align ?: align) - PAGE_SHIFT;
		pci_info(provider->pdev, "BAR %d vmemmap_shift %u\n", hbm_bar,
			 provider->vmemmap_shift);
		mutex_init(&provider->map_lock);
		xa_init(&provider->busy_blocks);
		nr_providers++;
	}
	pr_info("found %u PCI P2PDMA provider(s), HBM in BAR %d\n", found, hbm_bar);
	return 0;
}

void p2p_providers_exit(void)
{
	unsigned int i;

	for (i = 0; i < nr_providers; i++) {
		struct p2p_provider *provider = &providers[i];

		WARN_ON(!xa_empty(&provider->busy_blocks));
		xa_destroy(&provider->busy_blocks);
		mutex_destroy(&provider->map_lock);
		pci_dev_put(provider->pdev);
		*provider = (struct p2p_provider) { };
	}
	nr_providers = 0;
}
