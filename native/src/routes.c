#define _DEFAULT_SOURCE
#define _POSIX_C_SOURCE 200809L
#include "api.h"
#include "oc_peer.h"
#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <fcntl.h>
#include <ctype.h>
#include <errno.h>
#include <sys/utsname.h>

static int private_ipv4(uint32_t x){return (x>>24)==10||(x>>20)==0xAC1||(x>>16)==0xC0A8;}
static int excluded_interface(const char *name){static const char*prefixes[]={"docker","veth","virbr","tun","tap","wg","tailscale","zt","ppp","vpn"};if(!name||!strcmp(name,"lo"))return 1;for(size_t i=0;i<sizeof(prefixes)/sizeof(prefixes[0]);i++)if(!strncasecmp(name,prefixes[i],strlen(prefixes[i])))return 1;return 0;}
static int allowed(const char *s) {struct in_addr client;struct ifaddrs *list=NULL,*it;uint32_t x;if(!s||inet_pton(AF_INET,s,&client)!=1)return 0;x=ntohl(client.s_addr);if((x>>24)==127)return 1;if(!private_ipv4(x)||getifaddrs(&list)!=0)return 0;int ok=0;for(it=list;it;it=it->ifa_next){if(!it->ifa_addr||!it->ifa_netmask||it->ifa_addr->sa_family!=AF_INET||!(it->ifa_flags&IFF_UP)||excluded_interface(it->ifa_name))continue;uint32_t local=ntohl(((struct sockaddr_in*)it->ifa_addr)->sin_addr.s_addr),mask=ntohl(((struct sockaddr_in*)it->ifa_netmask)->sin_addr.s_addr);if(private_ipv4(local)&&(x&mask)==(local&mask)){ok=1;break;}}freeifaddrs(list);return ok;}
static int socket_write_all(int fd,const char*data,size_t len){size_t off=0;while(off<len){ssize_t n=write(fd,data+off,len-off);if(n<0&&errno==EINTR)continue;if(n<=0)return -1;off+=(size_t)n;}return 0;}
static void send_response(int fd, int code, const char *reason, const char *type, const char *body, size_t n) {
    char h[512]; int k = snprintf(h, sizeof(h), "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %lu\r\nConnection: close\r\nCache-Control: no-store\r\n\r\n", code, reason, type, (unsigned long)n);
    if (k > 0) (void)socket_write_all(fd,h,(size_t)k);
    if (n) (void)socket_write_all(fd,body,n);
}
static void json_error(int fd, int code, const char *reason, const char *message);
static int header_value(const char *request,const char *name,char *out,size_t cap){size_t n=strlen(name);const char*p=strstr(request,"\x0d\x0a");if(!p)return -1;p+=2;while(*p&&strncmp(p,"\x0d\x0a",2)){const char*e=strstr(p,"\x0d\x0a");if(!e)break;if((size_t)(e-p)>n+1&&!strncasecmp(p,name,n)&&p[n]==':'){const char*v=p+n+1;while(v<e&&isspace((unsigned char)*v))v++;size_t z=(size_t)(e-v);while(z&&isspace((unsigned char)v[z-1]))z--;if(z>=cap)return -1;memcpy(out,v,z);out[z]=0;return 0;}p=e+2;}return -1;}
static void html_escape(const char*src,char*out,size_t cap){size_t n=0;for(;src&&*src&&n+7<cap;src++){const char*r=NULL;switch(*src){case '&':r="&amp;";break;case '<':r="&lt;";break;case '>':r="&gt;";break;case '"':r="&quot;";break;case '\'':r="&#39;";break;default:out[n++]=*src;continue;}size_t z=strlen(r);memcpy(out+n,r,z);n+=z;}out[n]=0;}
static int same_host_referer(const char*referer,const char*host){if(!referer||!host||!*referer||!*host)return 0;const char*p=strstr(referer,"://");if(!p)return 0;if(strncasecmp(referer,"http://",7)&&strncasecmp(referer,"https://",8))return 0;p+=3;const char*e=p;while(*e&&*e!='/'&&*e!='?'&&*e!='#')e++;size_t n=(size_t)(e-p);return n==strlen(host)&&!strncasecmp(p,host,n);}
static int safe_url_host(const char*host){if(!host||!*host||strlen(host)>253)return 0;for(;*host;host++)if(!isalnum((unsigned char)*host)&&*host!='.'&&*host!='-')return 0;return 1;}
static void mode_wait_page(int fd,const char*target,const char*request){char host[256]="opencreatorsoc.local",dest[384],probe[384],body[6144],request_host[256]="",named[64]="";if(header_value(request,"Host",request_host,sizeof(request_host))==0){char*colon=strrchr(request_host,':');if(colon)*colon=0;if(safe_url_host(request_host))snprintf(host,sizeof(host),"%s",request_host);}if(!strcmp(target,"tunneled")){char remote[256];if(oc_get_remote_host(remote,sizeof(remote))==0&&safe_url_host(remote))snprintf(host,sizeof(host),"%s",remote);}snprintf(dest,sizeof(dest),"http://%s/",host);if(!strcmp(target,"tunneled"))snprintf(probe,sizeof(probe),"%s",dest);else snprintf(probe,sizeof(probe),"http://%s:7125/server/info",host);/* with the tick "local names": the name when this browser finds it, else the address as before */if(oc_names_on()){const char*name=!strcmp(target,"tunneled")?"opencreatorsbc.local":"opencreatorsoc.local";if(strcasecmp(name,host))snprintf(named,sizeof(named),"%s",name);}int n=snprintf(body,sizeof(body),"<!doctype html><html lang=\"en\"><head><meta charset=\"utf-8\"><meta name=\"viewport\" content=\"width=device-width, initial-scale=1\"><title>Mode change</title><style>body{font-family:Arial,sans-serif;background:#111;color:#eee;text-align:center;padding-top:20vh}p{color:#aaa}.spinner{margin:30px auto;width:42px;height:42px;border:4px solid #444;border-top-color:#2196f3;border-radius:50%%;animation:spin 1s linear infinite}@keyframes spin{to{transform:rotate(360deg)}}</style></head><body><h2>Printer rebooting…</h2><div class=\"spinner\"></div><p>Switching to %s mode.</p><p id=\"status\">Waiting for the printer to restart…</p><script>const host=\"%s\",name=\"%s\",destination=\"%s\",probe=\"%s\";var tries=0;function say(t){document.getElementById('status').textContent=t;}function ask(u){return new Promise(function(done){var c=new AbortController();var t=setTimeout(function(){c.abort();},4000);fetch(u,{mode:'no-cors',cache:'no-store',signal:c.signal}).then(function(){clearTimeout(t);done(true);}).catch(function(){clearTimeout(t);done(false);});});}function named(u){return u.replace('//'+host,'//'+name);}function go(u){say('System available. Redirecting…');setTimeout(function(){location.href=u;},3000);}function poll(){say('Checking system availability…');Promise.all([ask(probe),name?ask(named(probe)):false]).then(function(ok){if(ok[1])return go(named(destination));if(ok[0]&&(!name||++tries>3))return go(destination);say(ok[0]?'Looking for '+name+'…':'Printer is still starting. Please wait…');setTimeout(poll,2000);});}setTimeout(poll,20000);</script></body></html>",target,host,named,dest,probe);if(n<0||(size_t)n>=sizeof(body)){json_error(fd,500,"Internal Server Error","Unable to render mode wait page");return;}send_response(fd,200,"OK","text/html; charset=utf-8",body,(size_t)n);}
static void blocked_page(int fd,const char*message,const char*request){char referer[1024]="",host[256]="",safe_msg[768],safe_url[1200],body[4096];(void)header_value(request,"Referer",referer,sizeof(referer));(void)header_value(request,"Host",host,sizeof(host));if(!same_host_referer(referer,host))referer[0]=0;html_escape(message,safe_msg,sizeof(safe_msg));html_escape(referer,safe_url,sizeof(safe_url));int n=snprintf(body,sizeof(body),"<!doctype html><html lang=\"en\"><head><meta charset=\"utf-8\"><meta name=\"viewport\" content=\"width=device-width, initial-scale=1\"><meta name=\"referrer\" content=\"same-origin\"><title>Mode switch blocked</title><style>body{font-family:Arial,sans-serif;background:#111;color:#eee;text-align:center;padding:12vh 20px}main{max-width:560px;margin:auto}p{color:#bbb;line-height:1.5}a{color:#7ab7ff}</style></head><body><main><h2>Mode switch blocked</h2><p>%s</p><p>The printer is not idle. The current mode has not been changed.</p><p>Returning to the previous page…</p><p><a id=\"return-link\" href=\"%s\">Return now</a></p></main><script>(function(){var link=document.getElementById('return-link');var target=link.getAttribute('href');if(target){window.setTimeout(function(){window.location.replace(target);},5000);}else{link.href='javascript:history.back()';window.setTimeout(function(){if(window.history.length>1)window.history.back();else window.location.replace('/');},5000);}})();</script></body></html>",safe_msg,safe_url);if(n<0||(size_t)n>=sizeof(body)){json_error(fd,500,"Internal Server Error","Unable to render blocked page");return;}send_response(fd,200,"OK","text/html; charset=utf-8",body,(size_t)n);}
static void json_error(int fd, int code, const char *reason, const char *message) {
    char b[512]; int n = snprintf(b, sizeof(b), "{\"error\":\"%s\"}", message);
    send_response(fd, code, reason, "application/json; charset=utf-8", b, n > 0 ? (size_t)n : 0);
}

static const char *base_dir(void) {
    const char *p = getenv("OC_API_BASE_DIR");
    return p && *p ? p : "/usr/data/opencreator";
}
static int update_pitemp(const char *request,int fd){const char *body=strstr(request,"\r\n\r\n");const char *h=strstr(request,"Content-Length:");char path[512],tmp[544],value[33];size_t n=0;unsigned long v;int out; if(!body||!h)return -1;h+=15;while(*h==' ')h++;n=(size_t)strtoul(h,NULL,10);body+=4;if(n==0||n>32)return -1;size_t a=0;while(a<n&&isspace((unsigned char)body[a]))a++;while(n>a&&isspace((unsigned char)body[n-1]))n--;if(n<=a||n-a>=sizeof(value))return -1;memcpy(value,body+a,n-a);value[n-a]=0;for(size_t i=0;i<n-a;i++)if(!isdigit((unsigned char)value[i]))return -1;errno=0;v=strtoul(value,NULL,10);if(errno||v==0||v>150000)return -1;const char *configured=getenv("OC_API_RADXA_TEMP_FILE");if(!configured||!*configured)configured="/usr/data/opencreator/tmp/radxa_soc_temp";if(snprintf(path,sizeof(path),"%s",configured)>=(int)sizeof(path)||snprintf(tmp,sizeof(tmp),"%s.tmp",path)>=(int)sizeof(tmp))return -1;out=open(tmp,O_WRONLY|O_CREAT|O_TRUNC,0644);if(out<0)return -1;char data[40];int z=snprintf(data,sizeof(data),"%lu\n",v);if(write(out,data,(size_t)z)!=z||fsync(out)||close(out)){close(out);unlink(tmp);return -1;}if(rename(tmp,path)){unlink(tmp);return -1;}(void)oc_bridge_data_write("sbc_temp",value);char response[128];z=snprintf(response,sizeof(response),"{\"success\":true,\"temperature\":%lu}",v);send_response(fd,200,"OK","application/json; charset=utf-8",response,(size_t)z);return 0;}
static const char *dashboard_dir(void) {
    const char *p = getenv("OC_API_DASHBOARD_DIR");
    return p && *p ? p : "/usr/data/opencreator/plugins/api-server/frontend";
}
static void serve_file(int fd, const char *path, const char *type) {
    char *data = NULL; size_t len = 0;
    if (oc_read_file(path, &data, &len, 4 * 1024 * 1024) != 0) {
        json_error(fd,404,"Not Found","File not found"); return;
    }
    send_response(fd,200,"OK",type,data,len); free(data);
}
static void serve_asset(int fd, const char *filename, const char *type) {
    char path[768];
    if (snprintf(path,sizeof(path),"%s/%s",dashboard_dir(),filename) >= (int)sizeof(path)) {
        json_error(fd,500,"Internal Server Error","Path too long"); return;
    }
    serve_file(fd,path,type);
}

static const char *status_reason(int s){switch(s){case 200:return "OK";case 400:return "Bad Request";case 403:return "Forbidden";case 404:return "Not Found";case 413:return "Payload Too Large";case 502:return "Bad Gateway";default:return "Internal Server Error";}}
static void request_body(const char *request,const char **body,size_t *n){char v[32];const char *b=strstr(request,"\r\n\r\n");*body="";*n=0;if(!b)return;b+=4;*body=b;if(header_value(request,"Content-Length",v,sizeof(v))==0){size_t want=(size_t)strtoul(v,NULL,10),have=strlen(b);*n=want<have?want:have;}else *n=strlen(b);}
static void send_bridge(int fd,int rc,char *data,size_t len,int status){if(rc!=0||!data){json_error(fd,500,"Internal Server Error","Bridge error");return;}send_response(fd,status,status_reason(status),"application/json; charset=utf-8",data,len);free(data);}
/* These write in the config of the printer. When both machines are up to date (scripts/oc-peer.sh says so on the two boards) and
   linked, they are taken only from the link, which signs them, or from this machine. */
static int only_signed(const char *name){
    static const char *const names[]={"oc-config","oc-midi-files","oc-notifier-macros","oc-screen","oc-wled-macros","ocpm-lines"};
    static const char *const both[]={"oc-ready","peer-ready"};char ip[64];size_t i;
    for(i=0;i<sizeof(names)/sizeof(names[0])&&strcmp(name,names[i]);i++){}
    if(i==sizeof(names)/sizeof(names[0])||oc_peer_linked(ip,sizeof(ip)))return 0;
    for(i=0;i<2;i++){char *data=NULL;size_t len=0;int status=0,rc=oc_bridge_data_get(both[i],&data,&len,&status);free(data);if(rc||status!=200)return 0;}
    return 1;
}
/* the buttons of the Dashboard: a browser sends this header only from a page of this same address */
static int from_page(const char *name,const char *request){
    char v[8];
    return !strcmp(name,"oc-screen")&&header_value(request,"X-OC-Update",v,sizeof(v))==0&&!strcmp(v,"1");
}
/* bacheca + comandi generici: ritorna 1 se ha gestito la richiesta */
static int handle_bridge(int fd,const char *peer,const char *method,const char *path,const char *request){
    char *data=NULL;size_t len=0;int status=500,rc;const char *body;size_t bn;
    if(!strcmp(path,"/api/data")&&!strcmp(method,"GET")){rc=oc_bridge_data_list(&data,&len,&status);send_bridge(fd,rc,data,len,status);return 1;}
    if(!strcmp(path,"/api/cmd")&&!strcmp(method,"GET")){rc=oc_bridge_cmd_list(&data,&len,&status);send_bridge(fd,rc,data,len,status);return 1;}
    if(!strncmp(path,"/api/data/",10)){const char *key=path+10;
        if(!strcmp(method,"POST")){request_body(request,&body,&bn);rc=oc_bridge_data_put(key,body,bn,&data,&len,&status);}
        else if(!strcmp(method,"GET"))rc=oc_bridge_data_get(key,&data,&len,&status);
        else if(!strcmp(method,"DELETE"))rc=oc_bridge_data_delete(key,&data,&len,&status);
        else{json_error(fd,404,"Not Found","Endpoint not found");return 1;}
        send_bridge(fd,rc,data,len,status);return 1;}
    /* proxy verso l'SBC: /api/sbc/data..., /api/sbc/cmd... -> http://<sbc-ip>:8765/api/... */
    if(!strncmp(path,"/api/sbc/",9)&&(!strncmp(path+8,"/data",5)||!strncmp(path+8,"/cmd",4))){
        const char *rest=path+8;char extra[64]="";int timeout=10;
        if(!strncmp(rest,"/cmd/",5)){char t[16];int ct=30;if(header_value(request,"X-OC-Timeout",t,sizeof(t))==0)ct=atoi(t);if(ct<1)ct=30;if(ct>120)ct=120;snprintf(extra,sizeof(extra),"X-OC-Timeout: %d\r\n",ct);timeout=ct+5;}
        if(strcmp(method,"GET")&&strcmp(method,"POST")&&strcmp(method,"DELETE")){json_error(fd,404,"Not Found","Endpoint not found");return 1;}
        char fwd[1100];snprintf(fwd,sizeof(fwd),"/api%s",rest);request_body(request,&body,&bn);
        if(strcmp(method,"POST"))bn=0;
        if(oc_remote_request(method,fwd,bn?"text/plain":NULL,extra,body,bn,timeout,&data,&len,&status)!=0){json_error(fd,502,"Bad Gateway","SBC unreachable");return 1;}
        send_response(fd,status,status_reason(status),"application/json; charset=utf-8",data,len);free(data);return 1;}
    /* the same commands, from the SBC through OpenCreator's link: its service on this machine has checked the signature.
       The headers do not come through, and the address of who asks is this machine's: so the time is in the address, and the peer is the SBC */
    if(!strncmp(path,"/api/peer-cmd/",14)&&!strcmp(method,"POST")){char ip[64];const char *end=strstr(request,"\r\n"),*t=strstr(request,"?t=");
        if(strcmp(peer,"127.0.0.1")||oc_peer_linked(ip,sizeof(ip))){json_error(fd,403,"Forbidden","Only through the link (oc-plugin link)");return 1;}
        request_body(request,&body,&bn);rc=oc_bridge_cmd_run(path+14,body,bn,t&&t<end?atoi(t+3):30,ip,&data,&len,&status);send_bridge(fd,rc,data,len,status);return 1;}
    if(!strncmp(path,"/api/cmd/",9)&&!strcmp(method,"POST")&&strcmp(peer,"127.0.0.1")&&!from_page(path+9,request)&&only_signed(path+9)){json_error(fd,403,"Forbidden","This command is taken only signed, through the link of the two machines: see oc-plugin link");return 1;}
    if(!strncmp(path,"/api/cmd/",9)&&!strcmp(method,"POST")){char t[16];int timeout=30;if(header_value(request,"X-OC-Timeout",t,sizeof(t))==0)timeout=atoi(t);request_body(request,&body,&bn);rc=oc_bridge_cmd_run(path+9,body,bn,timeout,peer,&data,&len,&status);send_bridge(fd,rc,data,len,status);return 1;}
    return 0;
}

void oc_handle_request(int fd, const char *peer, const char *request) {
    char method[8]={0}, target[1024]={0}, path[1024]={0}, mode[32], screen[128];
    if (sscanf(request, "%7s %1023s", method, target) != 2) { json_error(fd,400,"Bad Request","Bad request"); return; }
    if (!allowed(peer) && !oc_network_allowed(peer)) {
        char b[400]; int n = snprintf(b,sizeof(b),"{\"error\":\"Access denied\",\"your_address\":\"%s\",\"help\":\"This address is not on the network of the printer. From a device that is, open this page and add its network under Allowed networks.\"}",peer);
        send_response(fd,403,"Forbidden","application/json; charset=utf-8",b,(size_t)n); return;
    }
    snprintf(path, sizeof(path), "%s", target); char *q = strchr(path, '?'); if (q) *q='\0';
    size_t plen=strlen(path); while (plen>1 && path[plen-1]=='/') path[--plen]='\0';
    if (handle_bridge(fd,peer,method,path,request)) return;
    /* the plugins of the SBC, for this machine's Dashboard: the Mode Monitor there answers, and checks user and password */
    if (!strcmp(path,"/api/sbc-plugins") || !strncmp(path,"/api/sbc-plugins/",17)) {
        const char *body=strstr(request,"\r\n\r\n"); char guard[8], *data=NULL; size_t len=0; int status=502, post=!strcmp(method,"POST");
        if (!post && strcmp(method,"GET")) { json_error(fd,404,"Not Found","Endpoint not found"); return; }
        if (post && (header_value(request,"X-OC-Update",guard,sizeof(guard))!=0 || strcmp(guard,"1"))) { json_error(fd,403,"Forbidden","Missing X-OC-Update header"); return; }
        body = post && body ? body+4 : "";
        if (oc_remote_request(method,target,*body?"application/json":NULL,post?"X-OC-Update: 1\r\n":"",body,strlen(body),strchr(target,'?')?180:20,&data,&len,&status)!=0) { json_error(fd,502,"Bad Gateway","The SBC does not answer"); return; }
        send_response(fd,status,status_reason(status),"application/json; charset=utf-8",data,len); free(data); return;
    }
    if (!strcmp(method,"POST")) {
        if (!strcmp(path,"/api/screen/grumpy") || !strcmp(path,"/api/screen/helix") || !strcmp(path,"/api/screen/happy")) {
            const char *screen = path + strlen("/api/screen/");
            if (!strcmp(screen,"helix") && oc_small_memory() && !oc_helix_installed()) { json_error(fd,409,"Conflict","HelixScreen is not installed: this printer has 256 MB of memory"); return; }
            if (oc_set_screen(screen) != 0) { json_error(fd,500,"Internal Server Error","Unable to update screen selection"); return; }
            char b[96]; int n = snprintf(b,sizeof(b),"{\"success\":true,\"screen\":\"%s\"}",screen);
            send_response(fd,200,"OK","application/json; charset=utf-8",b,(size_t)n); return;
        }
        if (!strcmp(path,"/api/pitemp")) {
            if (update_pitemp(request,fd) != 0) { json_error(fd,400,"Bad Request","Invalid temperature value"); return; }
            return;
        }
        if (!strcmp(path,"/api/oc-commands/run")) {
            char guard[8], *data=NULL; size_t len=0; int status=500; const char *body=strstr(request,"\r\n\r\n");
            if (header_value(request,"X-OC-Update",guard,sizeof(guard))!=0 || strcmp(guard,"1")) { json_error(fd,403,"Forbidden","Missing X-OC-Update header"); return; }
            if (oc_commands_run(body?body+4:"",&data,&len,&status)!=0 || !data) { json_error(fd,500,"Internal Server Error","Command failed"); return; }
            send_response(fd,status,status==409?"Conflict":status_reason(status),"application/json; charset=utf-8",data,len); free(data); return;
        }
        if (!strcmp(path,"/api/happyscreen")) {
            char guard[8], *data; int status=200; const char *body=strstr(request,"\r\n\r\n");
            if (header_value(request,"X-OC-Update",guard,sizeof(guard))!=0 || strcmp(guard,"1")) { json_error(fd,403,"Forbidden","Missing X-OC-Update header"); return; }
            data=oc_machine_choice(body?body+4:"",&status);
            send_response(fd,status,status_reason(status),"application/json; charset=utf-8",data,strlen(data)); free(data); return;
        }
        if (!strcmp(path,"/api/networks")) {
            char guard[8], *data=NULL; size_t len=0; int status=500; const char *body=strstr(request,"\r\n\r\n");
            if (header_value(request,"X-OC-Update",guard,sizeof(guard))!=0 || strcmp(guard,"1")) { json_error(fd,403,"Forbidden","Missing X-OC-Update header"); return; }
            if (oc_networks_set(body?body+4:"",peer,&data,&len,&status)!=0) { json_error(fd,500,"Internal Server Error","Unable to save"); return; }
            send_response(fd,status,status_reason(status),"application/json; charset=utf-8",data,len); free(data); return;
        }
        if (!strcmp(path,"/api/oc-setup")) {
            const char *body=strstr(request,"\r\n\r\n"); char *data=NULL; size_t len=0;
            if (oc_setup_request(body?body+4:"",&data,&len)!=0 || !data) { json_error(fd,500,"Internal Server Error","oc_setup.py failed"); return; }
            send_response(fd,200,"OK","application/json; charset=utf-8",data,len); free(data); return;
        }
        if (!strcmp(path,"/api/plugin-job") || !strcmp(path,"/api/plugin-job/input")) {
            /* the custom header makes a browser on another site ask first (CORS), and we never say yes */
            char guard[8], *data=NULL; size_t len=0; int status=500; const char *body=strstr(request,"\r\n\r\n");
            if (header_value(request,"X-OC-Update",guard,sizeof(guard))!=0 || strcmp(guard,"1")) { json_error(fd,403,"Forbidden","Missing X-OC-Update header"); return; }
            body = body ? body+4 : "";
            int rc = !strcmp(path,"/api/plugin-job") ? oc_plugin_job_start(body,&data,&len,&status) : oc_plugin_job_input(body,&data,&len,&status);
            if (rc!=0 || !data) { json_error(fd,500,"Internal Server Error","Plugin job failed"); return; }
            send_response(fd,status,status==200?"OK":status==409?"Conflict":status==404?"Not Found":status==403?"Forbidden":"Bad Request","application/json; charset=utf-8",data,len); free(data); return;
        }
        if (!strncmp(path,"/api/plugins/",13)) {
            const char *id=path+13; const char *suffix="/check-updates"; size_t ilen=strlen(id),slen=strlen(suffix);
            if (ilen<=slen || strcmp(id+ilen-slen,suffix)) { json_error(fd,404,"Not Found","Endpoint not found"); return; }
            char plugin_id[96],*data=NULL; size_t len=0; int status=500;
            if (ilen-slen>=sizeof(plugin_id)) { json_error(fd,400,"Bad Request","Invalid plugin ID"); return; }
            memcpy(plugin_id,id,ilen-slen);plugin_id[ilen-slen]=0;
            if (oc_check_plugin_update(plugin_id,&data,&len,&status)!=0) { json_error(fd,500,"Internal Server Error","Unable to check plugin updates"); return; }
            send_response(fd,status,status==200?"OK":(status==400?"Bad Request":"Not Found"),"application/json; charset=utf-8",data,len);free(data);return;
        }
        if (!strncmp(path,"/api/synchronization/",21)) {
            const char *item=path+21; char mode[32],body[256]; int rc;
            if (strchr(item,'/') || !*item) { json_error(fd,404,"Not Found","Unknown synchronization item"); return; }
            if (oc_get_mode(mode,sizeof(mode)) != 0) { json_error(fd,409,"Conflict","Printer mode is unknown"); return; }
            rc=oc_sync_item(item,mode);
            if (rc == -2) { json_error(fd,404,"Not Found","Unknown synchronization item"); return; }
            if (rc == -3) { json_error(fd,409,"Conflict","Firmware calibration synchronization is disabled"); return; }
            if (rc != 0) { json_error(fd,500,"Internal Server Error","Synchronization failed"); return; }
            int n=snprintf(body,sizeof(body),"{\"success\":true,\"item\":\"%s\",\"mode\":\"%s\"}",item,mode);
            send_response(fd,200,"OK","application/json; charset=utf-8",body,(size_t)n); return;
        }
        if (!strcmp(path,"/api/mode/soc") || !strcmp(path,"/api/mode/tunneled")) {
            char message[256], body[512];
            const char *target = !strcmp(path,"/api/mode/soc") ? "soc" : "tunneled";
            int rc = oc_change_mode(target, message, sizeof(message));
            int n = snprintf(body, sizeof(body), "{\"success\":%s,\"message\":\"%s\",\"mode\":\"%s\"}", rc >= 0 ? "true" : "false", message, target);
            send_response(fd, rc == 0 || rc == 1 ? 200 : (rc == -2 ? 409 : 500), rc == 0 || rc == 1 ? "OK" : (rc == -2 ? "Conflict" : "Internal Server Error"), "application/json; charset=utf-8", body, (size_t)n); return;
        }
        json_error(fd,404,"Not Found","Endpoint not found"); return;
    }
    if (strcmp(method,"GET")) { json_error(fd,404,"Not Found","Endpoint not found"); return; }
    if (!strcmp(path,"/go_soc") || !strcmp(path,"/go_tunneled") || !strcmp(path,"/api/go-soc") || !strcmp(path,"/api/go-tunneled") || !strcmp(path,"/on") || !strcmp(path,"/off")) {
        char message[256], body[768];
        const char *target = (!strcmp(path,"/go_tunneled") || !strcmp(path,"/api/go-tunneled") || !strcmp(path,"/on")) ? "tunneled" : "soc";
        int rc = oc_change_mode(target, message, sizeof(message));
        int n;
        if (rc == 0 || rc == 1) {
            mode_wait_page(fd,target,request);
        } else if (rc == -2) {
            blocked_page(fd,message,request);
        } else {
            n = snprintf(body, sizeof(body), "<!doctype html><html><head><meta charset=\"utf-8\"></head><body><h3>%s</h3><a href=\"javascript:history.back()\">Return</a></body></html>", message);
            send_response(fd,500,"Internal Server Error","text/html; charset=utf-8",body,(size_t)n);
        }
        return;
    }
    if (!strcmp(path,"/")) { serve_asset(fd,"index.html","text/html; charset=utf-8"); return; }
    if (!strcmp(path,"/dashboard.js")) { serve_asset(fd,"dashboard.js","application/javascript; charset=utf-8"); return; }
    if (!strcmp(path,"/dashboard.css")) { serve_asset(fd,"dashboard.css","text/css; charset=utf-8"); return; }
    if (!strcmp(path,"/api/happyscreen")) {
        int status=200; char *data=oc_machine_choice(NULL,&status);
        send_response(fd,status,status_reason(status),"application/json; charset=utf-8",data,strlen(data)); free(data); return;
    }
    if (!strcmp(path,"/api/networks")) {
        char *data=NULL; size_t len=0;
        if (oc_networks_get(peer,&data,&len)!=0) { json_error(fd,500,"Internal Server Error","Out of memory"); return; }
        send_response(fd,200,"OK","application/json; charset=utf-8",data,len); free(data); return;
    }
    if (!strcmp(path,"/api/plugin-job")) {
        char *data=NULL; size_t len=0;
        if (oc_plugin_job_status(&data,&len) != 0) { json_error(fd,500,"Internal Server Error","Unable to read the plugin job"); return; }
        send_response(fd,200,"OK","application/json; charset=utf-8",data,len); free(data); return;
    }
    if (!strcmp(path,"/api/plugins")) {
        char *data=NULL; size_t len=0;
        if (oc_collect_plugins(&data,&len) != 0) { json_error(fd,500,"Internal Server Error","Unable to collect plugins"); return; }
        send_response(fd,200,"OK","application/json; charset=utf-8",data,len); free(data); return;
    }
    if (!strcmp(path,"/api/plugins/report")) {
        char *data=NULL; size_t len=0; int check=strstr(target,"check=1")!=NULL;
        if (oc_collect_plugin_report(check,&data,&len) != 0) { json_error(fd,500,"Internal Server Error","Unable to collect plugin report"); return; }
        send_response(fd,200,"OK","application/json; charset=utf-8",data,len); free(data); return;
    }
    if (!strcmp(path,"/api/dashboard")) {
        char *data=NULL; size_t len=0;
        if (oc_collect_dashboard(&data,&len) != 0) { json_error(fd,500,"Internal Server Error","Unable to collect dashboard data"); return; }
        send_response(fd,200,"OK","application/json; charset=utf-8",data,len); free(data); return;
    }
    if (!strcmp(path,"/api/external-host")) {
        char *data=NULL; size_t len=0;
        if (oc_collect_external_host(&data,&len) != 0) { json_error(fd,500,"Internal Server Error","Unable to collect External Host status"); return; }
        send_response(fd,200,"OK","application/json; charset=utf-8",data,len); free(data); return;
    }
    if (!strcmp(path,"/api/synchronization")) {
        char *data=NULL; size_t len=0;
        if (oc_collect_synchronization(&data,&len) != 0) { json_error(fd,500,"Internal Server Error","Unable to collect synchronization data"); return; }
        send_response(fd,200,"OK","application/json; charset=utf-8",data,len); free(data); return;
    }
    if (!strcmp(path,"/api/native/print-state")) {
        int paused = 0; char state[64], b[160];
        if (oc_moonraker_print_state(state, sizeof(state), &paused) != 0) {
            json_error(fd, 503, "Service Unavailable", "Moonraker state unavailable"); return;
        }
        int n = snprintf(b, sizeof(b), "{\"state\":\"%s\",\"paused\":%s,\"switch_allowed\":%s}", state, paused ? "true" : "false", (!paused && (!strcmp(state,"idle") || !strcmp(state,"complete") || !strcmp(state,"cancelled") || !strcmp(state,"standby") || !strcmp(state,"error"))) ? "true" : "false");
        send_response(fd, 200, "OK", "application/json; charset=utf-8", b, (size_t)n); return;
    }
    if (!strcmp(path,"/api/native/status")) {
        const char *b="{\"native_core\":true,\"production_ready\":false,\"port\":8765,\"implemented\":[\"dashboard\",\"plugins\",\"plugin_report\",\"plugin_update_check\",\"external_host\",\"synchronization\",\"toolchanges\",\"nozzle_hours\",\"firmware_res\",\"mode_switch\",\"moonraker_safety\",\"screen_control\",\"pitemp\",\"bridge_data\",\"bridge_cmd\",\"bridge_sbc_proxy\",\"config\",\"calibrations\"]}";
        send_response(fd,200,"OK","application/json; charset=utf-8",b,strlen(b)); return;
    }
    if (!strcmp(path,"/status")) {
        if (oc_get_mode(mode,sizeof(mode))) { send_response(fd,409,"Conflict","text/plain; charset=utf-8","unknown",7); return; }
        const char *b = !strcmp(mode,"tunneled") ? "on" : "off"; send_response(fd,200,"OK","text/plain; charset=utf-8",b,strlen(b)); return;
    }
    if (!strcmp(path,"/api/status")) {
        if (oc_get_mode(mode,sizeof(mode))) strcpy(mode,"unknown");
        if (oc_get_screen(screen,sizeof(screen))) strcpy(screen,"unknown");
        char b[256]; int n=snprintf(b,sizeof(b),"{\"mode\":\"%s\",\"screen\":\"%s\",\"usb_sbc\":%s,\"small_memory\":%s,\"helix\":%s}",mode,screen,oc_usb_sbc()?"true":"false",oc_small_memory()?"true":"false",oc_helix_installed()?"true":"false");
        send_response(fd,200,"OK","application/json; charset=utf-8",b,(size_t)n); return;
    }
    if (!strcmp(path,"/api/printer/info")) {
        struct utsname u; char host[256]="unknown", b[768];
        (void)gethostname(host,sizeof(host)-1); host[sizeof(host)-1]='\0';
        if (uname(&u) != 0) memset(&u,0,sizeof(u));
        int n=snprintf(b,sizeof(b),"{\"hostname\":\"%s\",\"platform\":\"%s %s %s\",\"backend\":\"native-c\",\"mode\":\"%s\"}",host,u.sysname,u.release,u.machine,oc_get_mode(mode,sizeof(mode))?"unknown":mode);
        send_response(fd,200,"OK","application/json; charset=utf-8",b,(size_t)n); return;
    }
    if (!strcmp(path,"/api/calibration/extruder")) {
        char *data=NULL; size_t len=0; int rc=oc_read_config("extruder",&data,&len);
        if (rc) { json_error(fd,500,"Internal Server Error","Unable to read extruder calibration"); return; }
        send_response(fd,200,"OK","application/json; charset=utf-8",data,len); free(data); return;
    }
    if (!strcmp(path,"/api/calibration/zoffset")) {
        char *data=NULL; size_t len=0; int rc=oc_read_config("zoffset",&data,&len);
        if (rc) { json_error(fd,500,"Internal Server Error","Unable to read z-offset calibration"); return; }
        send_response(fd,200,"OK","application/json; charset=utf-8",data,len); free(data); return;
    }
    if (!strcmp(path,"/api/calibration/bed_mesh")) {
        char p[512];
        if (snprintf(p,sizeof(p),"%s/../firmwareRes/config/levelData",base_dir()) >= (int)sizeof(p)) { json_error(fd,500,"Internal Server Error","Path too long"); return; }
        serve_file(fd,p,"text/plain; charset=utf-8"); return;
    }
    if (!strcmp(path,"/api/oc-commands")) {
        char *data=NULL; size_t len=0;
        if (oc_commands_list(&data,&len)!=0) { json_error(fd,500,"Internal Server Error","Unable to list the commands"); return; }
        send_response(fd,200,"OK","application/json; charset=utf-8",data,len); free(data); return;
    }
    if (!strcmp(path,"/api/commands")) {
        const char *b="{\"screens\":[\"grumpy\",\"helix\",\"happy\"],\"modes\":[\"tunneled\",\"soc\"]}";
        send_response(fd,200,"OK","application/json; charset=utf-8",b,strlen(b)); return;
    }
    if (!strcmp(path,"/api/config")) {
        const char *b="{\"available\":[\"general\",\"total\",\"print\",\"time\",\"extruder\",\"filament\",\"zoffset\",\"test\",\"recovery\",\"recovery_flag\"]}";
        send_response(fd,200,"OK","application/json; charset=utf-8",b,strlen(b)); return;
    }
    if (!strncmp(path,"/api/config/",12) && path[12] && !strchr(path+12,'/')) {
        char *data=NULL; size_t len=0; int rc=oc_read_config(path+12,&data,&len);
        if (rc == -2) { json_error(fd,404,"Not Found","Configuration not allowed"); return; }
        if (rc) { json_error(fd,500,"Internal Server Error","Unable to read configuration"); return; }
        send_response(fd,200,"OK","application/json; charset=utf-8",data,len); free(data); return;
    }
    json_error(fd,404,"Not Found","Endpoint not found");
}
