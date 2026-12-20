#ifndef __KERN_SCHEDULE_SCHED_RR_H__
#define __KERN_SCHEDULE_SCHED_RR_H__

#include <sched.h>

extern struct sched_class default_sched_class;
extern struct sched_class stride_sched_class;

// ---- Challenge 1：其他基本调度算法（定义在 other_sched.c）----
extern struct sched_class fifo_sched_class;
extern struct sched_class sjf_sched_class;
extern struct sched_class prio_sched_class;
extern struct sched_class mlfq_sched_class;

// 编译期选择调度类：make DEFS+=-DUSE_SCHED_FIFO（可选 FIFO / SJF / PRIO / MLFQ / RR / STRIDE）。
// 没有定义任何 USE_SCHED_* 宏时原样返回 dflt，对默认行为没有影响。
struct sched_class *sched_class_override(struct sched_class *dflt);

#endif /* !__KERN_SCHEDULE_SCHED_RR_H__ */
