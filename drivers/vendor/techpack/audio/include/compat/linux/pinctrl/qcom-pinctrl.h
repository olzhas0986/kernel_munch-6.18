#ifndef __LINUX_PINCTRL_MSM_H__
#define __LINUX_PINCTRL_MSM_H__
static inline int msm_gpio_mpm_wake_set(unsigned int gpio, bool enable) { return 0; }
static inline int msm_qup_write(u32 mode, u32 val) { return 0; }
#endif
