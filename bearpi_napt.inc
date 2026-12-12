/* Bounded TCP/UDP NAPT for wlan0 <-> ap0. Runs only on the lwIP core. */
#define BP_NAPT_COUNT 512
#define BP_DNS_RESERVE 16
/* Hint only. Recheck the entire tuple and expiry even after slot reuse. */
static u16_t bp_hint[256];
#define BP_NAPT_PORT 45000
struct bp_napt_entry {
  u32_t inside, peer, touched;
  u16_t sport, dport;
  u8_t proto;
  u8_t close_flags;
};
static struct bp_napt_entry bp_flows[BP_NAPT_COUNT];
#include "lwip/dns.h"
#include "lwip/dhcp.h"
#include "lwip/bearpi_status.h"
static struct {u32_t sec, up, down;} bp_bins[10];
static u32_t bp_recent, bp_full_time, bp_peak, bp_alloc, bp_seen;
static u32_t bp_last_wan, bp_last_lan;
static u32_t bp_full, bp_tcp_reaped, bp_tcp_closed_reaped;
static u32_t bp_dns_req_in, bp_dns_req_nat, bp_dns_reply_in, bp_dns_reply_nat;

/* Everything below runs on tcpip's thread: no extra locks or per-frame
 * allocations. Byte counts include the IPv4 header, not the Wi-Fi framing.
 * Do not confuse these counters with acknowledgements or successful TX. */
#define BP_RATE_SLOTS 11U
struct bp_traffic_meter {
  uint64_t up_bytes, down_bytes;
  u32_t up_packets, down_packets;
  struct { u32_t sec, up, down; } bins[BP_RATE_SLOTS];
};
struct bp_lease_meter {
  struct bp_traffic_meter meter;
  u32_t ip, last;
  u8_t mac[6];
};
static struct bp_traffic_meter bp_total;
static struct bp_lease_meter bp_clients[BP_TRAFFIC_CLIENTS];
static u32_t bp_orphan, bp_reverse_miss, bp_invalid_l4;

static void bp_meter_add(struct bp_traffic_meter *m, u32_t sec, u16_t len, int up)
{
  unsigned slot = sec % BP_RATE_SLOTS;
  if (m->bins[slot].sec != sec) {
    m->bins[slot].sec = sec;
    m->bins[slot].up = m->bins[slot].down = 0;
  }
  if (up) {
    ++m->up_packets;
    m->up_bytes += len;
    m->bins[slot].up += len;
  } else {
    ++m->down_packets;
    m->down_bytes += len;
    m->bins[slot].down += len;
  }
}

static void bp_meter_rate(const struct bp_traffic_meter *m, u32_t sec, unsigned *up, unsigned *down)
{
  unsigned j;
  u32_t tx = 0, rx = 0;
  for (j = 0; j < BP_RATE_SLOTS; ++j) {
    u32_t age = sec - m->bins[j].sec;
    if (age > 0 && age < BP_RATE_SLOTS) {
      tx += m->bins[j].up;
      rx += m->bins[j].down;
    }
  }
  *up = tx / 10U;
  *down = rx / 10U;
}

/* The SDK's DHCP server assigns cli_addr = start_addr + slot, in host
 * order. A new MAC in the same slot must not inherit its previous usage.
 * Only report clients with a matching lease; static clients are still
 * included in the overall traffic. Never mutate DHCP from the observer. */
static struct bp_lease_meter *bp_lease_meter(struct netif *ap, u32_t host_ip, int create)
{
  struct bp_lease_meter *m;
  const struct dyn_lease_addr *lease;
  unsigned slot;
  if (!ap || !ap->dhcps || !host_ip) return NULL;
  slot = host_ip - ap->dhcps->start_addr.addr;
  if (slot >= BP_TRAFFIC_CLIENTS || slot >= ap->dhcps->lease_num) return NULL;
  lease = &ap->dhcps->leasearr[slot];
  m = &bp_clients[slot];
  if (lease->flags != 2U || lease->cli_addr.addr != host_ip) {
    /* DHCPS_ADDRESS_BOUND is private to this SDK's dhcps.c. */
    m->ip = 0;
    return NULL;
  }
  if (m->ip != host_ip || memcmp(m->mac, lease->cli_hwaddr, sizeof(m->mac)) != 0) {
    if (!create) return NULL;
    memset(m, 0, sizeof(*m));
    m->ip = host_ip;
    memcpy(m->mac, lease->cli_hwaddr, sizeof(m->mac));
  }
  return m;
}

static void bp_traffic_snapshot(struct bp_status *s, u32_t now)
{
  struct netif *ap = netif_find("ap0");
  unsigned i;
  s->up_bytes = bp_total.up_bytes;
  s->down_bytes = bp_total.down_bytes;
  s->up_packets = bp_total.up_packets;
  s->down_packets = bp_total.down_packets;
  bp_meter_rate(&bp_total, now / 1000U, &s->up_bps, &s->down_bps);
  s->tcp_orphan = bp_orphan;
  s->reverse_miss = bp_reverse_miss;
  s->invalid_l4 = bp_invalid_l4;
  for (i = 0; i < BP_TRAFFIC_CLIENTS; ++i) {
    struct bp_client_traffic *out = &s->clients[i];
    const struct bp_lease_meter *m = bp_lease_meter(ap, bp_clients[i].ip, 0);
    if (!m) continue;
    out->lease_ip = m->ip;
    out->up_bytes = m->meter.up_bytes;
    out->down_bytes = m->meter.down_bytes;
    out->up_packets = m->meter.up_packets;
    out->down_packets = m->meter.down_packets;
    out->last_activity = (now - m->last) / 1000U;
    bp_meter_rate(&m->meter, now / 1000U, &out->up_bps, &out->down_bps);
  }
}

static void bp_show_stats(u32_t event_count)
{
  if (event_count == 1 || event_count % 32 == 0) {
    LWIP_PLATFORM_DIAG(("[NAPT-STATS] full=%lu tcp_reaped=%lu early_closed=%lu dns_req_in=%lu dns_req_nat=%lu dns_reply_in=%lu dns_reply_nat=%lu\r\n",
      (unsigned long)bp_full, (unsigned long)bp_tcp_reaped, (unsigned long)bp_tcp_closed_reaped,
      (unsigned long)bp_dns_req_in, (unsigned long)bp_dns_req_nat,
      (unsigned long)bp_dns_reply_in, (unsigned long)bp_dns_reply_nat));
  }
}

static int bp_expire(struct bp_napt_entry *e, u32_t now)
{
  int closed = e->close_flags == 3 || (e->close_flags & 4);
  u32_t ttl = e->proto != 6 ? 60000U : (e->close_flags & 4) ? 10000U :
              closed ? 30000U : 300000U;
  if (e->proto == 0) return 1;
  if (now - e->touched <= ttl) return 0;
  if (e->proto == 6) {
    if (closed) ++bp_tcp_closed_reaped;
    bp_show_stats(++bp_tcp_reaped);
  }
  if (bp_alloc) { --bp_alloc; }
  e->proto = 0;
  return 1;
}

static u16_t bp_get16(const u8_t *b)
{
  return (u16_t)(((u16_t)b[0] << 8) | b[1]);
}

static void bp_put16(u8_t *b, u16_t v)
{
  b[0] = (u8_t)(v >> 8);
  b[1] = (u8_t)v;
}

static u16_t bp_replace(u16_t check, u16_t old, u16_t newval)
{
  u32_t sum = (u16_t)~check + (u32_t)(u16_t)~old + newval;
  sum = (sum & 65535U) + (sum >> 16);
  sum = (sum & 65535U) + (sum >> 16);
  return (u16_t)~sum;
}

/* 0: local/no translation; 1: forward translated; -1: drop. */
static int bp_napt(struct pbuf *p, struct netif *inp, u16_t ihl, u16_t len)
{
  struct netif *ap = netif_find("ap0");
  struct netif *sta = netif_find("wlan0");
  u8_t *ip = (u8_t *)p->payload;
  u32_t src, dst, wan, lan, mask, now, newaddr;
  u8_t *l4, *addr;
  u16_t sp, dp, c, newport;
  unsigned i, free_slot = BP_NAPT_COUNT, ck, minimum;
  u8_t proto;
  int outbound;

  if (!ap || !sta || (inp != ap && inp != sta) ||
      !netif_is_up(ap) || !netif_is_up(sta) ||
      !netif_is_link_up(sta) || ip4_addr_isany(netif_ip4_addr(sta))) {
    bp_last_wan = 0;
    return 0;
  }
  wan = ip4_addr_get_u32(netif_ip4_addr(sta));
  lan = ip4_addr_get_u32(netif_ip4_addr(ap));
  mask = ip4_addr_get_u32(netif_ip4_netmask(ap));
  if (wan != bp_last_wan || lan != bp_last_lan) {
    bp_alloc = 0; memset(bp_flows, 0, sizeof(bp_flows));
    bp_last_wan = wan;
    bp_last_lan = lan;
  }
  memcpy(&src, ip + 12, 4);
  memcpy(&dst, ip + 16, 4);
  outbound = (inp == ap);
  if (outbound) {
    if (dst == lan || dst == PP_HTONL(0xffffffffUL) ||
        dst == (lan | ~mask) || (ip[16] & 0xf0U) == 0xe0U) {
      return 0;
    }
    if ((src & mask) != (lan & mask) || src == lan ||
        src == (lan | ~mask) || (dst & mask) == (lan & mask) ||
        dst == wan || ip[16] == 0 || ip[16] == 127 || ip[16] >= 224 ||
        (wan & mask) == (lan & mask)) {
      return -1;
    }
  } else if (dst != wan) {
    return 0;
  }

  proto = ip[9];
  if (proto != 6 && proto != 17) {
    return outbound ? -1 : 0;
  }
  minimum = proto == 6 ? 20 : 8;
  ck = proto == 6 ? 16 : 6;
  if (len < ihl + minimum || p->len < ihl + minimum ||
      (bp_get16(ip + 6) & 0x3fffU) != 0) {
    if (outbound) ++bp_invalid_l4;
    return outbound ? -1 : 0;
  }
  l4 = ip + ihl;
  sp = bp_get16(l4);
  dp = bp_get16(l4 + 2);
  now = sys_now();
  if (outbound && dp == 53) bp_show_stats(++bp_dns_req_in);

  if (outbound) {
    unsigned key = (lwip_ntohl(src)*37U ^ dst ^ (dst>>16) ^ sp ^ (sp>>8) ^ dp ^ proto) & 255U;
    unsigned limit = dp == 53 ? BP_NAPT_COUNT : BP_NAPT_COUNT - BP_DNS_RESERVE;
    i = bp_hint[key];
    const struct bp_napt_entry *cached = &bp_flows[i];
    if (i >= limit || cached->proto != proto || cached->inside != src || cached->peer != dst ||
        cached->sport != sp || cached->dport != dp || bp_expire(&bp_flows[i], now)) {
      for (i = 0; i < limit; i++) {
        struct bp_napt_entry *e = &bp_flows[i];
        if (bp_expire(e, now)) {
          if (free_slot == BP_NAPT_COUNT) free_slot = i;
        } else if (e->proto == proto && e->inside == src && e->peer == dst &&
                   e->sport == sp && e->dport == dp) {
          break;
        }
      }
      if (i == limit) {
        if (proto == 6 && (l4[13] & 0x12U) != 0x02U) {
          ++bp_orphan;
          return -1;
        }
        if (free_slot == BP_NAPT_COUNT) { bp_full_time = now; bp_show_stats(++bp_full); return -1; }
        i = free_slot;
        if (++bp_alloc > bp_peak) bp_peak = bp_alloc;
        bp_flows[i] = (struct bp_napt_entry){src, dst, now, sp, dp, proto, 0};
      }
      bp_hint[key] = (u16_t)i;
    }
    addr = ip + 12;
    newaddr = wan;
    newport = (u16_t)(BP_NAPT_PORT + i);
  } else {
    struct bp_napt_entry *e;
    if (dp < BP_NAPT_PORT || dp >= BP_NAPT_PORT + BP_NAPT_COUNT) return 0;
    if (sp == 53) bp_show_stats(++bp_dns_reply_in);
    i = dp - BP_NAPT_PORT;
    e = &bp_flows[i];
    if (e->proto != proto || e->peer != src || e->dport != sp ||
        bp_expire(e, now)) {
      ++bp_reverse_miss;
      return -1;
    }
    addr = ip + 16;
    newaddr = e->inside;
    newport = e->sport;
  }

  c = bp_get16(l4 + ck);
  if (proto == 6 || c != 0) {
    const u8_t *newbytes = (const u8_t *)&newaddr;
    c = bp_replace(c, bp_get16(addr), bp_get16(newbytes));
    c = bp_replace(c, bp_get16(addr + 2), bp_get16(newbytes + 2));
    c = bp_replace(c, outbound ? sp : dp, newport);
    bp_put16(l4 + ck, proto == 17 && c == 0 ? 0xffffU : c);
  }
  bp_put16(l4 + (outbound ? 0 : 2), newport);
  memcpy(addr, &newaddr, 4);
  ip[10] = ip[11] = 0;
  ((struct ip_hdr *)ip)->_chksum = inet_chksum(ip, ihl);
  if (proto == 6) {
    if (l4[13] & 0x04U) bp_flows[i].close_flags |= 4; /* RST */
    if (l4[13] & 0x01U) bp_flows[i].close_flags |= outbound ? 1 : 2; /* FIN */
  }
  {
    u32_t sec=now/1000U, k=sec%10U;
    struct bp_lease_meter *m = bp_lease_meter(ap, lwip_ntohl(bp_flows[i].inside), 1);
    bp_meter_add(&bp_total, sec, len, outbound);
    if (m) {
      m->last = now;
      bp_meter_add(&m->meter, sec, len, outbound);
    }
    if(bp_bins[k].sec!=sec){bp_bins[k].sec=sec; bp_bins[k].up=bp_bins[k].down=0;}
    if(outbound) ++bp_bins[k].up;
    else {++bp_bins[k].down; bp_seen=1; bp_recent=now;}
  }
  bp_flows[i].touched = now;
  if (outbound && dp == 53) bp_show_stats(++bp_dns_req_nat);
  if (!outbound && sp == 53) bp_show_stats(++bp_dns_reply_nat);
  return 1;
}


/* Called synchronously on the tcpip core from the separate HTTP task. */
err_t bp_read_status(struct tcpip_api_call_data *call)
{
  struct bp_status *s = (struct bp_status *)call;
  struct netif *sta = netif_find("wlan0");
  unsigned i;
  u32_t now = sys_now();
  /* Keep lwIP's call metadata intact; never accumulate into a reused snapshot. */
  memset(&s->wan_ready, 0, sizeof(*s) - offsetof(struct bp_status, wan_ready));
  bp_traffic_snapshot(s, now);
  s->wan_ready = sta && netif_is_up(sta) && netif_is_link_up(sta) &&
                 !ip4_addr_isany(netif_ip4_addr(sta));
  if (s->wan_ready) {
    const ip4_addr_t *a = netif_ip4_addr(sta);
    s->wan[0] = ip4_addr1(a); s->wan[1] = ip4_addr2(a);
    s->wan[2] = ip4_addr3(a); s->wan[3] = ip4_addr4(a);
  }
  s->uptime=now/1000U; s->peak=bp_peak; s->seen_down=bp_seen;
  s->down_stamp=bp_recent; s->last_down=(now-bp_recent)/1000U; s->last_full=(now-bp_full_time)/1000U;
  for(i=0;i<10;i++){if(s->uptime-bp_bins[i].sec<10U){s->up10+=bp_bins[i].up; s->down10+=bp_bins[i].down;}}
  if(sta) ip4addr_ntoa_r(netif_ip4_gw(sta),s->gw,sizeof(s->gw));
  ipaddr_ntoa_r(dns_getserver(0),s->dns,sizeof(s->dns));
  s->capacity = BP_NAPT_COUNT;
  for (i = 0; i < BP_NAPT_COUNT; i++) {
    const struct bp_napt_entry *e = &bp_flows[i];
    u32_t ttl = e->proto != 6 ? 60000U : (e->close_flags & 4) ? 10000U :
                e->close_flags == 3 ? 30000U : 300000U;
    if (e->proto && now - e->touched <= ttl) {
      unsigned j;
      ++s->used;
      if (e->proto == 6) {
        ++s->tcp_active;
        if (e->close_flags) ++s->tcp_closing;
      } else {
        ++s->udp_active;
      }
      for (j = 0; j < BP_TRAFFIC_CLIENTS; ++j) {
        if (s->clients[j].lease_ip == lwip_ntohl(e->inside)) {
          ++s->clients[j].active;
          break;
        }
      }
    }
  }
  s->full = bp_full;
  s->reaped = bp_tcp_reaped;
  s->closed = bp_tcp_closed_reaped;
  s->dns_req_in = bp_dns_req_in; s->dns_req_nat = bp_dns_req_nat;
  s->dns_reply_in = bp_dns_reply_in; s->dns_reply_nat = bp_dns_reply_nat;
  return ERR_OK;
}



