#include <defs.h>
#include <list.h>
#include <proc.h>
#include <assert.h>
#include <default_sched.h>

// ============================================================================
// Challenge 1：在 ucore 调度器框架上实现 FIFO / SJF / 静态优先级 / MLFQ
//
// 关于“进程提示值”：内核并不知道进程要跑多久，所以约定用户进程通过
// lab6_setpriority(x) 把 x 写进 proc->lab6_priority，各算法的解释如下：
//   FIFO : 不使用
//   SJF  : x = 预估运行时间（越小越短越先调度）
//   PRIO : x = 优先级（越大越先调度）
//   MLFQ : 不使用；用 proc->lab6_stride 存放“当前所在队列层级”（只有 Stride 算法才用到该字段）
// lab6_priority == 0 表示进程还没有声明过提示值（刚 fork 出来、尚未运行），
// SJF/PRIO 约定“未声明者优先”，让它先跑一小段完成声明，之后才能按真实提示值排序。
// ============================================================================

// ---------------------------------------------------------------------------
// 公共辅助：以 rq->run_list 为队列的链表操作（FIFO / SJF / PRIO 共用）
// ---------------------------------------------------------------------------
static void
list_rq_init(struct run_queue *rq)
{
    list_init(&(rq->run_list));
    rq->proc_num = 0;
    rq->max_time_slice = MAX_TIME_SLICE;
}

static void
list_rq_enqueue(struct run_queue *rq, struct proc_struct *proc)
{
    assert(list_empty(&(proc->run_link)));
    list_add_before(&(rq->run_list), &(proc->run_link)); // 队尾：同等条件下先来先服务
    if (proc->time_slice == 0 || proc->time_slice > rq->max_time_slice)
    {
        proc->time_slice = rq->max_time_slice;
    }
    proc->rq = rq;
    rq->proc_num++;
}

static void
list_rq_dequeue(struct run_queue *rq, struct proc_struct *proc)
{
    assert(!list_empty(&(proc->run_link)) && proc->rq == rq);
    list_del_init(&(proc->run_link));
    proc->rq = NULL;
    rq->proc_num--;
}

static struct proc_struct *
list_rq_head(struct run_queue *rq)
{
    list_entry_t *le = list_next(&(rq->run_list));
    return (le != &(rq->run_list)) ? le2proc(le, run_link) : NULL;
}

// 时间片递减，耗尽则请求重新调度（抢占式算法共用）
static void
slice_tick(struct proc_struct *proc)
{
    if (proc->time_slice > 0)
    {
        proc->time_slice--;
    }
    if (proc->time_slice == 0)
    {
        proc->need_resched = 1;
    }
}

// ---------------------------------------------------------------------------
// 1. FIFO（先来先服务，非抢占）
//    proc_tick 什么都不做：进程只有在退出 / 阻塞 / 主动 yield 时才让出 CPU。
// ---------------------------------------------------------------------------
static void
FIFO_proc_tick(struct run_queue *rq, struct proc_struct *proc)
{
    // 非抢占：时钟节拍不消耗时间片，也不置 need_resched
}

struct sched_class fifo_sched_class = {
    .name = "FIFO_scheduler",
    .init = list_rq_init,
    .enqueue = list_rq_enqueue,
    .dequeue = list_rq_dequeue,
    .pick_next = list_rq_head,
    .proc_tick = FIFO_proc_tick,
};

// ---------------------------------------------------------------------------
// 2. SJF（最短作业优先，非抢占）
//    pick_next 线性扫描，选 lab6_priority（预估运行时间）最小者；
//    0（未声明）视为最小，相同时取最靠前者（先来先服务）。
// ---------------------------------------------------------------------------
static struct proc_struct *
SJF_pick_next(struct run_queue *rq)
{
    list_entry_t *le, *head = &(rq->run_list);
    struct proc_struct *best = NULL;
    for (le = list_next(head); le != head; le = list_next(le))
    {
        struct proc_struct *p = le2proc(le, run_link);
        if (best == NULL || p->lab6_priority < best->lab6_priority)
        {
            best = p; // 严格小于才替换，保证同值时先入队者优先
        }
    }
    return best;
}

struct sched_class sjf_sched_class = {
    .name = "SJF_scheduler",
    .init = list_rq_init,
    .enqueue = list_rq_enqueue,
    .dequeue = list_rq_dequeue,
    .pick_next = SJF_pick_next,
    .proc_tick = FIFO_proc_tick, // 非抢占
};

// ---------------------------------------------------------------------------
// 3. 静态优先级（抢占：时间片到期后重新选择；同优先级之间轮转）
//    lab6_priority 越大越优先；0（未声明）视为最高，先完成声明。
//    注意：没有老化机制，低优先级进程在高优先级进程不断运行时会饥饿。
// ---------------------------------------------------------------------------
static struct proc_struct *
PRIO_pick_next(struct run_queue *rq)
{
    list_entry_t *le, *head = &(rq->run_list);
    struct proc_struct *best = NULL;
    for (le = list_next(head); le != head; le = list_next(le))
    {
        struct proc_struct *p = le2proc(le, run_link);
        if (best == NULL)
        {
            best = p;
        }
        else if (best->lab6_priority != 0 &&
                 (p->lab6_priority == 0 || p->lab6_priority > best->lab6_priority))
        {
            best = p;
        }
    }
    return best;
}

static void
PRIO_proc_tick(struct run_queue *rq, struct proc_struct *proc)
{
    slice_tick(proc);
}

struct sched_class prio_sched_class = {
    .name = "priority_scheduler",
    .init = list_rq_init,
    .enqueue = list_rq_enqueue,
    .dequeue = list_rq_dequeue,
    .pick_next = PRIO_pick_next,
    .proc_tick = PRIO_proc_tick,
};

// ---------------------------------------------------------------------------
// 4. MLFQ（多级反馈队列）
//    3 层队列，层级越低优先级越高；各层时间片 2/4/8 个 tick（1 tick = 10ms）。
//    - 新进程进入第 0 层；
//    - 用完整个时间片 -> 降一层；时间片没用完就让出（yield/阻塞）-> 留在原层；
//    - 每 MLFQ_BOOST_TICKS 个 tick 把所有进程提升回第 0 层，防止饥饿。
//    层级存放在 proc->lab6_stride 中。
// ---------------------------------------------------------------------------
#define MLFQ_LEVELS 3
#define MLFQ_BOOST_TICKS 100

static list_entry_t mlfq_queue[MLFQ_LEVELS];
static const int mlfq_slice[MLFQ_LEVELS] = {2, 4, 8};
static unsigned int mlfq_ticks;

static void
MLFQ_init(struct run_queue *rq)
{
    int i;
    list_init(&(rq->run_list)); // 不使用，仅保持字段有效
    for (i = 0; i < MLFQ_LEVELS; i++)
    {
        list_init(&mlfq_queue[i]);
    }
    rq->proc_num = 0;
    rq->max_time_slice = MAX_TIME_SLICE;
    mlfq_ticks = 0;
}

static void
MLFQ_enqueue(struct run_queue *rq, struct proc_struct *proc)
{
    assert(list_empty(&(proc->run_link)));
    if (proc->lab6_stride >= MLFQ_LEVELS)
    {
        proc->lab6_stride = MLFQ_LEVELS - 1;
    }
    list_add_before(&mlfq_queue[proc->lab6_stride], &(proc->run_link));
    if (proc->time_slice == 0 || proc->time_slice > mlfq_slice[proc->lab6_stride])
    {
        proc->time_slice = mlfq_slice[proc->lab6_stride];
    }
    proc->rq = rq;
    rq->proc_num++;
}

static struct proc_struct *
MLFQ_pick_next(struct run_queue *rq)
{
    int i;
    for (i = 0; i < MLFQ_LEVELS; i++)
    {
        list_entry_t *le = list_next(&mlfq_queue[i]);
        if (le != &mlfq_queue[i])
        {
            return le2proc(le, run_link);
        }
    }
    return NULL;
}

static void
MLFQ_proc_tick(struct run_queue *rq, struct proc_struct *proc)
{
    // 周期性提升：把低层队列的进程全部挪回第 0 层
    if (++mlfq_ticks % MLFQ_BOOST_TICKS == 0)
    {
        int i;
        for (i = 1; i < MLFQ_LEVELS; i++)
        {
            while (!list_empty(&mlfq_queue[i]))
            {
                struct proc_struct *p = le2proc(list_next(&mlfq_queue[i]), run_link);
                list_del_init(&(p->run_link));
                p->lab6_stride = 0;
                p->time_slice = mlfq_slice[0];
                list_add_before(&mlfq_queue[0], &(p->run_link));
            }
        }
        proc->lab6_stride = 0; // 正在运行的进程也提升
    }
    if (proc->time_slice > 0)
    {
        proc->time_slice--;
    }
    if (proc->time_slice == 0)
    {
        proc->need_resched = 1;
        if (proc->lab6_stride < MLFQ_LEVELS - 1)
        {
            proc->lab6_stride++; // 用完整个时间片：降级（随后 schedule() 的 enqueue 会按新层级入队并换新时间片）
        }
    }
}

struct sched_class mlfq_sched_class = {
    .name = "MLFQ_scheduler",
    .init = MLFQ_init,
    .enqueue = MLFQ_enqueue,
    .dequeue = list_rq_dequeue,
    .pick_next = MLFQ_pick_next,
    .proc_tick = MLFQ_proc_tick,
};

// ---------------------------------------------------------------------------
// 编译期选择：make DEFS+=-DUSE_SCHED_FIFO 之类。供 sched_init() 调用。
// ---------------------------------------------------------------------------
struct sched_class *
sched_class_override(struct sched_class *dflt)
{
#if defined(USE_SCHED_FIFO)
    return &fifo_sched_class;
#elif defined(USE_SCHED_SJF)
    return &sjf_sched_class;
#elif defined(USE_SCHED_PRIO)
    return &prio_sched_class;
#elif defined(USE_SCHED_MLFQ)
    return &mlfq_sched_class;
#elif defined(USE_SCHED_RR)
    return &default_sched_class;
#elif defined(USE_SCHED_STRIDE)
    return &stride_sched_class;
#else
    return dflt;
#endif
}
