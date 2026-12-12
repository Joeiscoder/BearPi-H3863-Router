#ifndef BEARPI_STATUS_H
#define BEARPI_STATUS_H
#include <stddef.h>
#include <stdint.h>
#include "lwip/priv/tcpip_priv.h"
#define BP_TRAFFIC_CLIENTS 6
/* Successful NAPT translations only. Rates are bytes/s over ten completed
 * seconds. Host-order lease_ip matches netifapi_dhcps_get_client_ip(). */
struct bp_route_snapshot_data {
    struct tcpip_api_call_data call;
    unsigned attempted, failed, no_route;
    const char *last_reason;
};
extern err_t bp_route_snapshot(struct tcpip_api_call_data *data);

struct bp_client_traffic {
    uint64_t up_bytes, down_bytes;
    unsigned lease_ip, up_packets, down_packets, up_bps, down_bps;
    unsigned last_activity, active;
};
struct bp_status {
    struct tcpip_api_call_data call;
    unsigned wan_ready, wan[4], used, capacity;
    char gw[16], dns[48]; unsigned uptime, up10, down10, last_down, down_stamp, last_full, peak, seen_down;
    unsigned full, reaped, closed, dns_req_in, dns_req_nat, dns_reply_in, dns_reply_nat;
    uint64_t up_bytes, down_bytes;
    unsigned up_packets, down_packets, up_bps, down_bps;
    unsigned tcp_active, udp_active, tcp_closing, tcp_orphan, reverse_miss, invalid_l4;
    struct bp_client_traffic clients[BP_TRAFFIC_CLIENTS];
};
static inline const struct bp_client_traffic *bp_client_by_ip(const struct bp_status *s, unsigned lease_ip)
{
    unsigned i;
    for (i = 0; i < BP_TRAFFIC_CLIENTS; ++i) {
        if (lease_ip && s->clients[i].lease_ip == lease_ip) return &s->clients[i];
    }
    return NULL;
}
err_t bp_read_status(struct tcpip_api_call_data *call);
#endif


