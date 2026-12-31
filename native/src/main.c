#define _POSIX_C_SOURCE 200809L
#include "api.h"
#include <arpa/inet.h>
#include <errno.h>
#include <malloc.h>
#ifndef __GLIBC__ /* musl gives the memory back by itself and has none of these */
#define malloc_trim(n) ((void)0)
#define M_ARENA_MAX 0
#define M_TRIM_THRESHOLD 0
#define mallopt(a, b) ((void)0)
#endif
#include <netinet/in.h>
#include <pthread.h>
#include <stdlib.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#define LISTEN_PORT 8765
#define REQUEST_MAX 16384
static volatile sig_atomic_t running = 1;
static int server_fd = -1;
typedef struct { int fd; char peer[INET_ADDRSTRLEN]; } client_ctx;
static void stop_server(int sig) { (void)sig; running = 0; if (server_fd >= 0) close(server_fd); }
static size_t request_body_length(const char *request){const char *p=strstr(request,"\r\n");if(!p)return 0;while(p&&*p){p=strstr(p,"\r\n");if(!p)break;p+=2;if(!strncmp(p,"\r\n",2))break;if(!strncasecmp(p,"Content-Length:",15)){unsigned long n=strtoul(p+15,NULL,10);return n>REQUEST_MAX?REQUEST_MAX+1:(size_t)n;}}return 0;}
static void *serve_client(void *arg) {
    client_ctx *ctx = (client_ctx *)arg;
    char req[REQUEST_MAX+1]; size_t used=0,header_len=0,body_len=0,target_len=0; ssize_t n;
    int fd=ctx->fd; char peer[INET_ADDRSTRLEN];
    struct timeval timeout = {5, 0};
    memcpy(peer,ctx->peer,sizeof(peer)); free(ctx);
    (void)setsockopt(fd,SOL_SOCKET,SO_RCVTIMEO,&timeout,sizeof(timeout));
    (void)setsockopt(fd,SOL_SOCKET,SO_SNDTIMEO,&timeout,sizeof(timeout));
    while(used<REQUEST_MAX){n=read(fd,req+used,REQUEST_MAX-used);if(n<=0)break;used+=(size_t)n;req[used]='\0';char *sep=strstr(req,"\r\n\r\n");if(sep){header_len=(size_t)(sep-req)+4;body_len=request_body_length(req);if(body_len>REQUEST_MAX-header_len)break;target_len=header_len+body_len;if(used>=target_len)break;}}
    if(used){req[used]='\0';oc_handle_request(fd,peer,req);}
    close(fd);
    malloc_trim(0); /* give the request/response buffers back to the system */
    return NULL;
}
int main(void) {
    int one=1; struct sockaddr_in addr;
    signal(SIGINT,stop_server); signal(SIGTERM,stop_server);
    signal(SIGPIPE,SIG_IGN); /* a browser that leaves halfway through an answer must not stop the server */
    /* one heap for all threads: each client thread would otherwise keep its own arena */
    mallopt(M_ARENA_MAX,1); mallopt(M_TRIM_THRESHOLD,64*1024);
    server_fd=socket(AF_INET,SOCK_STREAM,0); if(server_fd<0){perror("socket");return 1;}
    setsockopt(server_fd,SOL_SOCKET,SO_REUSEADDR,&one,sizeof(one)); memset(&addr,0,sizeof(addr));
    addr.sin_family=AF_INET; addr.sin_addr.s_addr=htonl(INADDR_ANY); addr.sin_port=htons(LISTEN_PORT);
    if(bind(server_fd,(struct sockaddr*)&addr,sizeof(addr))<0){perror("bind");close(server_fd);return 1;}
    if(listen(server_fd,16)<0){perror("listen");close(server_fd);return 1;}
    puts("[API Server] Native C backend listening on TCP 8765.");
    oc_inject_start();
    oc_machine_start();
    oc_names_start();
    while(running){
        struct sockaddr_in client; socklen_t len=sizeof(client); int fd=accept(server_fd,(struct sockaddr*)&client,&len);
        if(fd<0){if(errno==EINTR||errno==ECONNABORTED)continue;if(!running)break;perror("accept");break;}
        client_ctx *ctx = calloc(1, sizeof(*ctx)); pthread_t thread;
        if (!ctx) { close(fd); continue; }
        ctx->fd=fd; inet_ntop(AF_INET,&client.sin_addr,ctx->peer,sizeof(ctx->peer));
        /* default 8 MB stack: /api/plugins keeps about 1.4 MB of arrays on the stack */
        if (pthread_create(&thread,NULL,serve_client,ctx) != 0) { free(ctx); close(fd); continue; }
        pthread_detach(thread);
    }
    if (server_fd >= 0) close(server_fd);
    return 0;
}
