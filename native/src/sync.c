#define _POSIX_C_SOURCE 200809L
#include "api.h"
#include "oc_peer.h"
#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <time.h>
#include <stdarg.h>
#include <unistd.h>

#define HTTP_LIMIT (2U * 1024U * 1024U + 8192U)
#define TOOL_LIMIT 4096U
#define NOZZLE_LIMIT 1024U

typedef struct { char *data; size_t len; int status; } http_result;
static int read_local(const char *path,char **data,size_t *len,size_t max);
static int config_remote_host(char *out,size_t cap);
static void keep_address(const char *ip);
static const char *base_dir(void) { const char *p=getenv("OC_API_BASE_DIR"); return p&&*p?p:"/usr/data/opencreator"; }
static const char *remote_host(void) { const char *p=getenv("OC_RADXA_HOST"); static char configured[256]; char resolved[INET_ADDRSTRLEN]; if(p&&*p)return p; { static char linked[INET_ADDRSTRLEN]; if(oc_peer_linked(resolved,sizeof(resolved))==0){ if(strcmp(linked,resolved)){ strcpy(linked,resolved); keep_address(resolved); } return linked; } } if(oc_resolve_ipv4_host("opencreatorsbc.local",resolved,sizeof(resolved))==0)return "opencreatorsbc.local"; if(config_remote_host(configured,sizeof(configured))==0)return configured; return ""; }
static const char *nozzle_path(void) { const char *p=getenv("OC_API_NOZZLE_FILE"); if(p&&*p)return p; static char b[512]; snprintf(b,sizeof(b),"%s/klipper/config/c5_misc_variables.cfg",base_dir()); return b; }
static const char *tool_path(void) { const char *p=getenv("OC_API_TOOLCHANGES_FILE"); if(p&&*p)return p; static char b[512]; snprintf(b,sizeof(b),"%s/klipper/config/toolchanges.txt",base_dir()); return b; }
static int avahi_resolve_ipv4(const char *host,char *ip,size_t cap){int pfd[2];pid_t pid;char output[512];size_t used=0;int status=0;if(pipe(pfd))return -1;pid=fork();if(pid<0){close(pfd[0]);close(pfd[1]);return -1;}if(pid==0){dup2(pfd[1],STDOUT_FILENO);close(pfd[0]);close(pfd[1]);const char *resolver=getenv("OC_AVAHI_RESOLVER");if(!resolver||!*resolver)resolver="/opt/bin/avahi-resolve-host-name";execl(resolver,resolver,"-4",host,(char*)NULL);_exit(127);}close(pfd[1]);while(used+1<sizeof(output)){struct pollfd waitfd={pfd[0],POLLIN,0};int ready=poll(&waitfd,1,3000);if(ready==0){kill(pid,SIGKILL);break;}if(ready<0){if(errno==EINTR)continue;kill(pid,SIGKILL);break;}ssize_t n=read(pfd[0],output+used,sizeof(output)-used-1);if(n<=0)break;used+=(size_t)n;}close(pfd[0]);while(waitpid(pid,&status,0)<0&&errno==EINTR){}if(!WIFEXITED(status)||WEXITSTATUS(status)!=0||!used)return -1;output[used]=0;char *save=NULL;char *name=strtok_r(output," \t\r\n",&save);char *p=strtok_r(NULL," \t\r\n",&save);(void)name;if(!p)return -1;struct in_addr a;if(inet_pton(AF_INET,p,&a)!=1||snprintf(ip,cap,"%s",p)>=(int)cap)return -1;return 0;}
int oc_resolve_ipv4_host(const char *host,char *ip,size_t cap){struct in_addr a;static pthread_mutex_t lock=PTHREAD_MUTEX_INITIALIZER;static char cached_host[256],cached_ip[INET_ADDRSTRLEN];static time_t cached_at=0;static int cached_result=-1;if(!host||!*host||!ip||cap<16||strlen(host)>=sizeof(cached_host))return -1;if(inet_pton(AF_INET,host,&a)==1){snprintf(ip,cap,"%s",host);return 0;}if(oc_peer_known(host,ip,cap)==0)return 0;time_t now=time(NULL);pthread_mutex_lock(&lock);if(!strcmp(host,cached_host)&&now-cached_at<(cached_result==0?30:3)){int rc=cached_result;if(rc==0)snprintf(ip,cap,"%s",cached_ip);pthread_mutex_unlock(&lock);return rc;}pthread_mutex_unlock(&lock);char resolved[INET_ADDRSTRLEN];int rc=avahi_resolve_ipv4(host,resolved,sizeof(resolved));if(rc!=0){struct addrinfo hints,*res=NULL;memset(&hints,0,sizeof(hints));hints.ai_family=AF_INET;hints.ai_socktype=SOCK_STREAM;if(getaddrinfo(host,NULL,&hints,&res)==0){struct sockaddr_in *sa=(struct sockaddr_in*)res->ai_addr;rc=inet_ntop(AF_INET,&sa->sin_addr,resolved,sizeof(resolved))?0:-1;freeaddrinfo(res);}}pthread_mutex_lock(&lock);snprintf(cached_host,sizeof(cached_host),"%s",host);cached_at=now;cached_result=rc;if(rc==0)snprintf(cached_ip,sizeof(cached_ip),"%s",resolved);if(rc==0)snprintf(ip,cap,"%s",resolved);pthread_mutex_unlock(&lock);return rc;}
static int config_remote_host(char *out,size_t cap){char path[512],*d=NULL;size_t n=0;snprintf(path,sizeof(path),"%s/api-server.json",base_dir());if(read_local(path,&d,&n,65536))return -1;char *p=strstr(d,"\"remote_host\"");if(!p||(p=strchr(p,':'))==NULL){free(d);return -1;}p++;while(isspace((unsigned char)*p))p++;if(*p!='\"'){free(d);return -1;}p++;char *e=strchr(p,'\"');if(!e||(size_t)(e-p)>=cap){free(d);return -1;}memcpy(out,p,(size_t)(e-p));out[e-p]=0;free(d);return *out?0:-1;}
int oc_get_remote_host(char *out,size_t cap){const char *p=remote_host();if(!out||cap<2||!p||!*p||strlen(p)>=cap)return -1;strcpy(out,p);return 0;}
static int connect_remote(int timeout_seconds) {
    struct addrinfo hints,*res=NULL,*it;char port[16]="8765",ip[256],fallback[256];int fd=-1,rc;const char *host=remote_host();const char *port_env=getenv("OC_RADXA_PORT");if(port_env&&*port_env)snprintf(port,sizeof(port),"%s",port_env);
    if(!host||!*host)return -1;
    if(oc_resolve_ipv4_host(host,ip,sizeof(ip))!=0){if(config_remote_host(fallback,sizeof(fallback))==0&&strcmp(fallback,host)&&oc_resolve_ipv4_host(fallback,ip,sizeof(ip))==0)host=fallback;else return -1;}
    memset(&hints,0,sizeof(hints));hints.ai_family=AF_UNSPEC;hints.ai_socktype=SOCK_STREAM;
    rc=getaddrinfo(ip,port,&hints,&res);if(rc!=0&&strcmp(ip,host)==0)rc=getaddrinfo(host,port,&hints,&res);if(rc!=0)return -1;
    for(it=res;it;it=it->ai_next){fd=socket(it->ai_family,it->ai_socktype,it->ai_protocol);if(fd<0)continue;struct timeval tv={timeout_seconds,0};setsockopt(fd,SOL_SOCKET,SO_RCVTIMEO,&tv,sizeof(tv));setsockopt(fd,SOL_SOCKET,SO_SNDTIMEO,&tv,sizeof(tv));if(connect(fd,it->ai_addr,it->ai_addrlen)==0)break;close(fd);fd=-1;}freeaddrinfo(res);return fd;
}
static int write_all(int fd,const char *data,size_t len){size_t off=0;while(off<len){ssize_t n=write(fd,data+off,len-off);if(n<0&&errno==EINTR)continue;if(n<=0)return -1;off+=(size_t)n;}return 0;}
static int http_on(int fd,const char *host,const char *port,const char *method,const char *path,const char *ctype,const char *extra,const char *body,size_t bodylen,http_result *out) {
    char head[1024],buf[8192]; size_t used=0; ssize_t n; int h;
    if(fd<0)return -1;
    h=snprintf(head,sizeof(head),"%s %s HTTP/1.1\r\nHost: %s:%s\r\nConnection: close\r\nCache-Control: no-cache\r\n%s%s%s%sContent-Length: %lu\r\n\r\n",method,path,host,port,ctype?"Content-Type: ":"",ctype?ctype:"",ctype?"\r\n":"",extra?extra:"",(unsigned long)bodylen);
    if(h<0||(size_t)h>=sizeof(head)||write_all(fd,head,(size_t)h)!=0){close(fd);return -1;}
    if(bodylen&&write_all(fd,body,bodylen)!=0){close(fd);return -1;}
    out->data=malloc(HTTP_LIMIT+1); if(!out->data){close(fd);return -1;}
    while((n=read(fd,buf,sizeof(buf)))>0){if(used+(size_t)n>HTTP_LIMIT){free(out->data);out->data=NULL;close(fd);return -1;}memcpy(out->data+used,buf,(size_t)n);used+=(size_t)n;}
    close(fd); out->data[used]='\0';out->len=used;out->status=0;
    char *e=strstr(out->data,"\r\n"); if(!e||sscanf(out->data,"HTTP/%*s %d",&out->status)!=1){free(out->data);out->data=NULL;return -1;}
    char *sep=strstr(out->data,"\r\n\r\n"); if(!sep){free(out->data);out->data=NULL;return -1;}
    size_t off=(size_t)(sep+4-out->data); memmove(out->data,out->data+off,used-off);out->len=used-off;out->data[out->len]='\0';return 0;
}
static int http_call_ex(const char *method,const char *path,const char *ctype,const char *extra,const char *body,size_t bodylen,int timeout,http_result *out){const char *port=getenv("OC_RADXA_PORT");return http_on(connect_remote(timeout),remote_host(),port&&*port?port:"8765",method,path,ctype,extra,body,bodylen,out);}
/* What changes something on the SBC goes through OpenCreator's link, which signs it: its service on this machine passes it on to the
   Mode Monitor. -1: not passed on (no link, or an older Mode Monitor), and then it goes directly as before. These requests can be repeated. */
static int link_call(const char *method,const char *path,const char *ctype,const char *body,size_t bodylen,http_result *out){
    char ip[INET_ADDRSTRLEN],full[300];const char *port=getenv("OC_LINK_PORT");struct sockaddr_in to;struct timeval tv={45,0};int fd;
    if(oc_peer_linked(ip,sizeof(ip)))return -1;
    if(!port||!*port)port="7135";
    if(snprintf(full,sizeof(full),"/peer/plugin/oc-tunneled-mode-monitor%s",path)>=(int)sizeof(full))return -1;
    if((fd=socket(AF_INET,SOCK_STREAM,0))<0)return -1;
    setsockopt(fd,SOL_SOCKET,SO_RCVTIMEO,&tv,sizeof(tv));setsockopt(fd,SOL_SOCKET,SO_SNDTIMEO,&tv,sizeof(tv));
    memset(&to,0,sizeof(to));to.sin_family=AF_INET;to.sin_port=htons((unsigned short)atoi(port));to.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
    if(connect(fd,(struct sockaddr*)&to,sizeof(to))){close(fd);return -1;}
    if(http_on(fd,"127.0.0.1",port,method,full,ctype,NULL,body,bodylen,out))return -1;
    if(out->status==403||out->status==404||out->status==502){free(out->data);out->data=NULL;return -1;}
    return 0;
}
static int http_call(const char *method,const char *path,const char *ctype,const char *body,size_t bodylen,http_result *out){if(strcmp(method,"GET")&&link_call(method,path,ctype,body,bodylen,out)==0)return 0;return http_call_ex(method,path,ctype,NULL,body,bodylen,10,out);}
/* bridge: richiesta verso l'SBC (indirizzo dal link, altrimenti nome risolto in IP con cache 30 s) */
int oc_remote_request(const char *method,const char *path,const char *ctype,const char *extra,const char *body,size_t bodylen,int timeout,char **data,size_t *len,int *status){http_result r={0};if(http_call_ex(method,path,ctype,extra,body,bodylen,timeout,&r)!=0)return -1;*data=r.data;*len=r.len;*status=r.status;return 0;}
static int read_local(const char *path,char **data,size_t *len,size_t max){FILE*f=fopen(path,"rb");long z;if(!f)return -1;if(fseek(f,0,SEEK_END)||(z=ftell(f))<0||(size_t)z>max||fseek(f,0,SEEK_SET)){fclose(f);return -1;}*data=malloc((size_t)z+1);if(!*data){fclose(f);return -1;}*len=fread(*data,1,(size_t)z,f);fclose(f);(*data)[*len]=0;if(*len!=(size_t)z){free(*data);*data=NULL;return -1;}return 0;}
static int valid_tool(const char *s,size_t n){char *copy=malloc(n+1);unsigned long long v[5]={0},sum=0;int seen[5]={0};size_t pos=0;if(!copy)return 0;memcpy(copy,s,n);copy[n]=0;while(pos<n){size_t end=pos;while(end<n&&copy[end]!='\n')end++;size_t z=end-pos;if(z&&copy[pos+z-1]=='\r')z--;if(!z){free(copy);return 0;}char line[128],key[16],num[32],extra;int k=-1;if(z>=sizeof(line)){free(copy);return 0;}memcpy(line,copy+pos,z);line[z]=0;for(int i=0;i<5;i++){static const char*names[]={"Total","T0","T1","T2","T3"};if(sscanf(line," %15[^:]: %31[0-9] %c",key,num,&extra)==2&&!strcmp(key,names[i])){k=i;break;}}if(k<0||seen[k]++){free(copy);return 0;}errno=0;v[k]=strtoull(num,NULL,10);if(errno){free(copy);return 0;}pos=end<n?end+1:end;}free(copy);for(int i=1;i<5;i++){if(v[i]>ULLONG_MAX-sum)return 0;sum+=v[i];}return seen[0]&&seen[1]&&seen[2]&&seen[3]&&seen[4]&&v[0]==sum;}
static void fsync_parent(const char *path){char dir[600];const char*slash;size_t n;int fd;slash=strrchr(path,'/');if(!slash)return;n=(size_t)(slash-path);if(n==0)n=1;if(n>=sizeof(dir))return;memcpy(dir,path,n);dir[n]=0;fd=open(dir,O_RDONLY);if(fd>=0){(void)fsync(fd);close(fd);}}
static int atomic_replace(const char *path,const char *data,size_t len,int backup){struct stat st;char tmp[600],bak[600];int fd; if(stat(path,&st))return -1;if(snprintf(tmp,sizeof(tmp),"%s.oc-sync-XXXXXX",path)>=(int)sizeof(tmp))return -1;if(backup){if(snprintf(bak,sizeof(bak),"%s.bak",path)>=(int)sizeof(bak))return -1;int in=open(path,O_RDONLY),out=open(bak,O_WRONLY|O_CREAT|O_TRUNC,0600);if(in<0||out<0){if(in>=0)close(in);if(out>=0)close(out);return -1;}char b[8192];ssize_t n;while((n=read(in,b,sizeof(b)))>0)if(write(out,b,(size_t)n)!=n){close(in);close(out);return -1;}fsync(out);close(in);close(out);struct stat bs;if(!stat(path,&bs)){chmod(bak,bs.st_mode&07777);}}
fd=mkstemp(tmp);if(fd<0)return -1;if(fchown(fd,st.st_uid,st.st_gid)||fchmod(fd,st.st_mode&07777)){close(fd);unlink(tmp);return -1;}size_t off=0;while(off<len){ssize_t n=write(fd,data+off,len-off);if(n<=0){close(fd);unlink(tmp);return -1;}off+=(size_t)n;}int failed=fsync(fd);if(close(fd))failed=1;if(failed||rename(tmp,path)){unlink(tmp);return -1;}fsync_parent(path);return 0;}
/* the address that the link knows, in api-server.json too: other plugins read it there. Not while the old mDNS plugin writes a name there. */
static void keep_address(const char *ip){char path[512],mdns[600],now[256],*d=NULL,*p,*e,*out;const char *plugins=getenv("OC_API_PLUGIN_DIR");size_t n=0,a,z;
    snprintf(mdns,sizeof(mdns),"%s/opencreator-mdns/opencreator-plugin.json",plugins&&*plugins?plugins:"/usr/data/opencreator/plugins");
    if(!access(mdns,F_OK))return;
    snprintf(path,sizeof(path),"%s/api-server.json",base_dir());
    if((config_remote_host(now,sizeof(now))==0&&!strcmp(now,ip))||read_local(path,&d,&n,65536))return;
    if((p=strstr(d,"\"remote_host\""))&&(p=strchr(p,':'))&&(p=strchr(p,'\"'))&&(e=strchr(p+1,'\"'))&&(out=malloc(n+32))){
        a=(size_t)(p+1-d);z=strlen(ip);memcpy(out,d,a);memcpy(out+a,ip,z);memcpy(out+a+z,e,n-(size_t)(e-d));
        (void)atomic_replace(path,out,a+z+n-(size_t)(e-d),0);free(out);}
    free(d);}
static int nozzle_extract(const char *data,size_t len,unsigned long long v[4]){char *c=malloc(len+1),*save=NULL,*line;int found[4]={0};if(!c)return -1;memcpy(c,data,len);c[len]=0;
    if (strchr(c,'{')) { int ok=1; for(int i=0;i<4;i++){char key[64],pattern[80];snprintf(key,sizeof(key),"nozzle_seconds_t%d",i);snprintf(pattern,sizeof(pattern),"\"%s\"",key);char *p=strstr(c,pattern);if(!p){ok=0;break;}p=strchr(p,':');if(!p){ok=0;break;}p++;while(isspace((unsigned char)*p))p++;if(!isdigit((unsigned char)*p)){ok=0;break;}char *endptr;errno=0;v[i]=strtoull(p,&endptr,10);if(errno){ok=0;break;}while(isspace((unsigned char)*endptr))endptr++;if(*endptr&&*endptr!=','&&*endptr!='}'){ok=0;break;}}if(ok){free(c);return 0;}memset(found,0,sizeof(found));}
    line=strtok_r(c,"\n",&save);while(line){char key[64];
        char *eq=strchr(line,'=');if(eq){char name[64],number[64];size_t a=(size_t)(eq-line);while(a&&isspace((unsigned char)line[a-1]))a--;size_t b=0;while(b<a&&isspace((unsigned char)line[b]))b++;size_t m=a-b;if(m<sizeof(name)){memcpy(name,line+b,m);name[m]=0;char *p=eq+1;while(isspace((unsigned char)*p))p++;size_t j=0;while(isdigit((unsigned char)p[j])&&j+1<sizeof(number))j++;if(j){char *tail=p+j;while(isspace((unsigned char)*tail))tail++;if(*tail&&*tail!='#'){free(c);return -1;}memcpy(number,p,j);number[j]=0;errno=0;unsigned long long value=strtoull(number,NULL,10);if(errno){free(c);return -1;}for(int i=0;i<4;i++){snprintf(key,sizeof(key),"nozzle_seconds_t%d",i);if(!strcmp(name,key)){if(found[i]++){free(c);return -1;}v[i]=value;}}}}}line=strtok_r(NULL,"\n",&save);}free(c);return found[0]&&found[1]&&found[2]&&found[3]?0:-1;}
static int nozzle_update(const char *data,size_t len,const unsigned long long v[4],char **out,size_t *outlen){char *src=malloc(len+1),*dst=malloc(len+256);size_t pos=0,used=0;if(!src||!dst){free(src);free(dst);return -1;}memcpy(src,data,len);src[len]=0;while(pos<len){size_t end=pos;while(end<len&&src[end]!='\n')end++;size_t lineend=end<len?end+1:end;char line[512];size_t n=end-pos;if(n>=sizeof(line)){free(src);free(dst);return -1;}memcpy(line,src+pos,n);line[n]=0;char *eq=strchr(line,'=');int replaced=0;if(eq){char name[64];size_t a=(size_t)(eq-line);while(a&&isspace((unsigned char)line[a-1]))a--;size_t b=0;while(b<a&&isspace((unsigned char)line[b]))b++;size_t m=a-b;if(m<sizeof(name)){memcpy(name,line+b,m);name[m]=0;for(int i=0;i<4;i++){char key[64];snprintf(key,sizeof(key),"nozzle_seconds_t%d",i);if(!strcmp(name,key)){char *value_start=eq+1;while(isspace((unsigned char)*value_start))value_start++;char *p=value_start;while(isdigit((unsigned char)*p))p++;int z=snprintf(dst+used,len+256-used,"%.*s%llu%s",(int)(value_start-line),line,(unsigned long long)v[i],p);if(z<0){free(src);free(dst);return -1;}used+=(size_t)z;if(lineend>end)dst[used++]='\n';replaced=1;break;}}}}if(!replaced){memcpy(dst+used,src+pos,lineend-pos);used+=lineend-pos;}pos=lineend;}free(src);*out=dst;*outlen=used;return 0;}
static int json_success_true(const char *d){const char *p=d?strstr(d,"\"success\""):NULL;if(!p)return 0;p+=9;while(isspace((unsigned char)*p))p++;if(*p!=':')return 0;p++;while(isspace((unsigned char)*p))p++;return !strncmp(p,"true",4);}
static int tool_total(const char *d,unsigned long long *t){const char *p=strstr(d,"Total:");if(!p)return -1;p+=6;while(*p==' '||*p=='\t')p++;if(!isdigit((unsigned char)*p))return -1;errno=0;*t=strtoull(p,NULL,10);return errno?-1:0;}
/* Counters only grow: the side with the larger Total is the newer one and wins, whatever the mode. */
static int sync_tool(const char *target){http_result r={0},up={0};char *local=NULL;size_t n=0;int rc=-1;unsigned long long lt=0,rt=0;(void)target;if(read_local(tool_path(),&local,&n,TOOL_LIMIT)||!valid_tool(local,n)||tool_total(local,&lt))goto done;if(http_call("GET","/api/toolchanges",NULL,NULL,0,&r)||r.status!=200||r.len>TOOL_LIMIT||!valid_tool(r.data,r.len)||tool_total(r.data,&rt))goto done;if(lt==rt){rc=0;goto done;}if(lt>rt){if(http_call("POST","/api/toolchanges","text/plain; charset=utf-8",local,n,&up))goto done;rc=(up.status==200&&json_success_true(up.data))?0:-1;}else rc=atomic_replace(tool_path(),r.data,r.len,1);done:free(local);free(r.data);free(up.data);return rc;}
/* Nozzle seconds only grow: each tool takes the larger value, written to whichever side is behind. */
static int sync_nozzle(const char *target){http_result r={0},up={0};char *local=NULL,*payload=NULL;size_t n=0,pn=0;unsigned long long lv[4],rv[4],mv[4];int rc=-1,ldiff=0,rdiff=0;(void)target;if(read_local(nozzle_path(),&local,&n,65536)||nozzle_extract(local,n,lv))goto done;if(http_call("GET","/api/nozzle_hours",NULL,NULL,0,&r)||r.status!=200||nozzle_extract(r.data,r.len,rv))goto done;for(int i=0;i<4;i++){mv[i]=lv[i]>rv[i]?lv[i]:rv[i];if(mv[i]!=lv[i])ldiff=1;if(mv[i]!=rv[i])rdiff=1;}if(ldiff){if(nozzle_update(local,n,mv,&payload,&pn)||atomic_replace(nozzle_path(),payload,pn,0))goto done;}if(rdiff){char b[512];int z=snprintf(b,sizeof(b),"{\"nozzle_seconds_t0\":%llu,\"nozzle_seconds_t1\":%llu,\"nozzle_seconds_t2\":%llu,\"nozzle_seconds_t3\":%llu}",mv[0],mv[1],mv[2],mv[3]);if(z<0||http_call("POST","/api/nozzle_hours","application/json",b,(size_t)z,&up)||up.status!=200||!json_success_true(up.data))goto done;}rc=0;done:free(local);free(payload);free(r.data);free(up.data);return rc;}
static int sync_firmware(const char *mode,const char *only);
static int firmware_sync_enabled(void);
int oc_sync_remote_available(void){int fd=connect_remote(1);if(fd<0)return 0;close(fd);return 1;}
int oc_sync_before_mode(const char *target){if(!oc_sync_remote_available())return 0;if(sync_tool(target)!=0)return -1;if(sync_nozzle(target)!=0)return -1;if(sync_firmware(target,NULL)!=0)return -1;return 0;}

int oc_sync_item(const char *item,const char *mode){if(!item||!mode|| (strcmp(mode,"soc")&&strcmp(mode,"tunneled")))return -1;if(!oc_sync_remote_available())return -1;if(!strcmp(item,"toolchanges"))return sync_tool(mode);if(!strcmp(item,"nozzle_hours"))return sync_nozzle(mode);if(!strcmp(item,"extruder")||!strcmp(item,"zoffset")){if(!firmware_sync_enabled())return -3;return sync_firmware(mode,!strcmp(item,"extruder")?"extruder.json":"zoffset.json");}return -2;}

static const char *firmware_dir(void){const char*p=getenv("OC_API_CONFIG_DIR");return p&&*p?p:"/usr/data/firmwareRes/config";}
static int firmware_sync_enabled(void){char p[512],*d=NULL;size_t n=0;snprintf(p,sizeof(p),"%s/api-server.json",base_dir());if(read_local(p,&d,&n,65536))return 0;int yes=0;char*k=strstr(d,"\"sync_firmware_res\"");if(k){char*q=strchr(k,':');if(q){q++;while(isspace((unsigned char)*q))q++;yes=!strncmp(q,"true",4);}}free(d);return yes;}
static const char b64tab[]="ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
static char *b64_encode(const unsigned char *src,size_t n,size_t*outn){size_t z=((n+2)/3)*4;char*out=malloc(z+1);if(!out)return NULL;size_t i=0,j=0;while(i<n){size_t rem=n-i;unsigned a=src[i++],b=rem>1?src[i++]:0,c=rem>2?src[i++]:0;out[j++]=b64tab[a>>2];out[j++]=b64tab[((a&3)<<4)|(b>>4)];out[j++]=rem>1?b64tab[((b&15)<<2)|(c>>6)]:'=';out[j++]=rem>2?b64tab[c&63]:'=';}out[j]=0;if(outn)*outn=j;return out;}
static int b64_value(char c){const char*p=strchr(b64tab,c);return p?(int)(p-b64tab):-1;}
static int b64_decode(const char*s,unsigned char**out,size_t*n){size_t len=strlen(s),cap=(len/4)*3,j=0;if(len%4||cap>1048576+3)return -1;unsigned char*b=malloc(cap+1);if(!b)return -1;for(size_t i=0;i<len;i+=4){int last=(i+4==len),a=b64_value(s[i]),c=b64_value(s[i+1]),d=s[i+2]=='='?-2:b64_value(s[i+2]),e=s[i+3]=='='?-2:b64_value(s[i+3]);if(a<0||c<0||d==-1||e==-1||(!last&&(d==-2||e==-2))||(d==-2&&e!=-2)){free(b);return -1;}b[j++]=(unsigned char)((a<<2)|(c>>4));if(d>=0){b[j++]=(unsigned char)((c<<4)|(d>>2));if(e>=0)b[j++]=(unsigned char)((d<<6)|e);}if(j>1048576){free(b);return -1;}}*out=b;*n=j;return 0;}
static int json_file_info(const char*json,const char*filename,int*exists,long long*mtime,char**data){char key[96];snprintf(key,sizeof(key),"\"%s\"",filename);const char*p=strstr(json,key);if(!p)return -1;p=strchr(p,'{');if(!p)return -1;const char*end=strchr(p,'}');if(!end)return -1;const char*q=strstr(p,"\"exists\"");if(!q||q>end)return -1;q=strchr(q,':')+1;while(isspace((unsigned char)*q))q++;*exists=!strncmp(q,"true",4);*mtime=0;*data=NULL;if(!*exists)return 0;q=strstr(p,"\"mtime_ns\"");if(!q||q>end)return -1;q=strchr(q,':')+1;while(isspace((unsigned char)*q))q++;char*ep;errno=0;*mtime=strtoll(q,&ep,10);if(ep==q||errno||*mtime<0)return -1;q=strstr(p,"\"data\"");if(!q||q>end)return -1;q=strchr(q,':')+1;while(isspace((unsigned char)*q))q++;if(*q!='\"')return -1;q++;const char*r=strchr(q,'\"');if(!r||(size_t)(r-q)>1400000)return -1;*data=strndup(q,(size_t)(r-q));return *data?0:-1;}
static int atomic_firmware(const char*path,const unsigned char*data,size_t len,long long mtime){struct stat st;int had=stat(path,&st)==0;char tmp[600];if(snprintf(tmp,sizeof(tmp),"%s.oc-sync-XXXXXX",path)>=(int)sizeof(tmp))return -1;int fd=mkstemp(tmp);if(fd<0)return -1;mode_t mode=had?(st.st_mode&07777):0644;if(fchmod(fd,mode)||(had&&fchown(fd,st.st_uid,st.st_gid))){close(fd);unlink(tmp);return -1;}size_t off=0;while(off<len){ssize_t z=write(fd,data+off,len-off);if(z<=0){close(fd);unlink(tmp);return -1;}off+=(size_t)z;}int failed=fsync(fd);if(close(fd))failed=1;if(failed){unlink(tmp);return -1;}struct timespec ts[2];ts[0].tv_sec=had?st.st_atime:mtime/1000000000LL;ts[0].tv_nsec=had?st.st_atim.tv_nsec:mtime%1000000000LL;ts[1].tv_sec=mtime/1000000000LL;ts[1].tv_nsec=mtime%1000000000LL;if(utimensat(AT_FDCWD,tmp,ts,0)||rename(tmp,path)){unlink(tmp);return -1;}fsync_parent(path);return 0;}
static int sync_firmware(const char*mode,const char*only){http_result r={0};(void)mode;char *local=NULL,*encoded=NULL;unsigned char *decoded=NULL;size_t ln=0,en=0,dn=0;int rc=-1;if(!firmware_sync_enabled())return 0;if(http_call("GET","/api/firmware_res",NULL,NULL,0,&r)||r.status!=200)goto done;char *success=strstr(r.data,"\"success\"");if(!success||(success=strchr(success,':'))==NULL)goto done;success++;while(isspace((unsigned char)*success))success++;if(strncmp(success,"true",4))goto done;const char*files[]={"extruder.json","zoffset.json"};for(int i=0;i<2;i++){const char*name=files[i];if(only&&strcmp(only,name))continue;int exists=0;long long mt=0;char*remote64=NULL;char path[512];snprintf(path,sizeof(path),"%s/%s",firmware_dir(),name);struct stat st;int local_exists=stat(path,&st)==0;if(local_exists&&read_local(path,&local,&ln,1048576)!=0)goto done;if(json_file_info(r.data,name,&exists,&mt,&remote64))goto done;long long lmt=local_exists?(long long)st.st_mtime*1000000000LL+st.st_mtim.tv_nsec:0;/* newest file wins, whatever the mode */const char *fmode=(local_exists&&(!exists||lmt>=mt))?"soc":"tunneled";if(!strcmp(fmode,"soc")){if(!local_exists){free(remote64);continue;}if(exists){if(b64_decode(remote64,&decoded,&dn)){free(remote64);goto done;}if(dn==ln&&!memcmp(decoded,local,ln)){free(remote64);free(decoded);decoded=NULL;free(local);local=NULL;continue;}free(decoded);decoded=NULL;}encoded=b64_encode((unsigned char*)local,ln,&en);if(!encoded){free(remote64);goto done;}size_t cap=en+256;char*payload=malloc(cap);if(!payload){free(remote64);goto done;}long long localmt=(long long)st.st_mtime*1000000000LL+st.st_mtim.tv_nsec;int z=snprintf(payload,cap,"{\"filename\":\"%s\",\"mtime_ns\":%lld,\"data\":\"%s\"}",name,localmt,encoded);http_result up={0};int hr=z>0?http_call("POST","/api/firmware_res","application/json",payload,(size_t)z,&up):-1;free(payload);free(encoded);encoded=NULL;char *upok=up.data?strstr(up.data,"\"success\""):NULL;int upload_ok=upok&&(upok=strchr(upok,':'))!=NULL;if(upload_ok){upok++;while(isspace((unsigned char)*upok))upok++;upload_ok=!strncmp(upok,"true",4);}free(up.data);if(hr||up.status!=200||!upload_ok){free(remote64);goto done;}}
        else if(exists){if(b64_decode(remote64,&decoded,&dn)){free(remote64);goto done;}if(!local_exists||dn!=ln||memcmp(decoded,local,ln)){if(atomic_firmware(path,(unsigned char*)decoded,dn,mt)){free(remote64);goto done;}}free(decoded);decoded=NULL;}
        free(remote64);free(local);local=NULL;ln=0;
    }rc=0;done:free(local);free(encoded);free(decoded);free(r.data);return rc;}

static size_t json_append(char *dst,size_t cap,size_t used,const char *src){while(*src&&used+2<cap){unsigned char c=(unsigned char)*src++;if(c=='"'||c=='\\'){dst[used++]='\\';dst[used++]=(char)c;}else if(c=='\n'){dst[used++]='\\';dst[used++]='n';}else if(c=='\r'){dst[used++]='\\';dst[used++]='r';}else if(c<0x20){dst[used++]=' ';}else dst[used++]=(char)c;}dst[used]=0;return used;}
static int addf(char *out,size_t cap,size_t *used,const char *fmt,...){va_list ap;int n;va_start(ap,fmt);n=vsnprintf(out+*used,cap-*used,fmt,ap);va_end(ap);if(n<0||(size_t)n>=cap-*used)return -1;*used+=(size_t)n;return 0;}
int oc_collect_synchronization(char **json,size_t *len){
    char *tool=NULL,*noz=NULL,*remote_tool=NULL;size_t tn=0,nn=0;unsigned long long nv[4];char mode[32],*out;size_t cap=3U*1024U*1024U,used=0;http_result rt={0},rn={0},rf={0};int avail=0,configured=0;char remote_name[256],remote_ip[INET_ADDRSTRLEN];
    if(!json||!len||oc_get_mode(mode,sizeof(mode)))return -1;
    if(read_local(tool_path(),&tool,&tn,TOOL_LIMIT)||!valid_tool(tool,tn)||read_local(nozzle_path(),&noz,&nn,65536)||nozzle_extract(noz,nn,nv))goto fail;
    configured=oc_get_remote_host(remote_name,sizeof(remote_name))==0&&oc_resolve_ipv4_host(remote_name,remote_ip,sizeof(remote_ip))==0;
    avail=configured&&oc_sync_remote_available();
    if(avail){if(!http_call("GET","/api/toolchanges",NULL,NULL,0,&rt)&&rt.status==200){remote_tool=rt.data;rt.data=NULL;}
        (void)http_call("GET","/api/nozzle_hours",NULL,NULL,0,&rn);(void)http_call("GET","/api/firmware_res",NULL,NULL,0,&rf);}
    out=malloc(cap);if(!out)goto fail;out[0]=0;
    if(addf(out,cap,&used,"{\"success\":true,\"mode\":\"%s\",\"sync_direction\":\"%s\",\"creator\":{\"success\":true,\"mode\":\"%s\",\"toolchanges\":\"",mode,"Newest wins (both directions)",mode))goto fail_out;
    used=json_append(out,cap,used,tool);
    if(addf(out,cap,&used,"\",\"nozzle_hours\":{\"nozzle_seconds_t0\":%llu,\"nozzle_seconds_t1\":%llu,\"nozzle_seconds_t2\":%llu,\"nozzle_seconds_t3\":%llu},\"firmware_res\":{\"success\":true,\"files\":{",nv[0],nv[1],nv[2],nv[3]))goto fail_out;
    const char*names[]={"extruder.json","zoffset.json"};
    for(int i=0;i<2;i++){char path[512],*data=NULL,*b64=NULL;size_t n=0,bn=0;struct stat st;if(i&&addf(out,cap,&used,","))goto fail_out;snprintf(path,sizeof(path),"%s/%s",firmware_dir(),names[i]);if(stat(path,&st)!=0){if(addf(out,cap,&used,"\"%s\":{\"exists\":false,\"mtime_ns\":null,\"data\":null}",names[i])){free(data);goto fail_out;}}else if(read_local(path,&data,&n,1048576)!=0){free(data);goto fail_out;}else{b64=b64_encode((unsigned char*)data,n,&bn);if(!b64){free(data);goto fail_out;}long long mt=(long long)st.st_mtime*1000000000LL+st.st_mtim.tv_nsec;if(addf(out,cap,&used,"\"%s\":{\"exists\":true,\"mtime_ns\":%lld,\"data\":\"%s\"}",names[i],mt,b64)){free(data);free(b64);goto fail_out;}free(data);free(b64);}}
    if(addf(out,cap,&used,"}}},\"external_host\":{\"configured\":%s,\"available\":%s,\"toolchanges\":",configured?"true":"false",avail?"true":"false"))goto fail_out;
    if(avail&&remote_tool){if(addf(out,cap,&used,"\""))goto fail_out;used=json_append(out,cap,used,remote_tool);if(addf(out,cap,&used,"\""))goto fail_out;}else if(addf(out,cap,&used,"null"))goto fail_out;
    if(addf(out,cap,&used,",\"nozzle_hours\":"))goto fail_out;
    if(avail&&rn.data&&rn.status==200){if(used+rn.len+1>=cap)goto fail_out;memcpy(out+used,rn.data,rn.len);used+=rn.len;out[used]=0;}else if(addf(out,cap,&used,"null"))goto fail_out;
    if(addf(out,cap,&used,",\"firmware_res\":"))goto fail_out;
    if(avail&&rf.data&&rf.status==200){if(used+rf.len+1>=cap)goto fail_out;memcpy(out+used,rf.data,rf.len);used+=rf.len;out[used]=0;}else if(addf(out,cap,&used,"null"))goto fail_out;
    char *fw=strstr(out,"\"firmware_res\":");if(!fw)goto fail_out;fw=strchr(fw,':')+1;while(isspace((unsigned char)*fw))fw++;char *fw_end=fw;int depth=0,in_string=0,escaped=0;for(;*fw_end;fw_end++){char ch=*fw_end;if(in_string){if(escaped)escaped=0;else if(ch=='\\')escaped=1;else if(ch=='\"')in_string=0;}else if(ch=='\"')in_string=1;else if(ch=='{')depth++;else if(ch=='}'&&--depth==0){fw_end++;break;}}if(depth!=0)goto fail_out;size_t fw_len=(size_t)(fw_end-fw);
    if(addf(out,cap,&used,"},\"toolchanges\":\""))goto fail_out;
    used=json_append(out,cap,used,tool);
    if(addf(out,cap,&used,"\",\"nozzle_hours\":{\"nozzle_seconds_t0\":%llu,\"nozzle_seconds_t1\":%llu,\"nozzle_seconds_t2\":%llu,\"nozzle_seconds_t3\":%llu},\"firmware_res\":",nv[0],nv[1],nv[2],nv[3]))goto fail_out;
    if(used+fw_len+2>=cap)goto fail_out;
    memcpy(out+used,fw,fw_len);used+=fw_len;out[used++]='}';out[used]=0;
    *json=out;*len=used;free(tool);free(noz);free(remote_tool);free(rt.data);free(rn.data);free(rf.data);return 0;
fail_out:free(out);
fail:free(tool);free(noz);free(remote_tool);free(rt.data);free(rn.data);free(rf.data);return -1;
}

/* ---- oc-zsafe-home flag (zsafe_last_z.json) ------------------------------
   Source = Klipper of the CURRENT mode. M84 there first, so Klipper saves Z
   on motor off; then the flag is mirrored: present -> copied, absent ->
   deleted on the other side. Best effort: errors never block a mode switch. */
static const char *zsafe_path(void){const char *p=getenv("OC_API_ZSAFE_FILE");if(p&&*p)return p;static char b[512];snprintf(b,sizeof(b),"%s/klipper/config/zsafe_last_z.json",base_dir());return b;}
static int zsafe_valid(const char *s,size_t n){if(!s||!n||n>256)return 0;for(size_t i=0;i<n;i++){unsigned char c=(unsigned char)s[i];if(c<0x20&&c!='\n'&&c!='\r'&&c!='\t')return 0;if(c>0x7e)return 0;}const char *k=strstr(s,"\"z\"");if(!k||(k=strchr(k,':'))==NULL)return 0;k++;while(isspace((unsigned char)*k))k++;char *end=NULL;double z=strtod(k,&end);if(end==k)return 0;return z>-50.0&&z<1000.0;}
int oc_sync_zsafe(const char *current_mode){
    http_result r={0};char *local=NULL;size_t n=0;int rc=-1;struct timespec ts={0,500000000L};
    if(!current_mode||(strcmp(current_mode,"soc")&&strcmp(current_mode,"tunneled")))return -1;
    if(!oc_sync_remote_available())return -1;
    (void)oc_moonraker_gcode_for_mode(current_mode,"M84");
    nanosleep(&ts,NULL);
    if(!strcmp(current_mode,"soc")){
        if(read_local(zsafe_path(),&local,&n,256)==0&&zsafe_valid(local,n)){
            if(http_call("POST","/api/zsafe","application/json",local,n,&r))goto done;
        }else{
            if(http_call("DELETE","/api/zsafe",NULL,NULL,0,&r))goto done;
        }
        rc=(r.status==200)?0:-1;
    }else{
        if(http_call("GET","/api/zsafe",NULL,NULL,0,&r))goto done;
        if(r.status==200&&zsafe_valid(r.data,r.len)){
            struct timespec now;clock_gettime(CLOCK_REALTIME,&now);
            rc=atomic_firmware(zsafe_path(),(const unsigned char*)r.data,r.len,(long long)now.tv_sec*1000000000LL+now.tv_nsec);
        }else if(r.status==404){
            if(unlink(zsafe_path())==0||errno==ENOENT){fsync_parent(zsafe_path());rc=0;}
        }
    }
done:free(local);free(r.data);return rc;}
