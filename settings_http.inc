#include "mbedtls/pkcs5.h"
#define BP_OWNER 0x5BA3
static int owner_state(uint8_t hash[32]){
 uint16_t n=0; errcode_t rc=uapi_nv_read(BP_OWNER,32,&n,hash);
 if(rc==ERRCODE_NV_KEY_NOT_FOUND)return 0;
 return (rc==0 && n==32)?1:-1;
}
static int owner_hash(const char *pw,uint8_t hash[32]){
 static const unsigned char salt[]="60a5f01e33c341efb5c6b8af09d0bddd";
 return mbedtls_pkcs5_pbkdf2_hmac_ext(MBEDTLS_MD_SHA256,(const unsigned char*)pw,strlen(pw),salt,sizeof(salt)-1,10000,32,hash);
}
#include "reboot_porting.h"
#define BP_HEAD "<!doctype html><html lang=zh-CN><meta charset=utf-8><meta name=viewport content='width=device-width,initial-scale=1'>" \
    "<meta name=referrer content=same-origin><title>小熊派 · 本地管理</title><style>" \
    "body{font:16px/1.6 system-ui;color:#163f45;background:#edf5f7;max-width:520px;margin:2vh auto;padding:16px}" \
    "form{background:white;border-radius:16px;padding:18px;margin:14px 0}h1,h2{margin:4px 0}h2{font-size:19px}" \
    "input,button,select{display:block;box-sizing:border-box;width:100%;font-size:16px;padding:11px;margin:6px 0 14px;border:1px solid #aec6cd;border-radius:8px}" \
    "button{background:#057c7d;color:white}input[type=checkbox]{display:inline;width:auto;margin-right:8px}" \
    "small{color:#40656a}a{color:#076a6a}nav{display:flex;gap:1em;flex-wrap:wrap}p{overflow-wrap:anywhere}</style>"
#define BP_PW "<label>管理密码<input required type=password name=t maxlength=63 autocomplete=current-password></label>"
#define BP_BACK "<p><a href=/settings>返回设置</a>　<a href=/>查看状态</a></p>"
static const char bp_first[] = BP_HEAD
    "<small>BEARPI H3863 · 01 / 02</small><h1>创建管理密码</h1>"
    "<form method=post action=/settings>新管理密码<input type=password name=t required minlength=10 maxlength=63 autocomplete=new-password>"
    "再次输入<input type=password name=c required maxlength=63 autocomplete=new-password>"
    "<small>10–63 字节。只用于本地管理，不要使用校园网密码。在可信热点上操作。</small><button>保存并继续</button></form>";

static int bp_reply_write(int fd, const char *buf, size_t len)
{
    while (len) {
        int n = send(fd, buf, len, 0);
        if (n <= 0) return 0;
        buf += n;
        len -= (size_t)n;
    }
    return 1;
}

static void bp_reply(int fd, const char *status, const char *body)
{
    char hdr[320];
    size_t len = strlen(body);
    int n = snprintf(hdr,sizeof(hdr),"HTTP/1.1 %s\r\nContent-Type: text/html; charset=utf-8\r\nContent-Length: %u\r\n"
        "Cache-Control: no-store\r\nX-Frame-Options: DENY\r\nX-Content-Type-Options: nosniff\r\n"
        "Referrer-Policy: same-origin\r\nConnection: close\r\n\r\n",status,(unsigned)len);
    if (n>0 && n<(int)sizeof(hdr) && bp_reply_write(fd,hdr,(size_t)n)) (void)bp_reply_write(fd,body,len);
}

/* Valid for quoted HTML attributes and text, not script or URL contexts. */
static int bp_html_escape(char *out, size_t cap, const char *s)
{
    size_t used = 0;
    if (!cap) return 0;
    out[0] = 0;
    while (*s) {
        const char *esc = NULL;
        switch (*s) {
        case '&': esc = "&amp;"; break;
        case '<': esc = "&lt;"; break;
        case '>': esc = "&gt;"; break;
        case '"': esc = "&quot;"; break;
        case 39: esc = "&#39;"; break;
        default: break;
        }
        size_t n = esc ? strlen(esc) : 1;
        if (n >= cap-used) { out[used]=0; return 0; }
        if (esc) memcpy(out+used,esc,n);
        else out[used]=*s;
        used += n;
        s++;
    }
    out[used]=0;
    return 1;
}
static int bp_hex(char c) { return c>='0'&&c<='9'?c-'0':c>='A'&&c<='F'?c-'A'+10:c>='a'&&c<='f'?c-'a'+10:-1; }
static int bp_decode(char *out,size_t cap,const char *s){
 size_t n=0; while(*s){unsigned char c=(unsigned char)*s++; if(c=='%'){if(!s[0]||!s[1]||bp_hex(s[0])<0||bp_hex(s[1])<0)return 0;c=(bp_hex(s[0])<<4)|bp_hex(s[1]);s+=2;}else if(c=='+')c=' '; if(c<32||c==127||n+1>=cap)return 0;out[n++]=(char)c;}out[n]=0;return 1;
}

#include "client_acl.inc"

/* The HTTP server is single-threaded. Keep the page off the MCU task stack. */
static void bp_form(int fd, const bp_conf *saved, int pending)
{
    static char page[5200];
    char up[193], ap[193];
    if (!bp_html_escape(up,sizeof(up),saved->up) || !bp_html_escape(ap,sizeof(ap),saved->ap)) {
        bp_reply(fd,"500 Internal Server Error","网络名称异常"); return;
    }
    int n=snprintf(page,sizeof(page),"%s"
        "<small>BEARPI H3863 · 本地管理</small><h1>%s</h1>"
        "<nav><a href=/>状态</a><a href=#wifi>无线网络</a><a href=#admin>管理密码</a><a href=#restart>重启</a></nav>"
        "<p>%s</p><small>本页使用 HTTP，仅在可信热点操作。请勿输入校园网门户密码。</small>"
        "<form id=wifi method=post action=/settings autocomplete=off><h2>上游 Wi-Fi</h2>"
        "<label>网络名称<input required name=u maxlength=32 value=\"%s\"></label>"
        "<label>加密方式<select name=m><option value=open%s>开放网络（例如网页认证）</option>"
        "<option value=psk%s>WPA2 个人版 / WPA 混合模式</option></select></label>"
        "<label>上游无线密码<input type=password name=k maxlength=63 autocomplete=new-password></label>"
        "<small>开放网络不填。加密网络须填 8–63 字节；同名加密网络留空保留原密码。更换上游时请重新填写。</small>"
        "<h2>本机热点</h2><label>热点名称<input required name=a maxlength=32 value=\"%s\"></label>"
        "<label>热点密码<input type=password name=p %s minlength=8 maxlength=63 autocomplete=new-password></label>"
        "<small>%s 网络名称均为 1–32 字节。</small>" BP_PW "<button>保存无线配置</button></form>"
        "<form id=admin method=post action=/settings><h2>修改管理密码</h2>" BP_PW
        "<label>新管理密码<input required type=password name=n minlength=10 maxlength=63 autocomplete=new-password></label>"
        "<label>再次输入新密码<input required type=password name=c minlength=10 maxlength=63 autocomplete=new-password></label>"
        "<small>10–63 字节，立即生效。不会改变 Wi-Fi 密码。</small><button>修改管理密码</button></form>"
        "<form id=restart method=post action=/settings><h2>重启小熊派</h2>" BP_PW
        "<label><input type=checkbox name=b value=restart required>我确认重启，所有设备将暂时断线。</label>"
        "<button>重启并应用已保存配置</button></form>",
        BP_HEAD,bp_live.up[0]?"系统设置":"设置 Wi-Fi · 02 / 02",
        pending?"有待应用的无线配置。下方显示已保存值，重启后生效。":"保存无线配置不会立即断网。重启后生效。",
        up,saved->uk[0]?"":" selected",saved->uk[0]?" selected":"",ap,
        saved->up[0]?"":"required",saved->up[0]?"留空保留已保存的热点密码。":"首次设置请填写新的热点密码。");
    if (n<=0 || n>=(int)sizeof(page)) {bp_reply(fd,"500 Internal Server Error","页面生成失败");return;}
    bp_reply(fd,"200 OK",page);
}

static int bp_nv_sync(void)
{
    /* In the supplied SDK a synchronous store returns NOT_SUPPORT from flush. */
    errcode_t rc=uapi_nv_flush();
    return rc==0 || rc==ERRCODE_NOT_SUPPORT;
}

static int bp_hash_equal(const uint8_t a[32], const uint8_t b[32])
{
    volatile unsigned diff=0;
    for (unsigned j=0;j<32;j++) diff |= a[j]^b[j];
    return diff==0;
}

static int bp_owner_save(const char *pw)
{
    uint8_t expected[32]={0},check[32]={0};
    return owner_hash(pw,expected)==0 && uapi_nv_write(BP_OWNER,expected,sizeof(expected))==0 &&
        bp_nv_sync() && owner_state(check)==1 && bp_hash_equal(expected,check);
}

/* Use saved settings, not merely live ones: a second edit before a reboot must
 * not silently restore stale passwords. Never render either password. */
static int bp_saved_conf(bp_conf *v)
{
    uint16_t len=0;
    errcode_t rc=uapi_nv_read(BP_KEY,sizeof(*v),&len,(uint8_t *)v);
    if (rc==ERRCODE_NV_KEY_NOT_FOUND) { *v=bp_live; return 1; }
    return rc==0 && len==sizeof(*v) && bp_valid(v);
}

static char *bp_form_body(int fd,char *req,size_t got,size_t cap)
{
    char *body=strstr(req,"\r\n\r\n");
    char *line=strstr(req,"\r\n");
    long length=-1;
    int form=0;
    if(!body || !line || got>=cap) return NULL;
    while (line<body) {
        line+=2;
        char *end=strstr(line,"\r\n");
        if(!end || end>body) return NULL;
        if(!strncasecmp(line,"Content-Length:",15)) {
            char *v=line+15;
            while(v<end && (*v==' ' || *v=='\t')) v++;
            if(length!=-1 || v==end) return NULL;
            length=0;
            while(v<end) {
                if(*v<'0'||*v>'9') return NULL;
                length=length*10+(*v++-'0');
                if(length>1024) return NULL;
            }
        } else if (!strncasecmp(line,"Transfer-Encoding:",18)) return NULL;
        else if (!strncasecmp(line,"Content-Type:",13)) {
            const char *v=line+13;
            const char type[]="application/x-www-form-urlencoded";
            while(v<end && (*v==' ' || *v=='\t')) v++;
            if(form || (size_t)(end-v)<sizeof(type)-1 || strncasecmp(v,type,sizeof(type)-1)) return NULL;
            v+=sizeof(type)-1;
            if(v<end && *v!=';') return NULL;
            form=1;
        }
        line=end;
    }
    body+=4;
    if(!form || length<1 || (size_t)(body-req)+(size_t)length>=cap) return NULL;
    size_t need=(size_t)(body-req)+(size_t)length;
    for(int tries=0;got<need && tries<6;tries++) {
        int n=recv(fd,req+got,need-got,0);
        if(n<=0) return NULL;
        got+=(size_t)n;
    }
    if(got!=need || memchr(body,0,(size_t)length)) return NULL;
    req[need]=0;
    return body;
}

static void bp_settings(int fd,char *req,size_t got,size_t cap)
{
    uint8_t owner[32]={0},candidate[32]={0};
    int state=owner_state(owner);
    bp_conf v={.magic=BP_MAGIC},saved={0};
    char token[64]={0},confirm[64]={0},action[20]={0},remark[33]={0};
    char password[64]={0},reboot[12]={0},mode[8]={0};
    unsigned seen=0;
    char *body,*next;
    if(state<0){bp_reply(fd,"503 Service Unavailable","无法读取管理员配置，未开放初始化。");return;}
    if(!strncmp(req,"GET ",4)) {
        if(!state) bp_reply(fd,"200 OK",bp_first);
        else if(!bp_saved_conf(&saved)) bp_reply(fd,"503 Service Unavailable","无法读取已存无线配置");
        else bp_form(fd,&saved,memcmp(&saved,&bp_live,sizeof(saved))!=0);
        return;
    }
    if(strncmp(req,"POST /settings HTTP/1.",22)) goto bad;
    body=bp_form_body(fd,req,got,cap);
    if(!body) goto bad;
    for(char *f=body;f;f=next) {
        next=strchr(f,'&');
        if(next) *next++=0;
        if(!f[0]||f[1]!='=') goto bad;
        char *out; size_t max; unsigned bit;
#define BP_FIELD(ch,var,flag) case ch: out=var; max=sizeof(var); bit=flag; break
        switch(*f) {
            BP_FIELD('t',token,1); BP_FIELD('u',v.up,2); BP_FIELD('k',v.uk,4);
            BP_FIELD('a',v.ap,8); BP_FIELD('p',v.ak,16); BP_FIELD('c',confirm,32);
            BP_FIELD('x',action,64); BP_FIELD('r',remark,128); BP_FIELD('n',password,256);
            BP_FIELD('b',reboot,512); BP_FIELD('m',mode,1024);
            default:goto bad;
        }
#undef BP_FIELD
        if((seen&bit)||!bp_decode(out,max,f+2)) goto bad;
        seen|=bit;
    }
    if(!state) {
        if(seen!=33 || strlen(token)<10 || strcmp(token,confirm)) {
            bp_reply(fd,"400 Bad Request",BP_HEAD "密码不一致或长度不符。" BP_BACK);return;
        }
        if(!bp_owner_save(token)) goto nv_fail;
        if(!bp_saved_conf(&saved)) goto nv_fail;
        bp_form(fd,&saved,memcmp(&saved,&bp_live,sizeof(saved))!=0);return;
    }
    if(!(seen&1) || owner_hash(token,candidate)!=0 || !bp_hash_equal(candidate,owner)) {
        osal_msleep(750); bp_reply(fd,"403 Forbidden",BP_HEAD "管理密码不正确。" BP_BACK);return;
    }
    if(seen==65) {acl_action(fd,action);return;}
    if(seen==193 && action[0]=='R') {acl_rename(fd,action,remark);return;}
    if(seen==289) {
        if(strlen(password)<10 || strcmp(password,confirm) || !strcmp(password,token)) {
            bp_reply(fd,"400 Bad Request",BP_HEAD "请检查新密码长度、两次输入是否一致，并使用不同于旧密码的新密码。" BP_BACK);return;
        }
        if(!bp_owner_save(password)) goto nv_fail;
        bp_reply(fd,"200 OK",BP_HEAD "管理密码已更新，后续操作请使用新密码。" BP_BACK);return;
    }
    if(seen==513 && !strcmp(reboot,"restart")) {
        if(!bp_nv_sync()) goto nv_fail;
        bp_reply(fd,"200 OK",BP_HEAD "小熊派即将重启。请稍后重新连接已保存的热点，再打开 192.168.43.1。");
        osal_msleep(1200);
        reboot_port_reboot_chip();
        return;
    }
    if(seen!=1055 || (strcmp(mode,"open") && strcmp(mode,"psk"))) goto bad;
    if(!bp_saved_conf(&saved)) goto nv_fail;
    if(!v.ak[0] && saved.up[0]) memcpy(v.ak,saved.ak,sizeof(v.ak));
    if(!strcmp(mode,"open")) {
        if(v.uk[0]) {bp_reply(fd,"400 Bad Request",BP_HEAD "开放上游不能填写密码。请选择加密方式或清空密码。" BP_BACK);return;}
    } else {
        if(!v.uk[0] && !strcmp(saved.up,v.up)) memcpy(v.uk,saved.uk,sizeof(v.uk));
        if(!v.uk[0]) goto bad;
    }
    if(!bp_valid(&v) || !strcmp(v.ap,v.up)) goto bad;
    if(memcmp(&v,&saved,sizeof(saved))) {
        bp_conf verify={0};
        if(uapi_nv_write(BP_KEY,(const uint8_t *)&v,sizeof(v))!=0 || !bp_nv_sync() ||
           !bp_saved_conf(&verify) || memcmp(&verify,&v,sizeof(v))) goto nv_fail;
    }
    bp_reply(fd,"200 OK",BP_HEAD "无线配置已保存。点击下方链接确认重启，或按 RST。"
        "<p><a href=/settings#restart>前往重启确认</a></p>" BP_BACK);return;
nv_fail:
    bp_reply(fd,"500 Internal Server Error",BP_HEAD "存储操作或读回校验失败，请先核对设置，不要立即重启。" BP_BACK);return;
bad:
    bp_reply(fd,"400 Bad Request",BP_HEAD "请检查表单。上下游名称须不同且各为 1–32 字节；无线密码 8–63 字节。更换加密上游须提供新密码。" BP_BACK);
}
