#include <stdio.h>
#include <string.h>
#include "../include/mochi_net.h"
int main(void){
 struct mochi_net_addr a; mochi_net_handle_t srv,cli,acc=-1; char buf[16]; int i,port;
 memset(&a,0,sizeof(a)); a.family=4; a.ip[0]=127;a.ip[3]=1;a.port=0;
 if(mochi_net_init()!=0)return 1;
 srv=mochi_net_socket(2,1,0); if(srv<0||mochi_net_bind(srv,&a)!=0||mochi_net_listen(srv,4)!=0){puts("FAIL listen");return 1;}
 port=mochi_net_local_port(srv); if(port<=0){puts("FAIL port");return 1;}
 a.port=(unsigned short)port;
 cli=mochi_net_socket(2,1,0);
 if(mochi_net_connect(cli,&a)!=0&&mochi_net_errno()!=MN_EINPROGRESS){puts("FAIL connect");return 1;}
 for(i=0;i<200&&acc<0;i++){ if(mochi_net_poll(srv,1,10)&1)acc=mochi_net_accept(srv); }
 if(acc<0){puts("FAIL accept");return 1;}
 if(mochi_net_write(cli,"ping",4)!=4){puts("FAIL write");return 1;}
 memset(buf,0,sizeof(buf));
 for(i=0;i<200;i++){ if(mochi_net_poll(acc,1,10)&1)break; }
 if(mochi_net_read(acc,buf,15)!=4||memcmp(buf,"ping",4)!=0){puts("FAIL read");return 1;}
 mochi_net_close(acc);mochi_net_close(cli);mochi_net_close(srv);mochi_net_close(-1);
 puts("PASS mochi_net integration loopback"); return 0;
}
