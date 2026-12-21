#include <defs.h>
#include <list.h>
#include <proc.h>
#include <assert.h>
#include <default_sched.h>
#include <stdio.h>

//lab6 function3 2411570 Stride 调度类
// 数据结构约定：
//   rq->lab6_run_pool   : 斜堆（最小堆）的根，stride 最小的进程在堆顶；队列为空时为 NULL
//   proc->lab6_run_pool : 进程在斜堆里的节点
//   proc->lab6_stride   : 进程当前的 stride（uint32_t，允许回绕）
//   proc->lab6_priority : 优先级，越大获得的 CPU 份额越多；0 表示还没有设置，按 1 处理
//   proc->time_slice    : 剩余时间片，由 proc_tick 每个时钟节拍减 1
//   rq->proc_num        : 队列中的进程数，必须始终等于堆中的节点数

// BIG_STRIDE 取 0x7FFFFFFF（int32_t 的最大值）。每次调度只给 stride 加 BIG_STRIDE / priority，
// 步长最大不超过 BIG_STRIDE，所以队列里任意两个进程的 stride 之差都小于 2^31，
// 用有符号数做差就能在 uint32_t 回绕之后仍然得到正确的大小关系。
#define BIG_STRIDE 0x7FFFFFFF

// proc_stride_comp_f - 斜堆的比较函数：a 的 stride 小返回 -1，相等返回 0，大返回 1
// 必须先做无符号减法再转成 int32_t，不能直接比较两个 uint32_t，否则回绕后顺序会反
static int
proc_stride_comp_f(void *a, void *b)
{
    struct proc_struct *p = le2proc(a, lab6_run_pool);
    struct proc_struct *q = le2proc(b, lab6_run_pool);
    int32_t c = p->lab6_stride - q->lab6_stride;
    if (c > 0)
        return 1;
    else if (c == 0)
        return 0;
    else
        return -1;
}

// stride_init - 初始化运行队列：空堆、0 个进程、设置时间片上限
static void
stride_init(struct run_queue *rq)
{
    list_init(&(rq->run_list)); // Stride 不用链表，这里只是保持成空链表
    rq->lab6_run_pool = NULL;
    rq->proc_num = 0;
    rq->max_time_slice = MAX_TIME_SLICE; // 不依赖调用者是否事先设置
}

// stride_enqueue - 把进程插入斜堆，并保证时间片在 [1, max_time_slice] 内
static void
stride_enqueue(struct run_queue *rq, struct proc_struct *proc)
{
    assert(proc->rq == NULL); // 防止重复入队：已经在某个队列里的进程不能再次插入
    rq->lab6_run_pool = skew_heap_insert(rq->lab6_run_pool, &(proc->lab6_run_pool), proc_stride_comp_f);
    // 时间片为 0（刚创建或刚用完）或比上限还大（异常值）时重新装满，yield 回来还有剩余的保持原值
    if (proc->time_slice == 0 || proc->time_slice > rq->max_time_slice)
    {
        proc->time_slice = rq->max_time_slice;
    }
    proc->rq = rq;
    rq->proc_num++;
}

// stride_dequeue - 把进程从斜堆中摘除，并把堆节点恢复成空节点，便于之后再次入队
static void
stride_dequeue(struct run_queue *rq, struct proc_struct *proc)
{
    assert(proc->rq == rq && rq->proc_num > 0); // 必须确实在这个队列里
    rq->lab6_run_pool = skew_heap_remove(rq->lab6_run_pool, &(proc->lab6_run_pool), proc_stride_comp_f);
    skew_heap_init(&(proc->lab6_run_pool));
    proc->rq = NULL;
    rq->proc_num--;
}

// stride_pick_next - 返回堆顶（stride 最小）的进程，并把它的 stride 加上步长；队列为空返回 NULL
// 这里只"看"堆顶，不摘除，摘除由 schedule() 随后调用的 dequeue 完成。
// stride 在这里更新是安全的：skew_heap_remove 只用被删节点的 parent/left/right，不会再比较它的 stride。
static struct proc_struct *
stride_pick_next(struct run_queue *rq)
{
    if (rq->lab6_run_pool == NULL)
    {
        return NULL;
    }
    struct proc_struct *p = le2proc(rq->lab6_run_pool, lab6_run_pool);
    if (p->lab6_priority == 0)
    {
        p->lab6_stride += BIG_STRIDE; // 优先级还没设置，按 1 处理，同时避免除以 0
    }
    else
    {
        p->lab6_stride += BIG_STRIDE / p->lab6_priority;
    }
    return p;
}

// stride_proc_tick - 每个时钟节拍消耗当前进程一个时间片，用完则请求重新调度
// 注意：idleproc 由 sched_class_proc_tick() 在框架层单独处理，不会进入这里
static void
stride_proc_tick(struct run_queue *rq, struct proc_struct *proc)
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

struct sched_class stride_sched_class = {
    .name = "stride_scheduler",
    .init = stride_init,
    .enqueue = stride_enqueue,
    .dequeue = stride_dequeue,
    .pick_next = stride_pick_next,
    .proc_tick = stride_proc_tick,
};
