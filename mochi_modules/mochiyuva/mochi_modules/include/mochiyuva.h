#ifndef MOCHIYUVA_H
#define MOCHIYUVA_H

#define MOCHIYUVA_VERSION "0.2.0"
#define MOCHIYUVA_ABI_VERSION "MBC1"

int mochiyuva_libuv_loaded(void);
unsigned int mochiyuva_libuv_version(void);
const char *mochiyuva_libuv_error(void);

#endif
