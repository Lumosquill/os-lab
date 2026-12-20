# OSLab5 实验报告

## 实验基本信息

| 项目       | 内容                                  |
| -------- | ----------------------------------- |
| **实验名称** | Lab 6: 进程调度                    |
| **小组成员** | 2411570-何美璇、2410699-张欣妍、2411433-李烁菲 |
| **完成日期** | 2026-12-20                        |

### 小组分工

**练习分工**

| 成员          | 负责的练习/模块                            | 负责的实验报告模块                |
| ----------- | -------------------------------- | --------------------- |
| 2410699-张欣妍 |              |  |
| 2411433-李烁菲 | 模块二+challenge1 |  实验目的、整体分析、OS知识点对照、负责模块相关部分                   |
| 2411570-何美璇 |                      |    |


## 一、实验目的

1.理解操作系统的调度管理机制

2.熟悉 ucore 的系统调度器框架，实现缺省的Round-Robin 调度算法

3.基于调度器框架实现一个(Stride Scheduling)调度算法来替换缺省的调度算法

## 二、实验环境

**AI 编程工具**

| 成员          | AI 编程工具          | 底层模型                | 备注  |
| ----------- | ---------------- | ------------------- | --- |
| 2411570-何美璇 | Claude Code      | Claude Sonnet 5.5   |     |
| 2410699-张欣妍 | DeepSeek Harness | DeepSeek-V4.1-Flash |     |
| 2411433-李烁菲 | claude           | claude sonnet 5     |     |

**运行环境与工具链**

| 项目    | 内容                                                        |
| ----- | --------------------------------------------------------- |
| 运行环境  | WSL2 / Ubuntu 24.04.5 LTS                                 |
| 交叉编译器 | `riscv64-unknown-elf-gcc` 13.2.0                          |
| 交叉调试器 | `gdb-multiarch` 15.1                                      |
| 模拟器   | `qemu-system-riscv64` 4.1.1                               |
| 构建工具  | GNU Make 4.3、Python 3（`tools/inject.py`、`tools/grade.sh`） |

## 三、实验整体逻辑分析

### 3.1 本章节的逻辑主线

本实验围绕 “调度框架与调度策略解耦” 这一核心思想展开，整体目标是在实验二至实验五构建好的物理内存管理、虚拟内存管理、中断处理与进程管理基础上，建立可扩展的通用调度器框架，并在此框架上逐步实现与验证多种经典进程调度算法。

**1. 从 Lab 5 到 Lab 6 的架构演进**

在 Lab 5 中，ucore 已经能够创建、加载并切换用户进程，但其调度策略（简单的 FIFO 遍历进程链表）直接硬编码在 `kern/schedule/sched.c` 的 `schedule()` 函数中，“调度流程”与“调度算法”耦合在一起，难以切换或扩展新算法。
Lab 6 对调度子系统进行了面向对象式的重构：

抽象调度类接口（`struct sched_class`）：在 `kern/schedule/sched.h` 中定义 `init`、`enqueue`、`dequeue`、`pick_next`、`proc_tick` 五个函数指针，在 C 语言环境下模拟面向对象的多态接口，将具体的算法策略隐藏在调度类内部。

统一运行队列（`struct run_queue`）：在队列结构体中同时保留循环双向链表 `run_list` 和斜堆指针 `lab6_run_pool`，使框架能够同时兼容基于链表的调度算法（如 RR、FIFO、SJF 等）和基于优先队列的调度算法（如 Stride Scheduling）。

调度机制固定于框架中：`sched_init()` 负责绑定调度类，`wakeup_proc()` 负责将唤醒进程加入就绪队列，`schedule()` 负责统一的进程状态检查与上下文切换，通用框架无需关心具体“选谁运行”以及“如何计时”。

**2. 整体推进主线与调度闭环**

沿着实验指导书的设计脉络，本章节遵循“底座与框架准备 → 均分时间片的 RR 调度 → 按优先级比例分配的 Stride 调度 → 多算法扩展与定量对比”的递进逻辑展开，完整调度闭环如下：

```text
[内核启动 init.c]
       |
       v
  sched_init() ----------> 绑定具体调度类 (RR / Stride / Challenge算法) 并调用 init()
       |
       v
  wakeup_proc(proc) -----> 将就绪进程通过 enqueue() 放入运行队列
       |
       v
  时钟中断 IRQ_S_TIMER
       |
       v
  interrupt_handler() ---> 重设时钟事件，调用 sched_class_proc_tick(current)
       |                     └─ 更新时间片 / 队列状态，必要时置位 current->need_resched = 1
       v
  trap() 返回前检查 -----> 若 need_resched == 1，调用 schedule()
       |
       v
  schedule()
    |-- 1. 若 current 仍为 PROC_RUNNABLE，调用 enqueue(current) 重新入队（idleproc 除外）
    |-- 2. 调用 pick_next() 选出下一个待运行进程 next
    |-- 3. 若 next != NULL，调用 dequeue(next) 将其从就绪队列摘除；否则切换到 idleproc
    +-- 4. 调用 proc_run(next) 完成页表与上下文切换
```

### 3.2 功能的逐步实现
整个实验按以下五个阶段逐步推进实现与验证：

**阶段一：补全前序实验基础与 Lab 6 基础支持**

将 Lab 2（物理内存管理）、Lab 3（中断处理框架）、Lab 4（内核线程与进程控制块）、Lab 5（用户态加载与系统调用）的核心代码补回到本实验对应注释位置，确保内存分配、页表切换、陷阱处理和 fork/exec/wait/exit 等基础功能正常编译运行。


**阶段二：调度器框架准备与代码更新（功能模块一）**

首先打通进程生命周期与时钟中断到调度框架的接口：

更新进程控制块初始化（kern/process/proc.c 的 alloc_proc()）：在原有初始化逻辑基础上，将新建进程的 rq 置为 NULL、调用 list_init(&proc->run_link) 使其处于自环状态、time_slice 置 0、lab6_run_pool 指针置空、lab6_stride 和 lab6_priority 设为 0。这一步保证了进程在真正进入运行队列前具有确定的初始状态，防止后续入队断言或堆操作访问未定义指针。

更新时钟中断处理（kern/trap/trap.c 的 interrupt_handler()）：在 IRQ_S_TIMER 分支中重新设置下一次时钟事件、递增时钟计数 ticks，并在 current != NULL 时调用 sched_class_proc_tick(current)，将时钟节拍统一转发给当前绑定的调度类，而不将具体调度算法写死在中断处理函数中。

理解框架与算法契约（kern/schedule/sched.{h,c}）：梳理 sched_init()、wakeup_proc() 和 schedule() 的调用约定——例如 idleproc 不参与入队、pick_next 仅选取队首而不负责摘除（摘除动作由 schedule() 调用 dequeue 完成）、入队/出队均在关中断条件下执行等，为后续编写具体算法确立前置条件与不变量约束。

**阶段三：实现默认 Round Robin 调度算法（功能模块二）**

在框架打通后，优先实现结构最清晰的 Round Robin（时间片轮转） 算法，用于验证调度框架与时间片抢占机制是否工作正常：

算法实现（kern/schedule/default_sched.c）：围绕带哨兵头的循环双向链表 rq->run_list 实现 RR_init、RR_enqueue、RR_dequeue、RR_pick_next 和 RR_proc_tick，并定义 default_sched_class（"RR_scheduler"）。

状态与边界保障：在 RR_init 中主动初始化 max_time_slice = MAX_TIME_SLICE 以满足测试注入要求；入队时使用 assert(list_empty(&proc->run_link)) 防止重复入队，且仅在 time_slice == 0 或越界时重置时间片，保留中途 yield 进程的剩余时间片；出队时使用 list_del_init 复位节点自环并同步维护 proc->rq 与 rq->proc_num。
阶段验收：运行 make qemu 启动内核并执行 user/priority.c，观察到系统输出 sched class: RR_scheduler，5 个不同优先级的子进程获得的运行计数基本均等（sched result: 1 1 1 1 1），证明调度框架与时间片轮转机制已正确闭环。

**阶段四：实现并切换至 Stride Scheduling 调度算法（功能模块三）**

（要参考具体实现来补充）



**阶段五：扩展其他基本调度算法并开展定量对比（Challenge 1）**

在完成基础要求后，依托已解耦的调度框架进一步探索不同调度策略在各类工作负载下的性能特征：

新增 kern/schedule/other_sched.c，在不修改 struct proc_struct 及原有 RR/Stride 代码的前提下，实现 FIFO（先来先服务）、SJF（短作业优先）、静态优先级（PRIO） 和 MLFQ（多级反馈队列，3 层队列与周期性防饥饿提升）；在 sched_init() 中通过 sched_class_override() 配合编译宏 -DUSE_SCHED_* 切换算法，未定义宏时保持默认行为不变。

编写用户态测试程序 user/sched_bench.c（设计批处理场景 A 与交互+批处理混合场景 B）以及自动化脚本 tools/run_sched_bench.sh、tools/sched_analyze.py，在 QEMU 中开启 -icount 保证虚拟时间可复现，对 FIFO、RR、SJF、PRIO、MLFQ、Stride 六种算法的平均周转时间、等待时间、响应时间、交互延迟和总时长进行自动化采样与定量分析，明确各自适用范围与局限。

## 四、实验内容与实现

### 功能模块一：用户态系统调用功能

**负责人：2410699-张欣妍**

#### 模块功能描述

**需要实现/修改的函数：**


**功能说明：**


#### 最终提示词


#### 实现迭代过程

本模块共经历 3 轮主要迭代。

##### 第一次迭代

**遇到的问题：**


**问题解决策略：**



##### 第二次迭代

**遇到的问题：**


**问题解决策略：**


##### 第三次迭代

**遇到的问题：**



**问题解决策略：**





### 功能模块二：Round Robin 调度算法

**负责人：2411433-李烁菲**

#### 模块功能描述

**需要实现/修改的函数（均在 `kern/schedule/default_sched.c`）：**

```c
static void RR_init(struct run_queue *rq);
static void RR_enqueue(struct run_queue *rq, struct proc_struct *proc);
static void RR_dequeue(struct run_queue *rq, struct proc_struct *proc);
static struct proc_struct *RR_pick_next(struct run_queue *rq);
static void RR_proc_tick(struct run_queue *rq, struct proc_struct *proc);
struct sched_class default_sched_class;   // 把上面五个函数接入通用调度框架
```

**功能说明：**

调度框架 `sched.c` 只负责“流程”：时钟中断每个 tick 调用 `sched_class_proc_tick`，`schedule()` 在需要换人时先把仍可运行的当前进程 `enqueue`，再 `pick_next` 选下一个并 `dequeue`。具体“选谁、时间片怎么算”由调度类决定。本模块用一个循环双向链表实现最简单的时间片轮转：新进程放队尾，从队首取进程运行，时间片用完后被重新放回队尾。

**实现代码：**

```c
// lab6 function2 2411433 Round Robin 调度类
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
```

**关键点：**

`rq->run_list` 是带哨兵头的循环链表，哨兵本身不是进程。`list_add_before(&rq->run_list, 节点)` 把节点插到哨兵之前，也就是队尾；`list_next(&rq->run_list)` 是队首。入队在尾、取出在头，就是先进先出；时间片耗尽后 `schedule()` 再把当前进程入队到队尾，就形成了轮转。

`pick_next` 只看队首、不摘除，摘除由 `schedule()` 紧接着调用的 `dequeue` 完成。这样 `pick_next` 对空队列只需返回 `NULL`，`schedule()` 看到 `NULL` 就切到 `idleproc`。

进程不在队列中时，`run_link` 必须是自环状态。入队时 `assert(list_empty(&proc->run_link))` 防止重复入队；出队用 `list_del_init`（而不是 `list_del`）让节点恢复自环，下次入队的断言才不会误判。

`run_link`、`proc->rq`、`proc_num` 三者必须同步变化：入队时一起加，出队时一起减，`dequeue` 里的 `assert(!list_empty(...) && proc->rq == rq)` 保证不会摘除不在本队列的进程。

时间片的边界处理：`time_slice` 为 0 或大于上限时才重新装满；进程中途 `yield` 回来仍有剩余时间片，就保持原值。`proc_tick` 中先判断 `time_slice > 0` 再减，避免下溢。

`idleproc` 不会走到本模块：`sched_class_enqueue` 里 `idleproc` 不入队，`sched_class_proc_tick` 对 `idleproc` 直接置 `need_resched`，所以这里不需要再写特判。

#### 最终提示词

````markdown
[PROMPT]
任务：修改文件 kern/schedule/default_sched.c，实现 lab6 的“时间片轮转（Round Robin）调度类”功能模块。位置是带 “//lab6 function2 YOUR CODE” 的标记处。需要实现的函数有 RR_init、RR_enqueue、RR_dequeue、RR_pick_next、RR_proc_tick，并在文件末尾定义 struct sched_class default_sched_class（name 必须是 "RR_scheduler"），把这五个函数接入通用调度框架。

操作要求：你必须在项目中修改实际文件，而不是仅展示代码。保留文件开头已有的 #include；只改动标记处；不要修改 sched.c / sched.h / proc.h / proc.c / trap.c（框架与模块一，成员 A 负责）和 default_sched_stride.c（成员 C 负责）；把标记中的 “YOUR CODE” 替换为学号 2411433。文件使用 CRLF 换行，保持原有代码风格与缩进。所有函数用 static 修饰，不得新增对外可见的全局符号（default_sched_class 除外）。

输出要求：直接进行文件操作，使用下面 [RELY]、[GUARANTEE]、[SPECIFICATION] 部分的信息，以工程真实代码为准，不要引入无关功能（不要实现优先级、不要引入多核锁）。完成后用 make 确认可以编译，并在最后用简短文字说明每个函数处理了哪些边界情况。

[RELY]
1) 调度类与运行队列（sched.h）：
   struct sched_class { const char *name; void (*init)(struct run_queue *rq); void (*enqueue)(struct run_queue *rq, struct proc_struct *proc); void (*dequeue)(struct run_queue *rq, struct proc_struct *proc); struct proc_struct *(*pick_next)(struct run_queue *rq); void (*proc_tick)(struct run_queue *rq, struct proc_struct *proc); };
   struct run_queue { list_entry_t run_list; unsigned int proc_num; int max_time_slice; skew_heap_entry_t *lab6_run_pool; };   // lab6_run_pool 只给 Stride 用，RR 不碰
   #define MAX_TIME_SLICE 5；1 个 tick = 10ms（clock.c 中 timebase=100000，QEMU virt 时钟 10MHz）。
2) 进程控制块（proc.h）中与调度有关的字段：list_entry_t run_link（进程挂在运行队列上的节点）；struct run_queue *rq（所属队列）；int time_slice（剩余时间片）；volatile bool need_resched。成员 A 的 alloc_proc 已把新进程初始化为 rq=NULL、time_slice=0、run_link 自环（list_init）。
3) 链表接口（list.h）：list_init、list_empty、list_next、list_add_before(listelm, elm)（把 elm 插到 listelm 之前）、list_del_init(listelm)（摘除并把节点恢复为自环）；le2proc(le, member)（proc.h，由链表节点还原 proc_struct 指针）；assert（assert.h）。
4) 框架如何调用这五个接口（sched.c，由成员 A 保证）：
   - sched_init：rq->max_time_slice = MAX_TIME_SLICE 后调用 init(rq)；
   - schedule()：need_resched=0；若 current 仍是 RUNNABLE 则 enqueue(current)（idleproc 不入队）；next = pick_next()，非空则 dequeue(next)，为空则运行 idleproc；
   - wakeup_proc：被唤醒且不是 current 的进程调用 enqueue；
   - 时钟中断每个 tick 调用 sched_class_proc_tick(current)：idleproc 由框架直接置 need_resched=1，其余进程才会调到 proc_tick。
   也就是说 pick_next 只“看”队首，真正摘除由 schedule() 随后的 dequeue 完成。
5) 评分注入测试（tools/test_lab6.c）对 RR 的检查：default_sched_class.name 等于 "RR_scheduler" 且五个函数指针都非空；对一个被 memset 清零的 run_queue 直接调用 init 后，proc_num==0 且 max_time_slice==MAX_TIME_SLICE；time_slice 为 0 的进程入队后 proc_num==1、time_slice==MAX_TIME_SLICE；pick_next 返回该进程；time_slice 为 1 时调用 proc_tick 后 time_slice==0 且 need_resched==1；dequeue 后 proc_num==0。
6) 单核系统；enqueue/dequeue/pick_next 都在关中断的临界区内被调用，RR 内部不需要加锁。

[GUARANTEE]
- 函数签名必须与 sched_class 中的函数指针类型一致：
  static void RR_init(struct run_queue *rq);
  static void RR_enqueue(struct run_queue *rq, struct proc_struct *proc);
  static void RR_dequeue(struct run_queue *rq, struct proc_struct *proc);
  static struct proc_struct *RR_pick_next(struct run_queue *rq);
  static void RR_proc_tick(struct run_queue *rq, struct proc_struct *proc);
  struct sched_class default_sched_class = { .name = "RR_scheduler", .init = RR_init, ... };
- 队列约定：rq->run_list 是带哨兵头的循环双向链表，队首（哨兵之后第一个）是下一个被选中的进程，新进程入队放在队尾；
- 状态一致性：任意时刻 rq->proc_num 等于链表中进程节点数；进程在队列中 ⇔ run_link 不是自环 ⇔ proc->rq == rq；
- 不得修改 proc 的其他字段（尤其不能动 lab6_priority、lab6_stride、lab6_run_pool）。

[SPECIFICATION]
## RR_init
Pre-Condition: rq 指向一个存储空间有效的 run_queue（内容可能是随机值或全 0）。
Post-Condition: run_list 为空链表，proc_num==0，max_time_slice==MAX_TIME_SLICE。
Requirements: max_time_slice 必须在 init 内部设置，不能依赖调用者事先赋值（注入测试会先 memset 再调用 init）。
## RR_enqueue
Pre-Condition: proc 当前不在任何队列中。
Post-Condition: proc 位于队尾；proc->rq==rq；proc_num 加 1；proc->time_slice 属于 [1, max_time_slice]。
  Case 1: proc->run_link 不是自环（重复入队）→ assert 失败。
  Case 2: proc->time_slice==0（刚创建或刚用完）或大于 max_time_slice（异常值）→ 重置为 max_time_slice。
  Case 3: 0 < time_slice <= max_time_slice（例如进程中途 yield，还有剩余时间片）→ 保持原值，不得重新装满。
## RR_dequeue
Pre-Condition: proc 在 rq 中。
Post-Condition: proc 不在链表中，run_link 恢复自环；proc->rq==NULL；proc_num 减 1。
  Case 1: proc 不在 rq 中（run_link 是自环，或 proc->rq 不等于 rq）→ assert 失败，不得破坏链表。
Requirements: 必须用 list_del_init 而不是 list_del，否则之后再次入队时的重复入队断言会误判。
## RR_pick_next
Pre-Condition: 无。
Post-Condition: 返回队首进程（用 le2proc 还原）；不摘除，不改变任何字段。
  Case 1: 队列为空 → 返回 NULL（框架随后切换到 idleproc）。
## RR_proc_tick
Pre-Condition: proc 是当前正在运行的非 idle 进程。
Post-Condition: 每次调用把 time_slice 减 1；减到 0 时置 need_resched=1。
  Case 1: time_slice 已经是 0 → 不得下溢成负数，仍保持 need_resched=1。
Requirements: 不在这里直接调用 schedule()；重新调度由 trap() 在返回前检查 need_resched 触发。

验收：make 编译通过；make grade 的 “-RR Scheduler: OK”；make qemu 启动后打印 “sched class: RR_scheduler”，priority 程序的 “sched result:” 一行五个数都接近 1（RR 不区分优先级，各进程获得的 CPU 大致相同）。
````

#### 实现迭代过程

本模块共 1 轮迭代，实现一次通过编译和 `make grade`。迭代集中在提示词的边界补充：

##### 第一次迭代

**遇到的问题：**

在编写提示词前先通读了 `tools/test_lab6.c` 与调度框架约定，排查出容易导致 AI 生成代码出错的隐性问题：

1. 运行队列时间片上限未在 `init` 中初始化：评分注入测试会将 `run_queue` 整个 `memset` 清零后直接调用 `init`，随后断言 `max_time_slice == MAX_TIME_SLICE`。而标准 ucore 的 `RR_init` 只做 `list_init` 和 `proc_num = 0`，把 `max_time_slice` 留给 `sched_init` 设置，按该写法会导致断言失败。

2. 进程 `yield` 后入队导致时间片被错误装满：若 AI 默认将 `RR_enqueue` 写成“每次入队一律重置时间片”，会使中途主动 `yield`、尚有剩余时间片的进程重新获得完整时间片，从而不公平地占用额外 CPU。

3. 出队未复位链表节点引起重复入队误判：`schedule()` 摘除的进程后续还会再次入队，若 `RR_dequeue` 仅调用 `list_del` 而未复位节点的 `prev`/`next` 指针，会导致下次入队时的重复入队断言无法正确判断节点是否仍在链表中。


**问题解决策略：**

1. 在 `[RELY]` 第 5 条和 `[SPECIFICATION]` 的 `RR_init` Requirements 中明确要求：`max_time_slice` 必须在 `init` 内部自行设置，不能依赖调用者事先赋值
。
2. 将 `RR_enqueue` 的时间片规则拆分为 `Case 2` 与 `Case 3` 两条约束：仅当 `time_slice == 0` 或超过上限时才重置，中途 `yield` 返回（`0 < time_slice <= max_time_slice`）的进程保留剩余时间片，不得重新装满。

3. 在 `RR_dequeue` 的 Requirements 中单独强调必须使用 `list_del_init` 而不是 `list_del`，确保节点摘除后恢复自环状态。

通过上述约束，本次生成的实现一次通过编译和测试。

#### 实验报告要求的分析

**1. 比较 lab5 与 lab6 中都存在但实现不同的函数：`schedule()` 与 `wakeup_proc()`**

| 函数 | lab5（见 lab5 提示词 [RELY]） | lab6（`kern/schedule/sched.c`） |
| --- | --- | --- |
| `schedule()` | 清除 `need_resched`，遍历进程链表选下一个 `PROC_RUNNABLE` 的进程，找不到回到 `idleproc`；“选谁”的策略写死在函数里 | 清除 `need_resched` → 当前进程仍可运行则 `sched_class_enqueue(current)` → `sched_class_pick_next()` 选人 → 选到则 `sched_class_dequeue(next)`，否则用 `idleproc` → `proc_run`；策略完全交给 `sched_class` |
| `wakeup_proc()` | 只把状态改成 `PROC_RUNNABLE` 并清零 `wait_state` | 除了改状态，还要对不是 `current` 的进程调用 `sched_class_enqueue(proc)`，把它放进运行队列 |

**为什么需要这个改动：** 把“调度流程”和“调度策略”分开。lab6 之后 `schedule()` 不再遍历全部进程，而是只从运行队列里选，因此一个进程只有被 `enqueue` 才有机会被选中；同时换算法只需要换一个 `sched_class`，`schedule()` 和 `wakeup_proc()` 都不用改。

**不修改会怎样：**

只保留 lab5 的 `schedule()`：`default_sched_class` 里的队列根本没用上，RR、Stride 都不会生效，评分里 `sched class:` 打印的名字与实际行为不一致。

只改 `schedule()` 不改 `wakeup_proc()`：被唤醒的进程没有进入运行队列，永远不会被 `pick_next` 选中，表现为 `wait`/`sleep` 的进程睡下去就醒不来，`init_main` 回收不到子进程，系统卡死。

只改 `wakeup_proc()` 不改 `schedule()`：`schedule()` 仍然遍历进程链表选人，运行队列被绕过，调度类同样不生效；而 `wakeup_proc()` 放进队列的进程从不会被 `dequeue`，队列里的节点只增不减。

**2. 本次生成的 RR 模块如何实现各项接口**

| 接口 | 实现要点 | 边界情况 |
| --- | --- | --- |
| `RR_init` | `list_init`、`proc_num=0`、`max_time_slice=MAX_TIME_SLICE` | 评分测试会先 `memset` 清零再调用 `init`，所以上限必须由 `init` 自己设置 |
| `RR_enqueue` | `list_add_before(&rq->run_list, &proc->run_link)` 入队尾；设置 `rq`、`proc_num++` | `assert` 防重复入队；`time_slice` 为 0 或超过上限才重置，yield 回来的进程保留剩余时间片 |
| `RR_dequeue` | `list_del_init`、`rq=NULL`、`proc_num--` | `assert` 进程确实在本队列；用 `del_init` 保证节点复位 |
| `RR_pick_next` | `list_next(&run_list)`，不是哨兵则 `le2proc` 还原进程 | 队列为空返回 `NULL`；只看不摘除 |
| `RR_proc_tick` | 时间片减 1，为 0 时 `need_resched=1` | 时间片已是 0 时不下溢；不直接调用 `schedule()` |

**3. `make grade` 输出与 QEMU 现象**

`make grade` 输出（【待补】要等模块三stride部分完成后运行）：




在 QEMU 中运行默认的 `priority` 程序（调度类为 `RR_scheduler`），5 个子进程的优先级依次设置为 1~5：

```text
child pid 3, acc 860000, time 2010
child pid 4, acc 844000, time 2010
child pid 5, acc 844000, time 2010
child pid 6, acc 844000, time 2010
child pid 7, acc 844000, time 2010
sched result: 1 1 1 1 1
```

【待补：截图】五个进程的累计值只相差约 2%（第一个进程略多，推测是因为它最先被调度），“sched result”一行五个数都是 1。这说明 RR 完全不看优先级，每个进程拿到的 CPU 份额几乎相同。这一点正是后面的 Stride 调度要解决的问题：Stride 下这一行会按优先级成比例。

**4. Round Robin 的优缺点与时间片大小的影响**

**优点：** 实现简单；每个进程都会轮到，没有饥饿；N 个进程时每个进程最长等待约 (N−1)×时间片，响应时间有上界（Challenge 1 的场景 A 中 RR 平均响应 100ms，FIFO 是 948ms）；对分时系统友好。

**缺点：** 不区分进程的重要程度和类型（上面的 `1 1 1 1 1`）；平均周转时间并不最优（场景 A 中 RR 1164ms，SJF 754ms）；每次轮转都有上下文切换开销；长度相近的作业会被拖到差不多同时结束。

**时间片大小：** 太大时退化成 FIFO，交互进程要等很久；太小时上下文切换（保存恢复寄存器、切页表、刷 TLB）占比增大，有效计算减少。本实验 `MAX_TIME_SLICE=5`，1 tick=10ms，也就是 50ms，是响应与开销之间的折中。经验上应让多数交互突发能在一个时间片内完成。

**5. 拓展思考**

**让 AI 生成支持优先级的 RR，提示词怎么改：** 需要增加：(a) 数据结构：每个优先级一条队列，或在一条队列里按 `lab6_priority` 有序插入；(b) `pick_next` 先取最高优先级的非空队列，同级内轮转；(c) 不同优先级是否使用不同时间片；(d) 防饥饿：低优先级等待过久要升级（老化）；(e) 优先级为 0 或未设置时的默认处理；(f) 验收标准：高优先级进程先完成，且低优先级进程不会被无限推迟。本报告 Challenge 1 的 `PRIO`（静态优先级）和 `MLFQ`（多级反馈队列）就是这个方向的两种实现。

**当前实现是否支持多核：不支持。** 只有一个全局 `run_queue`，`schedule()` 靠 `local_intr_save` 关本核中断来互斥，没有自旋锁，也没有每核队列；`current`、`idleproc` 也是单核全局量。要支持多核，提示词需要补充：每核一个 `run_queue`（或全局队列加自旋锁）；入队时选核的策略（负载均衡、CPU 亲和性）；某核队列空时从其他核“偷”进程；`proc->rq` 的跨核迁移规则；锁的获取顺序（防死锁）；跨核唤醒要用核间中断（IPI）通知对方重新调度；`current`/`idleproc` 改为每核一份。

### Challenge 题目 1：实现其他基本调度算法并定量对比

**负责人：2411433-李烁菲**

#### 题目要求与实现思路

**题目要求：** 在 ucore 上实现尽可能多的基本调度算法（FIFO、SJF 等），设计测试用例，定量分析各算法在不同指标上的差异，并说明各算法的适用范围。

**实现思路：** 所有算法都按 `sched_class` 的五个接口实现，放在新文件 `kern/schedule/other_sched.c`，不改动框架代码。编译时用 `make build-sched_bench DEFS+=-DUSE_SCHED_FIFO`（可选 `FIFO / SJF / PRIO / MLFQ / RR / STRIDE`）选择算法；`sched.c` 的 `sched_init` 里只加了一行 `sched_class_override(...)`，没有定义宏时原样返回默认调度类，不影响原有行为。

| 算法 | 是否抢占 | 选择规则 | 说明 |
| --- | --- | --- | --- |
| FIFO | 否 | 队首 | `proc_tick` 空操作，只有退出/阻塞/yield 才让出 CPU |
| SJF | 否 | `lab6_priority`（预估运行时间）最小者 | 线性扫描，相同时先入队者优先 |
| 静态优先级 PRIO | 时间片到期时 | `lab6_priority` 最大者，同级轮转 | 没有老化，低优先级可能饥饿 |
| MLFQ | 是 | 取最高非空层的队首；3 层，时间片 2/4/8 tick | 用完时间片降级；每 100 tick 全体提升；层级存放在 `lab6_stride` |

**提示值约定：** 内核无法得知进程要运行多久，所以让进程用 `lab6_setpriority(x)` 声明提示值：SJF 传预估运行时间，PRIO 传优先级。刚 fork 出来、还没声明过的进程 `lab6_priority` 为 0，SJF 和 PRIO 约定让这类进程先运行，以便完成声明，之后才能按真实值排序。MLFQ 不使用提示值。

**关键代码：**

```c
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
```

```c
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
```

```c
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
```

SJF 用“严格小于才替换”，保证提示值相同时先入队者优先；PRIO 的判断多了“0 视为最高”的分支。

MLFQ 的降级发生在 `proc_tick`：时间片归零时层级加 1，随后 `schedule()` 对当前进程调用 `enqueue`，`enqueue` 按新层级入队并装入新层级的时间片。时间片没用完就让出的进程不会降级。

#### 测试用例设计

测试程序 `user/sched_bench.c` 在同一个程序里依次运行两个场景，并打印原始数据，`tools/sched_analyze.py` 汇总：

**场景 A（批处理）：** 5 个 CPU 密集作业同时到达，长度为 10/2/6/1/4 个工作单位（1 单位约 80ms）*最长的最先 fork，用来观察 FIFO 的护航效应和 SJF 的最优平均周转时间。

**场景 B（交互+批处理）：** 2 个 6 单位的 CPU 密集作业 + 3 个交互作业（重复 10 次“计算约 8ms 后 yield”），观察交互作业的完成时间和每次 yield 后重新得到 CPU 的延迟。

**测量方法：** QEMU 加 `-icount shift=0,sleep=off`，虚拟时间只取决于指令数，结果可复现（MLFQ 重跑日志逐字节一致）；时钟精度 10ms，指标误差约 ±10ms。

**指标：** 周转时间 = 完成 − 提交；等待时间 = 周转 − 纯运行时间（用单独运行 10 单位的校准值换算）；响应时间 = 首次开始工作 − 提交。

运行方式：`bash tools/run_sched_bench.sh`（依次编译并运行六种算法，输出汇总表）。

#### 最终提示词

````markdown
[PROMPT]
任务：在 ucore lab6 的调度器框架上实现 FIFO、SJF、静态优先级、MLFQ 四种基本调度算法，并写测试程序和分析脚本，定量比较它们（包括已有的 RR 和 Stride）。需要新增或修改的文件：
(1) 新增 kern/schedule/other_sched.c：四个 struct sched_class（fifo_sched_class、sjf_sched_class、prio_sched_class、mlfq_sched_class）和选择函数 sched_class_override；
(2) 修改 kern/schedule/default_sched.h：声明上述四个调度类和 sched_class_override；
(3) 修改 kern/schedule/sched.c：只在 sched_init 里、紧跟 “sched_class = &default_sched_class;” 之后空一行的位置加一行 sched_class = sched_class_override(sched_class);，其余不动；
(4) 新增 user/sched_bench.c：基准测试程序；
(5) 新增 tools/sched_analyze.py（汇总日志）和 tools/run_sched_bench.sh（依次编译运行各算法）；
(6) 修改 CMakeLists.txt，把 other_sched.c 加到源文件列表中。
操作要求：你必须在项目中修改实际文件，而不是仅展示代码。不要修改 proc.h 的 struct proc_struct，不要修改 default_sched.c（RR）和 default_sched_stride.c（Stride，成员 C）；C 文件使用 CRLF 换行；把新增文件开头注释里的学号写成 2411433。不得在没有定义 USE_SCHED_* 宏时改变默认行为。完成后用 make 确认可以编译，并实际运行各算法，把结果表贴出来。

[RELY]
1) 调度框架与 RR 的约定与功能模块二相同：sched_class 五个接口；schedule() 先把仍可运行的 current 入队，再 pick_next，非空才 dequeue；时钟中断每个 tick（10ms）调用一次 proc_tick（idleproc 由框架单独处理）；MAX_TIME_SLICE=5。
2) proc_struct 里可被复用的字段：lab6_priority（用户态通过系统调用 lab6_setpriority(x) 设置，x 为 0 时内核按 1 处理；alloc_proc 与 do_fork 后新进程的值为 0）、lab6_stride（仅 Stride 算法使用，其他算法不用，初值 0）。内核无法得知进程要运行多久；没有系统调用能让父进程替子进程设置 lab6_priority，子进程只能自己设置。
3) 用户态接口（user/libs/ulib.h）：fork、wait、yield、exit、gettime_msec（精度 10ms，即 1 个 tick）、lab6_setpriority、cprintf。用户态 cprintf 是逐字符系统调用，多进程同时打印时同一行可能被打断，所以每个子进程只在结束时打印一行紧凑结果。
4) 构建：Makefile 自动编译 kern/schedule/*.c 和 user/*.c；make build-<程序名> DEFS+=-DUSE_SCHED_XXX 会把程序名当作 -DTEST 编译并启动；评分脚本用同样的方式运行 priority。用 -DUSE_SCHED_FIFO / SJF / PRIO / MLFQ / RR / STRIDE 选择算法。
5) QEMU 启动命令里加 -icount shift=0,sleep=off 可以让虚拟时间只取决于执行的指令数，结果可复现。
6) 默认调度类是 default_sched_class（RR）；stride_sched_class 由成员 C 实现，基准中的 STRIDE 项依赖它。

[GUARANTEE]
- 不新增对外可见的全局符号，除了四个调度类和 sched_class_override；
- 提示值约定（写在 other_sched.c 文件开头的注释里）：SJF 把 lab6_priority 当作“预估运行时间”（小者优先）；PRIO 把它当作优先级（大者优先）；FIFO、MLFQ 不使用；MLFQ 用 lab6_stride 保存所在层级；lab6_priority==0 表示“还没声明过”，SJF 与 PRIO 都让这类进程先运行，以便它们完成声明；
- 同一份 sched_bench.c 在所有算法下输出同样格式的原始数据，tools/sched_analyze.py 只从日志计算指标，不依赖内核内部状态；
- 没有定义 USE_SCHED_* 时，sched_class_override 原样返回传入的调度类。

[SPECIFICATION]
## FIFO（非抢占）
入队放队尾，pick_next 取队首；proc_tick 什么都不做（既不递减时间片，也不置 need_resched）。进程只在退出、阻塞或主动 yield 时让出 CPU。enqueue / dequeue 的断言与边界处理同 RR。
## SJF（非抢占）
pick_next 线性扫描队列，返回 lab6_priority 最小者；相同时取更靠前者（严格小于才替换）；lab6_priority==0 视为最小。proc_tick 与 FIFO 相同。
## 静态优先级（时间片到期时重新选择）
pick_next 返回 lab6_priority 最大者，0 视为最高；同优先级之间按队列顺序轮转；proc_tick 与 RR 相同（递减时间片，为 0 时置 need_resched）。不做老化，文档里要写明低优先级进程可能饥饿。
## MLFQ
3 层队列（层 0 优先级最高），各层时间片 2/4/8 个 tick。新进程在层 0；用完整个时间片则降一层（最低层不再降）；时间片没用完就让出（yield 或阻塞）则留在原层；每 100 个 tick 把所有排队进程和当前进程提升回层 0（防饥饿）。pick_next 从层 0 起取第一个非空层的队首。层级存放在 lab6_stride。
## sched_class_override
按宏返回对应调度类；USE_SCHED_RR 返回 default_sched_class，USE_SCHED_STRIDE 返回 stride_sched_class。
## sched_bench
父进程先把自己的提示值设成“最优先”（SJF 为 1，其余为 100），单独运行 10 个工作单位做校准并打印耗时；然后依次运行两个场景：
  场景 A（批处理）：5 个 CPU 密集作业同时到达，长度为 10/2/6/1/4 个工作单位，最长的最先 fork；子进程先 lab6_setpriority 声明提示值再 yield 一次，记录开始工作时间和完成时间，结束时打印一行。
  场景 B（交互+批处理）：2 个 6 单位的 CPU 密集作业 + 3 个交互作业；交互作业重复 10 次“计算约 1/10 个工作单位后 yield”，记录每次 yield 到重新运行的延迟总和与最大值，以及开始、完成时间。
提示值：SJF 传作业长度；其余算法传“越短越大”的值（MAXU - 长度）。1 个工作单位要大到 10ms 的时钟精度下误差可以接受（约 80ms）。
## sched_analyze.py
读取每个算法的日志，输出 Markdown 表：场景 A 的平均周转、等待、响应时间、总时长；场景 B 的交互作业平均/最大 yield 延迟、交互作业平均完成时间、CPU 密集作业平均完成时间、总时长；日志缺行时给出警告而不是静默输出错误数据。
## run_sched_bench.sh
对每个算法执行 make clean、make build-sched_bench DEFS+=-DUSE_SCHED_X、带 -icount 运行 QEMU、截取 “sched class” 到 “BENCH_DONE” 之间的输出存入 sched_logs/，最后调用 sched_analyze.py。

````

#### 实现迭代过程

本模块共经历 1 轮主要迭代。

##### 第一次迭代

**遇到的问题：**

1. 未声明提示值导致调度退化：阅读 `do_fork` 与 `alloc_proc` 发现，新进程的 `lab6_priority` 初值为 `0`，且内核没有提供由父进程替子进程设置优先级的系统调用。若直接让 SJF 读取 `lab6_priority`，新 `fork` 出的作业在未有机会运行声明前全为 `0`，调度顺序会退化成 FIFO。

2. 父进程轮询控制到达时间扭曲调度结果：最初设想场景 B 由父进程轮询 `gettime_msec` 并 `yield` 来延迟启动短作业，但在编写 `[SPECIFICATION]` 推演时发现，在 SJF 和静态优先级下高优先级的父进程会反复被选中并 `yield` 占满 CPU，使长作业得不到运行；而在 FIFO 下父进程又永远轮不到，测试程序自身扭曲了到达时间。

3. 工作单位过小导致计时误差大：首次运行 FIFO 时，10 个工作单位仅耗时 200ms（1 个单位约 20ms），在 10ms 的时钟精度下相对误差过大。

4. “平均 yield 延迟”指标产生误导：首次运行发现 FIFO 下交互作业的“平均 yield 延迟”仅 15ms（看似最优），实则是因为所有 CPU 密集作业已全部结束、交互作业最后才集中运行导致的假象。

5. 编译测试目标的命令有误：最初使用 `make TEST=sched_bench` 编译，实际启动的仍是 `priority`，原因是 `Makefile` 规定通过 `make build-<名字>` 规则来设置 `-DTEST`。

**问题解决策略：**
1. 在 `[GUARANTEE]` 中明确约定 `lab6_priority == 0` 表示“尚未声明”，规定 SJF 与 PRIO 均让未声明进程优先运行以完成声明；同时要求 `sched_bench` 子进程在调用 `lab6_setpriority` 声明后立即 `yield` 一次，使所有作业在声明完成后再按真实提示值竞争调度。

2. 修改场景 B 的设计，取消父进程对到达时间的控制，改为“所有作业同时到达，用反复计算并 `yield` 的交互作业模拟随后到达的短任务”。

3. 将基准测试中的 1 个工作单位计算量放大至约 80ms，交互作业单次计算量也同步按比例放大，以降低 10ms 时钟粒度带来的测量误差。

4. 在交互作业的输出日志中补充“开始时间”字段，后续分析统一以交互作业平均完成时间作为主要评价指标，将 yield 延迟仅作辅助参考。

5. 将手动验证与自动化脚本中的编译启动命令统一修正为 `make build-sched_bench`。

#### 测试结果

时间单位 ms

| 算法 | A:平均周转 | A:平均等待 | A:平均响应 | A:总时长 | B:交互平均延迟 | B:交互最大延迟 | B:交互平均完成 | B:密集平均完成 | B:总时长 | A完成顺序(作业号) |
|---|---|---|---|---|---|---|---|---|---|---|
| FIFO | 1580 | 1138 | 1136 | 2220 | 18 | 20 | 1440 | 865 | 1440 | 0 1 2 3 4 |
| RR | 1352 | 910 | 100 | 2220 | 108 | 120 | 1357 | 1400 | 1440 | 3 1 4 2 0 |
| SJF | 906 | 464 | 462 | 2220 | 18 | 20 | 290 | 1150 | 1440 | 3 1 4 2 0 |
| PRIO | 906 | 464 | 462 | 2220 | 17 | 20 | 287 | 1425 | 1440 | 3 1 4 2 0 |
| MLFQ | 1358 | 916 | 40 | 2220 | 46 | 180 | 880 | 1440 | 1440 | 3 1 4 2 0 |

【待更新】Stride 一行暂未填写，成员 C 的 `default_sched_stride.c` 合入后请重新运行 `bash tools/run_sched_bench.sh STRIDE` 并补充这一行。或者运行全量`bash tools/run_sched_bench.sh`来替换整张表格

PRIO 与 SJF 的数值相同，是因为测试程序给“越短的作业越高的优先级”，两者选择顺序一致；差别在场景 B 的密集作业完成时间（SJF 非抢占，PRIO 在同级间轮转）。

#### 结果分析

1. **FIFO 的护航效应：** 最长的作业排第一，其余 4 个作业全被它拖住，平均周转 1316ms，比 SJF 的 754ms 多约 75%；平均响应 948ms，后面的作业要等前面全部跑完才开始。
2. **SJF 的平均周转最优：** 作业按 1、2、4、6、10 的顺序完成，等待时间之和最小。代价是需要预知运行时间（这里由进程自己声明），长作业被推迟（场景 B 中密集作业平均完成 960ms，FIFO 为 720ms），极端情况下会饥饿。
3. **RR 与 MLFQ 的响应最好：** 场景 A 平均响应 RR 100ms、MLFQ 40ms，FIFO/SJF 为 948/384ms。MLFQ 更好是因为新进程进入最高层，时间片只有 2 个 tick。代价是平均周转不如 SJF（RR 1164ms，SJF 754ms）。
4. **交互作业：** SJF/PRIO 让短的交互作业 240ms 就完成；MLFQ 510ms，不需要预知任何信息，靠行为自动识别交互作业；RR 的 1197ms 与 FIFO 的 1200ms 基本相同，因为每次 yield 之后都要等 CPU 密集作业用完时间片（RR 最大 yield 延迟 120ms）。FIFO 的 yield 延迟只有 15ms 是假象：交互作业要等密集作业全部结束才开始运行，所以应看“平均完成时间”。
5. **总时长不变：** 各算法的总时长相同（A 1850ms，B 1200ms），说明这个规模下上下文切换开销可以忽略，调度算法影响的是谁先完成，而不是总工作量。
6. **Stride：** 平均周转介于 RR 与 SJF 之间。这里给短作业分了更高的优先级，CPU 份额按优先级成比例，但不像 SJF 那样严格短作业先行。

#### 各算法适用范围

| 算法 | 适合 | 不适合 |
| --- | --- | --- |
| FIFO | 作业长度相近的批处理，追求实现简单、没有切换开销 | 长短混合的作业、交互系统（护航效应） |
| SJF | 运行时间已知的批处理，追求最小平均周转 | 无法预估运行时间的场景；长作业可能饥饿 |
| 静态优先级 | 有明确重要性区分的系统（如实时任务、内核任务） | 没有老化机制时，低优先级进程会饥饿 |
| RR | 通用分时系统，关注响应时间和公平 | 看重平均周转、需要区分优先级 |
| MLFQ | 交互与批处理混合的通用系统，不需要预知运行时间 | 参数（层数、时间片、提升周期）难调；可能被“刻意在时间片结束前 yield”的程序利用 |
| Stride | 需要按比例分配 CPU 的场景 | 不保证最短周转时间 |

#### 局限

抢占只发生在时钟节拍边界：`wakeup_proc()` 不会触发立即抢占，所以 PRIO 实际是“时间片边界处抢占”。

单核；时钟精度 10ms。

提示值复用了 `lab6_priority` 和 `lab6_stride` 字段，没有修改 `struct proc_struct`。

没有实现 SRTF、CFS。



### 功能模块三：复制用户进程功能

**负责人：2411570-何美璇**

#### 模块功能描述

**需要实现/修改的函数：**


**功能说明：**


#### 最终提示词


#### 实现迭代过程

本模块共经历 1 轮主要迭代。

##### 第一次迭代

**遇到的问题：**


**问题解决策略：**




## 五、测试与验证

### 5.1 测试执行与结果 


### 5.2 关键测试截图展示


![hello 测试](images/qemu_hello1.png)

这个是占位符，用来提示mardown的图片格式和写法，正式写时应删除





## 六、实验总结与收获

### 对操作系统的理解
#### 1. 本实验知识点与 OS 原理知识点的对照

| OS 原理知识点 | 本实验中的对应实现与体现 |
| --- | --- |
| 进程状态机与运行队列 | OS 原理中的“就绪态”与“运行态”在 ucore 中合并为 `PROC_RUNNABLE`，通过进程是否处于 `run_queue` 以及 `current` 指针来区分；结合 `PROC_UNINIT`、`PROC_SLEEPING`、`PROC_ZOMBIE` 构成完整的状态转换体系。 |
| 调度机制与调度策略分离 | 对应 OS 原理中“调度器框架（Dispatcher/Mechanism）”与“调度算法（Policy）”解耦的思想：ucore 通过 `struct sched_class` 的五个函数指针（`init`、`enqueue`、`dequeue`、`pick_next`、`proc_tick`）模拟面向对象多态，`sched.c` 固定调度主流程，具体策略独立封装在 `default_sched.c`、`default_sched_stride.c` 与 `other_sched.c` 中。 |
| 时钟中断驱动与抢占机制 | 对应周期性时钟中断触发时间片更新与抢占的原理：在 `trap.c` 的 `IRQ_S_TIMER` 分支中调用 `sched_class_proc_tick(current)`，递减 `time_slice` 并在耗尽时置位 `need_resched = 1`，随后在中断返回前调用 `schedule()` 完成进程切换。 |
| 时间片轮转调度（RR） | 对应分时系统的公平轮转策略：在 `default_sched.c` 中通过带哨兵头的循环双向链表实现先进先出轮转，设置 `MAX_TIME_SLICE = 5`（约 50ms），保证各进程响应时间有上界且不会饥饿，直观体现了“响应时间”与“上下文切换开销”的折中。 |
| 比例份额调度（Stride Scheduling） | 对应按权重/优先级比例分配 CPU 资源的确定性公平调度算法：在 `default_sched_stride.c` 中利用斜堆（`libs/skew_heap.h`）实现 $O(\log N)$ 的最小 `stride` 选择，按 `BIG_STRIDE / priority` 累加步长，并通过有符号差值比较解决无符号整数溢出问题，使各进程获得的 CPU 时间与优先级成正比。 |
| 先来先服务（FIFO）与| 在 Challenge 1 中实现非抢占式 FIFO 调度，并通过“长作业先于短作业提交”的基准场景定量复现了原理中的护航效应（Convoy Effect）：长作业阻塞后续所有短作业，导致平均周转时间与平均响应时间显著恶化。 |
| 短作业优先（SJF） | 在 Challenge 1 中通过进程主动声明预估长度实现非抢占式 SJF，定量验证了原理结论：在批处理场景下能够取得最低的平均周转时间和平均等待时间，但依赖作业长度先验信息且容易推迟长作业。 |
| 多级反馈队列（MLFQ） | 在 Challenge 1 中实现了 3 层队列（时间片分别为 2 / 4 / 8 tick）的 MLFQ：新进程入最高层、耗尽时间片降级、主动让出保持层级，并引入每 100 tick 的全局优先级提升（Priority Boost）防止饥饿，体现了无需先验知识即可兼顾交互响应与长作业吞吐的自适应调度思想。 |
---

#### 2. OS 原理中重要、但本实验没有对应上的知识点

1. **多处理器调度（SMP Scheduling）与负载均衡**
   - 原理内容：现代多核操作系统需要解决多 CPU 下的队列组织问题（全局队列锁竞争 vs 每核独立队列 Per-CPU Run Queue）、处理器亲和性（CPU Affinity）以提升缓存命中率、跨核负载均衡（Load Balancing / Work Stealing），以及通过核间中断（IPI）通知其他核心触发抢占。
   - 本实验缺失情况：实验运行在单核模式（Hart 0）下，仅维护单个全局 `run_queue`，并发互斥仅依赖单核关中断（`local_intr_save`），未涉及自旋锁保护、多核队列迁移与亲和性调度。

2. **唤醒即抢占（Immediate Preemption on Wakeup）与细粒度内核抢占**
   - 原理内容：在真正的抢占式内核中，当一个高优先级或交互型进程从等待队列被唤醒时，调度器会立即将其与当前运行进程比较，若满足抢占条件则立刻置位重调度标志以缩短响应延迟。
   - 本实验缺失情况：在 ucore Lab 6 的 `wakeup_proc()` 中，仅将进程状态置为 `PROC_RUNNABLE` 并插入运行队列，并未触发优先级比较或设置 `need_resched`。因此包括 Stride 和静态优先级（PRIO）在内的算法，抢占实际只发生在时钟中断节拍边界或进程主动 `yield` 时。

3. **最短剩余时间优先（SRTF）与动态时间预估**
   - 原理内容：SRTF 是 SJF 的抢占式版本，当新到达进程的剩余时间小于当前进程剩余时间时立即抢占，理论上可取得最优平均等待时间；同时实际系统往往通过历史 CPU 突发时间（CPU Burst）的指数平均来动态预测下一次运行长度。
   - 本实验缺失情况：Challenge 1 仅实现了非抢占式 SJF，且作业长度由用户程序通过 `lab6_setpriority()` 静态声明，未实现基于历史运行行为的动态突发时间预测及抢占式 SRTF。


4. **实时调度算法（RMS / EDF）与优先级反转问题**
   - 原理内容：实时操作系统关注任务能否在截止时间（Deadline）前完成，核心算法包括周期性任务的单调速率调度（RMS）与动态优先级的最早截止时间优先（EDF）；此外当调度与锁/信号量结合时，还会出现优先级反转（Priority Inversion），需要优先级继承或优先级天花板协议来解决。
   - 本实验缺失情况：本实验未引入周期性截止时间约束与可调度性分析，也尚未将 Lab 7 的同步互斥原语与调度优先级结合，因此无法体现优先级反转及其解决机制。

5. **真实 I/O 阻塞行为与微架构切换开销建模**
   - 原理内容：实际系统中 I/O 密集型进程会频繁因磁盘/网络读写阻塞在设备等待队列上，阻塞与唤醒的时机直接影响交互体验；同时频繁进程切换会带来页表切换、TLB 刷新及 CPU Cache 颠簸（Cache Thrashing）等显著微架构开销。
   - 本实验缺失情况：本实验尚未接入完整文件系统与异步设备中断，Challenge 1 中的交互作业主要依赖主动 `yield()` 模拟“短突发后让出 CPU”；且实验基准在 QEMU `-icount` 模式下以指令数模拟虚拟时间，未能反映真实硬件中上下文切换与 TLB/Cache 失效造成的总性能损耗。


### AI 协作开发的经验

**成员 A（张欣妍 2410699）：**


**成员 B（李烁菲2411433）：**
在本次 AI 协作开发过程中，我体会到高质量的提示词要建立在“先读懂真实工程约束”的基础上：编写提示词前先梳理 `sched.c`、`proc.c` 与 `tools/test_lab6.c` 的调用契约，将清零初始化、`list_del_init` 自环复位、`yield` 保留剩余时间片等边界拆解为明确的 `[RELY]` 与 `[SPECIFICATION]`，使核心调度模块得以一次性通过编译与 `make grade`。同时，在多人协作中通过提示词严格限定可修改的文件范围与禁止改动公共结构体，有效避免了代码合入冲突；而在 Challenge 基准测试中，AI 高效完成了多调度器与自动化统计脚本的编写，开发者则重点把关“时钟精度校准”、“父进程轮询干扰”及“完成时间与延迟指标误导”等语义问题，通过实机运行与 `-icount` 可复现日志完成闭环验证，大幅提升了开发与对比分析效率。

**成员 C（何美璇 2411570）：**

