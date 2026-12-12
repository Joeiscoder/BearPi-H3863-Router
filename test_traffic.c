/* Offline-only harness. The Python runner inserts the production header and
 * NAPT implementation in place of the markers below. No physical interfaces. */
#include <stdint.h>
#include <stddef.h>
typedef uint8_t u8_t;
typedef uint16_t u16_t;
typedef uint32_t u32_t;
typedef int err_t;
typedef struct { u32_t addr; } ip4_addr_t;
struct tcpip_api_call_data { unsigned stamp; };
struct pbuf { void *payload; u16_t len; };
struct ip_hdr { u8_t pad[10]; u16_t _chksum; };
struct dyn_lease_addr {
    ip4_addr_t cli_addr;
    u8_t flags, cli_hwaddr[16];
};
struct dhcps {
    ip4_addr_t start_addr;
    u8_t lease_num;
    struct dyn_lease_addr leasearr[6];
};
struct netif { ip4_addr_t ip, mask; struct dhcps *dhcps; };
static struct dhcps dhcp;
static struct netif lan_if, wan_if;
static u32_t clock_ms;
#define sys_now() clock_ms
#define netif_find(name) ((name)[0] == 'a' ? &lan_if : &wan_if)
#define netif_is_up(p) ((p)->ip.addr != 0)
#define netif_is_link_up(p) netif_is_up(p)
#define netif_ip4_addr(p) (&(p)->ip)
#define netif_ip4_netmask(p) (&(p)->mask)
#define ip4_addr_get_u32(ptr) ((ptr)->addr)
#define ip4_addr_isany(ptr) (!(ptr)->addr)
#define ip4_addr1(p) (((const u8_t *)(p))[0])
#define ip4_addr2(p) (((const u8_t *)(p))[1])
#define ip4_addr3(p) (((const u8_t *)(p))[2])
#define ip4_addr4(p) (((const u8_t *)(p))[3])
#define ip4addr_ntoa_r(...) ((void)0)
#define ipaddr_ntoa_r(...) ((void)0)
#define inet_chksum(...) 0
#define LWIP_PLATFORM_DIAG(x) ((void)0)
#define ERR_OK 0
static u32_t lwip_ntohl(u32_t x) {
    return (x << 24) | ((x & 0xff00) << 8) | ((x >> 8) & 0xff00) | (x >> 24);
}
#define PP_HTONL lwip_ntohl
void *memset(void *dst, int ch, size_t n) {
    u8_t *d = dst;
    while (n--) *d++ = ch;
    return dst;
}
void *memcpy(void *dst, const void *src, size_t n) {
    u8_t *d = dst;
    const u8_t *s = src;
    while (n--) *d++ = *s++;
    return dst;
}
int memcmp(const void *a, const void *b, size_t n) {
    const u8_t *x = a, *y = b;
    while (n--) if (*x++ != *y++) return 1;
    return 0;
}
/* INSERT_STATUS */
/* INSERT_NAPT */
#line 1 "accounting_tests"
#define A 0xc0a82b04U
#define B (A+5U)
#define PEER 0xc000020bU
#define WAN 0xc6336403U
#define CHECK(x) do { if (!(x)) return -__LINE__; ++passed; } while(0)
static int packet(int up, u32_t client, u8_t proto, u16_t port, u16_t remote,
                  u16_t size, u8_t flags, int fragmented) {
    u8_t pkt[1500] = {0};
    struct pbuf frame = {pkt, size};
    u32_t src = lwip_ntohl(up ? client : PEER), dst = lwip_ntohl(up ? PEER : WAN);
    memcpy(pkt + 12, &src, 4);
    memcpy(pkt + 16, &dst, 4);
    pkt[9] = proto;
    pkt[6] = fragmented ? 0x20 : 0;
    bp_put16(pkt + 20, up ? port : remote);
    bp_put16(pkt + 22, up ? remote : port);
    pkt[33] = flags;
    return bp_napt(&frame, up ? &lan_if : &wan_if, 20, size);
}
int unit_tests(void) {
    unsigned passed = 0, tx, rx;
    struct bp_status s;
    const struct bp_client_traffic *a, *b;
    struct bp_traffic_meter m = {0};
    lan_if.ip.addr = lwip_ntohl(0xc0a82b01U);
    lan_if.mask.addr = lwip_ntohl(0xffffff00U);
    wan_if.ip.addr = lwip_ntohl(WAN);
    lan_if.dhcps = &dhcp;
    dhcp.start_addr.addr = A;
    dhcp.lease_num = 6;
    dhcp.leasearr[0].cli_addr.addr = A;
    dhcp.leasearr[0].flags = dhcp.leasearr[5].flags = 2;
    dhcp.leasearr[5].cli_addr.addr = B;
    dhcp.leasearr[0].cli_hwaddr[5] = 1;
    dhcp.leasearr[5].cli_hwaddr[5] = 2;
    s.call.stamp = 0x12345678;
    clock_ms = 20000;
    bp_read_status(&s.call);
    CHECK(!bp_client_by_ip(&s,A) && !s.up_packets && !s.used && s.wan_ready);
    CHECK(packet(1,A,17,1000,53,1200,0,0) == 1);
    CHECK(packet(0,A,17,BP_NAPT_PORT,53,500,0,0) == 1);
    CHECK(packet(1,B,6,2000,443,400,2,0) == 1);
    CHECK(packet(0,B,6,BP_NAPT_PORT+1,443,100,0x11,0) == 1);
    CHECK(packet(1,B,6,2000,443,100,0x11,0) == 1);
    bp_read_status(&s.call);
    CHECK(!s.up_bps && !s.down_bps);
    clock_ms += 3000;
    bp_read_status(&s.call);
    bp_read_status(&s.call);
    CHECK(s.call.stamp == 0x12345678 && s.up_packets == 3 && s.down_packets == 2);
    CHECK(s.up_bytes == 1700 && s.down_bytes == 600);
    CHECK(s.up_bps == 170 && s.down_bps == 60);
    CHECK(s.used == 2 && s.peak == 2 && s.udp_active == 1);
    CHECK(s.tcp_active == 1 && s.tcp_closing == 1);
    CHECK(s.dns_req_nat == 1 && s.dns_reply_nat == 1);
    a = bp_client_by_ip(&s,A); b = bp_client_by_ip(&s,B);
    CHECK(a && b && !bp_client_by_ip(&s,lwip_ntohl(A)));
    CHECK(a->active == 1 && a->up_packets == 1 && a->down_packets == 1);
    CHECK(a->up_bytes == 1200 && a->down_bytes == 500 && a->last_activity == 3);
    CHECK(a->up_bps == 120 && a->down_bps == 50);
    CHECK(b->active == 1 && b->up_packets == 2 && b->down_packets == 1);
    CHECK(b->up_bytes == 500 && b->down_bytes == 100 && b->last_activity == 3);
    CHECK(packet(1,B,6,7788,443,40,0x10,0) == -1);
    CHECK(packet(0,A,17,BP_NAPT_PORT,123,60,0,0) == -1);
    CHECK(packet(1,A,17,1000,53,60,0,1) == -1);
    bp_read_status(&s.call);
    CHECK(s.tcp_orphan == 1 && s.reverse_miss == 1 && s.invalid_l4 == 1);
    CHECK(s.up_bytes == 1700 && s.down_bytes == 600 && s.used == 2);
    CHECK(packet(1,B+1,17,3000,123,200,0,0) == 1);
    bp_read_status(&s.call);
    CHECK(!bp_client_by_ip(&s,B+1) && s.up_bytes == 1900);
    dhcp.leasearr[0].cli_hwaddr[5] = 3;
    bp_read_status(&s.call);
    CHECK(!bp_client_by_ip(&s,A));
    CHECK(packet(1,A,17,1000,53,300,0,0) == 1);
    bp_read_status(&s.call);
    a = bp_client_by_ip(&s,A);
    CHECK(a && a->up_bytes == 300 && !a->down_bytes && a->up_packets == 1);
    dhcp.leasearr[0].flags = 0;
    dhcp.lease_num = 5;
    bp_read_status(&s.call);
    CHECK(!bp_client_by_ip(&s,A) && !bp_client_by_ip(&s,B));
    clock_ms = 50000;
    bp_read_status(&s.call);
    CHECK(s.tcp_active == 1 && s.used == 3 && !s.up_bps && !s.down_bps);
    ++clock_ms;
    bp_read_status(&s.call);
    CHECK(!s.tcp_active && s.used == 2);
    clock_ms = 83001;
    bp_read_status(&s.call);
    CHECK(!s.used && s.up_bytes == 2200 && s.down_bytes == 600);
    m.up_bytes = 0xffffffffULL;
    bp_meter_add(&m,0,100,1);
    bp_meter_add(&m,10,200,0);
    CHECK(m.up_bytes == 0x100000063ULL);
    bp_meter_rate(&m,10,&tx,&rx);
    CHECK(tx == 10 && !rx);
    bp_meter_rate(&m,11,&tx,&rx);
    CHECK(!tx && rx == 20);
    bp_meter_add(&m,11,500,1);
    bp_meter_rate(&m,12,&tx,&rx);
    CHECK(tx == 50 && rx == 20);
    bp_meter_rate(&m,22,&tx,&rx);
    CHECK(!tx && !rx);
    unsigned accepted=0;
    for(unsigned k=0;k<495;k++) accepted+=packet(1,A+k%3,17,4000+k/3,443,80,0,0)==1;
    CHECK(accepted==495);
    CHECK(packet(1,A,17,5000,443,80,0,0)==1);
    CHECK(packet(1,A,17,5001,443,80,0,0)==-1);
    CHECK(packet(1,A+2,17,4164,443,80,0,0)==1);
    CHECK(packet(1,A+2,17,4164,443,80,0,0)==1);
    CHECK(packet(0,A,17,BP_NAPT_PORT+495,443,80,0,0)==1);
    accepted=0;
    for(unsigned k=0;k<16;k++) accepted+=packet(1,A+k%3,17,6000+k,53,80,0,0)==1;
    CHECK(accepted==16);
    CHECK(packet(0,A,17,BP_NAPT_PORT+511,53,80,0,0)==1);
    CHECK(packet(1,A,17,6500,53,80,0,0)==-1);
    bp_read_status(&s.call);
    CHECK(s.capacity==512 && s.used==512 && s.full==2);
    clock_ms+=60001;
    CHECK(packet(1,A,17,5000,443,80,0,0)==1);
    bp_read_status(&s.call);
    CHECK(s.used==1);
    return (int)passed;
}
