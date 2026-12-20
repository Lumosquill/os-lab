#include <defs.h>
#include <list.h>
#include <proc.h>
#include <assert.h>
#include <default_sched.h>

//lab6 function2 Round Robin 调度类
//
// 数据结构约定：
//   rq->run_list   : 带哨兵头的双向循环链表，队首 = 下一个被选中的进程，队尾 = 刚入队的进程
//   proc->run_link : 进程挂在 run_list 上的节点；不在队列中时必须是“自环”状态（list_init / list_del_init）
//   proc->rq       : 进程当前所属的运行队列；不在队列中时为 NULL
//   rq->proc_num   : 队列中的进程数，必须始终等于链表中的节点数
//   proc->time_slice : 进程剩余时间片，由 proc_tick 每个时钟节拍减 1

// RR_init - 初始化运行队列：空链表、0 个进程、设置时间片上限
static void
RR_init(struct run_queue *rq)
{
    list_init(&(rq->run_list));
    rq->proc_num = 0;
    rq->max_time_slice = MAX_TIME_SLICE; // 不依赖调用者是否事先设置
}

// RR_enqueue - 把进程放到队尾，保证先来先服务的轮转顺序
static void
RR_enqueue(struct run_queue *rq, struct proc_struct *proc)
{
    assert(list_empty(&(proc->run_link))); // 防止重复入队：已经在链表里的节点不能再次插入
    list_add_before(&(rq->run_list), &(proc->run_link)); // 插到哨兵之前 == 队尾
    // 时间片为 0（刚创建或刚用完）或比上限还大（异常值）时，重新装满
    if (proc->time_slice == 0 || proc->time_slice > rq->max_time_slice)
    {
        proc->time_slice = rq->max_time_slice;
    }
    proc->rq = rq;
    rq->proc_num++;
}

// RR_dequeue - 把进程从队列中摘除，并把节点恢复为“自环”，便于之后再次入队
static void
RR_dequeue(struct run_queue *rq, struct proc_struct *proc)
{
    assert(!list_empty(&(proc->run_link)) && proc->rq == rq); // 必须确实在这个队列里
    list_del_init(&(proc->run_link));
    proc->rq = NULL;
    rq->proc_num--;
}

// RR_pick_next - 返回队首进程但不摘除（摘除由 schedule() 调用 dequeue 完成）；队列为空返回 NULL
static struct proc_struct *
RR_pick_next(struct run_queue *rq)
{
    list_entry_t *le = list_next(&(rq->run_list));
    if (le != &(rq->run_list))
    {
        return le2proc(le, run_link);
    }
    return NULL;
}

// RR_proc_tick - 每个时钟节拍消耗当前进程一个时间片，用完则请求重新调度
// 注意：idleproc 由 sched_class_proc_tick() 在框架层单独处理，不会进入这里
static void
RR_proc_tick(struct run_queue *rq, struct proc_struct *proc)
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

struct sched_class default_sched_class = {
    .name = "RR_scheduler",
    .init = RR_init,
    .enqueue = RR_enqueue,
    .dequeue = RR_dequeue,
    .pick_next = RR_pick_next,
    .proc_tick = RR_proc_tick,
};
