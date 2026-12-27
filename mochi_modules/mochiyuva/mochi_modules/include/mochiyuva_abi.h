#ifndef MOCHIYUVA_ABI_H
#define MOCHIYUVA_ABI_H

#include <stddef.h>
#include <stdint.h>

#ifndef UV_H
typedef struct uv_loop_s uv_loop_t;
typedef struct uv_handle_s uv_handle_t;
typedef struct uv_timer_s uv_timer_t;
typedef struct uv_poll_s uv_poll_t;
typedef struct uv_async_s uv_async_t;
#ifdef _WIN32
typedef uintptr_t uv_os_sock_t;
#else
typedef int uv_os_sock_t;
#endif
typedef void (*uv_close_cb)(uv_handle_t *handle);
typedef void (*uv_timer_cb)(uv_timer_t *handle);
typedef void (*uv_poll_cb)(uv_poll_t *handle, int status, int events);
typedef void (*uv_async_cb)(uv_async_t *handle);
#endif

#ifdef __cplusplus
extern "C" {
#endif

uv_loop_t *uv_default_loop(void);
int uv_run(uv_loop_t *loop, int mode);
int uv_loop_close(uv_loop_t *loop);
int uv_loop_init(uv_loop_t *loop);
int uv_loop_alive(const uv_loop_t *loop);
void uv_stop(uv_loop_t *loop);
size_t uv_loop_size(void);
int uv_timer_init(uv_loop_t *loop, uv_timer_t *handle);
int uv_timer_start(uv_timer_t *handle, uv_timer_cb cb, uint64_t timeout, uint64_t repeat);
int uv_timer_stop(uv_timer_t *handle);
int uv_poll_init(uv_loop_t *loop, uv_poll_t *handle, int fd);
int uv_poll_init_socket(uv_loop_t *loop, uv_poll_t *handle, uv_os_sock_t socket);
int uv_poll_start(uv_poll_t *handle, int events, uv_poll_cb cb);
int uv_poll_stop(uv_poll_t *handle);
int uv_async_init(uv_loop_t *loop, uv_async_t *handle, uv_async_cb cb);
int uv_async_send(uv_async_t *handle);
void uv_close(uv_handle_t *handle, uv_close_cb close_cb);
unsigned int uv_version(void);
const char *uv_version_string(void);
const char *uv_strerror(int err);
const char *uv_err_name(int err);
int uv_translate_sys_error(int sys_errno);
void uv_update_time(uv_loop_t *loop);
uint64_t uv_now(const uv_loop_t *loop);
uint64_t uv_hrtime(void);
size_t uv_handle_size(int type);
size_t uv_req_size(int type);

#ifdef __cplusplus
}
#endif

#endif
