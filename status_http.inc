#include "lwip/sockets.h"
#include "lwip/bearpi_status.h"
#include <stdio.h>
#include <los_memory.h>
#include "wifi_device.h"
#include <string.h>
#include <strings.h>
#include <stdlib.h>
#include <stdarg.h>
#include "securec.h"
#include "settings_http.inc"
#include "dashboard_html.inc"

/* Only this one HTTP task owns these buffers. Bound all dynamic values. */
static char web_json[6144];
static size_t web_pos;
static void web_printf(const char *fmt, ...)
{
    if (web_pos >= sizeof(web_json)) return;
    va_list ap;
    va_start(ap,fmt);
    int n=vsnprintf(web_json+web_pos,sizeof(web_json)-web_pos,fmt,ap);
    va_end(ap);
    if(n<0 || (size_t)n>=sizeof(web_json)-web_pos) web_pos=sizeof(web_json);
    else web_pos+=(size_t)n;
}

static void web_string(const char *text)
{
    const unsigned char *s=(const unsigned char *)text;
    web_printf("\"");
    for(; *s; ++s){
        if(*s=='"' || *s=='\\' || *s<32 || *s=='<' || *s=='>' || *s=='&')
            web_printf("\\u%04x",(unsigned)*s);
        else web_printf("%c",(int)*s);
    }
    web_printf("\"");
}

/* Avoid printf's optional long-long format support in embedded libc. */
static void web_number(uint64_t v)
{
    char digits[22]; unsigned n=sizeof(digits)-1;
    digits[n]=0;
    do {digits[--n]=(char)('0'+v%10U);v/=10U;} while(v);
    web_printf("%s",digits+n);
}

static int web_send(int fd,const char *data,size_t len)
{
    while(len){
        int n=send(fd,data,len>1200U?1200U:len,0);
        if(n<=0) return -1;
        data+=n; len-=(size_t)n;
    }
    return 0;
}

static void web_ok(int fd,const char *type,const char *data,size_t len)
{
    char hdr[380];
    int n=snprintf(hdr,sizeof(hdr),"HTTP/1.1 200 OK\r\nContent-Type: %s; charset=utf-8\r\nContent-Length: %u\r\n"
       "Cache-Control: no-store\r\nX-Frame-Options: DENY\r\nReferrer-Policy: no-referrer\r\n"
       "X-Content-Type-Options: nosniff\r\nConnection: close\r\n\r\n",type,(unsigned)len);
    if(n>0 && n<(int)sizeof(hdr) && web_send(fd,hdr,(size_t)n)==0) (void)web_send(fd,data,len);
}

static void web_snapshot(int fd)
{
    struct bp_status s={0};
    struct bp_route_snapshot_data rt={0};
    wifi_sta_info_stru st[BP_STA_MAX]={0}; uint32_t count=BP_STA_MAX;
    wifi_linked_info_stru link={0};
    LOS_MEM_POOL_STATUS mem={0};
    struct sockaddr_in peer={0}; socklen_t plen=sizeof(peer);
    if(tcpip_api_call(bp_read_status,&s.call)!=ERR_OK || tcpip_api_call(bp_route_snapshot,&rt.call)!=ERR_OK){
        bp_reply(fd,"503 Service Unavailable","状态读取失败");return;
    }
    int have_peer=getpeername(fd,(struct sockaddr*)&peer,&plen)==0;
    int have_clients=wifi_softap_get_sta_list(st,&count)==0 && count<=BP_STA_MAX;
    int have_link=s.wan_ready && wifi_sta_get_ap_info(&link)==0;
    unsigned kb=LOS_MemInfoGet(m_aucSysMem0,&mem)==0?mem.uwTotalFreeSize/1024U:0;
    web_pos=0;
    web_printf("{\"v\":2,\"ap\":"); web_string(bp_live.ap);
    web_printf(",\"ssid\":"); web_string(bp_live.up);
    web_printf(",\"wan\":%u,\"ip\":\"%u.%u.%u.%u\",\"rssi\":%d,\"channel\":%d",
        s.wan_ready,s.wan[0],s.wan[1],s.wan[2],s.wan[3],have_link?(int)link.rssi:0,have_link?(int)link.channel_num:0);
    web_printf(",\"aclCount\":%d,\"up10\":%u,\"down10\":%u,\"gw\":",acl_lock?(int)acl.n:-1,s.up10,s.down10);
    web_string(s.gw);web_printf(",\"dns\":");web_string(s.dns);
    web_printf(",\"uptime\":%u,\"free\":%u,\"last\":%d,\"up\":%u,\"down\":%u,\"upBytes\":",
        s.uptime,kb,s.seen_down?(int)s.last_down:-1,s.up_bps,s.down_bps);
    web_number(s.up_bytes);web_printf(",\"downBytes\":");web_number(s.down_bytes);
    web_printf(",\"upPackets\":%u,\"downPackets\":%u,\"used\":%u,\"cap\":%u,\"peak\":%u,\"full\":%u,\"fullAge\":%d,"
        "\"tcp\":%u,\"udp\":%u,\"closing\":%u,\"reaped\":%u,\"early\":%u,\"orphan\":%u,\"miss\":%u,\"bad\":%u,",
        s.up_packets,s.down_packets,s.used,s.capacity,s.peak,s.full,s.full?(int)s.last_full:-1,
        s.tcp_active,s.udp_active,s.tcp_closing,s.reaped,s.closed,s.tcp_orphan,s.reverse_miss,s.invalid_l4);
    web_printf("\"queries\":%u,\"queryNat\":%u,\"replies\":%u,\"replyNat\":%u,\"tx\":%u,\"txErr\":%u,"
        "\"noRoute\":%u,\"routeReason\":\"%s\",\"listOk\":%d,\"clients\":[",
        s.dns_req_in,s.dns_req_nat,s.dns_reply_in,s.dns_reply_nat,rt.attempted,rt.failed,rt.no_route,rt.last_reason,have_clients);
    struct netif *ap=netifapi_netif_find("ap0");
    for(unsigned i=0;have_clients && i<count;i++){
        uint8_t *m=st[i].mac_addr;
        ip_addr_t lease={0}; char ip[16]={0}; unsigned self=0;
        const struct bp_client_traffic *t=NULL;
        if(ap && netifapi_dhcps_get_client_ip(ap,m,6,&lease)==ERR_OK && IP_IS_V4(&lease) &&
           !ip4_addr_isany(ip_2_ip4(&lease))){
            ip4_addr_t display; display.addr=lwip_htonl(ip_2_ip4(&lease)->addr);
            ip4addr_ntoa_r(&display,ip,sizeof(ip));
            self=have_peer && peer.sin_addr.s_addr==display.addr;
            t=bp_client_by_ip(&s,ip_2_ip4(&lease)->addr);
        }
        web_printf("%s{\"mac\":\"%02X:%02X:%02X:%02X:%02X:%02X\",\"ip\":\"%s\",\"self\":%u,\"rssi\":%d,\"name\":",
            i?",":"",m[0],m[1],m[2],m[3],m[4],m[5],ip,self,(int)st[i].rssi);
        web_string(acl_alias(m));
        if(t){
            web_printf(",\"up\":%u,\"down\":%u,\"flows\":%u,\"age\":%u,\"upBytes\":",t->up_bps,t->down_bps,t->active,t->last_activity);
            web_number(t->up_bytes);web_printf(",\"upPackets\":%u,\"downPackets\":%u",t->up_packets,t->down_packets);web_printf(",\"downBytes\":");web_number(t->down_bytes);
        }
        web_printf("}");
    }
    web_printf("]}");
    if(web_pos>=sizeof(web_json)){bp_reply(fd,"503 Service Unavailable","快照过大");return;}
    web_ok(fd,"application/json",web_json,web_pos);
}

static int web_headers_ok(const char *req,int post)
{
    const char *p=strstr(req,"\r\n");
    int host=0,origin=0,form=0,length=0;
    if(!p)return 0;
    for(p+=2;*p && strncmp(p,"\r\n",2);){
        const char *end=strstr(p,"\r\n");
        if(!end || p[0]==' ' || p[0]=='\t')return 0;
        const char *v=memchr(p,':',(size_t)(end-p));
        if(!v || v==p || v[-1]==' ' || v[-1]=='\t')return 0;
        ++v;while(v<end && (*v==' '||*v=='\t'))++v;
        size_t z=(size_t)(end-v);
        if(!strncasecmp(p,"Host:",5)){
            if(++host!=1 || !((z==12 && !memcmp(v,"192.168.43.1",12)) ||
                (z==15 && !memcmp(v,"192.168.43.1:80",15))))return 0;
        } else if(!strncasecmp(p,"Origin:",7)){
            if(++origin!=1 || !((z==19 && !memcmp(v,"http://192.168.43.1",19)) ||
                (z==22 && !memcmp(v,"http://192.168.43.1:80",22))))return 0;
        } else if(!strncasecmp(p,"Content-Type:",13)){
            if(z>=33 && !strncasecmp(v,"application/x-www-form-urlencoded",33) && (z==33||v[33]==';'))++form;
        } else if(!strncasecmp(p,"Content-Length:",15)){
            if(++length>1 || z==0)return 0;
            for(;v<end;++v)if(*v<'0'||*v>'9')return 0;
        } else if(!strncasecmp(p,"Transfer-Encoding:",18))return 0;
        p=end+2;
    }
    return host==1 && (!post || (origin==1 && form==1 && length==1));
}

static void bp_http_client(int fd)
{
    static char req[4096];
    size_t got=0; int post,root;
#if LWIP_SO_SNDRCVTIMEO_NONSTANDARD
    int timeout=2000;
#else
    struct timeval timeout={2,0};
#endif
    if(setsockopt(fd,SOL_SOCKET,SO_RCVTIMEO,&timeout,sizeof(timeout))!=0 ||
       setsockopt(fd,SOL_SOCKET,SO_SNDTIMEO,&timeout,sizeof(timeout))!=0)return;
    uint32_t start=osKernelGetTickCount();
    for(int j=0;j<16 && got<sizeof(req)-1;j++){
        int n=recv(fd,req+got,sizeof(req)-1-got,0);
        if(n<=0 || memchr(req+got,0,(size_t)n))goto finish;
        got+=(size_t)n; req[got]=0;
        if(strstr(req,"\r\n\r\n"))break;
        if(osKernelGetTickCount()-start>3U*osKernelGetTickFreq())break;
    }
    if(!strstr(req,"\r\n\r\n")){bp_reply(fd,"431 Request Header Fields Too Large","请求头不完整");goto finish;}
    post=!strncmp(req,"POST /settings HTTP/1.",22);
    if(!web_headers_ok(req,post)){bp_reply(fd,"403 Forbidden","请直接通过 http://192.168.43.1/ 打开管理页");goto finish;}
    root=!strncmp(req,"GET / HTTP/1.",13);
    if(post || !strncmp(req,"GET /settings HTTP/1.",21) || (root && !bp_live.up[0])){
        bp_settings(fd,req,got,sizeof(req));
    } else if(root){
        web_ok(fd,"text/html",bp_dashboard,sizeof(bp_dashboard)-1);
    } else if(bp_live.up[0] && !strncmp(req,"GET /api/status HTTP/1.",23)){
        web_snapshot(fd);
    } else if(bp_live.up[0] && !strncmp(req,"GET /clients HTTP/1.",20)){
        acl_page(fd);
    } else {
        bp_reply(fd,"404 Not Found","未找到页面");
    }
finish:
    (void)memset_s(req,sizeof(req),0,sizeof(req));
}
static void bp_status_task(void *unused)
{
    int server;
    struct ifreq iface = {0};
    struct sockaddr_in addr = {0};
    (void)unused;
    server = socket(AF_INET, SOCK_STREAM, 0);
    if (server < 0) return;
    memcpy(iface.ifr_name, "ap0", sizeof("ap0"));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(80);
    addr.sin_addr.s_addr = htonl(0xc0a82b01UL);
    /* Do not listen at all if the interface restriction fails. */
    if (setsockopt(server, SOL_SOCKET, SO_BINDTODEVICE, &iface, sizeof(iface)) != 0 ||
        bind(server, (struct sockaddr *)&addr, sizeof(addr)) != 0 || listen(server, 2) != 0) {
        PRINT("[MGMT] start failed; not exposed\r\n");
        lwip_close(server);
        return;
    }
    PRINT("[MGMT] listening on ap0 only\r\n");
    for (;;) {
        int fd = accept(server, NULL, NULL);
        if (fd < 0) { osal_msleep(200); continue; }
        bp_http_client(fd);
        lwip_close(fd);
    }
    lwip_close(server);
}

static void bp_start_status(void)
{
    acl_init();
    const osThreadAttr_t attr = {.name = "bp_status", .stack_size = 12288,
                                 .priority = osPriorityBelowNormal};
    if (!osThreadNew(bp_status_task, NULL, &attr)) PRINT("[MGMT] task failed\r\n");
}


