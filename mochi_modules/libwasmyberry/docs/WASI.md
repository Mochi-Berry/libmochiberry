# WASI preview1 shim

Modul `wasi_snapshot_preview1` dan alias `wasi_unstable` ditangani langsung oleh runtime (tanpa file `.wasm` host). Preopen didaftarkan lewat C ABI atau CLI.

## Mengaktifkan preopen

```c
void *rt = wasmy_runtime_new(mod);
wasmy_add_preopen(rt, "/", ".");          /* guest "/" -> direktori kerja host */
wasmy_add_preopen(rt, "/data", "C:/tmp/data");
wasmy_instantiate(rt);
```

```sh
wasmyberry --preopen /=. --preopen /data=D:/tmp/data prog.wasm run
```

- fd preopen mulai dari 3 (0/1/2 = stdin/stdout/stderr).
- Satu preopen bisa dipakai berulang; `fd_prestat_get` / `fd_prestat_dir_name` mengekspos nama guest.

## Fungsi yang didukung

### Standard I/O & file
| Fungsi | Catatan |
|---|---|
| `fd_write`, `fd_read` | stdio dan file; fd stdout/stderr jalan menulis ke stdout/stderr host. |
| `fd_close` | Menutup file/dir/preopen; fd tertutup mengembalikan `EBADF`. |
| `fd_seek`, `fd_tell` | File: whence SET/CUR/END (`i64` offset) dan posisi `u64`. Stdio: `ESPIPE`. |
| `fd_pread`, `fd_pwrite` | Baca/tulis pada offset tanpa mengubah posisi file (cursor dipulihkan di Windows). |
| `fd_sync`, `fd_datasync` | Flush file; stdio/dir sukses. |
| `fd_fdstat_get` | 24 byte: filetype (2=char device, 3=dir, 4=regular), flags append, rights. |
| `fd_fdstat_set_flags` | Mendukung flag APPEND (bit 0). |
| `fd_fdstat_set_rights` | No-op (selalu sukses untuk fd valid). |
| `fd_filestat_get` | 64 byte: filetype, nlink, size, atim/mtim/ctim (ns). |
| `fd_filestat_set_size` | Truncate/extend file. |
| `fd_filestat_set_times` | Flag ATIM/ATIM_NOW/MTIM/MTIM_NOW. |
| `fd_prestat_get`, `fd_prestat_dir_name` | Metadata nama preopen. |
| `fd_readdir` | Entri diurutkan berdasarkan nama; `d_next` cookie stabil untuk pagination; record terakhir boleh terpotong. |
| `fd_advise`, `fd_allocate` | No-op sukses. |

### Filesystem ber-sandbox
| Fungsi | Catatan |
|---|---|
| `path_open` | `oflags`: CREAT(1), DIRECTORY(2), EXCL(4), TRUNC(8); `fdflags`: APPEND(1); rights FD_READ/FD_WRITE/FD_FILESTAT_SET_SIZE/FD_FILESTAT_SET_TIMES. **Tidak** membuat direktori (gunakan `path_create_directory`); gabungan CREAT+DIRECTORY pada path yang belum ada mengembalikan `ENOENT`. |
| `path_filestat_get` | Stat path relatif terhadap dirfd. |
| `path_create_directory`, `path_remove_directory` | Buat/hapus direktori. |
| `path_unlink_file` | Hapus file/symlink. |
| `path_rename` | Rename dalam **dirfd yang sama**; beda dirfd mengembalikan `EXDEV` (75). |
| `path_symlink`, `path_readlink` | Symlink target juga dibatasi di dalam sandbox (absolut/`..` ditolak). Membuat symlink di Windows butuh hak istimewa; tanpa itu mengembalikan `EPERM`/`EACCES`. |

### Proses, argumen, lingkungan, waktu, acak
| Fungsi | Catatan |
|---|---|
| `args_sizes_get`, `args_get` | Dari `wasmy_set_args` / CLI. |
| `environ_sizes_get`, `environ_get` | Dari `wasmy_set_env`. |
| `clock_res_get`, `clock_time_get` | Resolusi 1 µs; waktu dari `std.time.nanoTimestamp()` (ns). |
| `random_get` | `std.crypto.random` (CSPRNG). |
| `proc_exit` | Graceful: set `wasmy_exited=1`, `wasmy_exit_code=code`; `wasmy_call` mengembalikan 0. |
| `sched_yield` | No-op sukses. |

Fungsi WASI lain yang belum diimplementasi (mis. `path_link`, `poll_oneoff`, `sock_*`) mengembalikan `ENOSYS` (52), bukan trap.

## Sandbox path

`resolveGuestPath()` menolak sebelum menyentuh host filesystem:

- path kosong → `EINVAL` (28)
- path absolut (`/…` atau `\…`) → `ENOTCAPABLE` (76)
- komponen `..` → `ENOTCAPABLE` (76)
- byte NUL → `EINVAL` (28)
- karakter `:` (mis. `C:foo`, ADS Windows) → `ENOTCAPABLE` (76)

Operasi dilakukan relatif terhadap handle `std.fs.Dir` milik dirfd (bukan join string bebas), sehingga preopen menjadi akar sandbox.

## Kode errno WASI yang dipakai

| Errno | Nilai | Kapan |
|---|---|---|
| `ESUCCESS` | 0 | sukses |
| `EACCES` | 2 | izin ditolak |
| `EBADF` | 8 | fd tidak valid/tertutup |
| `EEXIST` | 20 | sudah ada (EXCL, mkdir) |
| `EFAULT` | 21 | pointer guest di luar memory |
| `EINVAL` | 28 | argumen tidak valid |
| `EIO` | 29 | error host lain |
| `EISDIR` | 31 | operasi file pada direktori |
| `ENOENT` | 44 | tidak ditemukan |
| `ENOMEM` | 48 | kehabisan memori |
| `ENOSPC` | 51 | disk penuh |
| `ENOSYS` | 52 | fungsi dikenal tapi belum didukung |
| `ENOTDIR` | 54 | bukan direktori |
| `ENOTEMPTY` | 55 | direktori tidak kosong |
| `EPERM` | 63 | operasi tidak diizinkan (mis. symlink Windows) |
| `EROFS` | 69 | read-only filesystem |
| `ESPIPE` | 70 | seek pada stdio |
| `EXDEV` | 75 | rename lintas dirfd |
| `ENOTCAPABLE` | 76 | path keluar sandbox |

## Catatan platform
- Windows: `fd_filestat_set_times`/`fd_filestat_set_size` membutuhkan handle dengan akses tulis; `path_open` membuka file `read_write` bila rights menyertakan `FD_FILESTAT_SET_SIZE/TIMES`.
- `Dir.statFile` di Windows tidak bisa menstat direktori; helper `statGuest()` membuka direktori dan memakai `Dir.stat()`.
- `fd_readdir` membutuhkan `Dir.openDir(..., .{ .iterate = true })` di Windows.
