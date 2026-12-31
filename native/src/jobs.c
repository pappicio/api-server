/* Plugin jobs: oc-plugin install / update run inside a pseudo terminal, so a plugin's
   install.sh can ask questions (SSH host, user, password...) and the dashboard answers them.
   One job at a time. The runner leaves the api-server's session, so it survives
   `oc-plugin update api-server` restarting this very server.
   Files in the job dir (tmpfs): log, exit, child (pid of the shell), input (FIFO), meta. */
#define _DEFAULT_SOURCE
#define _XOPEN_SOURCE 600
#include "api.h"
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>

#define JOB_LOG_MAX (256 * 1024)
#define JOB_TAIL (64 * 1024)

static const char *job_dir(void){const char*p=getenv("OC_API_JOB_DIR");return p&&*p?p:"/tmp/oc-api-plugin-job";}
static const char *plugin_dir(void){const char*p=getenv("OC_API_PLUGIN_DIR");return p&&*p?p:"/usr/data/opencreator/plugins";}
static const char *manager_path(void){const char*p=getenv("OC_API_PLUGIN_MANAGER");return p&&*p?p:"/usr/data/opencreator/plugin-manager/oc-plugin";}
static const char *git_path(void){const char*p=getenv("OC_API_GIT");return p&&*p?p:"/opt/bin/git";}
static void jpath(char*out,size_t cap,const char*name){snprintf(out,cap,"%s/%s",job_dir(),name);}
static int safe_id(const char*s){if(!s||!*s||strlen(s)>80)return 0;for(;*s;s++)if(!isalnum((unsigned char)*s)&&*s!='_'&&*s!='-'&&*s!='.')return 0;return 1;}
/* https://host/path only: no quotes, spaces or shell characters, so it can sit in '...' */
static int safe_url(const char*s){size_t n=s?strlen(s):0;if(n<12||n>300||strncmp(s,"https://",8))return 0;for(size_t i=8;i<n;i++){unsigned char c=(unsigned char)s[i];if(!isalnum(c)&&!strchr(".-_~/:@+%",c))return 0;}return strchr(s+8,'/')!=NULL;}
static long read_long(const char*name){char p[512],b[32];FILE*f;long v;jpath(p,sizeof(p),name);f=fopen(p,"r");if(!f)return -1;v=fgets(b,sizeof(b),f)?strtol(b,NULL,10):-1;fclose(f);return v;}
static void write_text(const char*name,const char*text){char p[512],t[540];jpath(p,sizeof(p),name);snprintf(t,sizeof(t),"%s.tmp",p);FILE*f=fopen(t,"w");if(!f)return;fputs(text,f);fclose(f);rename(t,p);}
static int job_running(void){long pid=read_long("runner");if(pid<=0)return 0;if(kill((pid_t)pid,0)!=0&&errno==ESRCH)return 0;return read_long("exit")<0;}
static void bput(char*b,size_t cap,size_t*n,const char*s){size_t z=strlen(s);if(*n+z>=cap)return;memcpy(b+*n,s,z);*n+=z;b[*n]=0;}
static void bjson(char*b,size_t cap,size_t*n,const char*s,size_t len){bput(b,cap,n,"\"");for(size_t i=0;i<len;i++){unsigned char c=(unsigned char)s[i];char t[8];if(c=='"'||c=='\\'){t[0]='\\';t[1]=(char)c;t[2]=0;}else if(c=='\n')strcpy(t,"\\n");else if(c=='\r')strcpy(t,"\\r");else if(c=='\t')strcpy(t,"\\t");else if(c<32||c==127)snprintf(t,sizeof(t),"\\u%04x",c);else{t[0]=(char)c;t[1]=0;}bput(b,cap,n,t);}bput(b,cap,n,"\"");}
static void reply(char**json,size_t*len,int*status,int code,const char*text){*status=code;*json=strdup(text);*len=*json?strlen(*json):0;}

/* the relay between the terminal and the files; never returns */
static void runner(const char*cmd){
    char p[512];int master,in,logfd;pid_t child;
    /* drop the server's sockets: a restarted api-server must be able to bind port 8765 again */
    for(int fd=3;fd<1024;fd++)close(fd);
    {int nul=open("/dev/null",O_RDWR);if(nul>=0){dup2(nul,0);dup2(nul,1);dup2(nul,2);if(nul>2)close(nul);}}
    setsid();signal(SIGHUP,SIG_IGN);signal(SIGPIPE,SIG_IGN);signal(SIGCHLD,SIG_DFL);
    /* not from the plugin folder: the dashboard counts what runs there as the API Server's RAM */
    if(chdir("/")!=0){}
    jpath(p,sizeof(p),"log");logfd=open(p,O_WRONLY|O_CREAT|O_TRUNC|O_APPEND,0600);
    jpath(p,sizeof(p),"input");unlink(p);mkfifo(p,0600);in=open(p,O_RDWR|O_NONBLOCK);
    master=posix_openpt(O_RDWR|O_NOCTTY);
    if(logfd<0||in<0||master<0||grantpt(master)||unlockpt(master)){write_text("exit","126\n");_exit(1);}
    child=fork();
    if(child==0){
        const char*slave=ptsname(master);int s;
        setsid();
        s=open(slave,O_RDWR);if(s<0)_exit(126);
        ioctl(s,TIOCSCTTY,0);
        {struct winsize ws={40,120,0,0};ioctl(s,TIOCSWINSZ,&ws);}
        dup2(s,0);dup2(s,1);dup2(s,2);if(s>2)close(s);close(master);close(in);close(logfd);
        setenv("TERM","dumb",1);
        setenv("PATH","/opt/bin:/opt/sbin:/usr/local/bin:/usr/bin:/bin:/usr/sbin:/sbin",1);
        execl("/bin/sh","sh","-c",cmd,(char*)NULL);_exit(127);
    }
    if(child<0){write_text("exit","126\n");_exit(1);}
    {char t[32];snprintf(t,sizeof(t),"%d\n",(int)child);write_text("child",t);}
    char buf[4096];size_t written=0;int status=0;
    /* The job ends when the shell exits. Do not wait for the terminal to close: a service that
       oc-plugin (re)starts can inherit it and keep it open for ever. After the exit, the output
       still queued is read until the terminal stays quiet for a moment. */
    int done=0,quiet=0;
    for(;;){
        struct pollfd f[2]={{master,POLLIN,0},{in,POLLIN,0}};
        int r=poll(f,2,done?200:1000);
        if(r<0){if(errno==EINTR)continue;break;}
        if(!done&&waitpid(child,&status,WNOHANG)==child)done=1;
        if(f[1].revents&POLLIN){ssize_t n=read(in,buf,sizeof(buf));if(n>0&&!done)(void)!write(master,buf,(size_t)n);}
        if(f[0].revents&(POLLIN|POLLHUP|POLLERR)){
            ssize_t n=read(master,buf,sizeof(buf));
            if(n<=0){if(n<0&&errno==EINTR)continue;break;}   /* EIO: nobody has the terminal open any more */
            if(written<JOB_LOG_MAX){size_t k=(size_t)n;if(written+k>JOB_LOG_MAX)k=JOB_LOG_MAX-written;(void)!write(logfd,buf,k);written+=k;}
            quiet=0;
        }else if(done&&++quiet>=5)break;
    }
    if(!done)while(waitpid(child,&status,0)<0&&errno==EINTR){}
    {char t[32];snprintf(t,sizeof(t),"%d\n",WIFEXITED(status)?WEXITSTATUS(status):128+(WIFSIGNALED(status)?WTERMSIG(status):0));write_text("exit",t);}
    jpath(p,sizeof(p),"input");unlink(p);
    _exit(0);
}

static int start(const char*cmd,const char*meta){
    char p[512];pid_t a;int st=0;
    mkdir(job_dir(),0700);
    jpath(p,sizeof(p),"exit");unlink(p);
    jpath(p,sizeof(p),"child");unlink(p);
    jpath(p,sizeof(p),"log");{int f=open(p,O_WRONLY|O_CREAT|O_TRUNC,0600);if(f>=0)close(f);}
    write_text("meta",meta);
    a=fork();
    if(a<0)return -1;
    if(a==0){pid_t r=fork();if(r<0)_exit(1);if(r==0)runner(cmd);{char t[32];snprintf(t,sizeof(t),"%d\n",(int)r);write_text("runner",t);}_exit(0);}
    while(waitpid(a,&st,0)<0&&errno==EINTR){}
    return WIFEXITED(st)&&WEXITSTATUS(st)==0?0:-1;
}

int oc_job_field(const char*body,const char*key,char*out,size_t cap){char needle[64];snprintf(needle,sizeof(needle),"\"%s\"",key);const char*p=strstr(body?body:"",needle);size_t n=0;if(!p||!(p=strchr(p+strlen(needle),':')))return -1;while(*++p==' '){}if(*p!='"')return -1;p++;while(*p&&*p!='"'){char c=*p++;if(c=='\\'&&*p){char x=*p++;c=x=='n'?'\n':x=='r'?'\r':x=='t'?'\t':x;if(x=='u'&&isxdigit((unsigned char)p[0])&&isxdigit((unsigned char)p[1])&&isxdigit((unsigned char)p[2])&&isxdigit((unsigned char)p[3])){char h[5]={p[0],p[1],p[2],p[3],0};c=(char)strtol(h,NULL,16);p+=4;}}if(n+1>=cap)return -1;out[n++]=c;}out[n]=0;return 0;}

/* for commands.c: the same terminal, one job at a time */
int oc_job_running(void){return job_running();}
int oc_job_run(const char*cmd,const char*meta){return start(cmd,meta);}

int oc_plugin_job_start(const char*body,char**json,size_t*len,int*status){
    char action[32]="",id[96]="",url[320]="",force[8]="",cmd[1400],meta[512],dir[600],mode[32];int busy;struct stat st;
    oc_job_field(body,"action",action,sizeof(action));oc_job_field(body,"id",id,sizeof(id));oc_job_field(body,"url",url,sizeof(url));oc_job_field(body,"force",force,sizeof(force));
    if(job_running()){reply(json,len,status,409,"{\"success\":false,\"error\":\"Another plugin job is still running\"}");return 0;}
    if(strcmp(action,"install-url")&&strcmp(action,"add-sbc")&&!safe_id(id)){reply(json,len,status,400,"{\"success\":false,\"error\":\"Invalid plugin ID\"}");return 0;}
    snprintf(dir,sizeof(dir),"%s/%s",plugin_dir(),id);
    if(!strcmp(action,"update")||!strcmp(action,"force-update")){
        if(stat(dir,&st)||!S_ISDIR(st.st_mode)){reply(json,len,status,404,"{\"success\":false,\"error\":\"Plugin not installed\"}");return 0;}
        if(!strcmp(action,"update"))snprintf(cmd,sizeof(cmd),"'%s' update '%s'",manager_path(),id);
        else snprintf(cmd,sizeof(cmd),
            /* drop changes to tracked files, and delete the untracked ones that the update would bring
               (git pull refuses to overwrite them); other untracked files (settings, data) stay */
            "cd '%s' && G='%s' && $G fetch -q origin && B=$($G rev-parse --abbrev-ref HEAD) && $G checkout -- . && "
            "$G ls-files --others --exclude-standard | while IFS= read -r f; do "
            "$G cat-file -e \"origin/$B:$f\" 2>/dev/null && rm -f \"$f\" && echo \"removed $f (the update brings it)\"; done; "
            "'%s' update '%s'",dir,git_path(),manager_path(),id);
    }else if(!strcmp(action,"remove")||!strcmp(action,"remove-all")){
        if(stat(dir,&st)||!S_ISDIR(st.st_mode)){reply(json,len,status,404,"{\"success\":false,\"error\":\"Plugin not installed\"}");return 0;}
        snprintf(cmd,sizeof(cmd),"'%s' remove '%s'%s",manager_path(),id,!strcmp(action,"remove")?" --keep-data":"");
    }else if(!strcmp(action,"install")){
        /* a plugin of our own list that the catalog does not have: by its repository */
        if(oc_own_plugin_url(id,url,sizeof(url))==0&&safe_url(url))snprintf(cmd,sizeof(cmd),"'%s' install '%s'",manager_path(),url);
        else snprintf(cmd,sizeof(cmd),"'%s' install '%s'",manager_path(),id);
    }else if(!strcmp(action,"install-url")){
        if(!safe_url(url)){reply(json,len,status,400,"{\"success\":false,\"error\":\"Use a git URL like https://github.com/user/plugin\"}");return 0;}
        snprintf(cmd,sizeof(cmd),"'%s' install '%s'",manager_path(),url);
    }else if(!strcmp(action,"add-sbc")){
        /* the setup of an SBC over SSH: it asks its address and login in this terminal */
        snprintf(id,sizeof(id),"SBC");
        snprintf(cmd,sizeof(cmd),"sh '%s/api-server/scripts/add-sbc.sh'",plugin_dir());
    }else{reply(json,len,status,400,"{\"success\":false,\"error\":\"Unknown action\"}");return 0;}
    /* never while printing or calibrating: any of these can restart Klipper or Moonraker */
    if(strcmp(force,"1")){
        if(oc_get_mode(mode,sizeof(mode))!=0||(busy=oc_moonraker_busy_for_mode(mode))<0){reply(json,len,status,200,"{\"success\":false,\"need_force\":true,\"error\":\"The print state cannot be read\"}");return 0;}
        if(busy==1){reply(json,len,status,409,"{\"success\":false,\"error\":\"The printer is printing: try again when it is idle\"}");return 0;}
        if(busy){reply(json,len,status,409,"{\"success\":false,\"error\":\"Klipper is busy (calibration, homing or a macro): try again when it is idle\"}");return 0;}
    }
    /* installing and removing ask the login; an update only follows a plugin that is already there */
    if(strcmp(action,"update")&&strcmp(action,"force-update")){
        char user[80]="",password[512]="",msg[160];const char*error;
        oc_job_field(body,"user",user,sizeof(user));oc_job_field(body,"password",password,sizeof(password));
        error=!*password?"Password required":oc_check_login(user,password);
        memset(password,0,sizeof(password));
        if(error){snprintf(msg,sizeof(msg),"{\"success\":false,\"need_login\":true,\"error\":\"%s\"}",error);reply(json,len,status,403,msg);return 0;}
    }
    /* the first line of the terminal: what runs, in words (the command itself has quotes and $) */
    {char full[3000];if(!strcmp(action,"add-sbc"))snprintf(full,sizeof(full),"echo '$ add-sbc.sh'; %s",cmd);
     else snprintf(full,sizeof(full),"echo '$ oc-plugin %s %s'; %s",
        !strcmp(action,"force-update")?"update (forced: local changes discarded)":!strcmp(action,"update")?"update":!strcmp(action,"remove-all")?"remove (its data too)":!strcmp(action,"remove")?"remove":"install",
        !strcmp(action,"install-url")?url:id,cmd);
     snprintf(meta,sizeof(meta),"%s %s\n",action,!strcmp(action,"install-url")?url:id);
     if(start(full,meta)!=0){reply(json,len,status,500,"{\"success\":false,\"error\":\"Cannot start the job\"}");return 0;}}
    reply(json,len,status,200,"{\"success\":true}");return 0;
}

int oc_plugin_job_status(char**json,size_t*len){
    char p[512];size_t n=0,cap=JOB_TAIL*6+512;char*out=malloc(cap),*raw=malloc(JOB_TAIL+1);size_t got=0;long code;
    if(!out||!raw){free(out);free(raw);return -1;}
    out[0]=0;jpath(p,sizeof(p),"log");
    FILE*f=fopen(p,"rb");
    if(f){long size;fseek(f,0,SEEK_END);size=ftell(f);if(size>JOB_TAIL)fseek(f,size-JOB_TAIL,SEEK_SET);else fseek(f,0,SEEK_SET);got=fread(raw,1,JOB_TAIL,f);fclose(f);}
    code=read_long("exit");
    int running=job_running();
    char meta[256]="";jpath(p,sizeof(p),"meta");f=fopen(p,"r");if(f){if(!fgets(meta,sizeof(meta),f))meta[0]=0;fclose(f);}{size_t z=strlen(meta);while(z&&(meta[z-1]=='\n'||meta[z-1]=='\r'))meta[--z]=0;}
    bput(out,cap,&n,"{\"success\":true,\"exists\":");bput(out,cap,&n,read_long("runner")>0?"true":"false");
    bput(out,cap,&n,",\"running\":");bput(out,cap,&n,running?"true":"false");
    bput(out,cap,&n,",\"exit_code\":");if(running||code<0)bput(out,cap,&n,"null");else{char t[24];snprintf(t,sizeof(t),"%ld",code);bput(out,cap,&n,t);}
    bput(out,cap,&n,",\"job\":");bjson(out,cap,&n,meta,strlen(meta));
    bput(out,cap,&n,",\"log\":");bjson(out,cap,&n,raw,got);bput(out,cap,&n,"}");
    free(raw);*json=out;*len=n;return 0;
}

/* body: {"text":"..."}; a line is sent with its Enter; "\u0003" alone is Ctrl+C */
int oc_plugin_job_input(const char*body,char**json,size_t*len,int*status){
    char text[1024],p[512];
    if(!job_running()){reply(json,len,status,409,"{\"success\":false,\"error\":\"No job is running\"}");return 0;}
    if(oc_job_field(body,"text",text,sizeof(text))!=0){reply(json,len,status,400,"{\"success\":false,\"error\":\"Missing text\"}");return 0;}
    jpath(p,sizeof(p),"input");
    int fd=open(p,O_WRONLY|O_NONBLOCK);
    if(fd<0){reply(json,len,status,409,"{\"success\":false,\"error\":\"The job does not take input\"}");return 0;}
    size_t z=strlen(text);
    if(!(z==1&&text[0]==3))text[z++]='\n';
    int ok=write(fd,text,z)==(ssize_t)z;close(fd);
    reply(json,len,status,ok?200:500,ok?"{\"success\":true}":"{\"success\":false,\"error\":\"Cannot send\"}");return 0;
}
