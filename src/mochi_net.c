#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif
#include "mochi_net.h"
#include "mbplat.h"
#include <string.h>
#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <mstcpip.h>
typedef SOCKET sock_t; typedef int slen_t;
#define BAD INVALID_SOCKET
static int raw_err(void){return WSAGetLastError();}
#else
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <poll.h>
#include <netdb.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <unistd.h>
typedef int sock_t; typedef socklen_t slen_t;
#define BAD (-1)
static int raw_err(void){return errno;}
#endif
#if defined(_MSC_VER)
# define MN_TLS __declspec(thread)
#elif defined(__GNUC__)||defined(__clang__)
# define MN_TLS __thread
#else
# define MN_TLS
#endif
static MN_TLS int g_err=MN_OK; /* per-thread, review SubQ */
static int map_err(int e){
#if defined(_WIN32)
 if(e==WSAEWOULDBLOCK)return MN_EAGAIN;
 if(e==WSAEINPROGRESS||e==WSAEALREADY)return MN_EINPROGRESS;
 if(e==WSAECONNREFUSED)return MN_ECONNREFUSED;
 if(e==WSAECONNRESET)return MN_ECONNRESET;
 if(e==WSAETIMEDOUT)return MN_ETIMEDOUT;
 if(e==WSAEADDRINUSE)return MN_EADDRINUSE;
 if(e==WSAEINVAL)return MN_EINVAL;
 if(e==WSAENOTCONN)return MN_ENOTCONN;
#else
 if(e==EAGAIN||e==EWOULDBLOCK)return MN_EAGAIN;
 if(e==EINPROGRESS||e==EALREADY)return MN_EINPROGRESS;
 if(e==ECONNREFUSED)return MN_ECONNREFUSED;
 if(e==ECONNRESET)return MN_ECONNRESET;
 if(e==ETIMEDOUT)return MN_ETIMEDOUT;
 if(e==EADDRINUSE)return MN_EADDRINUSE;
 if(e==EINVAL)return MN_EINVAL;
 if(e==ENOTCONN)return MN_ENOTCONN;
#endif
 return MN_EIO;
}
int mochi_net_errno(void){return g_err;}
int mochi_net_init(void){
#if defined(_WIN32)
 static int done=0; WSADATA w;
 if(done)return 0;
 if(WSAStartup(MAKEWORD(2,2),&w)!=0){g_err=MN_EIO;return -1;} done=1;
#endif
 g_err=MN_OK;
 return 0;
}
static int set_nb(sock_t s){
#if defined(_WIN32)
 u_long m=1;
 return ioctlsocket(s,FIONBIO,&m);
#else
 int f=fcntl(s,F_GETFL,0);
 if(f<0)return -1;
 return fcntl(s,F_SETFL,f|O_NONBLOCK);
#endif
}
mochi_net_handle_t mochi_net_socket(int fam,int type,int proto){
 int af=(fam==4)?AF_INET:(fam==6)?AF_INET6:fam;
 sock_t s=socket(af,type,proto);
 if(s==BAD){g_err=map_err(raw_err());return -1;}
#if defined(__APPLE__)
 {int on=1;setsockopt(s,SOL_SOCKET,SO_NOSIGPIPE,&on,sizeof(on));}
#endif
 set_nb(s); g_err=MN_OK;
 return (mochi_net_handle_t)s;
}
static int fill_addr(const struct mochi_net_addr*a,struct sockaddr_storage*ss,slen_t*len){
 memset(ss,0,sizeof(*ss));
 if(a->family==4){struct sockaddr_in*in=(void*)ss;in->sin_family=AF_INET;
  memcpy(&in->sin_addr,a->ip,4);in->sin_port=htons(a->port);*len=sizeof(*in);return 0;}
 if(a->family==6){struct sockaddr_in6*in=(void*)ss;in->sin6_family=AF_INET6;
  memcpy(&in->sin6_addr,a->ip,16);in->sin6_port=htons(a->port);*len=sizeof(*in);return 0;}
 g_err=MN_EINVAL;return -1;
}
int mochi_net_bind(mochi_net_handle_t h,const struct mochi_net_addr*a){
 struct sockaddr_storage ss;slen_t len;int on=1;
 setsockopt((sock_t)h,SOL_SOCKET,SO_REUSEADDR,(const char*)&on,sizeof(on));
 if(fill_addr(a,&ss,&len)!=0)return -1;
 if(bind((sock_t)h,(struct sockaddr*)&ss,len)!=0){g_err=map_err(raw_err());return -1;}
 g_err=MN_OK;return 0;
}
int mochi_net_listen(mochi_net_handle_t h,int b){
 if(listen((sock_t)h,b)!=0){g_err=map_err(raw_err());return -1;} g_err=MN_OK;return 0;
}
mochi_net_handle_t mochi_net_accept(mochi_net_handle_t h){
 sock_t c;
#if defined(_WIN32)
 c=accept((sock_t)h,NULL,NULL);
#else
 do{c=accept((sock_t)h,NULL,NULL);}while(c<0&&errno==EINTR);
#endif
 if(c==BAD){g_err=map_err(raw_err());return -1;}
#if defined(__APPLE__)
 {int on=1;setsockopt(c,SOL_SOCKET,SO_NOSIGPIPE,&on,sizeof(on));}
#endif
 set_nb(c);g_err=MN_OK;return (mochi_net_handle_t)c;
}
int mochi_net_connect(mochi_net_handle_t h,const struct mochi_net_addr*a){
 struct sockaddr_storage ss;slen_t len;
 if(fill_addr(a,&ss,&len)!=0)return -1;
 if(connect((sock_t)h,(struct sockaddr*)&ss,len)==0){g_err=MN_OK;return 0;}
 g_err=map_err(raw_err());
 return -1;
}
long mochi_net_read(mochi_net_handle_t h,void*buf,unsigned long len){
 long n;
#if defined(_WIN32)
 n=recv((sock_t)h,(char*)buf,(int)len,0);
#else
 do{n=recv((sock_t)h,buf,len,0);}while(n<0&&errno==EINTR);
#endif
 if(n<0)g_err=map_err(raw_err()); else g_err=MN_OK;
 return n;
}
long mochi_net_write(mochi_net_handle_t h,const void*buf,unsigned long len){
 int flags=0; long n;
#if defined(__linux__)&&defined(MSG_NOSIGNAL)
 flags=MSG_NOSIGNAL;
#endif
#if defined(_WIN32)
 n=send((sock_t)h,(const char*)buf,(int)len,flags);
#else
 do{n=send((sock_t)h,buf,len,flags);}while(n<0&&errno==EINTR);
#endif
 if(n<0)g_err=map_err(raw_err()); else g_err=MN_OK;
 return n;
}
int mochi_net_poll(mochi_net_handle_t h,int events,int timeout_ms){
#if defined(_WIN32)
 fd_set r,w; struct timeval tv; int rc;
 FD_ZERO(&r);FD_ZERO(&w);
 if(events&1)FD_SET((sock_t)h,&r);
 if(events&2)FD_SET((sock_t)h,&w);
 tv.tv_sec=timeout_ms/1000;tv.tv_usec=(timeout_ms%1000)*1000;
 rc=select(0,(events&1)?&r:NULL,(events&2)?&w:NULL,NULL,&tv);
 if(rc<0){g_err=map_err(raw_err());return -1;}
 return ((events&1)&&FD_ISSET((sock_t)h,&r)?1:0)|((events&2)&&FD_ISSET((sock_t)h,&w)?2:0);
#else
 struct pollfd p; p.fd=(int)h;p.events=0;p.revents=0;
 if(events&1)p.events|=POLLIN;
 if(events&2)p.events|=POLLOUT;
 int rc; do{rc=poll(&p,1,timeout_ms);}while(rc<0&&errno==EINTR);
 if(rc<0){g_err=map_err(raw_err());return -1;}
 return ((p.revents&(POLLIN|POLLHUP|POLLERR))?1:0)|((p.revents&POLLOUT)?2:0);
#endif
}
int mochi_net_close(mochi_net_handle_t h){
 if(h<0){g_err=MN_OK;return 0;}
#if defined(_WIN32)
 closesocket((sock_t)h);
#else
 close((sock_t)h);
#endif
 g_err=MN_OK;return 0;
}
int mochi_net_local_port(mochi_net_handle_t h){
 struct sockaddr_storage ss;slen_t len=sizeof(ss);
 if(getsockname((sock_t)h,(struct sockaddr*)&ss,&len)!=0){g_err=map_err(raw_err());return -1;}
 if(ss.ss_family==AF_INET)return ntohs(((struct sockaddr_in*)&ss)->sin_port);
 if(ss.ss_family==AF_INET6)return ntohs(((struct sockaddr_in6*)&ss)->sin6_port);
 g_err=MN_EINVAL;return -1;
}

const char* mochi_net_strerror(int e){
 static const char* t[]={"ok","would block","in progress","invalid argument","connection refused","connection reset","timed out","address in use","io error","not connected","dns failure","unknown"};
 return (e>=0&&e<=11)?t[e]:t[11];
}
int mochi_net_connect_check(mochi_net_handle_t h){
 int err=0; slen_t len=sizeof(err);
 if(getsockopt((sock_t)h,SOL_SOCKET,SO_ERROR,(char*)&err,&len)!=0){g_err=map_err(raw_err());return -1;}
 if(err!=0){g_err=map_err(err);return -1;}
 g_err=MN_OK;return 0;
}
int mochi_net_shutdown(mochi_net_handle_t h,int how){
 int w=(how==0)?0:(how==1)?1:2;
#if defined(_WIN32)
 w=(how==0)?SD_RECEIVE:(how==1)?SD_SEND:SD_BOTH;
#else
 w=(how==0)?SHUT_RD:(how==1)?SHUT_WR:SHUT_RDWR;
#endif
 if(shutdown((sock_t)h,w)!=0){g_err=map_err(raw_err());return -1;}
 g_err=MN_OK;return 0;
}
int mochi_net_resolve(const char*host,unsigned short port,struct mochi_net_addr*out,int max){
 struct addrinfo hints,*res=NULL,*ai; int n=0; char ps[8];
 if(!host||!out||max<=0){g_err=MN_EINVAL;return -1;}
 memset(&hints,0,sizeof(hints)); hints.ai_socktype=SOCK_STREAM; hints.ai_family=AF_UNSPEC;
 snprintf(ps,sizeof(ps),"%u",(unsigned)port);
 if(getaddrinfo(host,ps,&hints,&res)!=0){g_err=MN_EDNS;return -1;}
 for(ai=res;ai&&n<max;ai=ai->ai_next){
  if(ai->ai_family==AF_INET){struct sockaddr_in*in=(void*)ai->ai_addr;
   out[n].family=4;memset(out[n].ip,0,16);memcpy(out[n].ip,&in->sin_addr,4);out[n].port=ntohs(in->sin_port);n++;}
  else if(ai->ai_family==AF_INET6){struct sockaddr_in6*in=(void*)ai->ai_addr;
   out[n].family=6;memcpy(out[n].ip,&in->sin6_addr,16);out[n].port=ntohs(in->sin6_port);n++;}
 }
 freeaddrinfo(res);
 if(n==0){g_err=MN_EDNS;return -1;}
 g_err=MN_OK;return n;
}
int mochi_net_peer_addr(mochi_net_handle_t h,struct mochi_net_addr*out){
 struct sockaddr_storage ss;slen_t len=sizeof(ss);
 if(getpeername((sock_t)h,(struct sockaddr*)&ss,&len)!=0){g_err=map_err(raw_err());return -1;}
 memset(out,0,sizeof(*out));
 if(ss.ss_family==AF_INET){struct sockaddr_in*in=(void*)&ss;out->family=4;memcpy(out->ip,&in->sin_addr,4);out->port=ntohs(in->sin_port);}
 else if(ss.ss_family==AF_INET6){struct sockaddr_in6*in=(void*)&ss;out->family=6;memcpy(out->ip,&in->sin6_addr,16);out->port=ntohs(in->sin6_port);}
 else{g_err=MN_EINVAL;return -1;}
 g_err=MN_OK;return 0;
}
int mochi_net_set_opt(mochi_net_handle_t h,int opt,int on){
 int lvl=SOL_SOCKET,name=SO_KEEPALIVE;
 if(opt==1){lvl=IPPROTO_TCP;name=TCP_NODELAY;}
 else if(opt==3){name=SO_REUSEADDR;}
 else if(opt!=2){g_err=MN_EINVAL;return -1;}
 if(setsockopt((sock_t)h,lvl,name,(const char*)&on,sizeof(on))!=0){g_err=map_err(raw_err());return -1;}
 g_err=MN_OK;return 0;
}
