#define BP_STA_MAX 8U
#define BP_ACL_KEY 0x5BA4
#define BP_ALIAS_BASE 0x5BA5U
#define BP_ALIAS_GROUPS 4U
#define BP_ALIAS_GROUP_SIZE 4U
typedef struct { uint8_t mac[6]; char name[33]; } bp_label;
typedef struct { bp_label row[BP_ALIAS_GROUP_SIZE]; } bp_alias_group;
/* The single HTTP owner task mutates these; the ACL worker only reads acl. */
static bp_alias_group bp_names[BP_ALIAS_GROUPS];
static unsigned bp_names_ready;
static int bp_name_ok(const char *text)
{
    /* Names are reused as plain text and quoted values, never interpreted as HTML. */
    const unsigned char *p=(const unsigned char *)text;
    while(*p) {
        unsigned c=*p++;
        if(c<32 || c==127 || c=='<' || c=='>' || c=='&' || c==39 || c==34) return 0;
        if(c<128) continue;
        if(c<194 || c>244 || (c==224 && *p<160) || (c==237 && *p>=160) ||
           (c==240 && *p<144) || (c==244 && *p>=144)) return 0;
        unsigned left=c<224?1U:c<240?2U:3U;
        while(left--) if((*p++ & 192U)!=128U) return 0;
    }
    return 1;
}
static void bp_names_init(void)
{
    for(unsigned k=0;k<BP_ALIAS_GROUPS;k++) {
        uint16_t bytes=0;
        bp_alias_group *g=&bp_names[k];
        errcode_t rc=uapi_nv_read(BP_ALIAS_BASE+k,sizeof(*g),&bytes,(uint8_t *)g);
        if(rc==ERRCODE_NV_KEY_NOT_FOUND) { memset(g,0,sizeof(*g));continue; }
        if(rc!=0 || bytes!=sizeof(*g)) return;
        for(unsigned j=0;j<BP_ALIAS_GROUP_SIZE;j++){
            if(!memchr(g->row[j].name,0,sizeof(g->row[j].name)) || !bp_name_ok(g->row[j].name)) return;
        }
    }
    bp_names_ready=1;
}
static const char *acl_alias(const uint8_t *mac)
{
    if(bp_names_ready) for(unsigned g=0;g<BP_ALIAS_GROUPS;g++){
        for(unsigned j=0;j<BP_ALIAS_GROUP_SIZE;j++){
            const bp_label *v=&bp_names[g].row[j];
            if(v->name[0] && !memcmp(v->mac,mac,6)) return v->name;
        }
    }
    return "";
}
typedef struct { unsigned n; uint8_t m[16][6]; } bp_acl;
static bp_acl acl;
static osMutexId_t acl_lock;
static int acl_index(const bp_acl *a,const uint8_t *m)
{
    for(unsigned j=0;j<a->n;j++) if(!memcmp(a->m[j],m,6)) return (int)j;
    return -1;
}
static void acl_poll(void *arg)
{
    (void)arg;
    for(;;){
        wifi_sta_info_stru st[BP_STA_MAX]={0};
        uint32_t count=BP_STA_MAX;
        osal_msleep(3000);
        if(osMutexAcquire(acl_lock,0)!=osOK) continue;
        int active=acl.n!=0;
        osMutexRelease(acl_lock);
        if(!active || wifi_softap_get_sta_list(st,&count)!=0) continue;
        for(unsigned j=0;j<count && j<BP_STA_MAX;j++){
            if(osMutexAcquire(acl_lock,0)!=osOK) continue;
            int blocked=acl_index(&acl,st[j].mac_addr)>=0;
            osMutexRelease(acl_lock);
            if(blocked) (void)wifi_softap_deauth_sta(st[j].mac_addr,6);
        }
    }
}
static void acl_init(void)
{
    uint16_t n=0;
    errcode_t rc=uapi_nv_read(BP_ACL_KEY,sizeof(acl),&n,(uint8_t *)&acl);
    if(rc==ERRCODE_NV_KEY_NOT_FOUND) memset(&acl,0,sizeof(acl));
    else if(rc!=0 || n!=sizeof(acl) || acl.n>16) return;
    bp_names_init();
    acl_lock=osMutexNew(NULL);
    const osThreadAttr_t attr={.name="bp_acl",.stack_size=3072,.priority=osPriorityBelowNormal};
    if(acl_lock && !osThreadNew(acl_poll,NULL,&attr)) {osMutexDelete(acl_lock);acl_lock=NULL;}
}
static int bp_read_target(const char *action,uint8_t mac[6])
{
    if(strlen(action)!=18) return 0;
    for(unsigned j=0;j<6;j++){
        const char *s=action+1+j*3;
        if(bp_hex(s[0])<0 || bp_hex(s[1])<0 || (j<5 && s[2]!=':')) return 0;
        mac[j]=(uint8_t)(bp_hex(s[0])*16+bp_hex(s[1]));
    }
    return !(mac[0]&1) && memcmp(mac,"\0\0\0\0\0\0",6)!=0;
}

static void acl_rename(int fd,const char *action,const char *name)
{
    uint8_t mac[6];
    int slot=-1,free_slot=-1;
    if(!bp_names_ready || !acl_lock || action[0]!='R' || !bp_read_target(action,mac) ||
       strlen(name)>32 || !bp_name_ok(name)){
        bp_reply(fd,"400 Bad Request",BP_HEAD "备注不可用或格式有误。请用 32 字节内的中英文，不含尖括号、引号或 &amp;。<a href=/clients>返回</a>");return;
    }
    for(unsigned k=0;k<BP_ALIAS_GROUPS*BP_ALIAS_GROUP_SIZE;k++){
        bp_label *v=&bp_names[k/BP_ALIAS_GROUP_SIZE].row[k%BP_ALIAS_GROUP_SIZE];
        if(!v->name[0]) {if(free_slot==-1)free_slot=(int)k;}
        else if(!memcmp(v->mac,mac,6)){slot=(int)k;break;}
    }
    if(slot<0){
        wifi_sta_info_stru st[BP_STA_MAX]={0}; uint32_t count=BP_STA_MAX;
        int known=acl_index(&acl,mac)>=0;
        if(!known && !wifi_softap_get_sta_list(st,&count) && count<=BP_STA_MAX){
            for(unsigned j=0;j<count;j++) if(!memcmp(st[j].mac_addr,mac,6)) known=1;
        }
        if(!known || free_slot<0 || !name[0]){
            bp_reply(fd,"400 Bad Request",BP_HEAD "请给列表中的设备填写备注。最多 16 条，清空旧备注可释放名额。<a href=/clients>返回</a>");return;
        }
        slot=free_slot;
    }
    unsigned g=(unsigned)slot/BP_ALIAS_GROUP_SIZE;
    bp_alias_group update=bp_names[g],check={0};
    bp_label *v=&update.row[(unsigned)slot%BP_ALIAS_GROUP_SIZE];
    memset(v,0,sizeof(*v));
    if(name[0]) {memcpy(v->mac,mac,6);memcpy(v->name,name,strlen(name));}
    if(memcmp(&update,&bp_names[g],sizeof(update))) {
        uint16_t n=0;
        if(uapi_nv_write(BP_ALIAS_BASE+g,(const uint8_t *)&update,sizeof(update))!=0 ||
           uapi_nv_read(BP_ALIAS_BASE+g,sizeof(check),&n,(uint8_t *)&check)!=0 ||
           n!=sizeof(update) || memcmp(&update,&check,sizeof(check))){
            bp_reply(fd,"500 Internal Server Error",BP_HEAD "备注读写校验失败。<a href=/clients>返回</a>");return;
        }
        bp_names[g]=update;
    }
    bp_reply(fd,"200 OK",BP_HEAD "备注已更新。<a href=/clients>返回接入管理</a>");
}

/* No page-sized buffer; connection close marks the end of the HTTP response. */
static int bp_client_write(int fd,const char *s)
{
    size_t left=strlen(s);
    while(left){
        int n=send(fd,s,left,0);
        if(n<=0) return 0;
        s+=n;left-=(size_t)n;
    }
    return 1;
}
static int bp_client_card(int fd,const uint8_t *m,const char *ip,int rssi,
                          int current,int allow_kick,int blocked)
{
    char mac[18],buf[768],signal[32]="";
    const char *alias=acl_alias(m);
    snprintf(mac,sizeof(mac),"%02X:%02X:%02X:%02X:%02X:%02X",m[0],m[1],m[2],m[3],m[4],m[5]);
    if(rssi<0) snprintf(signal,sizeof(signal)," · %d dBm",rssi);
    snprintf(buf,sizeof(buf),"<article><strong>%s</strong> <b>%s</b>%s<p><code>%s</code><br>%s%s</p>",
       *alias?alias:"未命名设备",current?"本机":ip?"在线":"离线",blocked?" · 已拉黑":"",
       mac,ip?ip:"未连接",signal);
    if(!bp_client_write(fd,buf)) return 0;
    if(bp_names_ready){
        snprintf(buf,sizeof(buf),"<details><summary>编辑备注</summary><form method=post action=/settings>"
           "<label>备注（留空删除）<input name=r value='%s' maxlength=32 placeholder='如：书房插座'></label>"
           "<label>管理密码<input name=t type=password required maxlength=63 autocomplete=current-password></label>"
           "<button name=x value='R%s'>保存备注</button></form></details>",alias,mac);
        if(!bp_client_write(fd,buf)) return 0;
    }
    if(blocked || (ip && !current && allow_kick)){
        snprintf(buf,sizeof(buf),"<details><summary>%s</summary><form method=post action=/settings>"
            "<label>管理密码<input type=password name=t required maxlength=63 autocomplete=current-password></label>"
            "<button name=x value='%c%s'>%s</button>", blocked?"解除限制":"连接控制",
            blocked?'U':'K',mac,blocked?"解除黑名单":"踢下线");
        if(!bp_client_write(fd,buf))return 0;
        if(!blocked){
            snprintf(buf,sizeof(buf),"<button class=danger name=x value='B%s' onclick='return confirm(&quot;确定加入黑名单？&quot;)'>加入黑名单</button>",mac);
            if(!bp_client_write(fd,buf))return 0;
        }
        if(!bp_client_write(fd,"</form></details>"))return 0;
    }
    return bp_client_write(fd,"</article>");
}
static void acl_page(int fd)
{
    wifi_sta_info_stru st[BP_STA_MAX]={0};
    uint32_t count=BP_STA_MAX;
    struct sockaddr_in peer={0}; socklen_t len=sizeof(peer);
    struct netif *ap=netifapi_netif_find("ap0");
    char ips[BP_STA_MAX][32]={{0}},text[192];
    int self=-1;
    if(!acl_lock || wifi_softap_get_sta_list(st,&count)!=0 || count>BP_STA_MAX){
        bp_reply(fd,"503 Service Unavailable","无法读取设备列表，请稍后再试。");return;
    }
    int have_peer=ap && getpeername(fd,(struct sockaddr *)&peer,&len)==0;
    for(unsigned j=0;j<count;j++){
        ip_addr_t lease={0};
        if(ap && netifapi_dhcps_get_client_ip(ap,st[j].mac_addr,6,&lease)==ERR_OK &&
           IP_IS_V4(&lease) && !ip4_addr_isany(ip_2_ip4(&lease))){
            ip4_addr_t ip;
            ip.addr=lwip_htonl(ip_2_ip4(&lease)->addr);
            ip4addr_ntoa_r(&ip,ips[j],sizeof(ips[j]));
            if(have_peer && ip.addr==peer.sin_addr.s_addr)self=(int)j;
        } else snprintf(ips[j],sizeof(ips[j]),"无 DHCP 租约");
    }
    if(!bp_client_write(fd,"HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=utf-8\r\n"
        "Cache-Control: no-store\r\nX-Frame-Options: DENY\r\nConnection: close\r\n\r\n"
        BP_HEAD "<style>article{background:white;border-radius:14px;padding:16px;margin:12px 0;overflow-wrap:anywhere}"
        "article b{color:#02786f;font-size:14px}article p{margin:6px 0;color:#496570}"
        "summary{cursor:pointer;padding:9px 0;border-top:1px solid #edf1f4}code{user-select:all}"
        "article form{padding:8px 0}button.danger{background:#a43521}</style>"
        "<a href=/>← 状态首页</a> · <a href=/clients>刷新</a><h1>接入管理</h1>"
        "<small>备注按 MAC 保存，最多 16 条，每条 32 字节。使用随机 MAC 时可能显示为新设备。备注对热点内设备可见，请勿填写隐私信息。</small>"))return;
    if(self<0 && !bp_client_write(fd,"<p>无法识别本机，已禁用踢下线和拉黑。请使用 DHCP 自动获取地址。</p>"))return;
    if(!bp_names_ready && !bp_client_write(fd,"<p>备注存储不可用，暂时无法编辑。</p>"))return;
    snprintf(text,sizeof(text),"<h2>当前在线 · %u</h2>",(unsigned)count);
    if(!bp_client_write(fd,text))return;
    bp_acl shown={0};
    for(unsigned j=0;j<count;j++){
        memcpy(shown.m[shown.n++],st[j].mac_addr,6);
        if(!bp_client_card(fd,st[j].mac_addr,ips[j],st[j].rssi,self==(int)j,self>=0,
                            acl_index(&acl,st[j].mac_addr)>=0))return;
    }
    snprintf(text,sizeof(text),"<h2>黑名单 · %u / 16</h2>",acl.n);
    if(!bp_client_write(fd,text) || !bp_client_write(fd,"<small>踢下线后可重连。黑名单每 3 秒检查一次，重新接入后再次断开；仍在线的设备显示在上方。</small>"))return;
    for(unsigned j=0;j<acl.n;j++){
        if(acl_index(&shown,acl.m[j])<0 && !bp_client_card(fd,acl.m[j],NULL,0,0,0,1))return;
    }
    if(!bp_client_write(fd,"<h2>其他离线备注</h2>"))return;
    int offline=0;
    if(bp_names_ready) for(unsigned k=0;k<BP_ALIAS_GROUPS;k++){
        for(unsigned j=0;j<BP_ALIAS_GROUP_SIZE;j++){
            const bp_label *v=&bp_names[k].row[j];
            if(v->name[0] && acl_index(&shown,v->mac)<0 && acl_index(&acl,v->mac)<0){
                offline=1;
                if(!bp_client_card(fd,v->mac,NULL,0,0,0,0))return;
            }
        }
    }
    (void)bp_client_write(fd,offline?"</html>":"<small>暂无其他备注</small></html>");
}
static void acl_action(int fd,const char *action)
{
    uint8_t mac[6]; char op=action[0];
    if(!acl_lock || !strchr("KBU",op) || !bp_read_target(action,mac)) goto bad;
    if(op!='U'){
        struct sockaddr_in peer={0}; socklen_t len=sizeof(peer);
        struct netif *ap=netifapi_netif_find("ap0");
        wifi_sta_info_stru st[BP_STA_MAX]={0}; uint32_t count=BP_STA_MAX;
        int self=0, target=0;
        if(!ap || getpeername(fd,(struct sockaddr *)&peer,&len)!=0 ||
           wifi_softap_get_sta_list(st,&count)!=0 || count>BP_STA_MAX) goto bad;
        for(unsigned j=0;j<count;j++){
            ip_addr_t ip={0};
            if(!memcmp(st[j].mac_addr,mac,6)) target=1;
            if(netifapi_dhcps_get_client_ip(ap,st[j].mac_addr,6,&ip)==ERR_OK &&
               lwip_htonl(ip_2_ip4(&ip)->addr)==peer.sin_addr.s_addr){
                if(!memcmp(st[j].mac_addr,mac,6)) goto bad;
                self=1;
            }
        }
        if(!self || !target) goto bad;
    }
    if(op!='K'){
        bp_acl v=acl,check={0}; uint16_t n=0;
        int ix=acl_index(&v,mac);
        if(op=='U'){
            if(ix<0) goto bad;
            --v.n;
            if((unsigned)ix!=v.n) memcpy(v.m[ix],v.m[v.n],6);
            memset(v.m[v.n],0,6);
        } else {
            if(ix>=0 || v.n>=16) goto bad;
            memcpy(v.m[v.n++],mac,6);
        }
        if(uapi_nv_write(BP_ACL_KEY,(const uint8_t *)&v,sizeof(v))!=0 ||
           uapi_nv_read(BP_ACL_KEY,sizeof(check),&n,(uint8_t *)&check)!=0 ||
           n!=sizeof(v) || memcmp(&check,&v,n)){
            bp_reply(fd,"500 Internal Server Error","黑名单读写校验失败");return;
        }
        osMutexAcquire(acl_lock,osWaitForever);acl=v;osMutexRelease(acl_lock);
    }
    if(op!='U' && wifi_softap_deauth_sta(mac,6)!=0){
        bp_reply(fd,"503 Service Unavailable",op=='B'?"已保存黑名单，等待定时检查":"断开失败，请刷新设备列表");return;
    }
    bp_reply(fd,"200 OK",BP_HEAD "操作已提交。<a href=/clients>返回接入管理</a>");return;
bad:
    bp_reply(fd,"400 Bad Request",BP_HEAD "未执行：请检查设备是否在线、管理手机是否使用 DHCP、是否选中了自己或名单已满。<a href=/clients>返回</a>");
}



