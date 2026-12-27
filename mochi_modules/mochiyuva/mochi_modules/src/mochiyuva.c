#include "mbjs_runtime.h"
#include "mochiyuva.h"
#include "mochiyuva_abi.h"

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif

#define YUVA_MAX_ARGS 8

static MBJSRuntime rt;

typedef struct {
    const char *name;
    void *fn;
    char ret;
    const char *args;
    unsigned char nargs;
    unsigned char required;
} YSymbol;

#define YUVA_SYMBOL_LIST(X) \
    X("uv_version", "i", "", 0, 1) \
    X("uv_version_string", "s", "", 0, 0) \
    X("uv_library_shutdown", "v", "", 0, 0) \
    X("uv_translate_sys_error", "i", "n", 1, 0) \
    X("uv_strerror", "s", "n", 1, 1) \
    X("uv_strerror_r", "p", "nnn", 3, 0) \
    X("uv_err_name", "s", "n", 1, 1) \
    X("uv_err_name_r", "p", "nnn", 3, 0) \
    X("uv_default_loop", "p", "", 0, 1) \
    X("uv_loop_init", "i", "n", 1, 0) \
    X("uv_loop_close", "i", "n", 1, 1) \
    X("uv_loop_new", "p", "", 0, 0) \
    X("uv_loop_delete", "v", "n", 1, 0) \
    X("uv_loop_size", "u", "", 0, 0) \
    X("uv_loop_alive", "i", "n", 1, 0) \
    X("uv_loop_configure", "i", "nnn", 3, 0) \
    X("uv_loop_fork", "i", "n", 1, 0) \
    X("uv_run", "i", "nn", 2, 1) \
    X("uv_stop", "v", "n", 1, 0) \
    X("uv_backend_fd", "i", "n", 1, 0) \
    X("uv_backend_timeout", "i", "n", 1, 0) \
    X("uv_walk", "v", "nnn", 3, 0) \
    X("uv_loop_get_data", "p", "n", 1, 0) \
    X("uv_loop_set_data", "v", "nn", 2, 0) \
    X("uv_metrics_info", "i", "nn", 2, 0) \
    X("uv_metrics_idle_time", "u", "n", 1, 0) \
    X("uv_update_time", "v", "n", 1, 1) \
    X("uv_now", "u", "n", 1, 1) \
    X("uv_handle_size", "u", "n", 1, 0) \
    X("uv_handle_get_type", "i", "n", 1, 0) \
    X("uv_handle_type_name", "s", "n", 1, 0) \
    X("uv_handle_get_data", "p", "n", 1, 0) \
    X("uv_handle_get_loop", "p", "n", 1, 0) \
    X("uv_handle_set_data", "v", "nn", 2, 0) \
    X("uv_req_size", "u", "n", 1, 0) \
    X("uv_req_get_data", "p", "n", 1, 0) \
    X("uv_req_set_data", "v", "nn", 2, 0) \
    X("uv_req_get_type", "i", "n", 1, 0) \
    X("uv_req_type_name", "s", "n", 1, 0) \
    X("uv_is_active", "i", "n", 1, 0) \
    X("uv_is_closing", "i", "n", 1, 0) \
    X("uv_close", "v", "nn", 2, 1) \
    X("uv_send_buffer_size", "i", "nn", 2, 0) \
    X("uv_recv_buffer_size", "i", "nn", 2, 0) \
    X("uv_fileno", "i", "nn", 2, 0) \
    X("uv_timer_init", "i", "nn", 2, 1) \
    X("uv_timer_start", "i", "nnnn", 4, 1) \
    X("uv_timer_stop", "i", "n", 1, 1) \
    X("uv_timer_again", "i", "n", 1, 0) \
    X("uv_timer_set_repeat", "v", "nn", 2, 0) \
    X("uv_timer_get_repeat", "u", "n", 1, 0) \
    X("uv_timer_get_due_in", "u", "n", 1, 0) \
    X("uv_prepare_init", "i", "nn", 2, 0) \
    X("uv_prepare_start", "i", "nn", 2, 0) \
    X("uv_prepare_stop", "i", "n", 1, 0) \
    X("uv_check_init", "i", "nn", 2, 0) \
    X("uv_check_start", "i", "nn", 2, 0) \
    X("uv_check_stop", "i", "n", 1, 0) \
    X("uv_idle_init", "i", "nn", 2, 0) \
    X("uv_idle_start", "i", "nn", 2, 0) \
    X("uv_idle_stop", "i", "n", 1, 0) \
    X("uv_poll_init", "i", "nnn", 3, 1) \
    X("uv_poll_init_socket", "i", "nnn", 3, 0) \
    X("uv_poll_start", "i", "nnn", 3, 1) \
    X("uv_poll_stop", "i", "n", 1, 1) \
    X("uv_async_init", "i", "nnn", 3, 1) \
    X("uv_async_send", "i", "n", 1, 1) \
    X("uv_signal_init", "i", "nn", 2, 0) \
    X("uv_signal_start", "i", "nnn", 3, 0) \
    X("uv_signal_start_oneshot", "i", "nnn", 3, 0) \
    X("uv_signal_stop", "i", "n", 1, 0) \
    X("uv_stream_get_write_queue_size", "u", "n", 1, 0) \
    X("uv_shutdown", "i", "nnn", 3, 0) \
    X("uv_listen", "i", "nnn", 3, 0) \
    X("uv_accept", "i", "nn", 2, 0) \
    X("uv_read_start", "i", "nnn", 3, 0) \
    X("uv_read_stop", "i", "n", 1, 0) \
    X("uv_write", "i", "nnnnn", 5, 0) \
    X("uv_write2", "i", "nnnnnn", 6, 0) \
    X("uv_try_write", "i", "nnn", 3, 0) \
    X("uv_try_write2", "i", "nnnn", 4, 0) \
    X("uv_is_readable", "i", "n", 1, 0) \
    X("uv_is_writable", "i", "n", 1, 0) \
    X("uv_stream_set_blocking", "i", "nn", 2, 0) \
    X("uv_tcp_init", "i", "nn", 2, 0) \
    X("uv_tcp_init_ex", "i", "nnn", 3, 0) \
    X("uv_tcp_open", "i", "nn", 2, 0) \
    X("uv_tcp_nodelay", "i", "nn", 2, 0) \
    X("uv_tcp_keepalive", "i", "nnn", 3, 0) \
    X("uv_tcp_simultaneous_accepts", "i", "nn", 2, 0) \
    X("uv_tcp_bind", "i", "nnnn", 4, 0) \
    X("uv_tcp_getsockname", "i", "nnn", 3, 0) \
    X("uv_tcp_getpeername", "i", "nnn", 3, 0) \
    X("uv_tcp_close_reset", "i", "nn", 2, 0) \
    X("uv_tcp_connect", "i", "nnnn", 4, 0) \
    X("uv_udp_init", "i", "nn", 2, 0) \
    X("uv_udp_init_ex", "i", "nnn", 3, 0) \
    X("uv_udp_open", "i", "nn", 2, 0) \
    X("uv_udp_bind", "i", "nnn", 3, 0) \
    X("uv_udp_connect", "i", "nn", 2, 0) \
    X("uv_udp_getpeername", "i", "nnn", 3, 0) \
    X("uv_udp_getsockname", "i", "nnn", 3, 0) \
    X("uv_udp_set_membership", "i", "nssn", 4, 0) \
    X("uv_udp_set_source_membership", "i", "nsssn", 5, 0) \
    X("uv_udp_set_multicast_loop", "i", "nn", 2, 0) \
    X("uv_udp_set_multicast_ttl", "i", "nn", 2, 0) \
    X("uv_udp_set_multicast_interface", "i", "ns", 2, 0) \
    X("uv_udp_set_broadcast", "i", "nn", 2, 0) \
    X("uv_udp_set_ttl", "i", "nn", 2, 0) \
    X("uv_udp_send", "i", "nnnnnn", 6, 0) \
    X("uv_udp_try_send", "i", "nnnn", 4, 0) \
    X("uv_udp_try_send2", "i", "nnnnnn", 6, 0) \
    X("uv_udp_recv_start", "i", "nnn", 3, 0) \
    X("uv_udp_using_recvmmsg", "i", "n", 1, 0) \
    X("uv_udp_recv_stop", "i", "n", 1, 0) \
    X("uv_udp_get_send_queue_size", "u", "n", 1, 0) \
    X("uv_udp_get_send_queue_count", "u", "n", 1, 0) \
    X("uv_pipe_init", "i", "nnn", 3, 0) \
    X("uv_pipe_open", "i", "nn", 2, 0) \
    X("uv_pipe_bind", "i", "ns", 2, 0) \
    X("uv_pipe_bind2", "i", "nsnn", 4, 0) \
    X("uv_pipe_connect", "v", "nnsn", 4, 0) \
    X("uv_pipe_connect2", "i", "nnsnnn", 6, 0) \
    X("uv_pipe_getsockname", "i", "nnn", 3, 0) \
    X("uv_pipe_getpeername", "i", "nnn", 3, 0) \
    X("uv_pipe_pending_instances", "v", "nn", 2, 0) \
    X("uv_pipe_pending_count", "i", "n", 1, 0) \
    X("uv_pipe_pending_type", "i", "n", 1, 0) \
    X("uv_pipe_chmod", "i", "nn", 2, 0) \
    X("uv_tty_init", "i", "nnnn", 4, 0) \
    X("uv_tty_set_mode", "i", "nn", 2, 0) \
    X("uv_tty_reset_mode", "i", "", 0, 0) \
    X("uv_tty_get_winsize", "i", "nnn", 3, 0) \
    X("uv_tty_set_vterm_state", "v", "n", 1, 0) \
    X("uv_tty_get_vterm_state", "i", "n", 1, 0) \
    X("uv_guess_handle", "i", "n", 1, 0) \
    X("uv_fs_req_cleanup", "v", "n", 1, 0) \
    X("uv_fs_get_type", "i", "n", 1, 0) \
    X("uv_fs_get_result", "u", "n", 1, 0) \
    X("uv_fs_get_system_error", "i", "n", 1, 0) \
    X("uv_fs_get_ptr", "p", "n", 1, 0) \
    X("uv_fs_get_path", "s", "n", 1, 0) \
    X("uv_fs_get_statbuf", "p", "n", 1, 0) \
    X("uv_fs_scandir_next", "i", "nn", 2, 0) \
    X("uv_fs_close", "i", "nnnn", 4, 0) \
    X("uv_fs_open", "i", "nnsnnn", 6, 0) \
    X("uv_fs_read", "i", "nnnnnn", 6, 0) \
    X("uv_fs_write", "i", "nnnnnn", 6, 0) \
    X("uv_fs_unlink", "i", "nnsn", 4, 0) \
    X("uv_fs_copyfile", "i", "nnssnn", 6, 0) \
    X("uv_fs_mkdir", "i", "nnsnn", 5, 0) \
    X("uv_fs_mkdtemp", "i", "nnsn", 4, 0) \
    X("uv_fs_mkstemp", "i", "nnsn", 4, 0) \
    X("uv_fs_rmdir", "i", "nnsn", 4, 0) \
    X("uv_fs_scandir", "i", "nnsnn", 5, 0) \
    X("uv_fs_opendir", "i", "nnsn", 4, 0) \
    X("uv_fs_readdir", "i", "nnnn", 4, 0) \
    X("uv_fs_closedir", "i", "nnnn", 4, 0) \
    X("uv_fs_stat", "i", "nnsn", 4, 0) \
    X("uv_fs_fstat", "i", "nnnn", 4, 0) \
    X("uv_fs_rename", "i", "nnssn", 5, 0) \
    X("uv_fs_fsync", "i", "nnnn", 4, 0) \
    X("uv_fs_fdatasync", "i", "nnnn", 4, 0) \
    X("uv_fs_ftruncate", "i", "nnnnn", 5, 0) \
    X("uv_fs_sendfile", "i", "nnnnnnn", 7, 0) \
    X("uv_fs_access", "i", "nnsnn", 5, 0) \
    X("uv_fs_chmod", "i", "nnsnn", 5, 0) \
    X("uv_fs_fchmod", "i", "nnnnn", 5, 0) \
    X("uv_fs_lstat", "i", "nnsn", 4, 0) \
    X("uv_fs_link", "i", "nnssn", 5, 0) \
    X("uv_fs_symlink", "i", "nnssnn", 6, 0) \
    X("uv_fs_readlink", "i", "nnsn", 4, 0) \
    X("uv_fs_realpath", "i", "nnsn", 4, 0) \
    X("uv_fs_chown", "i", "nnsnnn", 6, 0) \
    X("uv_fs_fchown", "i", "nnnnnn", 6, 0) \
    X("uv_fs_lchown", "i", "nnsnnn", 6, 0) \
    X("uv_fs_statfs", "i", "nnsn", 4, 0) \
    X("uv_fs_poll_init", "i", "nn", 2, 0) \
    X("uv_fs_poll_start", "i", "nnsn", 4, 0) \
    X("uv_fs_poll_stop", "i", "n", 1, 0) \
    X("uv_fs_poll_getpath", "i", "nnn", 3, 0) \
    X("uv_fs_event_init", "i", "nn", 2, 0) \
    X("uv_fs_event_start", "i", "nnsn", 4, 0) \
    X("uv_fs_event_stop", "i", "n", 1, 0) \
    X("uv_fs_event_getpath", "i", "nnn", 3, 0) \
    X("uv_spawn", "i", "nnn", 3, 0) \
    X("uv_process_kill", "i", "nn", 2, 0) \
    X("uv_kill", "i", "nn", 2, 0) \
    X("uv_process_get_pid", "i", "n", 1, 0) \
    X("uv_disable_stdio_inheritance", "v", "", 0, 0) \
    X("uv_getaddrinfo", "i", "nnnssn", 6, 0) \
    X("uv_freeaddrinfo", "v", "n", 1, 0) \
    X("uv_getnameinfo", "i", "nnnnn", 5, 0) \
    X("uv_ip4_addr", "i", "ssn", 3, 0) \
    X("uv_ip6_addr", "i", "ssn", 3, 0) \
    X("uv_ip4_name", "i", "nnn", 3, 0) \
    X("uv_ip6_name", "i", "nnn", 3, 0) \
    X("uv_ip_name", "i", "nnn", 3, 0) \
    X("uv_inet_ntop", "i", "nnnn", 4, 0) \
    X("uv_inet_pton", "i", "nsn", 3, 0) \
    X("uv_queue_work", "i", "nnnn", 4, 0) \
    X("uv_cancel", "i", "n", 1, 0) \
    X("uv_random", "i", "nnnnnn", 6, 0) \
    X("uv_hrtime", "u", "", 0, 0) \
    X("uv_uptime", "i", "n", 1, 0) \
    X("uv_get_free_memory", "u", "", 0, 0) \
    X("uv_get_total_memory", "u", "", 0, 0) \
    X("uv_get_constrained_memory", "u", "", 0, 0) \
    X("uv_get_available_memory", "u", "", 0, 0) \
    X("uv_available_parallelism", "i", "", 0, 0) \
    X("uv_resident_set_memory", "i", "n", 1, 0) \
    X("uv_cpu_info", "i", "nn", 2, 0) \
    X("uv_free_cpu_info", "v", "nn", 2, 0) \
    X("uv_interface_addresses", "i", "nn", 2, 0) \
    X("uv_free_interface_addresses", "v", "nn", 2, 0) \
    X("uv_os_environ", "i", "nn", 2, 0) \
    X("uv_os_free_environ", "v", "nn", 2, 0) \
    X("uv_os_getenv", "i", "snn", 3, 0) \
    X("uv_os_setenv", "i", "ss", 2, 0) \
    X("uv_os_unsetenv", "i", "s", 1, 0) \
    X("uv_os_gethostname", "i", "nn", 2, 0) \
    X("uv_os_homedir", "i", "nn", 2, 0) \
    X("uv_os_tmpdir", "i", "nn", 2, 0) \
    X("uv_os_getpid", "i", "", 0, 0) \
    X("uv_os_getppid", "i", "", 0, 0) \
    X("uv_os_getpriority", "i", "nn", 2, 0) \
    X("uv_os_setpriority", "i", "nn", 2, 0) \
    X("uv_get_process_title", "i", "nn", 2, 0) \
    X("uv_set_process_title", "i", "s", 1, 0) \
    X("uv_exepath", "i", "nn", 2, 0) \
    X("uv_cwd", "i", "nn", 2, 0) \
    X("uv_chdir", "i", "s", 1, 0) \
    X("uv_loadavg", "v", "n", 1, 0) \
    X("uv_sleep", "v", "n", 1, 0) \
    X("uv_cpumask_size", "i", "", 0, 0) \
    X("uv_dlopen", "i", "sn", 2, 0) \
    X("uv_dlclose", "v", "n", 1, 0) \
    X("uv_dlsym", "i", "nsn", 3, 0) \
    X("uv_dlerror", "s", "n", 1, 0) \
    X("uv_pipe", "i", "nnn", 3, 0) \
    X("uv_socketpair", "i", "nnnnn", 5, 0) \
    X("uv_clock_gettime", "i", "nn", 2, 0) \
    X("uv_gettimeofday", "i", "n", 1, 0) \
    X("uv_getrusage", "i", "n", 1, 0) \
    X("uv_getrusage_thread", "i", "n", 1, 0) \
    X("uv_os_get_passwd", "i", "n", 1, 0) \
    X("uv_os_free_passwd", "v", "n", 1, 0) \
    X("uv_os_uname", "i", "n", 1, 0) \
    X("uv_if_indextoname", "i", "nnn", 3, 0) \
    X("uv_if_indextoiid", "i", "nnn", 3, 0) \
    X("uv_utf16_length_as_wtf8", "u", "nn", 2, 0) \
    X("uv_utf16_to_wtf8", "i", "nnnn", 4, 0) \
    X("uv_wtf8_length_as_utf16", "u", "n", 1, 0) \
    X("uv_wtf8_to_utf16", "v", "nnn", 3, 0) \
    X("uv_thread_create", "i", "nnn", 3, 0) \
    X("uv_thread_create_ex", "i", "nnnn", 4, 0) \
    X("uv_thread_join", "i", "n", 1, 0) \
    X("uv_thread_detach", "i", "n", 1, 0) \
    X("uv_thread_self", "u", "", 0, 0) \
    X("uv_thread_equal", "i", "nn", 2, 0) \
    X("uv_thread_getcpu", "i", "", 0, 0) \
    X("uv_thread_setname", "i", "s", 1, 0) \
    X("uv_thread_getname", "i", "nnn", 3, 0) \
    X("uv_mutex_init", "i", "n", 1, 0) \
    X("uv_mutex_init_recursive", "i", "n", 1, 0) \
    X("uv_mutex_destroy", "v", "n", 1, 0) \
    X("uv_mutex_lock", "v", "n", 1, 0) \
    X("uv_mutex_trylock", "i", "n", 1, 0) \
    X("uv_mutex_unlock", "v", "n", 1, 0) \
    X("uv_rwlock_init", "i", "n", 1, 0) \
    X("uv_rwlock_destroy", "v", "n", 1, 0) \
    X("uv_rwlock_rdlock", "v", "n", 1, 0) \
    X("uv_rwlock_tryrdlock", "i", "n", 1, 0) \
    X("uv_rwlock_rdunlock", "v", "n", 1, 0) \
    X("uv_rwlock_wrlock", "v", "n", 1, 0) \
    X("uv_rwlock_trywrlock", "i", "n", 1, 0) \
    X("uv_rwlock_wrunlock", "v", "n", 1, 0) \
    X("uv_sem_init", "i", "nn", 2, 0) \
    X("uv_sem_destroy", "v", "n", 1, 0) \
    X("uv_sem_post", "v", "n", 1, 0) \
    X("uv_sem_wait", "v", "n", 1, 0) \
    X("uv_sem_trywait", "i", "n", 1, 0) \
    X("uv_cond_init", "i", "n", 1, 0) \
    X("uv_cond_destroy", "v", "n", 1, 0) \
    X("uv_cond_signal", "v", "n", 1, 0) \
    X("uv_cond_broadcast", "v", "n", 1, 0) \
    X("uv_cond_wait", "v", "nn", 2, 0) \
    X("uv_cond_timedwait", "i", "nnn", 3, 0) \
    X("uv_barrier_init", "i", "nn", 2, 0) \
    X("uv_barrier_destroy", "v", "n", 1, 0) \
    X("uv_barrier_wait", "i", "n", 1, 0) \
    X("uv_once", "v", "nn", 2, 0) \
    X("uv_key_create", "i", "n", 1, 0) \
    X("uv_key_delete", "v", "n", 1, 0) \
    X("uv_key_get", "p", "n", 1, 0) \
    X("uv_key_set", "v", "nn", 2, 0)

#define YUVA_SYMBOL_INIT(name, ret, args, nargs, required) \
    { name, NULL, ret[0], args, nargs, required },

static YSymbol symbols[] = {
    YUVA_SYMBOL_LIST(YUVA_SYMBOL_INIT)
};

typedef uintptr_t (*YCall0)(void);
typedef uintptr_t (*YCall1)(uintptr_t);
typedef uintptr_t (*YCall2)(uintptr_t, uintptr_t);
typedef uintptr_t (*YCall3)(uintptr_t, uintptr_t, uintptr_t);
typedef uintptr_t (*YCall4)(uintptr_t, uintptr_t, uintptr_t, uintptr_t);
typedef uintptr_t (*YCall5)(uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t);
typedef uintptr_t (*YCall6)(uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t);
typedef uintptr_t (*YCall7)(uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t);
typedef uintptr_t (*YCall8)(uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t);

#ifdef _WIN32
typedef struct {
    unsigned long len;
    char *base;
    void *data;
    int owned;
} YBuf;
#else
typedef struct {
    char *base;
    size_t len;
    void *data;
    int owned;
} YBuf;
#endif

static void *uv_lib = NULL;
static int lib_loaded = 0;
static char error_buf[512];
static char source_buf[512];
static void **owned_handles = NULL;
static size_t owned_len = 0;
static size_t owned_cap = 0;

static void set_error(const char *fmt, const char *arg)
{
    snprintf(error_buf, sizeof(error_buf), fmt, arg);
}

static YSymbol *find_symbol(const char *name)
{
    size_t i;

    if (!name)
        return NULL;
    for (i = 0; i < sizeof(symbols) / sizeof(symbols[0]); i++) {
        if (strcmp(symbols[i].name, name) == 0)
            return &symbols[i];
    }
    return NULL;
}

static void *symbol_fn(const char *name)
{
    YSymbol *symbol = find_symbol(name);

    return symbol ? symbol->fn : NULL;
}

static uintptr_t call_symbol(YSymbol *symbol, uintptr_t *args)
{
    void *fn;
    uintptr_t a[YUVA_MAX_ARGS];

    if (!symbol || !symbol->fn)
        return 0;
    fn = symbol->fn;
    memset(a, 0, sizeof(a));
    if (args)
        memcpy(a, args, sizeof(uintptr_t) * symbol->nargs);
    switch (symbol->nargs) {
    case 0: return ((YCall0)fn)();
    case 1: return ((YCall1)fn)(a[0]);
    case 2: return ((YCall2)fn)(a[0], a[1]);
    case 3: return ((YCall3)fn)(a[0], a[1], a[2]);
    case 4: return ((YCall4)fn)(a[0], a[1], a[2], a[3]);
    case 5: return ((YCall5)fn)(a[0], a[1], a[2], a[3], a[4]);
    case 6: return ((YCall6)fn)(a[0], a[1], a[2], a[3], a[4], a[5]);
    case 7: return ((YCall7)fn)(a[0], a[1], a[2], a[3], a[4], a[5], a[6]);
    case 8: return ((YCall8)fn)(a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7]);
    default: return 0;
    }
}

static uintptr_t call_named(const char *name, uintptr_t *args)
{
    YSymbol *symbol = find_symbol(name);

    if (!symbol || !symbol->fn) {
        set_error("symbol unavailable: %s", name);
        return 0;
    }
    return call_symbol(symbol, args);
}

static void *lib_open(const char *path)
{
#ifdef _WIN32
    return (void *)LoadLibraryA(path);
#else
    return dlopen(path, RTLD_NOW | RTLD_LOCAL);
#endif
}

static void lib_close(void *handle)
{
    if (!handle)
        return;
#ifdef _WIN32
    FreeLibrary((HMODULE)handle);
#else
    dlclose(handle);
#endif
}

static void *lib_sym(void *handle, const char *name)
{
    void *out = NULL;
#ifdef _WIN32
    FARPROC p = GetProcAddress((HMODULE)handle, name);
    if (!p)
        return NULL;
    memcpy(&out, &p, sizeof(p));
#else
    out = dlsym(handle, name);
#endif
    return out;
}

static int bind_symbols(void *handle)
{
    size_t i;

    for (i = 0; i < sizeof(symbols) / sizeof(symbols[0]); i++) {
        symbols[i].fn = lib_sym(handle, symbols[i].name);
        if (symbols[i].required && !symbols[i].fn) {
            set_error("missing required libuv symbol: %s", symbols[i].name);
            return 0;
        }
    }
    return 1;
}

static int try_bind(const char *path)
{
    void *handle;

    if (!path || !*path)
        return 0;
    handle = lib_open(path);
    if (!handle) {
        set_error("cannot load libuv: %s", path);
        return 0;
    }
    if (!bind_symbols(handle)) {
        lib_close(handle);
        return 0;
    }
    uv_lib = handle;
    lib_loaded = 1;
    snprintf(source_buf, sizeof(source_buf), "%s", path);
    error_buf[0] = 0;
    return 1;
}

static int ensure_path(const char *path)
{
    static const char *builtin[] = {
        "libuv/uv.dll", "libuv/libuv.dll", "libuv/libuv-1.dll", "libuv/uv_x86_64.dll",
        "libuv/libuv.so.1", "libuv/libuv.so", "libuv/libuv.dylib",
        "uv.dll", "libuv.dll", "libuv-1.dll", "uv_x86_64.dll",
        "libuv.so.1", "libuv.so", "libuv.dylib"
    };
    const char *env_path;
    size_t i;

    if (lib_loaded)
        return 1;
    if (path && try_bind(path))
        return 1;
    env_path = getenv("MOCHIYUVA_LIBUV");
    if (env_path && *env_path && try_bind(env_path))
        return 1;
    for (i = 0; i < sizeof(builtin) / sizeof(builtin[0]); i++) {
        if (try_bind(builtin[i]))
            return 1;
    }
    if (!error_buf[0])
        snprintf(error_buf, sizeof(error_buf), "%s", "libuv is not available");
    return 0;
}

static int ensure_adapter(void)
{
    return ensure_path(NULL);
}

static int own_handle(void *p)
{
    void **next;

    if (!p)
        return 0;
    if (owned_len < owned_cap) {
        owned_handles[owned_len++] = p;
        return 1;
    }
    next = (void **)realloc(owned_handles, sizeof(void *) * (owned_cap + 16));
    if (!next)
        return 0;
    owned_handles = next;
    owned_cap += 16;
    owned_handles[owned_len++] = p;
    return 1;
}

static int is_owned_handle(void *p)
{
    size_t i;

    for (i = 0; i < owned_len; i++) {
        if (owned_handles[i] == p)
            return 1;
    }
    return 0;
}

static void drop_owned_handle(void *p)
{
    size_t i;

    for (i = 0; i < owned_len; i++) {
        if (owned_handles[i] == p) {
            owned_handles[i] = owned_handles[owned_len - 1];
            owned_len--;
            return;
        }
    }
}

static void owned_close_cb(uv_handle_t *handle)
{
    drop_owned_handle(handle);
    free(handle);
}

static void *alloc_handle(void)
{
    void *p = calloc(1, 512);

    if (!p)
        return NULL;
    if (!own_handle(p)) {
        free(p);
        return NULL;
    }
    return p;
}

uv_loop_t *uv_default_loop(void)
{
    return (uv_loop_t *)(uintptr_t)call_named("uv_default_loop", NULL);
}

int uv_run(uv_loop_t *loop, int mode)
{
    uintptr_t args[2] = { (uintptr_t)loop, (uintptr_t)mode };
    return (int)call_named("uv_run", args);
}

int uv_loop_close(uv_loop_t *loop)
{
    uintptr_t args[1] = { (uintptr_t)loop };
    return (int)call_named("uv_loop_close", args);
}

int uv_loop_init(uv_loop_t *loop)
{
    uintptr_t args[1] = { (uintptr_t)loop };
    return (int)call_named("uv_loop_init", args);
}

int uv_loop_alive(const uv_loop_t *loop)
{
    uintptr_t args[1] = { (uintptr_t)loop };
    return (int)call_named("uv_loop_alive", args);
}

void uv_stop(uv_loop_t *loop)
{
    uintptr_t args[1] = { (uintptr_t)loop };
    call_named("uv_stop", args);
}

size_t uv_loop_size(void)
{
    return (size_t)call_named("uv_loop_size", NULL);
}

int uv_timer_init(uv_loop_t *loop, uv_timer_t *handle)
{
    uintptr_t args[2] = { (uintptr_t)loop, (uintptr_t)handle };
    return (int)call_named("uv_timer_init", args);
}

int uv_timer_start(uv_timer_t *handle, uv_timer_cb cb, uint64_t timeout, uint64_t repeat)
{
    uintptr_t args[4] = { (uintptr_t)handle, (uintptr_t)cb, (uintptr_t)timeout, (uintptr_t)repeat };
    return (int)call_named("uv_timer_start", args);
}

int uv_timer_stop(uv_timer_t *handle)
{
    uintptr_t args[1] = { (uintptr_t)handle };
    return (int)call_named("uv_timer_stop", args);
}

int uv_poll_init(uv_loop_t *loop, uv_poll_t *handle, int fd)
{
    uintptr_t args[3] = { (uintptr_t)loop, (uintptr_t)handle, (uintptr_t)fd };
    return (int)call_named("uv_poll_init", args);
}

int uv_poll_init_socket(uv_loop_t *loop, uv_poll_t *handle, uv_os_sock_t socket)
{
    uintptr_t args[3] = { (uintptr_t)loop, (uintptr_t)handle, (uintptr_t)socket };
    return (int)call_named("uv_poll_init_socket", args);
}

int uv_poll_start(uv_poll_t *handle, int events, uv_poll_cb cb)
{
    uintptr_t args[3] = { (uintptr_t)handle, (uintptr_t)events, (uintptr_t)cb };
    return (int)call_named("uv_poll_start", args);
}

int uv_poll_stop(uv_poll_t *handle)
{
    uintptr_t args[1] = { (uintptr_t)handle };
    return (int)call_named("uv_poll_stop", args);
}

int uv_async_init(uv_loop_t *loop, uv_async_t *handle, uv_async_cb cb)
{
    uintptr_t args[3] = { (uintptr_t)loop, (uintptr_t)handle, (uintptr_t)cb };
    return (int)call_named("uv_async_init", args);
}

int uv_async_send(uv_async_t *handle)
{
    uintptr_t args[1] = { (uintptr_t)handle };
    return (int)call_named("uv_async_send", args);
}

void uv_close(uv_handle_t *handle, uv_close_cb close_cb)
{
    uintptr_t args[2] = { (uintptr_t)handle, (uintptr_t)close_cb };
    call_named("uv_close", args);
}

unsigned int uv_version(void)
{
    return (unsigned int)call_named("uv_version", NULL);
}

const char *uv_version_string(void)
{
    return (const char *)(uintptr_t)call_named("uv_version_string", NULL);
}

const char *uv_strerror(int err)
{
    uintptr_t args[1] = { (uintptr_t)err };
    return (const char *)(uintptr_t)call_named("uv_strerror", args);
}

const char *uv_err_name(int err)
{
    uintptr_t args[1] = { (uintptr_t)err };
    return (const char *)(uintptr_t)call_named("uv_err_name", args);
}

int uv_translate_sys_error(int sys_errno)
{
    uintptr_t args[1] = { (uintptr_t)sys_errno };
    return (int)call_named("uv_translate_sys_error", args);
}

void uv_update_time(uv_loop_t *loop)
{
    uintptr_t args[1] = { (uintptr_t)loop };
    call_named("uv_update_time", args);
}

uint64_t uv_now(const uv_loop_t *loop)
{
    uintptr_t args[1] = { (uintptr_t)loop };
    return (uint64_t)call_named("uv_now", args);
}

uint64_t uv_hrtime(void)
{
    return (uint64_t)call_named("uv_hrtime", NULL);
}

size_t uv_handle_size(int type)
{
    uintptr_t args[1] = { (uintptr_t)type };
    return (size_t)call_named("uv_handle_size", args);
}

size_t uv_req_size(int type)
{
    uintptr_t args[1] = { (uintptr_t)type };
    return (size_t)call_named("uv_req_size", args);
}

int mochiyuva_libuv_loaded(void)
{
    return ensure_adapter();
}

unsigned int mochiyuva_libuv_version(void)
{
    return uv_version();
}

const char *mochiyuva_libuv_error(void)
{
    return error_buf[0] ? error_buf : "";
}

static char *js_cstr(MBJSContext *ctx, MBJSValueConst value)
{
    size_t len = 0;
    const char *ptr;
    char *out;

    if (!rt.ready)
        return NULL;
    ptr = rt.ToCStringLen(ctx, &len, value);
    if (!ptr)
        return NULL;
    out = (char *)malloc(len + 1);
    if (!out) {
        rt.FreeCString(ctx, ptr);
        return NULL;
    }
    memcpy(out, ptr, len);
    out[len] = 0;
    rt.FreeCString(ctx, ptr);
    return out;
}

static int js_ptr(MBJSContext *ctx, MBJSValueConst value, void **out)
{
    double number = 0;

    if (!rt.ready || rt.ToFloat64(ctx, &number, value) < 0 || number <= 0)
        return -1;
    *out = (void *)(uintptr_t)number;
    return 0;
}

static int js_u64(MBJSContext *ctx, MBJSValueConst value, uint64_t *out)
{
    double number = 0;

    if (!rt.ready || rt.ToFloat64(ctx, &number, value) < 0 || number < 0)
        return -1;
    *out = (uint64_t)number;
    return 0;
}

static int js_int(MBJSContext *ctx, MBJSValueConst value, int *out)
{
    double number = 0;

    if (!rt.ready || rt.ToFloat64(ctx, &number, value) < 0)
        return -1;
    *out = (int)number;
    return 0;
}

static MBJSValue ptr_to_js(MBJSContext *ctx, void *ptr)
{
    return MBJS_NewFloat64(ctx, (double)(uintptr_t)ptr);
}

static void append_text(char *buf, size_t cap, size_t *used, const char *fmt, ...)
{
    va_list ap;
    int written;

    if (*used >= cap - 1)
        return;
    va_start(ap, fmt);
    written = vsnprintf(buf + *used, cap - *used, fmt, ap);
    va_end(ap);
    if (written < 0)
        return;
    if ((size_t)written >= cap - *used)
        *used = cap - 1;
    else
        *used += (size_t)written;
}

static MBJSValue status_json(MBJSContext *ctx)
{
    char buf[2048];
    YSymbol *version_symbol = find_symbol("uv_version");
    unsigned int version = 0;

    ensure_adapter();
    if (version_symbol && version_symbol->fn)
        version = (unsigned int)call_symbol(version_symbol, NULL);
    snprintf(buf, sizeof(buf),
             "{\"loaded\":%s,\"version\":%u,\"abi\":\"%s\",\"symbols\":%u,\"source\":\"%s\",\"error\":\"%s\"}",
             lib_loaded ? "true" : "false",
             version,
             MOCHIYUVA_ABI_VERSION,
             (unsigned)(sizeof(symbols) / sizeof(symbols[0])),
             source_buf[0] ? source_buf : "",
             error_buf[0] ? error_buf : "");
    return rt.NewStringLen(ctx, buf, strlen(buf));
}

static MBJSValue y_load(MBJSContext *ctx, MBJSValueConst this_val, int argc, MBJSValueConst *argv)
{
    char *path = NULL;

    if (argc > 0)
        path = js_cstr(ctx, argv[0]);
    ensure_path(path);
    free(path);
    return status_json(ctx);
}

static MBJSValue y_is_loaded(MBJSContext *ctx, MBJSValueConst this_val, int argc, MBJSValueConst *argv)
{
    return MBJS_NewInt32(ctx, ensure_adapter() ? 1 : 0);
}

static MBJSValue y_version(MBJSContext *ctx, MBJSValueConst this_val, int argc, MBJSValueConst *argv)
{
    return MBJS_NewInt32(ctx, (int)uv_version());
}

static MBJSValue y_version_string(MBJSContext *ctx, MBJSValueConst this_val, int argc, MBJSValueConst *argv)
{
    const char *text = uv_version_string();

    return rt.NewStringLen(ctx, text ? text : "", text ? strlen(text) : 0);
}

static MBJSValue y_status(MBJSContext *ctx, MBJSValueConst this_val, int argc, MBJSValueConst *argv)
{
    return status_json(ctx);
}

static MBJSValue y_default_loop(MBJSContext *ctx, MBJSValueConst this_val, int argc, MBJSValueConst *argv)
{
    return ptr_to_js(ctx, (void *)(uintptr_t)uv_default_loop());
}

static MBJSValue y_run(MBJSContext *ctx, MBJSValueConst this_val, int argc, MBJSValueConst *argv)
{
    void *loop = NULL;
    int mode = 0;

    if (js_ptr(ctx, argv[0], &loop) < 0 || js_int(ctx, argv[1], &mode) < 0)
        return MBJS_NewInt32(ctx, -1);
    return MBJS_NewInt32(ctx, uv_run((uv_loop_t *)loop, mode));
}

static MBJSValue y_loop_close(MBJSContext *ctx, MBJSValueConst this_val, int argc, MBJSValueConst *argv)
{
    void *loop = NULL;

    if (js_ptr(ctx, argv[0], &loop) < 0)
        return MBJS_NewInt32(ctx, -1);
    return MBJS_NewInt32(ctx, uv_loop_close((uv_loop_t *)loop));
}

static MBJSValue y_loop_init(MBJSContext *ctx, MBJSValueConst this_val, int argc, MBJSValueConst *argv)
{
    void *loop = NULL;

    if (js_ptr(ctx, argv[0], &loop) < 0)
        return MBJS_NewInt32(ctx, -1);
    return MBJS_NewInt32(ctx, uv_loop_init((uv_loop_t *)loop));
}

static MBJSValue y_loop_alive(MBJSContext *ctx, MBJSValueConst this_val, int argc, MBJSValueConst *argv)
{
    void *loop = NULL;

    if (js_ptr(ctx, argv[0], &loop) < 0)
        return MBJS_NewInt32(ctx, -1);
    return MBJS_NewInt32(ctx, uv_loop_alive((uv_loop_t *)loop));
}

static MBJSValue y_stop(MBJSContext *ctx, MBJSValueConst this_val, int argc, MBJSValueConst *argv)
{
    void *loop = NULL;

    if (js_ptr(ctx, argv[0], &loop) == 0)
        uv_stop((uv_loop_t *)loop);
    return MBJS_UNDEFINED;
}

static MBJSValue y_loop_size(MBJSContext *ctx, MBJSValueConst this_val, int argc, MBJSValueConst *argv)
{
    return MBJS_NewFloat64(ctx, (double)uv_loop_size());
}

static MBJSValue y_timer_init(MBJSContext *ctx, MBJSValueConst this_val, int argc, MBJSValueConst *argv)
{
    void *loop = NULL;
    void *handle;

    if (js_ptr(ctx, argv[0], &loop) < 0 || !ensure_adapter())
        return MBJS_NewFloat64(ctx, 0);
    handle = alloc_handle();
    if (!handle)
        return MBJS_NewFloat64(ctx, 0);
    if (uv_timer_init((uv_loop_t *)loop, (uv_timer_t *)handle) < 0) {
        drop_owned_handle(handle);
        free(handle);
        return MBJS_NewFloat64(ctx, 0);
    }
    return ptr_to_js(ctx, handle);
}

static MBJSValue y_timer_start(MBJSContext *ctx, MBJSValueConst this_val, int argc, MBJSValueConst *argv)
{
    void *handle = NULL;
    uint64_t callback = 0;
    uint64_t timeout = 0;
    uint64_t repeat = 0;

    if (js_ptr(ctx, argv[0], &handle) < 0 || js_u64(ctx, argv[1], &callback) < 0 ||
        js_u64(ctx, argv[2], &timeout) < 0 || js_u64(ctx, argv[3], &repeat) < 0)
        return MBJS_NewInt32(ctx, -1);
    return MBJS_NewInt32(ctx, uv_timer_start((uv_timer_t *)handle,
        (uv_timer_cb)(uintptr_t)callback, timeout, repeat));
}

static MBJSValue y_timer_stop(MBJSContext *ctx, MBJSValueConst this_val, int argc, MBJSValueConst *argv)
{
    void *handle = NULL;

    if (js_ptr(ctx, argv[0], &handle) < 0)
        return MBJS_NewInt32(ctx, -1);
    return MBJS_NewInt32(ctx, uv_timer_stop((uv_timer_t *)handle));
}

static MBJSValue y_poll_init(MBJSContext *ctx, MBJSValueConst this_val, int argc, MBJSValueConst *argv)
{
    void *loop = NULL;
    int fd = 0;
    void *handle;

    if (js_ptr(ctx, argv[0], &loop) < 0 || js_int(ctx, argv[1], &fd) < 0 || !ensure_adapter())
        return MBJS_NewFloat64(ctx, 0);
    handle = alloc_handle();
    if (!handle)
        return MBJS_NewFloat64(ctx, 0);
    if (uv_poll_init((uv_loop_t *)loop, (uv_poll_t *)handle, fd) < 0) {
        drop_owned_handle(handle);
        free(handle);
        return MBJS_NewFloat64(ctx, 0);
    }
    return ptr_to_js(ctx, handle);
}

static MBJSValue y_poll_init_socket(MBJSContext *ctx, MBJSValueConst this_val, int argc, MBJSValueConst *argv)
{
    void *loop = NULL;
    uint64_t socket = 0;
    void *handle;

    if (js_ptr(ctx, argv[0], &loop) < 0 || js_u64(ctx, argv[1], &socket) < 0 || !ensure_adapter())
        return MBJS_NewFloat64(ctx, 0);
    handle = alloc_handle();
    if (!handle)
        return MBJS_NewFloat64(ctx, 0);
    if (uv_poll_init_socket((uv_loop_t *)loop, (uv_poll_t *)handle,
                            (uv_os_sock_t)(uintptr_t)socket) < 0) {
        drop_owned_handle(handle);
        free(handle);
        return MBJS_NewFloat64(ctx, 0);
    }
    return ptr_to_js(ctx, handle);
}

static MBJSValue y_poll_start(MBJSContext *ctx, MBJSValueConst this_val, int argc, MBJSValueConst *argv)
{
    void *handle = NULL;
    int events = 0;
    uint64_t callback = 0;

    if (js_ptr(ctx, argv[0], &handle) < 0 || js_int(ctx, argv[1], &events) < 0 ||
        js_u64(ctx, argv[2], &callback) < 0)
        return MBJS_NewInt32(ctx, -1);
    return MBJS_NewInt32(ctx, uv_poll_start((uv_poll_t *)handle, events,
        (uv_poll_cb)(uintptr_t)callback));
}

static MBJSValue y_poll_stop(MBJSContext *ctx, MBJSValueConst this_val, int argc, MBJSValueConst *argv)
{
    void *handle = NULL;

    if (js_ptr(ctx, argv[0], &handle) < 0)
        return MBJS_NewInt32(ctx, -1);
    return MBJS_NewInt32(ctx, uv_poll_stop((uv_poll_t *)handle));
}

static MBJSValue y_async_init(MBJSContext *ctx, MBJSValueConst this_val, int argc, MBJSValueConst *argv)
{
    void *loop = NULL;
    uint64_t callback = 0;
    void *handle;

    if (js_ptr(ctx, argv[0], &loop) < 0 || js_u64(ctx, argv[1], &callback) < 0 || !ensure_adapter())
        return MBJS_NewFloat64(ctx, 0);
    handle = alloc_handle();
    if (!handle)
        return MBJS_NewFloat64(ctx, 0);
    if (uv_async_init((uv_loop_t *)loop, (uv_async_t *)handle,
                      (uv_async_cb)(uintptr_t)callback) < 0) {
        drop_owned_handle(handle);
        free(handle);
        return MBJS_NewFloat64(ctx, 0);
    }
    return ptr_to_js(ctx, handle);
}

static MBJSValue y_async_send(MBJSContext *ctx, MBJSValueConst this_val, int argc, MBJSValueConst *argv)
{
    void *handle = NULL;

    if (js_ptr(ctx, argv[0], &handle) < 0)
        return MBJS_NewInt32(ctx, -1);
    return MBJS_NewInt32(ctx, uv_async_send((uv_async_t *)handle));
}

static MBJSValue y_close(MBJSContext *ctx, MBJSValueConst this_val, int argc, MBJSValueConst *argv)
{
    void *handle = NULL;

    if (js_ptr(ctx, argv[0], &handle) < 0)
        return MBJS_NewInt32(ctx, -1);
    if (is_owned_handle(handle))
        uv_close((uv_handle_t *)handle, owned_close_cb);
    else
        uv_close((uv_handle_t *)handle, NULL);
    return MBJS_NewInt32(ctx, 0);
}

static MBJSValue y_strerror(MBJSContext *ctx, MBJSValueConst this_val, int argc, MBJSValueConst *argv)
{
    int err = 0;
    const char *text;

    if (js_int(ctx, argv[0], &err) < 0)
        return rt.NewStringLen(ctx, "", 0);
    text = uv_strerror(err);
    return rt.NewStringLen(ctx, text ? text : "", text ? strlen(text) : 0);
}

static MBJSValue y_err_name(MBJSContext *ctx, MBJSValueConst this_val, int argc, MBJSValueConst *argv)
{
    int err = 0;
    const char *text;

    if (js_int(ctx, argv[0], &err) < 0)
        return rt.NewStringLen(ctx, "", 0);
    text = uv_err_name(err);
    return rt.NewStringLen(ctx, text ? text : "", text ? strlen(text) : 0);
}

static MBJSValue y_translate_sys_error(MBJSContext *ctx, MBJSValueConst this_val, int argc, MBJSValueConst *argv)
{
    int err = 0;

    if (js_int(ctx, argv[0], &err) < 0)
        return MBJS_NewInt32(ctx, -1);
    return MBJS_NewInt32(ctx, uv_translate_sys_error(err));
}

static MBJSValue y_update_time(MBJSContext *ctx, MBJSValueConst this_val, int argc, MBJSValueConst *argv)
{
    void *loop = NULL;

    if (js_ptr(ctx, argv[0], &loop) == 0)
        uv_update_time((uv_loop_t *)loop);
    return MBJS_UNDEFINED;
}

static MBJSValue y_now(MBJSContext *ctx, MBJSValueConst this_val, int argc, MBJSValueConst *argv)
{
    void *loop = NULL;

    if (js_ptr(ctx, argv[0], &loop) < 0)
        return MBJS_NewFloat64(ctx, 0);
    return MBJS_NewFloat64(ctx, (double)uv_now((const uv_loop_t *)loop));
}

static MBJSValue y_hrtime(MBJSContext *ctx, MBJSValueConst this_val, int argc, MBJSValueConst *argv)
{
    return MBJS_NewFloat64(ctx, (double)uv_hrtime());
}

static MBJSValue y_handle_size(MBJSContext *ctx, MBJSValueConst this_val, int argc, MBJSValueConst *argv)
{
    int type = 0;

    if (js_int(ctx, argv[0], &type) < 0)
        return MBJS_NewFloat64(ctx, 0);
    return MBJS_NewFloat64(ctx, (double)uv_handle_size(type));
}

static MBJSValue y_req_size(MBJSContext *ctx, MBJSValueConst this_val, int argc, MBJSValueConst *argv)
{
    int type = 0;

    if (js_int(ctx, argv[0], &type) < 0)
        return MBJS_NewFloat64(ctx, 0);
    return MBJS_NewFloat64(ctx, (double)uv_req_size(type));
}

static MBJSValue y_available(MBJSContext *ctx, MBJSValueConst this_val, int argc, MBJSValueConst *argv)
{
    char *name = NULL;
    YSymbol *symbol;
    int available = 0;

    if (argc > 0)
        name = js_cstr(ctx, argv[0]);
    symbol = find_symbol(name);
    if (symbol && symbol->fn)
        available = 1;
    free(name);
    return MBJS_NewInt32(ctx, available);
}

static MBJSValue y_symbol_count(MBJSContext *ctx, MBJSValueConst this_val, int argc, MBJSValueConst *argv)
{
    return MBJS_NewInt32(ctx, (int)(sizeof(symbols) / sizeof(symbols[0])));
}

static MBJSValue y_symbol_name(MBJSContext *ctx, MBJSValueConst this_val, int argc, MBJSValueConst *argv)
{
    int index = -1;
    size_t count = sizeof(symbols) / sizeof(symbols[0]);

    if (js_int(ctx, argv[0], &index) < 0 || index < 0 || (size_t)index >= count)
        return rt.NewStringLen(ctx, "", 0);
    return rt.NewStringLen(ctx, symbols[index].name, strlen(symbols[index].name));
}

static MBJSValue y_symbol_meta(MBJSContext *ctx, MBJSValueConst this_val, int argc, MBJSValueConst *argv)
{
    int index = -1;
    size_t count = sizeof(symbols) / sizeof(symbols[0]);
    char buf[256];

    if (js_int(ctx, argv[0], &index) < 0 || index < 0 || (size_t)index >= count)
        return rt.NewStringLen(ctx, "", 0);
    snprintf(buf, sizeof(buf), "%s|%c|%s|%u|%s",
             symbols[index].name, symbols[index].ret, symbols[index].args,
             (unsigned)symbols[index].nargs, symbols[index].fn ? "1" : "0");
    return rt.NewStringLen(ctx, buf, strlen(buf));
}

static MBJSValue y_symbols(MBJSContext *ctx, MBJSValueConst this_val, int argc, MBJSValueConst *argv)
{
    static char buf[65536];
    size_t used = 0;
    size_t i;

    append_text(buf, sizeof(buf), &used, "[");
    for (i = 0; i < sizeof(symbols) / sizeof(symbols[0]); i++) {
        append_text(buf, sizeof(buf), &used,
                    "%s{\"name\":\"%s\",\"ret\":\"%c\",\"args\":\"%s\",\"nargs\":%u,\"available\":%s}",
                    i ? "," : "", symbols[i].name, symbols[i].ret, symbols[i].args,
                    (unsigned)symbols[i].nargs, symbols[i].fn ? "true" : "false");
    }
    append_text(buf, sizeof(buf), &used, "]");
    return rt.NewStringLen(ctx, buf, used);
}

static MBJSValue y_invoke(MBJSContext *ctx, MBJSValueConst this_val, int argc, MBJSValueConst *argv)
{
    char *name = NULL;
    YSymbol *symbol;
    uintptr_t args[YUVA_MAX_ARGS];
    char *strings[YUVA_MAX_ARGS];
    int string_count = 0;
    uintptr_t result;
    size_t i;
    MBJSValue out;

    if (argc < 1)
        return rt.ThrowTypeError(ctx, "invoke requires a symbol name");
    name = js_cstr(ctx, argv[0]);
    symbol = find_symbol(name);
    free(name);
    if (!symbol)
        return rt.ThrowTypeError(ctx, "unknown libuv symbol");
    if (!symbol->fn)
        return rt.ThrowTypeError(ctx, "libuv symbol is unavailable");
    memset(args, 0, sizeof(args));
    memset(strings, 0, sizeof(strings));
    for (i = 0; i < symbol->nargs; i++) {
        MBJSValueConst value = argv[i + 1];
        if (symbol->args[i] == 's') {
            strings[string_count] = js_cstr(ctx, value);
            args[i] = (uintptr_t)strings[string_count];
            string_count++;
        } else {
            uint64_t number = 0;
            if (js_u64(ctx, value, &number) < 0)
                number = 0;
            args[i] = (uintptr_t)number;
        }
    }
    result = call_symbol(symbol, args);
    for (i = 0; i < (size_t)string_count; i++)
        free(strings[i]);
    switch (symbol->ret) {
    case 'i': out = MBJS_NewInt32(ctx, (int)(int32_t)result); break;
    case 'p': out = ptr_to_js(ctx, (void *)result); break;
    case 'u': out = MBJS_NewFloat64(ctx, (double)result); break;
    case 's': {
        const char *text = (const char *)(uintptr_t)result;
        out = rt.NewStringLen(ctx, text ? text : "", text ? strlen(text) : 0);
        break;
    }
    case 'v': out = MBJS_UNDEFINED; break;
    default: out = MBJS_NewFloat64(ctx, (double)result); break;
    }
    return out;
}

static MBJSValue y_alloc(MBJSContext *ctx, MBJSValueConst this_val, int argc, MBJSValueConst *argv)
{
    int size = 0;

    if (js_int(ctx, argv[0], &size) < 0 || size <= 0)
        return MBJS_NewFloat64(ctx, 0);
    return ptr_to_js(ctx, calloc(1, (size_t)size));
}

static MBJSValue y_free(MBJSContext *ctx, MBJSValueConst this_val, int argc, MBJSValueConst *argv)
{
    void *ptr = NULL;

    if (js_ptr(ctx, argv[0], &ptr) == 0)
        free(ptr);
    return MBJS_UNDEFINED;
}

static MBJSValue y_buf_alloc(MBJSContext *ctx, MBJSValueConst this_val, int argc, MBJSValueConst *argv)
{
    int size = 0;
    YBuf *buf;

    if (js_int(ctx, argv[0], &size) < 0 || size < 0)
        return MBJS_NewFloat64(ctx, 0);
    buf = (YBuf *)calloc(1, sizeof(YBuf));
    if (!buf)
        return MBJS_NewFloat64(ctx, 0);
    buf->base = size ? (char *)calloc(1, (size_t)size) : NULL;
    buf->len = (size_t)size;
    buf->data = buf->base;
    buf->owned = 1;
    return ptr_to_js(ctx, buf);
}

static MBJSValue y_buf_data(MBJSContext *ctx, MBJSValueConst this_val, int argc, MBJSValueConst *argv)
{
    void *ptr = NULL;
    YBuf *buf;

    if (js_ptr(ctx, argv[0], &ptr) < 0)
        return MBJS_NewFloat64(ctx, 0);
    buf = (YBuf *)ptr;
    return ptr_to_js(ctx, buf->base);
}

static MBJSValue y_buf_len(MBJSContext *ctx, MBJSValueConst this_val, int argc, MBJSValueConst *argv)
{
    void *ptr = NULL;
    YBuf *buf;

    if (js_ptr(ctx, argv[0], &ptr) < 0)
        return MBJS_NewFloat64(ctx, 0);
    buf = (YBuf *)ptr;
    return MBJS_NewFloat64(ctx, (double)buf->len);
}

static MBJSValue y_buf_set(MBJSContext *ctx, MBJSValueConst this_val, int argc, MBJSValueConst *argv)
{
    void *ptr = NULL;
    void *data = NULL;
    int len = 0;
    YBuf *buf;

    if (js_ptr(ctx, argv[0], &ptr) < 0 || js_ptr(ctx, argv[1], &data) < 0 ||
        js_int(ctx, argv[2], &len) < 0)
        return MBJS_NewInt32(ctx, -1);
    buf = (YBuf *)ptr;
    if (buf->owned && buf->data)
        free(buf->data);
    buf->base = (char *)data;
    buf->len = len < 0 ? 0 : (size_t)len;
    buf->data = data;
    buf->owned = 0;
    return MBJS_NewInt32(ctx, 0);
}

static MBJSValue y_buf_free(MBJSContext *ctx, MBJSValueConst this_val, int argc, MBJSValueConst *argv)
{
    void *ptr = NULL;
    YBuf *buf;

    if (js_ptr(ctx, argv[0], &ptr) < 0)
        return MBJS_UNDEFINED;
    buf = (YBuf *)ptr;
    if (buf->owned && buf->data)
        free(buf->data);
    free(buf);
    return MBJS_UNDEFINED;
}

static MBJSValue y_read_string(MBJSContext *ctx, MBJSValueConst this_val, int argc, MBJSValueConst *argv)
{
    void *ptr = NULL;
    const char *text;
    size_t max = 4096;
    size_t len = 0;

    if (js_ptr(ctx, argv[0], &ptr) < 0)
        return rt.NewStringLen(ctx, "", 0);
    if (argc > 1) {
        uint64_t limit = 0;
        if (js_u64(ctx, argv[1], &limit) == 0 && limit > 0)
            max = (size_t)limit;
    }
    text = (const char *)ptr;
    while (len < max && text[len])
        len++;
    return rt.NewStringLen(ctx, text, len);
}

static MBJSValue y_write_string(MBJSContext *ctx, MBJSValueConst this_val, int argc, MBJSValueConst *argv)
{
    void *ptr = NULL;
    char *text = NULL;
    uint64_t limit = 0;
    size_t len;
    size_t max;

    if (js_ptr(ctx, argv[0], &ptr) < 0)
        return MBJS_NewInt32(ctx, -1);
    text = js_cstr(ctx, argv[1]);
    if (!text)
        return MBJS_NewInt32(ctx, -1);
    len = strlen(text);
    max = 4096;
    if (argc > 2 && js_u64(ctx, argv[2], &limit) == 0 && limit > 0)
        max = (size_t)limit;
    if (len > max - 1)
        len = max - 1;
    memcpy(ptr, text, len);
    ((char *)ptr)[len] = 0;
    free(text);
    return MBJS_NewInt32(ctx, (int)len);
}

static MBJSValue y_read_double(MBJSContext *ctx, MBJSValueConst this_val, int argc, MBJSValueConst *argv)
{
    void *ptr = NULL;

    if (js_ptr(ctx, argv[0], &ptr) < 0)
        return MBJS_NewFloat64(ctx, 0);
    return MBJS_NewFloat64(ctx, *(double *)ptr);
}

static MBJSValue y_read_int(MBJSContext *ctx, MBJSValueConst this_val, int argc, MBJSValueConst *argv)
{
    void *ptr = NULL;

    if (js_ptr(ctx, argv[0], &ptr) < 0)
        return MBJS_NewInt32(ctx, 0);
    return MBJS_NewInt32(ctx, *(int *)ptr);
}

static MBJSValue y_read_uint(MBJSContext *ctx, MBJSValueConst this_val, int argc, MBJSValueConst *argv)
{
    void *ptr = NULL;

    if (js_ptr(ctx, argv[0], &ptr) < 0)
        return MBJS_NewFloat64(ctx, 0);
    return MBJS_NewFloat64(ctx, (double)*(size_t *)ptr);
}

static const MBJSCFunctionListEntry module_exports[] = {
    MBJS_CFUNC_DEF("load", 1, y_load),
    MBJS_CFUNC_DEF("isLoaded", 0, y_is_loaded),
    MBJS_CFUNC_DEF("libuvVersion", 0, y_version),
    MBJS_CFUNC_DEF("libuvVersionString", 0, y_version_string),
    MBJS_CFUNC_DEF("status", 0, y_status),
    MBJS_CFUNC_DEF("defaultLoop", 0, y_default_loop),
    MBJS_CFUNC_DEF("run", 2, y_run),
    MBJS_CFUNC_DEF("loopClose", 1, y_loop_close),
    MBJS_CFUNC_DEF("loopInit", 1, y_loop_init),
    MBJS_CFUNC_DEF("loopAlive", 1, y_loop_alive),
    MBJS_CFUNC_DEF("stop", 1, y_stop),
    MBJS_CFUNC_DEF("loopSize", 0, y_loop_size),
    MBJS_CFUNC_DEF("timerInit", 1, y_timer_init),
    MBJS_CFUNC_DEF("timerStart", 4, y_timer_start),
    MBJS_CFUNC_DEF("timerStop", 1, y_timer_stop),
    MBJS_CFUNC_DEF("pollInit", 3, y_poll_init),
    MBJS_CFUNC_DEF("pollInitSocket", 3, y_poll_init_socket),
    MBJS_CFUNC_DEF("pollStart", 3, y_poll_start),
    MBJS_CFUNC_DEF("pollStop", 1, y_poll_stop),
    MBJS_CFUNC_DEF("asyncInit", 2, y_async_init),
    MBJS_CFUNC_DEF("asyncSend", 1, y_async_send),
    MBJS_CFUNC_DEF("close", 1, y_close),
    MBJS_CFUNC_DEF("strerror", 1, y_strerror),
    MBJS_CFUNC_DEF("errName", 1, y_err_name),
    MBJS_CFUNC_DEF("translateSysError", 1, y_translate_sys_error),
    MBJS_CFUNC_DEF("updateTime", 1, y_update_time),
    MBJS_CFUNC_DEF("now", 1, y_now),
    MBJS_CFUNC_DEF("hrtime", 0, y_hrtime),
    MBJS_CFUNC_DEF("handleSize", 1, y_handle_size),
    MBJS_CFUNC_DEF("reqSize", 1, y_req_size),
    MBJS_CFUNC_DEF("available", 1, y_available),
    MBJS_CFUNC_DEF("symbolCount", 0, y_symbol_count),
    MBJS_CFUNC_DEF("symbolName", 1, y_symbol_name),
    MBJS_CFUNC_DEF("symbolMeta", 1, y_symbol_meta),
    MBJS_CFUNC_DEF("symbols", 0, y_symbols),
    MBJS_CFUNC_DEF("invoke", 8, y_invoke),
    MBJS_CFUNC_DEF("alloc", 1, y_alloc),
    MBJS_CFUNC_DEF("free", 1, y_free),
    MBJS_CFUNC_DEF("bufAlloc", 1, y_buf_alloc),
    MBJS_CFUNC_DEF("bufData", 1, y_buf_data),
    MBJS_CFUNC_DEF("bufLen", 1, y_buf_len),
    MBJS_CFUNC_DEF("bufSet", 3, y_buf_set),
    MBJS_CFUNC_DEF("bufFree", 1, y_buf_free),
    MBJS_CFUNC_DEF("readString", 2, y_read_string),
    MBJS_CFUNC_DEF("writeString", 3, y_write_string),
    MBJS_CFUNC_DEF("readDouble", 1, y_read_double),
    MBJS_CFUNC_DEF("readInt", 1, y_read_int),
    MBJS_CFUNC_DEF("readUInt", 1, y_read_uint)
};

static int module_init(MBJSContext *ctx, MBJSModuleDef *module)
{
    return rt.SetModuleExportList(ctx, module, module_exports,
                                  (int)(sizeof(module_exports) / sizeof(module_exports[0])));
}

MBJSModuleDef *mbjs_init_module(MBJSContext *ctx, const char *module_name)
{
    MBJSModuleDef *module;

    if (mbjs_runtime_resolve(&rt)) {
        rt.ThrowTypeError(ctx, "mochiyuva: MBJS runtime ABI unavailable");
        return NULL;
    }
    module = rt.NewCModule(ctx, module_name ? module_name : "mochiyuva", module_init);
    if (!module)
        return NULL;
    rt.AddModuleExportList(ctx, module, module_exports,
                           (int)(sizeof(module_exports) / sizeof(module_exports[0])));
    return module;
}
