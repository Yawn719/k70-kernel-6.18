// SPDX-License-Identifier: GPL-2.0-only
/* Board-specific Wi-Fi concurrency and WoWLAN policy for Xiaomi Vermeer. */
#include <linux/device.h>
#include <linux/etherdevice.h>
#include <linux/export.h>
#include <linux/file.h>
#include <linux/fs.h>
#include <linux/gpio/consumer.h>
#include <linux/interrupt.h>
#include <linux/of.h>
#include <linux/pci.h>
#include <linux/pm_wakeirq.h>
#include <linux/pm_wakeup.h>
#include <linux/suspend.h>
#include <linux/vermeer_wifi.h>
#include <net/cfg80211.h>
#include <net/mac80211.h>
#include <net/neighbour.h>
#include <net/netevent.h>

#define VERMEER_WIFI_MAX_STA_IFACES	2
#define VERMEER_WIFI_MAX_VIF_ADDRS	4

static u8 vermeer_wifi_mac[ETH_ALEN];
static DEFINE_MUTEX(vermeer_wifi_mac_lock);

/* Read the device-specific record while persist is visible to first-stage init. */
void vermeer_wifi_load_mac(void)
{
	static const char path[] = "/mnt/vendor/persist/kiwi_v2/wlan_mac.bin";
	static const char prefix[] = "wlan0=";
	char record[sizeof(prefix) - 1 + ETH_ALEN * 2];
	struct file *file;
	u8 addr[ETH_ALEN];
	loff_t pos = 0;
	ssize_t len;

	if (!of_machine_is_compatible("xiaomi,vermeer"))
		return;

	guard(mutex)(&vermeer_wifi_mac_lock);
	if (is_valid_ether_addr(vermeer_wifi_mac))
		return;

	file = filp_open(path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK, 0);
	if (IS_ERR(file))
		return;

	len = kernel_read(file, record, sizeof(record), &pos);
	fput(file);
	if (len != sizeof(record) || memcmp(record, prefix, sizeof(prefix) - 1) ||
	    hex2bin(addr, record + sizeof(prefix) - 1, ETH_ALEN) ||
	    !is_valid_ether_addr(addr))
		return;

	ether_addr_copy(vermeer_wifi_mac, addr);
}

bool vermeer_wifi_is_wcn7850(struct device *dev)
{
	return dev && of_machine_is_compatible("xiaomi,vermeer") &&
	       !strcmp(dev_driver_string(dev), "ath12k_pci");
}
EXPORT_SYMBOL_GPL(vermeer_wifi_is_wcn7850);

/* HyperOS uses p2p_no_group_iface and changes the MAC on p2p0 itself. */
bool vermeer_wifi_legacy_p2p(struct device *dev)
{
	return vermeer_wifi_is_wcn7850(dev);
}
EXPORT_SYMBOL_GPL(vermeer_wifi_legacy_p2p);

static bool vermeer_wifi_station(struct device *dev, const struct ieee80211_vif *vif)
{
	return vif->type == NL80211_IFTYPE_STATION && !vif->p2p &&
	       vermeer_wifi_is_wcn7850(dev);
}

/* Keep EAPOL and data on the same native Wi-Fi TX path. In Ethernet
 * mode ath12k has to reinject EAPOL via firmware with a raw descriptor.
 * Decide before mac80211 selects netdev ops and before TCL bank setup.
 */
void vermeer_wifi_sta_tx(struct device *dev, struct ieee80211_vif *vif)
{
	if (vermeer_wifi_station(dev, vif))
		vif->offload_flags &= ~IEEE80211_OFFLOAD_ENCAP_ENABLED;
}
EXPORT_SYMBOL_GPL(vermeer_wifi_sta_tx);

/* Cover the AP's four one-second handshake attempts, not every RX packet. */
void vermeer_wifi_assoc_wake(struct device *dev, struct ieee80211_vif *vif)
{
	if (vermeer_wifi_station(dev, vif) && device_may_wakeup(dev))
		pm_wakeup_event(dev, 4500);
}
EXPORT_SYMBOL_GPL(vermeer_wifi_assoc_wake);

/* ARP does not set NTF_ROUTER. Only accept a failed IPv4 neighbour whose
 * cached hardware address matches a router learned on this association.
 * A failed lookup for an arbitrary LAN peer must not trigger a radio wake.
 */
static bool vermeer_wifi_router_failed(struct vermeer_wifi_monitor *mon,
				       struct neighbour *neigh)
{
	u8 addr[ETH_ALEN] __aligned(2);
	bool failed = READ_ONCE(neigh->nud_state) == NUD_FAILED;

	if (neigh->dev->addr_len != ETH_ALEN || READ_ONCE(neigh->dead))
		return false;

	if (neigh->tbl->family == AF_INET6 && (READ_ONCE(neigh->flags) & NTF_ROUTER)) {
		neigh_ha_snapshot(addr, neigh, neigh->dev);
		if (is_valid_ether_addr(addr))
			WRITE_ONCE(mon->router_mac, ether_addr_to_u64(addr));
		return failed;
	}
	if (!failed || neigh->tbl->family != AF_INET)
		return false;

	neigh_ha_snapshot(addr, neigh, neigh->dev);
	return is_valid_ether_addr(addr) &&
	       ether_addr_to_u64(addr) == READ_ONCE(mon->router_mac);
}

static int vermeer_wifi_neigh_event(struct notifier_block *nb,
				    unsigned long event, void *data)
{
	struct vermeer_wifi_monitor *mon = container_of(nb, struct vermeer_wifi_monitor, nb);
	struct neighbour *neigh = data;
	unsigned long next, now = jiffies;

	if (event != NETEVENT_NEIGH_UPDATE || neigh->dev != mon->netdev ||
	    !vermeer_wifi_router_failed(mon, neigh))
		return NOTIFY_DONE;

	next = READ_ONCE(mon->next_probe);
	if (time_before(now, next) ||
	    cmpxchg(&mon->next_probe, next, now + 60 * HZ) != next)
		return NOTIFY_DONE;

	/* Cover both default 500 ms nullfunc attempts across autosuspend. */
	if (device_may_wakeup(wiphy_dev(mon->wiphy)))
		pm_wakeup_event(wiphy_dev(mon->wiphy), 1000);
	WRITE_ONCE(mon->pending, true);
	if (IS_ENABLED(CONFIG_XIAOMI_VERMEER_DEBUG))
		netdev_info(mon->netdev, "IPv%d router unreachable, scheduling AP probe\n",
			    neigh->tbl->family == AF_INET ? 4 : 6);
	wiphy_work_queue(mon->wiphy, mon->work);
	return NOTIFY_OK;
}

void vermeer_wifi_monitor_start(struct vermeer_wifi_monitor *mon,
				struct net_device *netdev, struct wiphy_work *work)
{
	struct wiphy *wiphy = netdev->ieee80211_ptr->wiphy;

	lockdep_assert_wiphy(wiphy);
	if (!vermeer_wifi_is_wcn7850(wiphy_dev(wiphy)) || mon->netdev)
		return;

	mon->wiphy = wiphy;
	mon->work = work;
	mon->netdev = netdev;
	mon->router_mac = 0;
	mon->next_probe = jiffies;
	mon->nb.notifier_call = vermeer_wifi_neigh_event;
	if (register_netevent_notifier(&mon->nb))
		mon->netdev = NULL;
}
EXPORT_SYMBOL_GPL(vermeer_wifi_monitor_start);

/* Only the wiphy worker can change firmware PS. A nullfunc ACK can arrive
 * before the next ARP/ND retry, so keep the station active beyond that ACK.
 */
bool vermeer_wifi_monitor_recover(struct vermeer_wifi_monitor *mon,
				  struct wiphy_delayed_work *restore)
{
	lockdep_assert_wiphy(mon->wiphy);
	if (!xchg(&mon->pending, false))
		return false;

	mon->awake = true;
	if (device_may_wakeup(wiphy_dev(mon->wiphy)))
		pm_wakeup_event(wiphy_dev(mon->wiphy), 5000);
	wiphy_delayed_work_queue(mon->wiphy, restore, 5 * HZ);
	return true;
}
EXPORT_SYMBOL_GPL(vermeer_wifi_monitor_recover);

void vermeer_wifi_monitor_stop(struct vermeer_wifi_monitor *mon,
			       struct wiphy_delayed_work *restore)
{
	if (!mon->netdev)
		return;

	lockdep_assert_wiphy(mon->wiphy);
	/* Drain atomic callbacks before cancelling work for this association. */
	unregister_netevent_notifier(&mon->nb);
	wiphy_work_cancel(mon->wiphy, mon->work);
	wiphy_delayed_work_cancel(mon->wiphy, restore);
	mon->pending = false;
	mon->awake = false;
	mon->netdev = NULL;
}
EXPORT_SYMBOL_GPL(vermeer_wifi_monitor_stop);

/* The wiphy lock serializes this record with the next connection attempt. */
void vermeer_wifi_handshake_timeout(struct device *dev, struct ieee80211_vif *vif,
				    struct vermeer_wifi_retry *retry)
{
	const struct cfg80211_chan_def *oper = &vif->bss_conf.chanreq.oper;

	if (!vermeer_wifi_station(dev, vif) || ieee80211_vif_is_mld(vif) ||
	    !oper->chan || oper->chan->band != NL80211_BAND_5GHZ ||
	    oper->width != NL80211_CHAN_WIDTH_160)
		return;

	ether_addr_copy(retry->bssid, vif->cfg.ap_addr);
	retry->expires = jiffies + 120 * HZ;
}
EXPORT_SYMBOL_GPL(vermeer_wifi_handshake_timeout);

u32 vermeer_wifi_max_sta_ifaces(struct device *dev)
{
	if (!of_machine_is_compatible("xiaomi,vermeer"))
		return 1;

	return VERMEER_WIFI_MAX_STA_IFACES;
}
EXPORT_SYMBOL_GPL(vermeer_wifi_max_sta_ifaces);

void vermeer_wifi_setup_wiphy_addrs(struct device *dev, struct wiphy *wiphy,
				    u8 *perm_addr)
{
	struct mac_address *addrs;
	int i;

	if (!of_machine_is_compatible("xiaomi,vermeer") ||
	    !dev || !wiphy || wiphy->addresses || !perm_addr)
		return;

	/* Only replace the WCN7850 firmware placeholder address. */
	if (!memcmp(perm_addr, "\x00\x03\x7f\x12", 4)) {
		guard(mutex)(&vermeer_wifi_mac_lock);

		if (is_valid_ether_addr(vermeer_wifi_mac)) {
			ether_addr_copy(perm_addr, vermeer_wifi_mac);
			dev_info(dev, "using Vermeer persist WLAN address\n");
		}
	}
	if (!is_valid_ether_addr(perm_addr))
		return;

	addrs = devm_kcalloc(dev, VERMEER_WIFI_MAX_VIF_ADDRS, sizeof(*addrs),
			     GFP_KERNEL);
	if (!addrs)
		return;

	ether_addr_copy(addrs[0].addr, perm_addr);
	for (i = 1; i < VERMEER_WIFI_MAX_VIF_ADDRS; i++) {
		ether_addr_copy(addrs[i].addr, perm_addr);
		addrs[i].addr[0] = (addrs[i].addr[0] & ~0x01) | 0x02;
		addrs[i].addr[5] += i;
		if (ether_addr_equal(addrs[i].addr, perm_addr))
			addrs[i].addr[4] ^= 0x01;
	}

	/* Leave wiphy->addr_mask zeroed so Android MAC randomization stays enabled. */
	wiphy->addresses = addrs;
	wiphy->n_addresses = VERMEER_WIFI_MAX_VIF_ADDRS;
}
EXPORT_SYMBOL_GPL(vermeer_wifi_setup_wiphy_addrs);

#ifdef CONFIG_PCI
static irqreturn_t vermeer_wifi_wake(int irq, void *data)
{
	struct device *dev = data;

	/* Cover a falling edge before noirq and allow RX after resume. */
	if (device_may_wakeup(dev)) {
		pm_wakeup_event(dev, 1000);
		if (IS_ENABLED(CONFIG_XIAOMI_VERMEER_DEBUG))
			dev_info_ratelimited(dev, "WLAN WAKE# edge irq %d\n", irq);
	}
	return IRQ_HANDLED;
}
#endif

int vermeer_wifi_setup_wake_irq(struct device *dev)
{
#ifdef CONFIG_PCI
	struct pci_host_bridge *host;
	struct device *rc;
	struct gpio_desc *wake;
	int irq, ret;

	if (!of_machine_is_compatible("xiaomi,vermeer") || !dev_is_pci(dev))
		return 0;

	host = pci_find_host_bridge(to_pci_dev(dev)->bus);
	rc = host->dev.parent;
	if (!rc || !of_device_is_compatible(rc->of_node, "qcom,pcie-sm8550"))
		return 0;

	/* RC0 describes WAKE# but the endpoint owns WoWLAN wake policy. */
	wake = devm_fwnode_gpiod_get(dev, dev_fwnode(rc), "wake", GPIOD_IN,
				    "vermeer-wlan-wake");
	if (IS_ERR(wake))
		return PTR_ERR(wake);
	irq = gpiod_to_irq(wake);
	if (irq < 0)
		return irq;

	ret = devm_request_irq(dev, irq, vermeer_wifi_wake, IRQF_TRIGGER_FALLING,
			       "vermeer-wlan-wake", dev);
	if (ret)
		return ret;

	return devm_pm_set_wake_irq(dev, irq);
#else
	return 0;
#endif
}
EXPORT_SYMBOL_GPL(vermeer_wifi_setup_wake_irq);

/*
 * The WCN7850 has already entered M3 and can signal through GPIO WAKE#.
 * Save the function in D0 so pci_pm_suspend_noirq() leaves it and the
 * upstream bridge in D0. ASPM and the firmware's WoW filters stay enabled.
 * Without a wake IRQ, leave PCI PME and power-state selection to the core.
 */
int vermeer_wifi_save_pci_state(struct device *dev)
{
#if defined(CONFIG_PCI) && defined(CONFIG_PM_SLEEP)
	struct pci_dev *pdev;
	int ret;

	if (pm_suspend_target_state != PM_SUSPEND_TO_IDLE ||
	    !vermeer_wifi_is_wcn7850(dev) || !dev_is_pci(dev) ||
	    !device_may_wakeup(dev) || !dev->power.wakeirq)
		return 0;

	pdev = to_pci_dev(dev);
	if (pci_domain_nr(pdev->bus) != 0 || pdev->current_state != PCI_D0)
		return 0;
	if (!pci_device_is_present(pdev))
		return -ENOLINK;

	ret = pci_save_state(pdev);
	if (!ret && IS_ENABLED(CONFIG_XIAOMI_VERMEER_DEBUG))
		dev_info_once(dev, "WoW M3 retaining PCI D0 with GPIO wake\n");
	return ret;
#else
	return 0;
#endif
}
EXPORT_SYMBOL_GPL(vermeer_wifi_save_pci_state);

/*
 * Stock HyperOS wpa_supplicant_overlay.conf only requests magic_pkt WoWLAN
 * triggers, leaving disconnect and GTK/EAPOL rekey wakeups unset. Arm them
 * for associated Vermeer STA vdevs so long standby never silently drops WPA3
 * sessions or group rekeys.
 */
bool vermeer_wifi_force_sta_wow_wakeups(struct device *dev)
{
	return of_machine_is_compatible("xiaomi,vermeer");
}
EXPORT_SYMBOL_GPL(vermeer_wifi_force_sta_wow_wakeups);

/* Preserve Android's running scan only when WoW can signal matches.
 * A separate net-detect request owns the firmware scan engine instead.
 */
bool vermeer_wifi_keep_pno(struct device *dev, const struct cfg80211_wowlan *wow)
{
	return wow->magic_pkt && !wow->nd_config &&
	       vermeer_wifi_is_wcn7850(dev) && device_may_wakeup(dev);
}
EXPORT_SYMBOL_GPL(vermeer_wifi_keep_pno);

/* Called for an up Vermeer STA. Keep the supplicant's explicit filters.
 * Match only the current destination and EtherType, ignoring the gateway.
 */
int vermeer_wifi_sta_patterns(const struct ieee80211_vif *vif,
			      const struct cfg80211_wowlan *wowlan,
			      struct cfg80211_pkt_pattern *patterns,
			      struct ethhdr *frames, unsigned int capacity)
{
	static const u8 mask[] = { 0x3f, 0x30 };
	static const __be16 types[] = { htons(ETH_P_IP), htons(ETH_P_IPV6) };
	unsigned int i;

	if (!vif->cfg.assoc || vif->p2p || !wowlan->magic_pkt ||
	    wowlan->n_patterns || capacity < ARRAY_SIZE(types))
		return 0;

	for (i = 0; i < ARRAY_SIZE(types); i++) {
		ether_addr_copy(frames[i].h_dest, vif->addr);
		frames[i].h_proto = types[i];
		patterns[i] = (struct cfg80211_pkt_pattern) {
			.mask = mask,
			.pattern = (const u8 *)&frames[i],
			.pattern_len = ETH_HLEN,
		};
	}
	return ARRAY_SIZE(types);
}
EXPORT_SYMBOL_GPL(vermeer_wifi_sta_patterns);

/* WCN7850 rejects WoWLAN with a beaconing AP. The subsequent cfg80211
 * fallback tears down both the hotspot and the upstream association.
 * mac80211 raises carrier on the first beacon and drops it on the last.
 */
static struct wakeup_source *vermeer_softap_ws;

static int vermeer_softap_event(struct notifier_block *nb, unsigned long event,
				void *data)
{
	struct net_device *dev = netdev_notifier_info_to_dev(data);
	struct net_device *iter;

	if (!dev->ieee80211_ptr || !net_eq(dev_net(dev), &init_net))
		return NOTIFY_DONE;

	switch (event) {
	case NETDEV_UP:
	case NETDEV_CHANGE:
	case NETDEV_DOWN:
	case NETDEV_UNREGISTER:
		break;
	default:
		return NOTIFY_DONE;
	}

	/* Recompute under RTNL so a second AP cannot release the first. */
	for_each_netdev(&init_net, iter) {
		struct wireless_dev *wdev = iter->ieee80211_ptr;

		if (wdev && (wdev->iftype == NL80211_IFTYPE_AP ||
			     wdev->iftype == NL80211_IFTYPE_P2P_GO) &&
		    netif_running(iter) && netif_carrier_ok(iter)) {
			__pm_stay_awake(vermeer_softap_ws);
			return NOTIFY_OK;
		}
	}
	__pm_relax(vermeer_softap_ws);
	return NOTIFY_OK;
}

static struct notifier_block vermeer_softap_nb = {
	.notifier_call = vermeer_softap_event,
};

static int __init vermeer_softap_init(void)
{
	int ret;

	if (!of_machine_is_compatible("xiaomi,vermeer"))
		return 0;

	vermeer_softap_ws = wakeup_source_register(NULL, "vermeer-softap");
	if (!vermeer_softap_ws)
		return -ENOMEM;

	ret = register_netdevice_notifier(&vermeer_softap_nb);
	if (ret)
		wakeup_source_unregister(vermeer_softap_ws);
	return ret;
}
late_initcall(vermeer_softap_init);

/* HyperOS hostapd advertises 11ac even on the 2.4 GHz band where our
 * radio only supports HT and HE. Some clients then stall before EAPOL.
 * Keep the beacon and responses consistent on the private WMI copies.
 */
void vermeer_wifi_filter_ap_vht(struct ieee80211_vif *vif, struct sk_buff *skb,
				struct ieee80211_mutable_offsets *offs)
{
	struct ieee80211_channel *chan = vif->bss_conf.chanreq.oper.chan;
	struct ieee80211_mgmt *mgmt = (void *)skb->data;
	const struct element *ie;
	unsigned int start, len, removed = 0;
	__le16 fc;
	u8 *ies;

	if (vif->type != NL80211_IFTYPE_AP || vif->p2p || ieee80211_vif_is_mld(vif) ||
	    !chan || chan->band != NL80211_BAND_2GHZ || skb->len < sizeof(fc) ||
	    skb_is_nonlinear(skb) || skb_cloned(skb) || skb_shared(skb) ||
	    !of_machine_is_compatible("xiaomi,vermeer"))
		return;

	fc = mgmt->frame_control;
	if (ieee80211_has_protected(fc))
		return;
	if (ieee80211_is_beacon(fc) || ieee80211_is_probe_resp(fc))
		start = offsetof(struct ieee80211_mgmt, u.beacon.variable);
	else if (ieee80211_is_assoc_resp(fc) || ieee80211_is_reassoc_resp(fc))
		start = offsetof(struct ieee80211_mgmt, u.assoc_resp.variable);
	else
		return;
	if (skb->len <= start)
		return;

	ies = skb->data + start;
	len = skb->len - start;
	for_each_element(ie, ies, len) {
		if (ie->id == WLAN_EID_MMIE || ie->id == WLAN_EID_MIC ||
		    ie->id == WLAN_EID_MULTIPLE_BSSID || ie->id == WLAN_EID_FRAGMENT)
			return;
	}
	if (!for_each_element_completed(ie, ies, len))
		return;

	/* Save the next offset before moving an overlapping element. */
	for (unsigned int off = 0; off < len;) {
		u8 *src = ies + off;
		unsigned int size = sizeof(*ie) + src[1];
		unsigned int end = start + off + size - removed;

		off += size;
		if (*src != WLAN_EID_VHT_CAPABILITY && *src != WLAN_EID_VHT_OPERATION) {
			if (removed)
				memmove(src - removed, src, size);
			continue;
		}
		removed += size;
		if (!offs)
			continue;
		if (offs->tim_offset >= end)
			offs->tim_offset -= size;
		for (int i = 0; i < ARRAY_SIZE(offs->cntdwn_counter_offs); i++)
			if (offs->cntdwn_counter_offs[i] >= end)
				offs->cntdwn_counter_offs[i] -= size;
	}
	skb_trim(skb, skb->len - removed);
}
EXPORT_SYMBOL_GPL(vermeer_wifi_filter_ap_vht);
