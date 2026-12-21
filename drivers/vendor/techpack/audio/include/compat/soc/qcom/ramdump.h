#ifndef _RAMDUMP_HEADER
#define _RAMDUMP_HEADER
struct ramdump_segment { char *name; unsigned long address; void *v_address; unsigned long size; };
static inline void *create_ramdump_device(const char *n, void *d) { return NULL; }
static inline void destroy_ramdump_device(void *d) { }
static inline int do_ramdump(void *h, struct ramdump_segment *s, int n) { return -ENODEV; }
static inline int do_elf_ramdump(void *h, struct ramdump_segment *s, int n) { return -ENODEV; }
#endif
