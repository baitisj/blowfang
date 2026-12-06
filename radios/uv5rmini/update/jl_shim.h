/* SPDX-License-Identifier: MIT
 * What JieLi's BR23 update library (update.a, Apache-2.0, fw-AC63_BT_SDK fdc018d) needs from
 * the image on the cable-update path. The prototypes are the library's own: update.a is LLVM
 * bitcode, and these are its `declare` lines (clang -S -emit-llvm -x ir). */
#ifndef JL_SHIM_H
#define JL_SHIM_H
#include <stdint.h>
#include <stddef.h>

uint16_t CRC16(const void *p, uint32_t len);
int  boot_info_get_sfc_base_addr(void);
int  clk_get(const char *name);
void clr_wdt(void);
void wdt_clear(void);
void cpu_assert_debug();
int  gpio_set_pull_down(uint32_t gpio, int on);
int  gpio_set_pull_up(uint32_t gpio, int on);
void log_print(int level, const char *tag, const char *fmt, ...);
int  printf(const char *fmt, ...);
int  norflash_origin_read(void *buf, uint32_t addr, uint32_t len);
uint8_t sfc_erase(int cmd, uint32_t addr);
void os_time_dly(int ticks);
void p33_soft_reset(void);
void *memcpy(void *d, const void *s, size_t n);
int  memcmp(const void *a, const void *b, size_t n);
void *memset(void *d, int c, size_t n);
size_t strlen(const char *s);
void *malloc(uint32_t n);
void *zalloc(uint32_t n);
void free(void *p);
extern const int config_asser;
extern const uint8_t log_tag_const_i_UPDATE;
extern const uint8_t log_tag_const_e_UPDATE;

#endif
