#define _DEFAULT_SOURCE
#define _POSIX_C_SOURCE 200809L
#include "api.h"
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#define PLUGIN_MAX 512
#define PLUGIN_TEXT 65536
typedef struct {char id[96],name[160],description[1536],author[128],url[512],note[1536],modes[96];int official,own;} plugin_entry;
typedef struct {char *s;size_t cap,n;} builder;
static const char *plugin_dir(void){const char*p=getenv("OC_API_PLUGIN_DIR");return p&&*p?p:"/usr/data/opencreator/plugins";}
/* The catalog, best copy first: the one oc-plugin downloads from the plugin-catalog repository and keeps
   here (at boot and at every search or install), then the older ones shipped with OpenCreator. */
static int catalog_path(int i,char*out,size_t cap){
    static const char*const old[]={"/usr/data/opencreator/opencreator-fs/fs/usr/data/opencreator/plugin-manager/catalog.json","/usr/data/opencreator/plugin-manager/catalog.json"};
    const char*p=getenv("OC_API_PLUGIN_CATALOG");
    if(p&&*p){if(i)return -1;snprintf(out,cap,"%s",p);return 0;}
    if(i==0){snprintf(out,cap,"%s/.catalog.json",plugin_dir());return 0;}
    if(i>2)return -1;
    snprintf(out,cap,"%s",old[i-1]);return 0;
}
static const char *git_path(void){const char*p=getenv("OC_API_GIT");return p&&*p?p:"/opt/bin/git";}
static const char *manager_path(void){const char*p=getenv("OC_API_PLUGIN_MANAGER");return p&&*p?p:"/usr/data/opencreator/plugin-manager/oc-plugin";}
static int join_path(char*out,size_t cap,const char*a,const char*b,const char*c){size_t x=strlen(a),y=strlen(b),z=c?strlen(c):0;if(x+y+z+3>cap)return -1;memcpy(out,a,x);out[x]='/';memcpy(out+x+1,b,y);if(c){out[x+y+1]='/';memcpy(out+x+y+2,c,z);x+=y+z+2;}else x+=y+1;out[x]=0;return 0;}
static int read_text(const char*path,char**out,size_t*len,size_t max){FILE*f=fopen(path,"rb");long n;if(!f)return -1;if(fseek(f,0,SEEK_END)||(n=ftell(f))<0||(size_t)n>max||fseek(f,0,SEEK_SET)){fclose(f);return -1;}*out=malloc((size_t)n+1);if(!*out){fclose(f);return -1;}*len=fread(*out,1,(size_t)n,f);fclose(f);(*out)[*len]=0;if(*len!=(size_t)n){free(*out);*out=NULL;return -1;}return 0;}
static char *obj_end(char *p){int depth=0,in=0,esc=0;if(!p||*p!='{')return NULL;for(;*p;p++){char c=*p;if(in){if(esc)esc=0;else if(c=='\\')esc=1;else if(c=='"')in=0;}else if(c=='"')in=1;else if(c=='{')depth++;else if(c=='}'&&--depth==0)return p+1;}return NULL;}
/* after a backslash-u: the UTF-8 bytes, 1 to 4 */
static size_t unescape_u(const char**pp,char*o){
    unsigned v=0,w=0;const char*p=*pp;int i;
    for(i=0;i<4&&isxdigit((unsigned char)*p);i++,p++)v=v*16+(unsigned)(isdigit((unsigned char)*p)?*p-'0':(*p|32)-'a'+10);
    if(i<4||!v){*pp=p;o[0]='?';return 1;}
    if(v>=0xD800&&v<0xDC00&&p[0]=='\\'&&p[1]=='u'){
        const char*q=p+2;
        for(i=0;i<4&&isxdigit((unsigned char)*q);i++,q++)w=w*16+(unsigned)(isdigit((unsigned char)*q)?*q-'0':(*q|32)-'a'+10);
        if(i==4&&w>=0xDC00&&w<0xE000){v=0x10000+((v-0xD800)<<10)+(w-0xDC00);p=q;}
    }
    *pp=p;
    if(v>=0xD800&&v<0xE000){o[0]='?';return 1;}
    if(v<0x80){o[0]=(char)v;return 1;}
    if(v<0x800){o[0]=(char)(0xC0|v>>6);o[1]=(char)(0x80|(v&63));return 2;}
    if(v<0x10000){o[0]=(char)(0xE0|v>>12);o[1]=(char)(0x80|((v>>6)&63));o[2]=(char)(0x80|(v&63));return 3;}
    o[0]=(char)(0xF0|v>>18);o[1]=(char)(0x80|((v>>12)&63));o[2]=(char)(0x80|((v>>6)&63));o[3]=(char)(0x80|(v&63));return 4;
}
static int field_string(const char*obj,const char*key,char*out,size_t cap){char needle[128];if(snprintf(needle,sizeof(needle),"\"%s\"",key)>=(int)sizeof(needle))return -1;const char*p=strstr(obj,needle);if(!p||(p=strchr(p,':'))==NULL)return -1;while(*++p&&isspace((unsigned char)*p)){}if(*p++!='"')return -1;size_t n=0;while(*p&&*p!='"'){char c=*p++;if(c=='\\'&&*p){char x=*p++;if(x=='u'){char u[4];size_t z=unescape_u(&p,u);if(n+z>=cap)return -1;memcpy(out+n,u,z);n+=z;continue;}c=x=='n'?'\n':x=='r'?'\r':x=='t'?'\t':x;}if(n+1>=cap)return -1;out[n++]=c;}if(*p!='"')return -1;out[n]=0;return 0;}
static int field_bool(const char*obj,const char*key){char needle[128];if(snprintf(needle,sizeof(needle),"\"%s\"",key)>=(int)sizeof(needle))return 0;const char*p=strstr(obj,needle);if(!p||(p=strchr(p,':'))==NULL)return 0;while(*++p&&isspace((unsigned char)*p)){}return !strncmp(p,"true",4);}
static int safe_id(const char*s){if(!s||!*s||strlen(s)>80)return 0;for(;*s;s++)if(!isalnum((unsigned char)*s)&&*s!='_'&&*s!='-'&&*s!='.')return 0;return 1;}
static void braw(builder*b,const char*s){size_t n=strlen(s);if(b->n+n>=b->cap)return;memcpy(b->s+b->n,s,n);b->n+=n;b->s[b->n]=0;}
static void bstr(builder*b,const char*s){braw(b,"\"");for(;s&&*s;s++){char t[3]={0};if(*s=='"'||*s=='\\'){t[0]='\\';t[1]=*s;braw(b,t);}else if(*s=='\n')braw(b,"\\n");else if(*s=='\r')braw(b,"\\r");else if((unsigned char)*s<32)braw(b," ");else{t[0]=*s;braw(b,t);}}braw(b,"\"");}
/* the page of a plugin: http(s) only, "host:port" gets http:// */
static void blink(builder*b,const char*link){if(!strncmp(link,"http://",7)||!strncmp(link,"https://",8))bstr(b,link);else if(link[0]&&!strstr(link,"://")){braw(b,"\"http://");char t[600];builder q={t,sizeof(t),0};t[0]=0;bstr(&q,link);braw(b,t+1);}else braw(b,"\"\"");}
static int load_catalog_file(const char*path,plugin_entry*items,size_t*count){char*data=NULL;size_t len=0;*count=0;if(read_text(path,&data,&len,2*1024*1024))return -1;char*p=strstr(data,"\"plugins\"");if(!p||(p=strchr(p,'['))==NULL){free(data);return -1;}p++;while(*p&&*p!=']'&&*count<PLUGIN_MAX){while(*p&&(isspace((unsigned char)*p)||*p==','))p++;if(*p==']'||!*p)break;if(*p!='{'){p++;continue;}char*end=obj_end(p);if(!end)break;char saved=*end;*end=0;plugin_entry*e=&items[*count];memset(e,0,sizeof(*e));field_string(p,"id",e->id,sizeof(e->id));field_string(p,"name",e->name,sizeof(e->name));field_string(p,"description",e->description,sizeof(e->description));field_string(p,"author",e->author,sizeof(e->author));field_string(p,"url",e->url,sizeof(e->url));field_string(p,"note",e->note,sizeof(e->note));e->official=field_bool(p,"official");{const char*m=strstr(p,"\"modes\"");const char*a=m?strchr(m,'['):NULL;const char*z=a?strchr(a,']'):NULL;if(a&&z&&(size_t)(z-a)<sizeof(e->modes)){memcpy(e->modes,a+1,(size_t)(z-a-1));e->modes[z-a-1]=0;}}if(safe_id(e->id))(*count)++;*end=saved;p=end;}free(data);return 0;}
static int load_cart_catalog(plugin_entry*items,size_t*count){char path[512];for(int i=0;catalog_path(i,path,sizeof(path))==0;i++)if(load_catalog_file(path,items,count)==0&&*count)return 0;*count=0;return -1;}
/* The plugins of pappicio, in the same format as the catalog: a file of this plugin, so they are listed also when
   the catalog does not have them. What is in the catalog, by ID or by repository, is taken from there. */
static void clean_url(char*s);
static int same_repo(const char*a,const char*b){char x[512],y[512];snprintf(x,sizeof(x),"%s",a);snprintf(y,sizeof(y),"%s",b);clean_url(x);clean_url(y);return x[0]&&!strcasecmp(x,y);}
static void own_list_path(char*out,size_t cap){const char*p=getenv("OC_API_MY_PLUGINS");if(p&&*p)snprintf(out,cap,"%s",p);else snprintf(out,cap,"%s/api-server/api-server_my_plugins.json",plugin_dir());}
static int load_catalog(plugin_entry*items,size_t*count){
    char path[600];size_t mine=0;plugin_entry*own=calloc(PLUGIN_MAX,sizeof(*own));
    int r=load_cart_catalog(items,count);
    own_list_path(path,sizeof(path));
    if(own&&load_catalog_file(path,own,&mine)==0)for(size_t i=0;i<mine&&*count<PLUGIN_MAX;i++){
        size_t j=0;
        while(j<*count&&strcmp(items[j].id,own[i].id)&&!same_repo(items[j].url,own[i].url))j++;
        if(j<*count)continue;
        own[i].own=1;own[i].official=0;items[(*count)++]=own[i];
    }
    free(own);return r;
}
/* the repository of a plugin that only our list has: oc-plugin does not know its ID. 0 if there is one */
int oc_own_plugin_url(const char*id,char*out,size_t cap){
    plugin_entry*cat=calloc(PLUGIN_MAX,sizeof(*cat));size_t n=0;int r=-1;
    if(cat){(void)load_catalog(cat,&n);for(size_t i=0;i<n;i++)if(cat[i].own&&!strcmp(cat[i].id,id)&&cat[i].url[0]&&strlen(cat[i].url)<cap){strcpy(out,cat[i].url);r=0;break;}}
    free(cat);return r;
}
/* where a plugin is listed: the catalog first, then our list */
static const char*source_of(const plugin_entry*e){return !e?"\"\"":e->own?"\"own\"":e->official?"\"official\"":"\"unofficial\"";}
static const plugin_entry *catalog_find(plugin_entry*a,size_t n,const char*id){for(size_t i=0;i<n;i++)if(!strcmp(a[i].id,id))return &a[i];return NULL;}
static int plugin_names(char names[][96],size_t*count){DIR*d=opendir(plugin_dir());struct dirent*e;*count=0;if(!d)return -1;while((e=readdir(d))&&*count<PLUGIN_MAX){if(e->d_name[0]=='.'||!safe_id(e->d_name))continue;char path[512];struct stat st;if(join_path(path,sizeof(path),plugin_dir(),e->d_name,NULL)==0&&stat(path,&st)==0&&S_ISDIR(st.st_mode)){size_t z=strlen(e->d_name);if(z<96){memcpy(names[*count],e->d_name,z+1);(*count)++;}}}closedir(d);for(size_t i=0;i<*count;i++)for(size_t j=i+1;j<*count;j++)if(strcmp(names[i],names[j])>0){char t[96];strcpy(t,names[i]);strcpy(names[i],names[j]);strcpy(names[j],t);}return 0;}
static int manifest(const char*folder,char*data,size_t cap,char*name,size_t ncap,char*version,size_t vcap,char*id,size_t icap,char*description,size_t dcap,char*open_link,size_t lcap){char path[512],*raw=NULL;size_t n=0;if(join_path(path,sizeof(path),plugin_dir(),folder,"opencreator-plugin.json")!=0)return -1;if(read_text(path,&raw,&n,PLUGIN_TEXT))return -1;if(n+1>cap){free(raw);return -1;}memcpy(data,raw,n+1);field_string(raw,"name",name,ncap);field_string(raw,"version",version,vcap);field_string(raw,"id",id,icap);field_string(raw,"description",description,dcap);field_string(raw,"open_link",open_link,lcap);free(raw);return 0;}
static int run_cmd(char *const argv[],char*out,size_t cap,int timeout,int*exitcode){int fds[2];pid_t pid;size_t used=0;int status=0;if(pipe(fds))return -1;pid=fork();if(pid<0){close(fds[0]);close(fds[1]);return -1;}if(pid==0){dup2(fds[1],STDOUT_FILENO);dup2(fds[1],STDERR_FILENO);close(fds[0]);close(fds[1]);execv(argv[0],argv);_exit(127);}close(fds[1]);while(used+1<cap){struct pollfd p={fds[0],POLLIN,0};int ready=poll(&p,1,timeout*1000);if(ready==0){kill(pid,SIGKILL);break;}if(ready<0){if(errno==EINTR)continue;kill(pid,SIGKILL);break;}ssize_t n=read(fds[0],out+used,cap-used-1);if(n<=0)break;used+=(size_t)n;}close(fds[0]);while(waitpid(pid,&status,0)<0&&errno==EINTR){}out[used]=0;if(exitcode)*exitcode=WIFEXITED(status)?WEXITSTATUS(status):-1;return 0;}
static void load_states(char ids[][96],char states[][96],size_t *count){char output[65536],*save=NULL,*line;int code=0;char*argv[]={(char*)manager_path(),(char*)"list",NULL};*count=0;if(run_cmd(argv,output,sizeof(output),10,&code)||code)return;line=strtok_r(output,"\n",&save);while(line&&*count<PLUGIN_MAX){char id[96],a[96],b[96];if(sscanf(line,"%95s %95s %95s",id,a,b)==3&&safe_id(id)){strncpy(ids[*count],id,95);ids[*count][95]=0;strncpy(states[*count],!strcmp(a,"BROKEN")?"BROKEN":b,95);states[*count][95]=0;(*count)++;}line=strtok_r(NULL,"\n",&save);}}
static const char *state_for(const char*id,char ids[][96],char states[][96],size_t count){for(size_t i=0;i<count;i++)if(!strcmp(ids[i],id))return states[i];return "?";}
static int git_cmd(const char*dir,const char*a,const char*b,const char*c,char*out,size_t cap,int timeout,int*code){char*argv[10];int n=0;argv[n++]=(char*)git_path();argv[n++]=(char*)"--no-optional-locks";argv[n++]=(char*)"-C";argv[n++]=(char*)dir;if(a)argv[n++]=(char*)a;if(b)argv[n++]=(char*)b;if(c)argv[n++]=(char*)c;argv[n]=NULL;int r=run_cmd(argv,out,cap,timeout,code);if(r==0){size_t l=strlen(out);while(l&&isspace((unsigned char)out[l-1]))out[--l]=0;}return r;}
static void clean_url(char*s){char*p=strstr(s,"//");if(p){char*at=strchr(p+2,'@');char*slash=strchr(p+2,'/');if(at&&(!slash||at<slash))memmove(p+2,at+1,strlen(at+1)+1);}size_t n=strlen(s);while(n&&s[n-1]=='/')s[--n]=0;if(n>4&&!strcmp(s+n-4,".git"))s[n-4]=0;}
static int git_info(const char*folder,char*url,size_t ucap,char*commit,size_t ccap,char*branch,size_t bcap,int*dirty){char dir[512],tmp[2048];int code=0;if(join_path(dir,sizeof(dir),plugin_dir(),folder,NULL)!=0)return 0;if(join_path(tmp,sizeof(tmp),dir,".git",NULL)!=0)return 0;struct stat st;if(stat(tmp,&st))return 0;if(git_cmd(dir,"remote","get-url","origin",tmp,sizeof(tmp),5,&code)==0&&code==0){strncpy(url,tmp,ucap-1);url[ucap-1]=0;}if(git_cmd(dir,"rev-parse","HEAD",NULL,tmp,sizeof(tmp),5,&code)==0&&code==0){strncpy(commit,tmp,ccap-1);commit[ccap-1]=0;}if(git_cmd(dir,"branch","--show-current",NULL,tmp,sizeof(tmp),5,&code)==0&&code==0){strncpy(branch,tmp,bcap-1);branch[bcap-1]=0;}if(git_cmd(dir,"status","--porcelain","--untracked-files=no",tmp,sizeof(tmp),5,&code)==0&&code==0)*dirty=tmp[0]!=0;clean_url(url);return 1;}
static int report_update(const char*folder,const char*branch,const char*head,const char*repo,char*result,size_t cap){char dir[512],remote[2048],*argv[10];int code=0;if(join_path(dir,sizeof(dir),plugin_dir(),folder,NULL)!=0)return -1;snprintf(result,cap,"unknown");if(!branch[0]||!head[0]||!repo[0])return 0;argv[0]=(char*)git_path();argv[1]=(char*)"ls-remote";argv[2]=(char*)repo;char ref[256];snprintf(ref,sizeof(ref),"refs/heads/%s",branch);argv[3]=ref;argv[4]=NULL;if(run_cmd(argv,remote,sizeof(remote),10,&code)||code||!remote[0])return 0;char remote_hash[80];if(sscanf(remote,"%79s",remote_hash)!=1)return 0;if(!strcmp(remote_hash,head)){strcpy(result,"ok");return 0;}char*anc[9]={(char*)git_path(),(char*)"-C",dir,(char*)"merge-base",(char*)"--is-ancestor",remote_hash,(char*)"HEAD",NULL};if(run_cmd(anc,remote,sizeof(remote),5,&code)==0&&code==0)strcpy(result,"ahead");else strcpy(result,"update");return 0;}
static int collect_plugins(plugin_entry *cat,char (*names)[96],char **json,size_t *len){size_t cn=0,nn=0;builder b;char *out=malloc(2*1024*1024);if(!out)return -1;b=(builder){out,2*1024*1024,0};out[0]=0;load_catalog(cat,&cn);plugin_names(names,&nn);braw(&b,"{\"success\":true,\"plugins\":[");for(size_t i=0;i<nn;i++){char raw[PLUGIN_TEXT+1]={0},name[160]={0},version[64]={0},id[96]={0},desc[512]={0},link[512]={0};const plugin_entry*e;char path[512];if(i)braw(&b,",");if(join_path(path,sizeof(path),plugin_dir(),names[i],NULL)!=0)continue;if(manifest(names[i],raw,sizeof(raw),name,sizeof(name),version,sizeof(version),id,sizeof(id),desc,sizeof(desc),link,sizeof(link))!=0)raw[0]=0;e=catalog_find(cat,cn,names[i]);if(!name[0])snprintf(name,sizeof(name),"%.159s",e&&e->name[0]?e->name:names[i]);braw(&b,"{\"id\":");bstr(&b,names[i]);braw(&b,",\"name\":");bstr(&b,name);braw(&b,",\"open_link\":");blink(&b,link);braw(&b,",\"description\":");bstr(&b,e?e->description:"");braw(&b,",\"author\":");bstr(&b,e?e->author:"");braw(&b,",\"official\":");braw(&b,e&&e->official?"true":"false");braw(&b,",\"repository\":");bstr(&b,e?e->url:"");braw(&b,",\"note\":");bstr(&b,e?e->note:"");char gitdir[600];if(join_path(gitdir,sizeof(gitdir),path,".git",NULL)!=0)gitdir[0]=0;braw(&b,",\"installed\":true,\"trackable\":");braw(&b,e&&e->url[0]&&access(gitdir,F_OK)==0?"true":"false");braw(&b,",\"update_status\":\"not_checked\"}");}braw(&b,"],\"available\":[");int first=1;for(size_t i=0;i<cn;i++){char path[512];if(!cat[i].url[0]||join_path(path,sizeof(path),plugin_dir(),cat[i].id,NULL)!=0||access(path,F_OK)==0)continue;if(!first)braw(&b,",");first=0;braw(&b,"{\"id\":");bstr(&b,cat[i].id);braw(&b,",\"name\":");bstr(&b,cat[i].name[0]?cat[i].name:cat[i].id);braw(&b,",\"description\":");bstr(&b,cat[i].description);braw(&b,",\"author\":");bstr(&b,cat[i].author);braw(&b,",\"official\":");braw(&b,cat[i].official?"true":"false");braw(&b,",\"repository\":");bstr(&b,cat[i].url);braw(&b,",\"note\":");bstr(&b,cat[i].note);braw(&b,"}");}braw(&b,"]}");*json=out;*len=b.n;return 0;}
typedef struct {int pid,ppid;long rss;char comm[32];char path[512];int match,deny;} proc_ent;
static int proc_lower_in(const char*s,const char*name){return s&&!strncmp(s,name,strlen(name));}
static int proc_scan(proc_ent*p,int max){DIR*d=opendir("/proc");struct dirent*e;int n=0;long page=sysconf(_SC_PAGESIZE)/1024;if(!d)return 0;if(page<1)page=4;while((e=readdir(d))&&n<max){char f[64],buf[1024];FILE*fp;int pid=atoi(e->d_name);ssize_t l;proc_ent*x=&p[n];if(pid<=0)continue;memset(x,0,sizeof(*x));x->pid=pid;snprintf(f,sizeof(f),"/proc/%d/stat",pid);fp=fopen(f,"r");if(!fp)continue;if(fgets(buf,sizeof(buf),fp)){char*a=strchr(buf,'('),*z=strrchr(buf,')');if(a&&z&&z>a){size_t c=(size_t)(z-a-1);if(c>=sizeof(x->comm))c=sizeof(x->comm)-1;memcpy(x->comm,a+1,c);x->comm[c]=0;{char st;if(sscanf(z+2,"%c %d",&st,&x->ppid)!=2)x->ppid=0;}}}fclose(fp);snprintf(f,sizeof(f),"/proc/%d/statm",pid);fp=fopen(f,"r");if(!fp)continue;{long sz=0,rs=0;if(fscanf(fp,"%ld %ld",&sz,&rs)==2)x->rss=rs*page;}fclose(fp);if(x->rss<=0)continue;snprintf(f,sizeof(f),"/proc/%d/exe",pid);l=readlink(f,x->path,sizeof(x->path)-1);if(l>0)x->path[l]=0;else x->path[0]=0;n++;}closedir(d);return n;}
static int proc_under(const char*s,const char*prefix){return s&&*s&&!strncmp(s,prefix,strlen(prefix));}
static int proc_cmd_has(int pid,const char*prefix){char f[64],buf[2048];FILE*fp;size_t n;int hit=0;snprintf(f,sizeof(f),"/proc/%d/cmdline",pid);fp=fopen(f,"r");if(!fp)return 0;n=fread(buf,1,sizeof(buf)-1,fp);fclose(fp);buf[n]=0;for(size_t i=0;i<n&&!hit;){if(proc_under(buf+i,prefix))hit=1;i+=strlen(buf+i)+1;}return hit;}
static int proc_cwd_under(int pid,const char*prefix){char f[64],t[512];ssize_t l;snprintf(f,sizeof(f),"/proc/%d/cwd",pid);l=readlink(f,t,sizeof(t)-1);if(l<=0)return 0;t[l]=0;{size_t pl=strlen(prefix);if(pl&&!strncmp(t,prefix,pl-1)&&(t[pl-1]==0||t[pl-1]=='/'))return 1;}return 0;}
/* own = processes of the plugin itself (shells/sleep and bundled third-party UIs excluded); tree = own + bundled third-party + all descendants. -1 = nothing running */
/* RAM of a process from /proc/PID/status (FlashForge's kernel has no smaps): its own memory
   (RssAnon + RssShmem) and the files it maps (RssFile: executable and libraries). Old kernels
   without those lines: all of statm's RSS counts as its own. */
static void proc_mem(const proc_ent*x,long*mine,long*file){char f[64],line[128];FILE*fp;long a=-1,sh=0,fi=0;snprintf(f,sizeof(f),"/proc/%d/status",x->pid);fp=fopen(f,"r");if(fp){while(fgets(line,sizeof(line),fp)){if(!strncmp(line,"RssAnon:",8))a=atol(line+8);else if(!strncmp(line,"RssShmem:",9))sh=atol(line+9);else if(!strncmp(line,"RssFile:",8))fi=atol(line+8);}fclose(fp);}if(a<0){*mine=x->rss;*file=0;}else{*mine=a+sh;*file=fi;}}
/* Who maps which file (executables and libraries), for all the processes: a file that only one plugin uses is its own. */
typedef struct {unsigned dev;unsigned long ino;int proc;} map_ent;
typedef struct {map_ent *e;size_t n,cap;} map_list;
/* the next file of an open /proc/PID/maps; path may be NULL */
static int map_next(FILE *fp, map_ent *m, char *path, size_t cap) {
    char line[700];
    while (fgets(line, sizeof(line), fp)) {
        unsigned major, minor; unsigned long ino; int at = 0; size_t l = strlen(line);
        int whole = l && line[l-1] == '\n';
        if (whole) line[l-1] = 0;
        else { int c; while ((c = fgetc(fp)) != EOF && c != '\n') {} }
        if (sscanf(line, "%*s %*s %*s %x:%x %lu %n", &major, &minor, &ino, &at) != 3 || !ino || !at || line[at] != '/') continue;
        m->dev = major << 20 | minor; m->ino = ino;
        if (path) snprintf(path, cap, "%s", whole ? line + at : "");
        return 1;
    }
    return 0;
}
static FILE *map_open(int pid) { char f[64]; snprintf(f, sizeof(f), "/proc/%d/maps", pid); return fopen(f, "r"); }
static void map_all(const proc_ent *p, int n, map_list *list) {
    memset(list, 0, sizeof(*list));
    for (int i = 0; i < n; i++) {
        FILE *fp = map_open(p[i].pid); map_ent m, last = {0, 0, 0};
        if (!fp) continue;
        while (map_next(fp, &m, NULL, 0)) {
            if (m.ino == last.ino && m.dev == last.dev) continue;
            last = m; m.proc = i;
            if (list->n == list->cap) {
                size_t cap = list->cap ? list->cap * 2 : 1024; map_ent *e = realloc(list->e, cap * sizeof(*e));
                if (!e) break;
                list->e = e; list->cap = cap;
            }
            list->e[list->n++] = m;
        }
        fclose(fp);
    }
}
/* kB of a file that are in memory now */
static long file_kb(const char *path) {
    struct stat st; long kb = 0, page = sysconf(_SC_PAGESIZE); int fd = open(path, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
    if (fd < 0) return 0;
    if (page > 0 && fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0 && st.st_size < (256L << 20)) {
        size_t pages = ((size_t)st.st_size + (size_t)page - 1) / (size_t)page;
        void *at = mmap(NULL, (size_t)st.st_size, PROT_READ, MAP_SHARED, fd, 0); unsigned char *in = malloc(pages);
        if (at != MAP_FAILED) {
            if (in && mincore(at, (size_t)st.st_size, in) == 0) for (size_t i = 0; i < pages; i++) if (in[i] & 1) kb += page / 1024;
            munmap(at, (size_t)st.st_size);
        }
        free(in);
    }
    close(fd);
    return kb;
}
/* kB of the files that only the processes in "in" use */
static long own_files(const proc_ent *p, int n, const char *in, const map_list *all) {
    map_ent *seen = NULL; size_t sn = 0, cap = 0; long kb = 0;
    for (int i = 0; i < n; i++) {
        FILE *fp; map_ent m; char path[600];
        if (!in[i] || !(fp = map_open(p[i].pid))) continue;
        while (map_next(fp, &m, path, sizeof(path))) {
            size_t k;
            for (k = 0; k < sn && (seen[k].ino != m.ino || seen[k].dev != m.dev); k++) {}
            if (k < sn) continue;
            if (sn == cap) { map_ent *e = realloc(seen, (cap += 64) * sizeof(*e)); if (!e) break; seen = e; }
            seen[sn++] = m;
            for (k = 0; k < all->n && (all->e[k].ino != m.ino || all->e[k].dev != m.dev || in[all->e[k].proc]); k++) {}
            if (k == all->n) kb += file_kb(path);
        }
        fclose(fp);
    }
    free(seen);
    return kb;
}
/* What would be free without the plugin: the memory of its processes and of those they launched, and the files (programs,
   libraries) that nobody else uses. alone: only the memory of the programs of the plugin itself. The screens (HappyScreen...)
   are programs of their own. -1: nothing runs. */
static long proc_ram(const proc_ent *p, int n, const char *dir, const map_list *all, long *alone) {
    char prefix[600], in[4096], not[4096]; int any = 0;
    *alone = -1; long kb = 0, files = 0, own;
    if (n <= 0 || n > 4096 || snprintf(prefix, sizeof(prefix), "%s/", dir) >= (int)sizeof(prefix)) return -1;
    *alone = 0;
    memset(in, 0, sizeof(in)); memset(not, 0, sizeof(not));
    for (int i = 0; i < n; i++) {
        const char *c = p[i].comm;
        if (proc_lower_in(c, "grumpyscreen") || proc_lower_in(c, "happyscreen") || proc_lower_in(c, "helix")) not[i] = 1;
        else if (proc_under(p[i].path, prefix) || proc_cwd_under(p[i].pid, prefix) || proc_cmd_has(p[i].pid, prefix)) {
            in[i] = 1;
            if (strcmp(c, "sh") && strcmp(c, "bash") && strcmp(c, "dash") && strcmp(c, "ash") && strcmp(c, "sleep")) {
                long m = 0, f = 0; proc_mem(&p[i], &m, &f); *alone += m; any = 1;
            }
        }
    }
    if (!any) { *alone = -1; return -1; }
    for (int pass = 0, more = 1; pass < 8 && more; pass++) {
        more = 0;
        for (int i = 0; i < n; i++) if (!in[i] && !not[i])
            for (int j = 0; j < n; j++) if (in[j] && p[i].ppid == p[j].pid) { in[i] = 1; more = 1; break; }
    }
    for (int i = 0; i < n; i++) if (in[i]) { long m = 0, f = 0; proc_mem(&p[i], &m, &f); kb += m; files += f; }
    own = own_files(p, n, in, all);
    return kb + (own < files ? own : files);        /* a file can be in memory without being used */
}

/* startup items of type service, as oc-plugin runs them: pid file in .run, its marker in /proc,
   and the last "===" line of the log (a crashing service keeps being restarted by a live runner) */
static const char *item_log_dir(void){const char*p=getenv("OC_API_PLUGIN_LOGS");return p&&*p?p:"/tmp";}
static const char *item_state(const char*id,const char*name,char*detail,size_t dcap){
    char path[700],buf[4097],marker[300];FILE*f;long pid=-1;size_t n;
    detail[0]=0;
    snprintf(path,sizeof(path),"%s/.run/%s.%s.pid",plugin_dir(),id,name);
    f=fopen(path,"r");if(f){if(fscanf(f,"%ld",&pid)!=1)pid=-1;fclose(f);}
    if(pid<=0)return "stopped";
    snprintf(path,sizeof(path),"/proc/%ld/cmdline",pid);
    f=fopen(path,"rb");if(!f)return "stopped";
    n=fread(buf,1,sizeof(buf)-1,f);fclose(f);
    snprintf(marker,sizeof(marker),"oc-plugin:%s:%s",id,name);
    {int hit=0;size_t ml=strlen(marker);for(size_t i=0;i+ml<=n;i++)if(!memcmp(buf+i,marker,ml)){hit=1;break;}if(!hit)return "stopped";}
    snprintf(path,sizeof(path),"%s/oc-plugin-%s-%s.log",item_log_dir(),id,name);
    f=fopen(path,"rb");if(!f)return "running";
    {long size;fseek(f,0,SEEK_END);size=ftell(f);fseek(f,size>4096?size-4096:0,SEEK_SET);n=fread(buf,1,4096,f);fclose(f);buf[n]=0;}
    {char*last_mark=NULL,*last_text=NULL,*save=NULL;for(char*line=strtok_r(buf,"\n",&save);line;line=strtok_r(NULL,"\n",&save)){if(!strncmp(line,"=== ",4))last_mark=line;else{char*t=line;while(*t&&isspace((unsigned char)*t))t++;if(*t)last_text=line;}}
     if(last_mark&&strstr(last_mark," exited ")){snprintf(detail,dcap,"%.200s",last_text?last_text:last_mark);return "crashing";}}
    return "running";
}
static void services_json(builder*b,const char*id,const char*raw,int disabled){
    const char*p=raw?strstr(raw,"\"startup\""):NULL;int first=1;
    braw(b,",\"services\":[");
    if(p&&(p=strchr(p,'['))!=NULL){
        p++;
        while(*p&&*p!=']'){
            while(*p&&*p!='{'&&*p!=']')p++;
            if(*p!='{')break;
            char*end=obj_end((char*)p);if(!end)break;
            char obj[1024];size_t z=(size_t)(end-p);if(z>=sizeof(obj))z=sizeof(obj)-1;memcpy(obj,p,z);obj[z]=0;
            char name[96]="",type[32]="service",detail[256]="";
            field_string(obj,"name",name,sizeof(name));field_string(obj,"type",type,sizeof(type));
            if(safe_id(name)&&!strcmp(type,"service")){
                const char*st=disabled?"disabled":item_state(id,name,detail,sizeof(detail));
                if(!first){braw(b,",");}first=0;
                braw(b,"{\"name\":");bstr(b,name);braw(b,",\"state\":");bstr(b,st);braw(b,",\"detail\":");bstr(b,detail);braw(b,"}");
            }
            p=end;
        }
    }
    braw(b,"]");
}
static int collect_plugin_report(plugin_entry *cat,char (*names)[96],char (*state_ids)[96],char (*state_values)[96],int check,char **json,size_t *len){size_t cn=0,nn=0,sn=0;int cart=0;builder b;char*out=malloc(2*1024*1024);if(!out)return -1;b=(builder){out,2*1024*1024,0};out[0]=0;cart=load_catalog(cat,&cn)==0;plugin_names(names,&nn);load_states(state_ids,state_values,&sn);proc_ent*procs=calloc(4096,sizeof(proc_ent));int pn=procs?proc_scan(procs,4096):0;map_list maps;map_all(procs,pn,&maps);char oc_mode[16]="soc";{char m[32];if(oc_get_mode(m,sizeof(m))==0&&!strcmp(m,"tunneled"))strcpy(oc_mode,"sbc");}braw(&b,"{\"success\":true,\"pluginMode\":");bstr(&b,oc_mode);braw(&b,",\"checked\":");braw(&b,check?"true":"false");braw(&b,",\"catalogOk\":");braw(&b,cart?"true":"false");braw(&b,",\"plugins\":[");int first=1;for(size_t i=0;i<nn;i++){char raw[PLUGIN_TEXT+1]={0},name[160]={0},version[64]="?",id[96]={0},desc[512]={0},link[512]={0},url[512]={0},commit[128]={0},branch[128]={0},update[32]="unknown";int dirty=0;char dir[512];const plugin_entry*e;if(join_path(dir,sizeof(dir),plugin_dir(),names[i],NULL)!=0)continue;(void)manifest(names[i],raw,sizeof(raw),name,sizeof(name),version,sizeof(version),id,sizeof(id),desc,sizeof(desc),link,sizeof(link));if(!id[0])snprintf(id,sizeof(id),"%.95s",names[i]);e=catalog_find(cat,cn,id);git_info(names[i],url,sizeof(url),commit,sizeof(commit),branch,sizeof(branch),&dirty);if(check&&url[0])report_update(names[i],branch,commit,e&&e->url[0]?e->url:url,update,sizeof(update));if(!first)braw(&b,",");first=0;braw(&b,"{\"id\":");bstr(&b,id);braw(&b,",\"name\":");bstr(&b,name[0]?name:(e&&e->name[0]?e->name:id));braw(&b,",\"version\":");bstr(&b,version);braw(&b,",\"description\":");bstr(&b,desc[0]?desc:(e?e->description:""));braw(&b,",\"open_link\":");blink(&b,link);braw(&b,",\"installed\":true,\"state\":");bstr(&b,state_for(id,state_ids,state_values,sn));braw(&b,",\"catalog\":");braw(&b,e?"true":"false");braw(&b,",\"source\":");braw(&b,source_of(e));braw(&b,",\"url\":");bstr(&b,url);braw(&b,",\"commit\":");{char short_commit[8];snprintf(short_commit,sizeof(short_commit),"%.7s",commit);bstr(&b,short_commit);}braw(&b,",\"update\":");if(check)bstr(&b,update);else braw(&b,"null");braw(&b,",\"otherOrigin\":");{char catalog_norm[512];snprintf(catalog_norm,sizeof(catalog_norm),"%s",e?e->url:"");clean_url(catalog_norm);braw(&b,e&&catalog_norm[0]&&url[0]&&strcmp(catalog_norm,url)?"true":"false");}braw(&b,",\"dirty\":");braw(&b,dirty?"true":"false");services_json(&b,id,raw,!strcmp(state_for(id,state_ids,state_values,sn),"disabled"));{long ro,rt;char num[32];rt=proc_ram(procs,pn,dir,&maps,&ro);braw(&b,",\"ramKb\":");if(ro<0)braw(&b,"null");else{snprintf(num,sizeof(num),"%ld",ro);braw(&b,num);}braw(&b,",\"ramTreeKb\":");if(rt<0)braw(&b,"null");else{snprintf(num,sizeof(num),"%ld",rt);braw(&b,num);}}braw(&b,"}");}
    for(size_t i=0;i<cn;i++){char path[512];if(!cat[i].url[0]||join_path(path,sizeof(path),plugin_dir(),cat[i].id,NULL)!=0||access(path,F_OK)==0)continue;if(!first)braw(&b,",");first=0;braw(&b,"{\"id\":");bstr(&b,cat[i].id);braw(&b,",\"name\":");bstr(&b,cat[i].name[0]?cat[i].name:cat[i].id);braw(&b,",\"description\":");bstr(&b,cat[i].description);braw(&b,cat[i].own?",\"installed\":false,\"catalog\":true,\"own\":true,\"url\":":",\"installed\":false,\"catalog\":true,\"own\":false,\"url\":");bstr(&b,cat[i].url);braw(&b,",\"author\":");bstr(&b,cat[i].author);braw(&b,",\"note\":");bstr(&b,cat[i].note);braw(&b,",\"source\":");braw(&b,source_of(&cat[i]));braw(&b,",\"official\":");braw(&b,cat[i].official?"true":"false");{char want[24];snprintf(want,sizeof(want),"\"%s\"",oc_mode);braw(&b,",\"compatible\":");braw(&b,!cat[i].modes[0]||strstr(cat[i].modes,want)?"true":"false");braw(&b,",\"modes\":");bstr(&b,cat[i].modes);}braw(&b,"}");}free(procs);free(maps.e);braw(&b,"]}");*json=out;*len=b.n;return 0;}
static int check_plugin_update(plugin_entry *cat,const char*id,char**json,size_t*len,int*status){size_t cn=0;const plugin_entry*e;char dir[512],url[512]={0},commit[128]={0},branch[128]={0},tmp[4096],normalized[512],catalog_url[512];int dirty=0,code=0;char*out=malloc(4096);if(!out)return -1;if(!safe_id(id)){*status=400;snprintf(out,4096,"{\"success\":false,\"status\":\"not_trackable\",\"error\":\"Invalid plugin ID\"}");goto done;}load_catalog(cat,&cn);e=catalog_find(cat,cn,id);if(join_path(dir,sizeof(dir),plugin_dir(),id,NULL)!=0){*status=400;snprintf(out,4096,"{\"success\":false,\"status\":\"not_trackable\",\"error\":\"Invalid plugin path\"}");goto done;}struct stat st;if(!e||stat(dir,&st)||!S_ISDIR(st.st_mode)){*status=404;snprintf(out,4096,"{\"success\":false,\"status\":\"not_trackable\",\"error\":\"Plugin is not catalogued or installed\"}");goto done;}if(git_info(id,url,sizeof(url),commit,sizeof(commit),branch,sizeof(branch),&dirty)==0||!url[0]){*status=200;snprintf(out,4096,"{\"success\":true,\"status\":\"not_trackable\",\"error\":\"No Git repository\"}");goto done;}snprintf(catalog_url,sizeof(catalog_url),"%s",e->url);clean_url(catalog_url);snprintf(normalized,sizeof(normalized),"%s",url);clean_url(normalized);if(strcmp(catalog_url,normalized)||!branch[0]){*status=200;snprintf(out,4096,"{\"success\":true,\"status\":\"not_trackable\",\"error\":\"Git origin does not match the plugin catalog or detached HEAD\"}");goto done;}
    char remote[2048],ref[256];snprintf(ref,sizeof(ref),"refs/heads/%s",branch);char*argv[]={(char*)git_path(),(char*)"ls-remote",(char*)e->url,ref,NULL};if(run_cmd(argv,remote,sizeof(remote),10,&code)||code||!remote[0]){*status=200;snprintf(out,4096,"{\"success\":false,\"status\":\"unable_to_check\",\"error\":\"Remote branch not found\"}");goto done;}char remote_hash[128];if(sscanf(remote,"%127s",remote_hash)!=1){*status=200;snprintf(out,4096,"{\"success\":false,\"status\":\"unable_to_check\",\"error\":\"Invalid remote response\"}");goto done;}snprintf(tmp,sizeof(tmp),"%s",remote_hash);*status=200;snprintf(out,4096,"{\"success\":true,\"status\":\"%s\",\"local_commit\":\"%s\",\"remote_commit\":\"%s\",\"branch\":\"%s\",\"dirty\":%s}",strcmp(remote_hash,commit)?"update_available":"up_to_date",commit,remote_hash,branch,dirty?"true":"false");
done:*json=out;*len=strlen(out);return 0;}

/* The catalog and name tables (about 1.4 MB) live on the heap, not on the stack of the
   request thread: glibc keeps the stacks of finished threads, so touched stack stays in RAM. */
int oc_collect_plugins(char **json,size_t *len){
    plugin_entry *cat=calloc(PLUGIN_MAX,sizeof(*cat)); char (*names)[96]=calloc(PLUGIN_MAX,96); int r=-1;
    if(cat&&names) r=collect_plugins(cat,names,json,len);
    free(cat); free(names); return r;
}
int oc_collect_plugin_report(int check,char **json,size_t *len){
    plugin_entry *cat=calloc(PLUGIN_MAX,sizeof(*cat)); char (*n)[96]=calloc(PLUGIN_MAX,96),(*si)[96]=calloc(PLUGIN_MAX,96),(*sv)[96]=calloc(PLUGIN_MAX,96); int r=-1;
    if(cat&&n&&si&&sv) r=collect_plugin_report(cat,n,si,sv,check,json,len);
    free(cat); free(n); free(si); free(sv); return r;
}
int oc_check_plugin_update(const char*id,char**json,size_t*len,int*status){
    plugin_entry *cat=calloc(PLUGIN_MAX,sizeof(*cat)); int r=-1;
    if(cat) r=check_plugin_update(cat,id,json,len,status);
    free(cat); return r;
}
