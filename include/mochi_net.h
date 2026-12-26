/* mochi_net.h - ABI beku integrasi mochinode_net <-> shim socket portable.
 * Review SubQ 2026-12-26: signature stabil, error internal, nonblocking,
 * JS tidak pernah melihat errno native. */
#ifndef MOCHI_NET_H
#define MOCHI_NET_H
#ifdef __cplusplus
extern "C" {
#endif
#define MOCHI_NET_ABI_VERSION 1
typedef long long mochi_net_handle_t; /* -1 invalid, opaque */
enum mochi_net_err {
  MN_OK=0, MN_EAGAIN=1, MN_EINPROGRESS=2, MN_EINVAL=3,
  MN_ECONNREFUSED=4, MN_ECONNRESET=5, MN_ETIMEDOUT=6,
  MN_EADDRINUSE=7, MN_EIO=8, MN_ENOTCONN=9, MN_EDNS=10, MN_EUNKNOWN=11
};
struct mochi_net_addr { int family; unsigned char ip[16]; unsigned short port; };
int mochi_net_init(void);
mochi_net_handle_t mochi_net_socket(int family,int type,int proto);
int mochi_net_bind(mochi_net_handle_t h,const struct mochi_net_addr*a);
int mochi_net_listen(mochi_net_handle_t h,int backlog);
mochi_net_handle_t mochi_net_accept(mochi_net_handle_t h);
int mochi_net_connect(mochi_net_handle_t h,const struct mochi_net_addr*a);
long mochi_net_read(mochi_net_handle_t h,void*buf,unsigned long len);
long mochi_net_write(mochi_net_handle_t h,const void*buf,unsigned long len);
int mochi_net_poll(mochi_net_handle_t h,int events,int timeout_ms); /*1 readable 2 writable*/
int mochi_net_close(mochi_net_handle_t h); /* idempoten */
int mochi_net_errno(void); /* enum mochi_net_err */
int mochi_net_local_port(mochi_net_handle_t h);
int mochi_net_connect_check(mochi_net_handle_t h); /* SO_ERROR: 0 connected */
int mochi_net_shutdown(mochi_net_handle_t h,int how); /*0 rd 1 wr 2 both*/
int mochi_net_resolve(const char*host,unsigned short port,struct mochi_net_addr*out,int max); /* sync DNS, return count/-1; panggil di worker */
int mochi_net_peer_addr(mochi_net_handle_t h,struct mochi_net_addr*out);
int mochi_net_set_opt(mochi_net_handle_t h,int opt,int on); /*1 nodelay 2 keepalive 3 reuse*/
const char* mochi_net_strerror(int err); /* string statis enum, thread-safe */
#ifdef __cplusplus
}
#endif
#endif
