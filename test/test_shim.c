#include "mbplat.h"
#include "mochi_net.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
int main(void){
 char buf[512],dir[512]; struct mochi_net_addr addrs[4],a,peer;
 mochi_net_handle_t srv,cli,acc; char msg[16]; long n; int i,port,ok=0;
 assert(mbplat_path_join("/tmp","x/y",buf,sizeof buf)>0&&strcmp(buf,"/tmp/x/y")==0);
 assert(mbplat_path_join("/tmp/","x",buf,sizeof buf)>0&&strcmp(buf,"/tmp/x")==0);
 assert(mbplat_path_join("/tmp","/etc",buf,sizeof buf)>0&&strcmp(buf,"/etc")==0);
 snprintf(dir,sizeof dir,"/tmp/mbshim-test-%llu",(unsigned long long)mbplat_now_ms());
 assert(mbplat_path_join(dir,"a/b",buf,sizeof buf)>0);
 assert(mbplat_mkdir_p(buf)==0&&mbplat_is_dir(buf));
 assert(mbplat_cpu_count()>=1); mbplat_sleep_ms(1);
 assert(mbplat_native_filename("mochinode_net",buf,sizeof buf)>0);
 printf("platform=%s arch=%s file=%s cpu=%d\n",MBPLAT_NAME,MBPLAT_ARCH,buf,mbplat_cpu_count());
 assert(mochi_net_init()==0);
 assert(mochi_net_resolve("localhost",0,addrs,4)>=1);
 srv=mochi_net_socket(4,1,0); assert(srv>=0);
 memset(&a,0,sizeof a); a.family=4; a.ip[0]=127;a.ip[3]=1;a.port=0;
 assert(mochi_net_bind(srv,&a)==0&&mochi_net_listen(srv,4)==0);
 port=mochi_net_local_port(srv); assert(port>0); a.port=(unsigned short)port;
 cli=mochi_net_socket(4,1,0); assert(cli>=0);
 assert(mochi_net_set_opt(cli,1,1)==0);
 if(mochi_net_connect(cli,&a)!=0) assert(mochi_net_errno()==MN_EINPROGRESS||mochi_net_errno()==MN_EAGAIN);
 for(i=0;i<100;i++){ if(mochi_net_poll(cli,2,50)>0&&mochi_net_connect_check(cli)==0){ok=1;break;} }
 assert(ok);
 acc=mochi_net_accept(srv); assert(acc>=0);
 assert(mochi_net_peer_addr(acc,&peer)==0&&peer.family==4);
 assert(mochi_net_write(cli,"halo",4)==4);
 assert(mochi_net_shutdown(cli,1)==0); /* half-close */
 assert(mochi_net_poll(acc,1,1000)>0);
 n=mochi_net_read(acc,msg,sizeof msg); assert(n==4&&memcmp(msg,"halo",4)==0);
 n=mochi_net_read(acc,msg,sizeof msg); assert(n==0); /* EOF dari shutdown */
 assert(strcmp(mochi_net_strerror(MN_EDNS),"dns failure")==0);
 /* DNS gagal tidak dites: resolver lingkungan ini wildcard. */
 mochi_net_close(cli);mochi_net_close(acc);mochi_net_close(srv);
 printf("PASS mbplat+mochi_net shim v2 loopback+dns+shutdown\n");
 return 0;
}
