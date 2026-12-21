# OSLab6 实验报告

## 实验基本信息

| 项目       | 内容                                  |
| -------- | ----------------------------------- |
| **实验名称** | Lab 6: 进程调度                    |
| **小组成员** | 2411570-何美璇、2410699-张欣妍、2411433-李烁菲 |
| **完成日期** | 2026-12-21                       |

### 小组分工

**练习分工**

| 成员          | 负责的练习/模块                            | 负责的实验报告模块                |
| ----------- | -------------------------------- | --------------------- |
| 2410699-张欣妍 | 模块一（任务 1-1 更新进程控制块初始化、任务 1-2 更新时钟中断、任务 1-3 理解调度器框架） | 功能模块一相关部分（含任务 1-3 理解题） |
| 2411433-李烁菲 | 模块二+challenge1 |  实验目的、整体分析、OS知识点对照、负责模块相关部分                   |
| 2411570-何美璇 | <span style="color:">模块三：Stride 调度算法</span> | <span style="color:">阶段四整体分析、功能模块三相关部分、测试与验证</span> |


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
       |                     └─ 更新时间片，必要时置位 current->need_resched = 1（不改队列状态）
       v
  trap() 返回前检查 -----> 仅 !in_kernel（返回用户态前）检查：先查 PF_EXITING，再在 need_resched == 1 时调用 schedule()
       |
       v
  schedule()
    |-- 1. 若 current 仍为 PROC_RUNNABLE，调用 enqueue(current) 重新入队（idleproc 除外）
    |-- 2. 调用 pick_next() 选出下一个待运行进程 next
    |-- 3. 若 next != NULL，调用 dequeue(next) 将其从就绪队列摘除；否则切换到 idleproc
    +-- 4. next->runs++；仅当 next != current 时调用 proc_run(next) 完成页表与上下文切换
```

### 3.2 功能的逐步实现
整个实验按以下五个阶段逐步推进实现与验证：

**阶段一：补全前序实验基础与 Lab 6 基础支持**

将 Lab 2（物理内存管理）、Lab 3（中断处理框架）、Lab 4（内核线程与进程控制块）、Lab 5（用户态加载与系统调用）的核心代码补回到本实验对应注释位置，确保内存分配、页表切换、陷阱处理和 fork/exec/wait/exit 等基础功能正常编译运行。


**阶段二：调度器框架准备与代码更新（功能模块一）**

首先打通进程生命周期与时钟中断到调度框架的接口：

更新进程控制块初始化（kern/process/proc.c 的 alloc_proc()）：在原有初始化逻辑基础上，将新建进程的 rq 置为 NULL、调用 list_init(&proc->run_link) 使其处于自环状态、time_slice 置 0、lab6_run_pool 指针置空、lab6_stride 和 lab6_priority 设为 0。这一步保证了进程在真正进入运行队列前具有确定的初始状态，防止后续入队断言或堆操作访问未定义指针。

更新时钟中断处理（kern/trap/trap.c 的 interrupt_handler()）：在 IRQ_S_TIMER 分支中重新设置下一次时钟事件、递增时钟计数 ticks，并在 current != NULL 时调用 sched_class_proc_tick(current)，将时钟节拍统一转发给当前绑定的调度类，而不将具体调度算法写死在中断处理函数中。

理解框架与算法契约（kern/schedule/sched.{h,c}）：梳理 sched_init()、wakeup_proc() 和 schedule() 的调用约定——例如 idleproc 不参与入队、pick_next 按当前调度类的策略选出下一个进程且不负责摘除（如 RR 取队首、Stride 取 lab6_stride 最小者；摘除动作由 schedule() 调用 dequeue 完成）、入队/出队均在关中断条件下执行等，为后续编写具体算法确立前置条件与不变量约束。

**阶段三：实现默认 Round Robin 调度算法（功能模块二）**

在框架打通后，优先实现结构最清晰的 Round Robin（时间片轮转） 算法，用于验证调度框架与时间片抢占机制是否工作正常：

算法实现（kern/schedule/default_sched.c）：围绕带哨兵头的循环双向链表 rq->run_list 实现 RR_init、RR_enqueue、RR_dequeue、RR_pick_next 和 RR_proc_tick，并定义 default_sched_class（"RR_scheduler"）。

状态与边界保障：在 RR_init 中主动初始化 max_time_slice = MAX_TIME_SLICE 以满足测试注入要求；入队时使用 assert(list_empty(&proc->run_link)) 防止重复入队，且仅在 time_slice == 0 或越界时重置时间片，保留中途 yield 进程的剩余时间片；出队时使用 list_del_init 复位节点自环并同步维护 proc->rq 与 rq->proc_num。
阶段验收：运行 make qemu 启动内核并执行 user/priority.c，观察到系统输出 sched class: RR_scheduler，5 个不同优先级的子进程获得的运行计数基本均等（sched result: 1 1 1 1 1），证明调度框架与时间片轮转机制已正确闭环。

**阶段四：实现并切换至 Stride Scheduling 调度算法（功能模块三）**

<span style="color:">**算法实现（kern/schedule/default_sched_stride.c）：** 用斜堆（`libs/skew_heap.h`）组织运行队列，`rq->lab6_run_pool` 指向堆顶，进程在堆中的节点是 `proc->lab6_run_pool`。实现 `proc_stride_comp_f`、`stride_init`、`stride_enqueue`、`stride_dequeue`、`stride_pick_next` 和 `stride_proc_tick`，并定义 `stride_sched_class`（"stride_scheduler"）。</span>

<span style="color:">**比较与溢出处理：** `BIG_STRIDE` 取 `0x7FFFFFFF`，步长为 `BIG_STRIDE / priority`。比较函数先用无符号减法求 stride 之差，再转成 `int32_t` 判断符号，返回 -1、0 或 1，这样 stride 回绕之后仍能得到正确的先后顺序。</span>

<span style="color:">**状态与边界保障：** stride 只在 `stride_pick_next` 中增加，选出堆顶后加上步长，优先级为 0 时按 1 处理；入队时用 `assert(proc->rq == NULL)` 防止重复入队，仅在 `time_slice` 为 0 或越界时重置时间片；出队后把堆节点恢复为空节点，并同步维护 `proc->rq` 与 `rq->proc_num`。</span>

<span style="color:">**切换调度类（kern/schedule/sched.c）：** 把 `sched_init` 中的 `sched_class = &default_sched_class` 改为 `&stride_sched_class`。Challenge 1 的 `sched_class_override` 保持不变，用 `-DUSE_SCHED_RR` 仍可切回 RR。</span>

<span style="color:">阶段验收：运行 `make qemu`，输出 `sched class: stride_scheduler`，`priority` 中优先级为 1 到 5 的五个子进程累计值随优先级递增，`sched result` 为 `1 2 3 3 4`（与指导书参考输出的趋势一致，具体数值随运行环境波动）；评分注入测试输出 `[Test Stride Scheduler] PASS`。具体输出见 5.1。</span>



**阶段五：扩展其他基本调度算法并开展定量对比（Challenge 1）**

在完成基础要求后，依托已解耦的调度框架进一步探索不同调度策略在各类工作负载下的性能特征：

新增 kern/schedule/other_sched.c，在不修改 struct proc_struct 及原有 RR/Stride 代码的前提下，实现 FIFO（先来先服务）、SJF（短作业优先）、静态优先级（PRIO） 和 MLFQ（多级反馈队列，3 层队列与周期性防饥饿提升）；在 sched_init() 中通过 sched_class_override() 配合编译宏 -DUSE_SCHED_* 切换算法，未定义宏时保持默认行为不变。

编写用户态测试程序 user/sched_bench.c（设计批处理场景 A 与交互+批处理混合场景 B）以及自动化脚本 tools/run_sched_bench.sh、tools/sched_analyze.py，在 QEMU 中开启 -icount 保证虚拟时间可复现，对 FIFO、RR、SJF、PRIO、MLFQ、Stride 六种算法的平均周转时间、等待时间、响应时间、交互延迟和总时长进行自动化采样与定量分析，明确各自适用范围与局限。

## 四、实验内容与实现

### 功能模块一：调度器框架准备、进程控制块与时钟中断更新

**负责人：2410699-张欣妍**

#### 模块功能描述

**需要实现/修改的函数：**

```c
// kern/process/proc.c
static struct proc_struct *alloc_proc(void);

// kern/trap/trap.c
void interrupt_handler(struct trapframe *tf);
```

**功能说明：**

本模块对应指导书的任务 1-1、1-2、1-3，功能修改只有两处：

| 任务 | 位置 | 改动 |
| --- | --- | --- |
| 1-1 | `kern/process/proc.c` 的 `alloc_proc()`（130–155 行） | 在 lab5 字段之后补齐 lab6 的 6 个调度字段初值 |
| 1-2 | `kern/trap/trap.c` 的 `interrupt_handler()`（108–135 行） | `IRQ_S_TIMER` 分支删除 `ticks % TICK_NUM` 写法，改为每 tick 调用 `sched_class_proc_tick(current)` |
| 1-3 | 阅读 `kern/schedule/sched.h`、`sched.c`、`proc.h` 等 | 回答本节「任务 1-3」的六道理解题 |

`alloc_proc()` 给刚 `kmalloc` 出来的 PCB 一个合法、确定的起点：新进程尚未被调度，不属于任何运行队列，但 RR 使用的 `run_link` 必须是合法空链表节点（自环），Stride 使用的 `lab6_run_pool` 必须是空斜堆节点（三个指针为 NULL）；`time_slice`、`lab6_stride`、`lab6_priority` 清零，交给调度类的 `enqueue` 和时间片记账去使用。`interrupt_handler()` 的 `IRQ_S_TIMER` 分支是时钟节拍入口：先重新挂下一次时钟事件（OpenSBI 的定时器每次只触发一个事件，不续期就停摆），再 `ticks++`，最后把节拍交给当前调度类的统一接口 `sched_class_proc_tick(current)`。它不写死 RR 或 Stride，也不在中断里直接切换进程；是否切换由 `trap()` 在返回用户态前按 `need_resched` 决定。

**1. 任务 1-1：alloc_proc() 的 Lab6 字段初始化**

**现状与思路。** 更新前，`alloc_proc()` 只初始化了 lab4/lab5 的字段；lab6 的六个调度字段仅靠 `memset(proc, 0, ...)` 变成 0。0 对指针/整数看起来“空”，但对链表节点不是合法空节点：`run_link.next/prev == NULL` 无法满足 `list_empty()` 的“自环”判断，第一次 `list_add`/`list_del_init` 会破坏链表。因此先完全保留原有初始化，再在 `if (proc != NULL)` 内、lab5 字段之后显式加入六个字段。

| 字段 | 初值 | 含义 | 谁使用 | 不这样初始化的后果 |
| --- | --- | --- | --- | --- |
| `rq` | `NULL` | 进程当前所属的运行队列 | `enqueue` 时赋为 `rq`，`dequeue` 时清空 | 悬空指针，出队时改错队列 |
| `run_link` | `list_init` 自环 | RR 运行队列链表节点 | `list_add_before` / `list_del_init` / `list_empty` | `next/prev` 为 NULL，入队、出队或断言失败 |
| `time_slice` | `0` | 剩余时间片（tick） | `enqueue` 在 `time_slice == 0` 或 `time_slice > max_time_slice` 时重置为 `max_time_slice`，`proc_tick` 递减 | 初值不确定，可能永不轮转或刚开始就耗尽 |
| `lab6_run_pool` | `skew_heap_init` 三指针 NULL | Stride 斜堆节点 | `skew_heap_insert/remove` | 野指针破坏斜堆 |
| `lab6_stride` | `0` | Stride 已消费的调度权值 | `pick_next` 选最小者、再累加 pass | 随机大值会让新进程长期得不到调度 |
| `lab6_priority` | `0` | 优先级；0 表示“未设置” | `lab6_set_priority` 归一、Stride 的 pass 计算 | 不能表达“未设置”，或 C 忘记兜底 0 时会除零 |

**最终代码（`kern/process/proc.c:144–151`）：**

```c
        //lab6 function1-1 2410699 update alloc_proc
        // 调度字段：新进程还没进入任何运行队列，也没被调度过
        proc->rq = NULL;                        // 尚未挂到 run_queue
        proc->time_slice = 0;                   // 由调度类的 enqueue 归一为 max_time_slice
        list_init(&(proc->run_link));           // 空链表节点，可安全 list_add/list_del_init
        skew_heap_init(&(proc->lab6_run_pool)); // 空斜堆节点，可直接 skew_heap_insert
        proc->lab6_stride = 0;                  // Stride 初值（最小调度权）
        proc->lab6_priority = 0;                // 0=未设置，由 lab6_set_priority / Stride 兜底归一
```

**边界处理：**

- `kmalloc` 失败：`if (proc != NULL)` 不进入，返回 NULL，未碰任何全局状态。
- `run_link`：`list_init` 把 next/prev 都指向自己；`schedule()` 每次出队用 `list_del_init` 又恢复自环，因此同一进程可以反复入队/出队。若仅靠 memset 的 NULL，`list_empty()` 不成立。
- `lab6_run_pool`：`skew_heap_init` 把 parent/left/right 都置 NULL；入队前是一个确定空节点，不依赖 kmalloc 旧内存。
- 为什么不把 `time_slice` 初值设为 `MAX_TIME_SLICE`：把时间片装满的职责在 `RR_enqueue`（`default_sched.c:32-35`：`time_slice == 0` 或 `time_slice > rq->max_time_slice` 时才重置为 `max_time_slice`；负数不会进入该重置分支）；初值 0 同时意味着新进程还没跑过，也保留中途 yield 进程的剩余时间片。
- 为什么不把 `lab6_priority` 初值设为 1：0 表示“未设置”，内核线程直接以 0 创建；用户调用 `lab6_set_priority(0)` 时函数本身把它置 1（`proc.c:1037-1044`）；Stride 计算 pass 时要兜底，否则 `BIG_STRIDE / 0` 会除零。
- 不入队：函数不调用 `sched_class_enqueue/wakeup_proc/schedule`，不写 `current`、不碰全局 `rq`。就绪入队统一由 `wakeup_proc()`（`sched.c:75-78`）和 `schedule()`（`sched.c:97-99`）负责；`sched_class_enqueue` 和 `sched_class_proc_tick` 对 `idleproc` 有专门的跳过/置标志处理（`sched.c:19,39-46`）。
- `idleproc` 也走同一个 `alloc_proc()`，六个字段同样合法；随后 `proc_init()` 单独设置它的 pid、state、kstack、need_resched。

**2. 任务 1-2：interrupt_handler() 的每 tick 派发**

**Lab5 写法为什么不行。** 更新前时钟分支是 `if (ticks % TICK_NUM == 0) { assert(current); current->need_resched = 1; }`，每 100 tick（约 1 秒）才置一次重调度标记，从不调用调度类的 `proc_tick`。而 Lab6 的 `MAX_TIME_SLICE = 5`（`sched.h:8`），最终默认的 `stride_proc_tick`（`default_sched_stride.c:99-109`）和 RR 对照的 `RR_proc_tick`（`default_sched.c:65-75`）都依赖每个 tick 被调用：它们每 tick 减一次 `time_slice`，减到 0 才置 `need_resched`。沿用 100 tick：① 若仍直接写 `need_resched`，`proc_tick` 不会执行，`time_slice` 永远是 5；切到 Stride 后，虽然 `lab6_stride` 仍会在每次 `stride_pick_next()` 选中进程时累加，但 `stride_proc_tick` 不执行，剩余时间片不会递减，`need_resched` 也不会被置位，因而无法按时间片正常抢占换人。模块一首次交付时 C 的 Stride 尚未合入，这一结论当时是根据接口契约推演的；C 最终交付的实现在同一时钟入口下运行，验证了该契约；② 即使改成每 100 tick 调一次 `sched_class_proc_tick`，一个 5 tick 的时间片也要 500 tick（约 5 秒），而 `priority.c` 只观察 2000ms，看不到正常轮转。因此必须删除整个 `ticks % TICK_NUM` 块，每 tick 调用 `sched_class_proc_tick(current)`。

**最终代码（`trap.c:114–126`）：**

```c
        case IRQ_S_TIMER:
            // OpenSBI 一次只能设定一个时钟事件，必须每拍重新续期，否则只会收到一次中断
            clock_set_next_event();
            ticks++;

            //lab6 function1-2 2410699 update interrupt_handler
            // 每个 tick 都把节拍交给当前调度类：RR/Stride 的 proc_tick 负责 time_slice--，
            // 耗尽时置 need_resched，由 trap() 返回用户态前的 schedule() 统一换人。
            if (current != NULL) {
                sched_class_proc_tick(current);
            }

            break;
```

**从时钟到切换的时序。** `clock_set_next_event()`（`clock.c:45`，`sbi_set_timer(get_cycles()+timebase)`，timebase=100000，10ms/tick）先续期 → `ticks++` → `if (current != NULL)` → `sched_class_proc_tick(current)`（`sched.c:37-47`）→ 非 idle 走 `sched_class->proc_tick(rq,proc)` → 最终默认调用 `stride_proc_tick`（RR 模式下为 `RR_proc_tick`），仅当 `time_slice > 0` 时把 `time_slice` 减 1，到 0 置 `current->need_resched = 1` → 中断返回 `trap()`（`trap.c:244-253`）检查到 `!in_kernel && need_resched` → `schedule()`。中断处理本身不做上下文切换。

**边界处理：**

| 边界 | 处理 | 说明 / 不处理的后果 |
| --- | --- | --- |
| `current == NULL` | `if (current != NULL)` 包住调用 | 启动早期不空指针解引用。`intr_enable` 在 `proc_init` 之后，但代码仍防御 |
| `current == idleproc` | 仍调 `sched_class_proc_tick`，由框架 `sched.c:39-46` 直接 `need_resched=1` | 不把 idle 送进具体调度类的 `proc_tick`（最终默认 `stride_proc_tick`，RR 模式为 `RR_proc_tick`），避免 `time_slice` 被减成负数 |
| 当前是普通用户进程 | 每 tick 仅当 `time_slice > 0` 时 `time_slice--`，减到 0 置位；`trap()` 返回用户态前 `schedule()` | 形成 5 tick ≈ 50ms 的抢占周期 |
| 当前陷入来自内核态（`in_kernel`） | 照常减时间片，但 `trap()` 只在 `!in_kernel` 时检查 `need_resched` | 内核线程不可抢占，在主动调度点让出 |
| 定时器丢拍 | `clock_set_next_event()` 放在分支最前，无条件每 tick 续期 | 否则只会收到一次时钟中断，系统“静止” |
| `sched_class` 尚未绑定 | 不在中断里判空；`sched_init()` 在 `init.c:40`，早于 `clock_init()/intr_enable()`（43–44 行） | 正常顺序不会发生；若调整启动顺序需同步检查 |
| 调试打印 | `TICK_NUM` 宏与 `print_ticks()` 保留但不再调用 | `-DDEBUG_GRADE` 下调用 `print_ticks()` 会 `panic("EOT: kernel seems ok.")`，grade 直接失败 |
| 中断里直接调度 | 分支只调 `sched_class_proc_tick`，不调 `schedule()/proc_run()/switch_to()` | 在中断栈上切走上文会破坏上下文 |
| `ticks` 溢出 | `size_t`，单次实验不会溢出；`sys_gettime` 只看低位 | 长时间理论风险，本实验不处理 |

#### 最终提示词

##### 任务 1-1 prompt（alloc_proc）

````markdown
[PROMPT]
任务：在 lab6 工程中，只修改 kern/process/proc.c 里 “//lab6 function1-1 YOUR CODE update alloc_proc” 标记所在的 alloc_proc()，为新建 PCB 补齐 lab6 调度字段的初始化。必须直接修改真实文件并落盘，不要只输出代码片段。

操作要求：
1) 保留 kmalloc、memset、state=PROC_UNINIT、pid=-1、pgdir=boot_pgdir_pa，以及 lab5 的 wait_state/cptr/yptr/optr 初始化，一行都不能删；
2) 只在 if (proc != NULL) 内、lab5 字段之后追加 lab6 的 6 个字段初始化；
3) 不得入队：不调用 sched_class_enqueue、list_add、wakeup_proc、schedule，不写 current、不碰全局 rq；
4) 原有注释（包括 “//lab6 function1-1 YOUR CODE update alloc_proc” 占位行）保持原样、不要删除；在 6 项初始化前加一行 “//lab6 function1-1 2410699 update alloc_proc”，保留实验室要求的学号标记；
5) 文件是 CRLF 换行，保持 4 空格缩进与中文注释风格；不要改本文件其他函数与 lab2~lab5 标记。

[RELY]
1) struct proc_struct（kern/process/proc.h:43-68）调度字段：
   struct run_queue *rq; list_entry_t run_link; int time_slice;
   skew_heap_entry_t lab6_run_pool; uint32_t lab6_stride; uint32_t lab6_priority;
2) struct run_queue（kern/schedule/sched.h:40-47）：run_list、proc_num、max_time_slice、lab6_run_pool；MAX_TIME_SLICE=5（sched.h:8）。
3) list.h：list_init(list_entry_t *le) 令 le->next=le->prev=le；list_add/list_add_before/list_del_init 都要求节点已初始化。
4) skew_heap.h：skew_heap_init(skew_heap_entry_t *a) 置 a->left=a->right=a->parent=NULL；skew_heap_insert 内部会再次 init，但入队前节点必须是确定值。
5) alloc_proc 已 memset 整个 PCB；但 run_link 的零值（next/prev=NULL）不是合法空链表，必须 list_init。
6) 调度约定：RR_enqueue（default_sched.c:27-38）在 proc->time_slice == 0 或 proc->time_slice > rq->max_time_slice 时把 proc->time_slice 重置为 rq->max_time_slice（负数不会进入该重置分支）；lab6_set_priority(0) 会把当前进程的 lab6_priority 置为 1（proc.c:1037-1044），0 在 PCB 中保留“尚未设置”的语义。Stride 的优先级归一和 pass 计算由成员 C 实现，不在本函数里提前改成 1。
7) 调用方：proc_init()（proc.c:1048+）先用 alloc_proc 造 idleproc，kernel_thread→do_fork 再为每个新进程调用；返回后由 set_links 挂 proc_list、由 hash_proc 挂 hash_list，调度字段在此之前必须已是合法空值。

[GUARANTEE]
- 签名不变：static struct proc_struct *alloc_proc(void)；kmalloc 失败返回 NULL。
- 必须且只能新增这 6 项初始化（顺序不限，可各配一句中文注释）：
  proc->rq = NULL;
  proc->time_slice = 0;
  list_init(&(proc->run_link));
  skew_heap_init(&(proc->lab6_run_pool));
  proc->lab6_stride = 0;
  proc->lab6_priority = 0;
- 不得把 time_slice 设成 MAX_TIME_SLICE（会让 enqueue 的归一逻辑失效）；不得把 lab6_priority 设成 1（初值表示“未设置”，由 lab6_set_priority 归一）。
- 不得用 memset 代替 list_init，不得把 run_link 置 NULL，不得调用任何队列操作。

[SPECIFICATION]
## alloc_proc（lab6 增补）
Pre: 任意上下文可调用；不要求 sched_init 已完成（alloc_proc 不得依赖 rq）。
Post: 返回 PCB 处于 PROC_UNINIT；六个调度字段满足：
  rq == NULL；run_link 自环空链表；time_slice == 0；lab6_run_pool 三指针 NULL；lab6_stride == 0；lab6_priority == 0。
Cases:
  Case 1 kmalloc 失败 → 返回 NULL，不修改任何全局变量。
  Case 2 成功 → 只初始化本 PCB；不入队、不增加 nr_process（由 set_links 负责）。
  Case 3 idleproc（pid 0）也走本函数 → 字段同样合法；idleproc 不参与入队，但每 tick 会被 sched_class_proc_tick 置 need_resched。
  Case 4 进程被回收前可能多次 enqueue/dequeue → run_link 必须能被 list_del_init 反复使用（自环初值满足）。
Requirements: 先 memset，再基础字段，再 lab5 字段，最后 lab6 字段；不得提前把进程加入运行队列。
验收：
  a) make 编译无 warning/error；
  b) gdb 在 alloc_proc 的 return 处 p *proc，六个字段符合上表；
  c) make qemu 后 priority 能正常 fork/切换/退出，无 list 相关 panic。
````

##### 任务 1-2 prompt（interrupt_handler）

````markdown
[PROMPT]
任务：只修改 kern/trap/trap.c 的 interrupt_handler() 中 IRQ_S_TIMER 分支（标记 “//lab6 function1-2 YOUR CODE update interrupt_handler” 所在文件），把 lab5 的“每 TICK_NUM=100 个 tick 置一次 current->need_resched”改为“每个 tick 把节拍交给当前调度类”。必须直接修改真实文件。

操作要求：
1) 保留 clock_set_next_event() 与 ticks++（顺序：续期 → 计数 → 派发）；
2) 删除 ticks % TICK_NUM 的 if 块及其中的 assert/need_resched 赋值和只解释旧逻辑的注释，不得调用 print_ticks；保留分支入口处已有的 OpenSBI 续期说明；
3) 在 current != NULL 时调用 sched_class_proc_tick(current)；
4) 不调用 schedule()/proc_run()/switch_to()，不直接写 current->need_resched，不在本函数里出现 RR/Stride 的 time_slice/stride 细节；
5) 保留 IRQ_S_SOFT、default 分支与 exception_handler 全部逻辑；保留 lab3/lab5 标记行以及与本次修改无关的历史注释；
6) 原有注释（包括 “//lab6 function1-2 YOUR CODE update interrupt_handler” 占位行）保持原样、不要删除；在派发代码前加一行 “//lab6 function1-2 2410699 update interrupt_handler”，保留实验室要求的学号标记；文件 CRLF，风格不变。

[RELY]
1) trap.c 已 #include <sched.h>（第 15 行）；sched.h:52 声明 void sched_class_proc_tick(struct proc_struct *proc)；
   sched.c:37-47 实现：proc != idleproc 时转 sched_class->proc_tick(rq, proc)，否则 proc->need_resched = 1。
2) clock.c：volatile size_t ticks（第 7 行）；timebase=100000（第 28 行）→ 10ms/tick；clock_set_next_event()=sbi_set_timer(get_cycles()+timebase)（第 45 行）；OpenSBI 只挂一个定时事件，必须每拍续期。
3) libs/riscv.h:161 IRQ_S_TIMER=5；trap.c:111 已把 cause 最高位剥离。
4) proc.h:78 extern struct proc_struct *current；proc_init 之前 current==NULL，但 intr_enable 在 proc_init 之后（init.c:40-44），仍要判空防御。
5) MAX_TIME_SLICE=5（sched.h:8）→ 每个进程连续最多 5 tick≈50ms；RR_proc_tick（default_sched.c:65-75）每 tick 把 time_slice 减 1，减到 0 置 need_resched=1。Stride 的 proc_tick 由成员 C 实现，接口语义相同。
6) trap()（trap.c:226-255）只在 !in_kernel 时检查 need_resched 并调用 schedule()；内核线程在主动调度点让出。
7) 评分构建带 -DDEBUG_GRADE，print_ticks() 被调用会 panic("EOT: kernel seems ok.")，所以不能恢复 lab3 的“100 ticks 打印/关机”。

[GUARANTEE]
- 只改 IRQ_S_TIMER 分支；IRQ_S_SOFT/default/exception_handler 不动。
- 分支固定为：
      clock_set_next_event();
      ticks++;
      if (current != NULL) {
          sched_class_proc_tick(current);
      }
      break;
- 不得在分支中调用 schedule()、不得直接置 need_resched、不得修改 tf 或 current。
- 不得保留任何 ticks % TICK_NUM 逻辑；不得把 sched_class_proc_tick 放进 if (ticks % TICK_NUM == 0)。
- TICK_NUM 宏与 print_ticks() 可以保留（未被调用），不得删除以免影响其他构建。

[SPECIFICATION]
## interrupt_handler / IRQ_S_TIMER
Pre: 时钟中断在 S 态进入；tf->cause 已剥离最高位等于 IRQ_S_TIMER；current 可能为 NULL。
Post: 下一次时钟事件已挂好；ticks 加 1；current 非空时当前调度类的 proc_tick 已被调用（时间片减 1，必要时 need_resched 置 1）；中断返回后由 trap() 在返回用户态前决定是否 schedule()。
Cases:
  Case 1 current == NULL → 只续期+计数，不派发（不得空指针解引用）。
  Case 2 current == idleproc → sched_class_proc_tick 内部置 need_resched=1，cpu_idle 随即 schedule。
  Case 3 current 是用户进程 → 每 tick time_slice-1；到 0 置 need_resched；trap() 返回用户态前调用 schedule()。
  Case 4 current 是内核线程（in_kernel）→ 同样计 tick，但 trap() 不做调度检查；由内核线程主动 schedule。
Requirements: 续期必须在最前（否则丢拍后可能再也收不到中断）；不得在中断上下文直接切换进程；不得把“置 need_resched”写死在本函数，否则切换成 Stride 后 time_slice/stride 都不更新。
验收：
  a) make 编译通过；
  b) gdb 断 sched_class_proc_tick，连续 c 看到同一进程 time_slice 5→4→3→2→1→0、随后 need_resched=1 并换人；
  c) make qemu 的 priority 中 children 能持续轮转，ticks 持续增长；
  d) make grade 不因时钟停摆超时。
````

#### 实现迭代过程

本模块的实现经历了 2 次迭代，过程如下：

##### 第一次迭代：`alloc_proc` 的 6 项初始化写到了 `if (proc != NULL)` 外面

**遇到的问题：**

第一次把 lab6 的 6 项初始化放进 `alloc_proc()` 时，`if (proc != NULL)` 的右大括号被提前写在了 lab5 字段之后，六项初始化落在 `if` 外面、`return` 之前。此时 `proc` 的类型仍是 `struct proc_struct *`，所以**编译器不会报错**；但 `kmalloc` 失败返回 NULL 时，这六行会通过空指针写 PCB，触发内核态 store page fault 并 panic，也违反了“kmalloc 失败时返回 NULL、不碰全局状态”的规格。这是一个正常运行和编译都发现不了、只在失败路径才暴露的边界错误。

**问题解决策略：**

把 6 项初始化移回 `if (proc != NULL)` 内、lab5 的 `cptr/yptr/optr` 初始化之后，保持 8 空格缩进；确认右大括号在六项初始化之后、`return proc;` 在 `if` 外。提示词上把“只在 `if (proc != NULL)` 内、lab5 字段之后追加”写成 [GUARANTEE] 的硬约束，并在 [SPECIFICATION] 中单列 `Case 1 kmalloc 失败 → 返回 NULL，不修改任何全局变量`，用边界用例而不仅是编译来验收。

##### 第二次迭代：框架 `kmalloc.c` 的 `-Wint-conversion` 阻断编译

**遇到的问题：**

位置改对后执行 `make clean && make -j4`，编译停在：

```text
kern/mm/kmalloc.c:92:29: error: passing argument 1 of 'kva2page' makes pointer from integer without a cast [-Wint-conversion]
```

`__slob_free_pages(unsigned long kva, int order)` 把 `unsigned long` 直接传给形参为 `void *` 的 `kva2page`，GCC 把该警告当成 error，整棵代码树停在编译阶段，走不到链接。这是 Lab6 骨架自带的前序遗留/构建兼容问题，不是本次两处功能代码的错误。

**问题解决策略：**

在 `kern/mm/kmalloc.c:92` 把调用改为 `free_pages(kva2page((void *)kva), 1 << order);`，只做显式 `(void *)` 转换，不改变分配/释放逻辑，也不屏蔽警告。报告和提交中把它单列为“框架构建兼容性修复”，不计入模块一的功能实现。修复后编译可以走到 `ld`，此时唯一的错误是 `undefined reference to 'default_sched_class'`，原因是当时 B 的 `default_sched.c` 尚未交付，不是本模块的问题。`interrupt_handler()` 的改动没有出现返工。


经过 2 次迭代，本模块交付时：

- 编译、链接通过（仅 `user/testbss.c:29` 故意越界写 BSS 的告警）；
- 当时最终工程尚未合入 C 的 Stride，调度类绑定仍是 RR；在该联调基线下 `make qemu` 输出 `sched class: RR_scheduler`、`sched result: 1 1 1 1 1`，`priority` 正常轮转并退出（实测截图见第五节）。这些结果证明本模块的字段初始化、每 tick 派发和调度框架契约在 RR 下生效；
- `alloc_proc()` 的六项初始化在 `if (proc != NULL)` 内，`interrupt_handler()` 每 tick 调用 `sched_class_proc_tick(current)`，满足两条提示词中的 SPEC。


**关键改进点总结：**

1. 编译通过不等于边界正确：`kmalloc` 失败路径不会出现在正常运行和注入测试里，必须把 `if (proc != NULL)`、失败返回等写进 [GUARANTEE]/[SPECIFICATION] 的 Case，并由人工审查。
2. 区分“本模块功能错误”和“框架构建兼容性修复”：后者单独记录、单独说明，不能混进 `alloc_proc()`/`interrupt_handler()` 的实现，也不能为它改动验收标准。
3. 中断分支只负责把节拍交给 `sched_class_proc_tick(current)`，不直接置 `need_resched`、不调用 `schedule()`；改动保持最小，无需返工。

#### 任务 1-3：调度器框架理解

##### 1. `struct sched_class` 的每个函数指针

| 成员                    | 作用                                    | 调用时机                                                                                                                                                           |
| --------------------- | ------------------------------------- | -------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `name`                | 调度类名字，用于打印和测试识别                       | `sched_init()` 末尾 `cprintf("sched class: %s\n", sched_class->name)`（`sched.c:62`）；`tools/test_lab6.c` 断言 RR 为 `"RR_scheduler"`、Stride 为 `"stride_scheduler"`   |
| `init(rq)`            | 初始化运行队列                               | `sched_init()` 设好 `rq->max_time_slice` 后调用 `sched_class->init(rq)`（`sched.c:60`）；最终默认的 `stride_init` 初始化空堆并保证 `proc_num=0`、`max_time_slice=MAX_TIME_SLICE`；RR 模式下则由 `RR_init` 初始化空链表和同样的计数、时间片上限 |
| `enqueue(rq, proc)`   | 把就绪进程挂入就绪队列                           | `sched_class_enqueue` 包装：`wakeup_proc()` 唤醒非 current 进程时（`sched.c:75-78`）；`schedule()` 中 current 仍 RUNNABLE 时（`sched.c:97-99`）；包装对 `idleproc` 跳过（`sched.c:19`） |
| `dequeue(rq, proc)`   | 把进程从就绪队列摘除                            | `schedule()` 调用 `pick_next()` 得到非空 `next` 后紧接着调用（`sched.c:102-105`）                                                                                            |
| `pick_next(rq)`       | 按算法选下一个就绪进程，只看不摘；空队列返回 NULL           | `schedule()`（`sched.c:102`）；返回 NULL 时框架回退 `idleproc`（`sched.c:106-109`）                                                                                        |
| `proc_tick(rq, proc)` | 处理一次时钟节拍：减少剩余时间片，耗尽时置 `need_resched` | 每 tick 的 `sched_class_proc_tick()` 中，`proc != idleproc` 时调用（`sched.c:39-42`）；由 `IRQ_S_TIMER` 驱动。Stride 的 `lab6_stride` 不在 `proc_tick` 中更新，而是在 `stride_pick_next()` 选中进程时累加步长 |

**为什么用函数指针而不是固定调度函数：** ① 策略与机制分离——`schedule()` 只依赖这五个操作，不再出现任何算法细节，新增算法不用改核心调度流程；② 可替换绑定——`sched_class` 是一个全局指针，`sched_init()` 先把它绑定到最终默认的 `stride_sched_class`，再经 B 的 `sched_class_override()` 按编译宏选择（未定义宏时原样返回 Stride），框架其余部分只通过这个指针调用具体算法；③ C 没有虚函数，函数指针表就是 ucore 的“接口/虚表”，模拟面向对象多态；④ 便于扩展与测试——RR、Stride 等不同调度类可同时存在，`test_lab6.c` 能直接对每个类实例化测试，`sched.h:31-37` 的注释还预留了 SMP 的 `load_balance/get_proc` 接口。

##### 2. lab5 与 lab6 的 `struct run_queue`

对照实验5工作区源码核实：**lab5 没有 `struct run_queue`，也没有 `struct sched_class`**；实验5的 `sched.h` 只声明了 `schedule()` 和 `wakeup_proc()`，没有 `sched_init()`，`init.c` 也不调用 `sched_init()`；实验5的 PCB 中调度相关只有 `need_resched`，没有 `rq/run_link/time_slice/lab6_*`。

| 对比项 | lab5（实验5工作区源码） | lab6（当前工作区） |
| --- | --- | --- |
| 运行队列结构 | 无 `run_queue`，可运行进程都在 `proc_list` 中 | `sched.h:40-47`：`run_list`、`proc_num`、`max_time_slice`、`lab6_run_pool` |
| 就绪集合的组织 | `proc_list` 按创建顺序串起，`schedule()` 从 current 的下一个开始扫链表，找第一个 PROC_RUNNABLE | 有独立的运行队列，进程经 `enqueue` 才进入队；`proc_list` 仍保留，但不再用于选下一个进程 |
| PCB 调度字段 | 只有 `need_resched` | 新增 `rq`、`run_link`、`time_slice`、`lab6_run_pool`、`lab6_stride`、`lab6_priority`（`proc.h:62-67`） |
| 就绪容器 | 单链表（`proc_list`） | 同时预留两种：链表 `run_list`（RR 等）与斜堆根 `lab6_run_pool`（Stride） |

**为什么 lab6 的运行队列要同时支持链表和斜堆：** RR 需要 FIFO 顺序——`run_list` 是带哨兵头的双向循环链表，入队尾插、取队首、出队删除都是 O(1)，`pick_next` 只看队首不摘除；Stride 需要按 `lab6_stride` 找最小者——用斜堆优先队列，取最小是 O(1)，插入/删除的摊还时间复杂度为 O(log n)，而 `lab6_stride` 在选中进程时还要累加。两种结构存在同一个 `run_queue` 和同一个 PCB 中（`run_link` 与 `lab6_run_pool` 是两个独立的节点），任一时刻只有当前绑定的调度类使用其中一个；这样切换算法不必修改 `run_queue`/`proc_struct` 的定义，框架也不用为每个算法单独改结构。

##### 3. `sched_init()`、`wakeup_proc()`、`schedule()` 的 lab6 变化

| 函数 | lab5（实验5源码） | lab6（当前 `sched.c`） | 为什么改 |
| --- | --- | --- | --- |
| `sched_init` | 实验5没有该函数 | `sched.c:51-63`：初始化 `timer_list`；最终代码先取 `sched_class = &stride_sched_class`（55 行），再经 `sched_class_override()`（57 行；无宏时原样返回 Stride，定义 `USE_SCHED_RR` 时返回 `&default_sched_class`）；`rq = &__rq`；`rq->max_time_slice = MAX_TIME_SLICE`；调用 `sched_class->init(rq)`（最终默认调用 `stride_init`）；打印类名 `stride_scheduler` | 把“用哪个算法”变成可替换的调度类指针，并由 init 回调初始化该算法自己的运行队列；模块一实现的时钟派发、框架包装不绑定具体算法 |
| `wakeup_proc` | `sched.c:37-54`：只在关中断下把非 RUNNABLE 的进程置为 RUNNABLE、清 `wait_state`，不入任何队列 | `sched.c:65-86`：状态和 wait_state 处理相同，另外在 `proc != current` 时调用 `sched_class_enqueue(proc)`（75-78 行） | lab6 的 `schedule()` 只看运行队列，不再扫描 `proc_list`；被唤醒的进程必须入队才能被 `pick_next` 选中 |
| `schedule` | `sched.c:66-112`：清 `need_resched`，从 `proc_list` 中 current 的下一个开始循环找第一个 RUNNABLE，找不到选 `idleproc`，`next->runs++`，`next != current` 则 `proc_run(next)` | `sched.c:89-117`：清 `need_resched`；若 current 仍 RUNNABLE 则 `sched_class_enqueue(current)`（idleproc 由包装跳过）；`next = sched_class_pick_next()`；非空则 `sched_class_dequeue(next)`，为空则 `next = idleproc`；`next->runs++`；`next != current` 时 `proc_run(next)` | 通用框架只负责状态检查、入队/选人/摘除/切换的固定流程，不再知道具体算法 |

**解耦点：** `schedule()` 里没有任何 `time_slice`、`stride`、链表或斜堆判断，具体策略全部下沉到 `sched_class` 的五个回调。若只保留 lab5 的 `schedule()`，当前调度类管理的运行队列（最终默认是 Stride 的斜堆，RR 模式下是链表）根本用不上，RR/Stride 的入队、选人和出队都不生效；若只改 `schedule()` 不改 `wakeup_proc()`，被唤醒的进程没有进入运行队列，永远不会被选中，`wait/sleep` 后可能睡下去就醒不来。两者必须一起改，才能实现“就绪态 = 在运行队列里”。

##### 4. 从内核启动到调度器初始化完成的完整流程

```text
kern_init()                                      (init.c:19)
  → cons_init() → dtb_init() → pmm_init()
  → pic_init() → idt_init() → vmm_init()
  → sched_init()                                 (init.c:40 → sched.c:51-63)
       list_init(&timer_list)
       sched_class = &stride_sched_class        // 最终默认：成员 C 在模块三把这里从 RR 改为 Stride
       sched_class = sched_class_override(sched_class)  // 无 USE_SCHED_* 宏时原样返回 Stride
       rq = &__rq
       rq->max_time_slice = MAX_TIME_SLICE      // 5
       sched_class->init(rq)                    // 最终默认 stride_init: run_list 自环、lab6_run_pool=NULL、proc_num=0、max_time_slice=5
       cprintf("sched class: %s\n", sched_class->name)  // 最终默认输出 stride_scheduler
  → proc_init()                                  (init.c:41 → proc.c:1048-1083)
       alloc_proc() → idleproc (pid 0)：state=PROC_RUNNABLE, need_resched=1
       current = idleproc
       kernel_thread(init_main) → do_fork → alloc_proc() → initproc (pid 1)
  → clock_init()                                 (init.c:43 → clock.c:34-43)
       set_csr(sie, MIP_STIP); clock_set_next_event(); ticks = 0
  → intr_enable()                                (init.c:44)  // 此后才可能接收时钟中断
  → cpu_idle() → 发现 need_resched → schedule() → proc_run(next) → switch_to(...)
```

**`stride_sched_class`、`default_sched_class` 如何与框架关联：** `default_sched_class` 是 RR 调度类的符号名，并不表示它在最终工程中一定是默认类。B 在 `default_sched.c:77-84` 定义它（`.name="RR_scheduler"`），C 在 `default_sched_stride.c:111-118` 定义 `stride_sched_class`（`.name="stride_scheduler"`），`default_sched.h:6-7` 分别用 `extern` 声明；`sched.c:7` 包含该头文件。最终 `sched_init()` 在 `sched.c:55` 先把文件内的静态全局 `sched_class` 指向 `&stride_sched_class`，第 57 行再让 `sched_class = sched_class_override(sched_class)`：未定义任何 `USE_SCHED_*` 宏时原样返回传入的 Stride，定义 `USE_SCHED_RR` 时才返回 `&default_sched_class`，定义 FIFO/SJF/PRIO/MLFQ/Stride 宏时返回相应调度类（`other_sched.c:271-289`）。之后 `sched_class_enqueue/dequeue/pick_next` 等包装（`sched.c:16-35`）和 `sched_class_proc_tick` 都通过当前指针间接调到所选调度类的函数：最终默认是 Stride 的五个接口，而不是 RR 的接口。

##### 5. 进程调度流程图与 `need_resched`

下图以**时钟中断触发的调度路径**为主线，按**最终默认的 Stride 调度类**标注；同时画出 `idleproc` 返回后由 `cpu_idle()` 调度的分支和内核态返回路径。`do_wait()/do_exit()/lock()` 等主动调度点不经过时钟中断，属于图外的另一类入口。RR 模式下框架调用顺序完全相同，只是 `proc_tick` 与选择、摘除的具体回调换成 RR 版本。

```mermaid
flowchart TD
    A["时钟中断 IRQ_S_TIMER：trap → trap_dispatch → interrupt_handler"] --> B["clock_set_next_event(); ticks++"]
    B --> C{"current != NULL ?"}
    C -->|否| T0["trap() 直接返回（不检查调度）"]
    C -->|是| D["sched_class_proc_tick(current)"]
    D --> E{"current == idleproc ?"}
    E -->|是| F["idleproc：current->need_resched = 1（不减 time_slice）"]
    E -->|否| G["sched_class->proc_tick(rq, current)（最终默认：stride_proc_tick）"]
    G --> H["stride_proc_tick：time_slice > 0 才减 1；time_slice == 0 时 need_resched = 1"]
    H --> K["trap_dispatch 返回 trap()"]
    F --> K
    K --> L{"in_kernel ?（陷入前是否内核态）"}
    L -->|否：返回用户态前| PE{"current->flags 含 PF_EXITING ?"}
    PE -->|是| EX["do_exit(-E_KILLED)"]
    PE -->|否| NR{"current->need_resched ?"}
    NR -->|否| TU["恢复现场，sret 回用户态"]
    NR -->|是| M["schedule()"]
    L -->|是：内核态陷入| TK["trap() 跳过内部调度检查，恢复现场回到内核执行点"]
    TK --> IDLE["若原执行点是 cpu_idle 循环：看到 current->need_resched == 1 → schedule()"]
    IDLE --> M
    M --> N["local_intr_save()：关中断"]
    N --> O["current->need_resched = 0"]
    O --> P{"current->state == PROC_RUNNABLE ?"}
    P -->|是| P1["sched_class_enqueue(current)（idleproc 会被包装跳过）"]
    P -->|否| Q["next = sched_class_pick_next()"]
    P1 --> Q
    Q --> S{"next != NULL ?"}
    S -->|是| T["sched_class_dequeue(next)"]
    S -->|否| U["next = idleproc"]
    T --> V["next->runs++"]
    U --> V
    V --> W{"next != current ?"}
    W -->|是| X["proc_run(next)：写 satp、flush_tlb、switch_to"]
    W -->|否| Z["local_intr_restore()；schedule() 返回调用点"]
    X --> Z
```

调用顺序（普通用户进程、最终默认 Stride 下时钟耗尽时间片的情形）：

```text
时钟中断（从用户态陷入）
  → trap → trap_dispatch → interrupt_handler(IRQ_S_TIMER)
  → clock_set_next_event(); ticks++
  → current != NULL → sched_class_proc_tick(current)
       → current != idleproc → sched_class->proc_tick(rq, current)
            → stride_proc_tick: time_slice > 0 则减 1；减到 0 则 need_resched = 1
  → 返回 trap()：!in_kernel → PF_EXITING 检查（否）→ need_resched == 1
  → schedule()
       → local_intr_save()
       → current->need_resched = 0
       → current 仍 RUNNABLE → sched_class_enqueue(current)
            → 最终默认 stride_enqueue: 把 current 插回斜堆并维护 proc_num
       → next = sched_class_pick_next()
            → 最终默认 stride_pick_next: 取 lab6_run_pool 堆顶（lab6_stride 最小者），给该进程的 stride 加上 pass = BIG_STRIDE / priority（priority 为 0 时按 1 处理）
       → next 非空 → sched_class_dequeue(next)
            → 最终默认 stride_dequeue: 用 skew_heap_remove 把刚选中的堆顶进程摘除并维护 proc_num
       → next 为空 → next = idleproc
       → next->runs++
       → next != current → proc_run(next)：写 satp、flush_tlb、switch_to
       → 被切回时 local_intr_restore()；返回调用点
```

**RR 对照的差异：** 用 `-DUSE_SCHED_RR` 切回 RR 后，上图中 `stride_proc_tick` 换成 `RR_proc_tick`（同样每 tick 在 `time_slice > 0` 时减 1，到 0 置 `need_resched`），`stride_pick_next` 换成 `RR_pick_next`（返回 `run_list` 队首，不更新 stride），`stride_dequeue` 换成 `RR_dequeue`（从链表摘除）。时钟中断入口、`sched_class_proc_tick(current)`、`schedule()` 的入队—选人—摘除—切换顺序以及 `trap()` 对 `need_resched` 的检查都不变。

**两条容易漏掉的分支：** ① `current == idleproc` 时，`sched_class_proc_tick()` 直接给 idleproc 置 `need_resched=1`，不会调用 `proc_tick`；由于时钟中断发生在内核态（`in_kernel == true`），`trap()` 不在内部调度，返回 `cpu_idle()` 的循环后才由 `cpu_idle()` 调用 `schedule()`（`proc.c:114-123`）。② 其他内核线程在时钟中断返回时同样不在 `trap()` 里被抢占，只能在主动调度点调用 `schedule()`；`do_wait()/do_exit()/lock()` 等也直接调用 `schedule()`，不经过本图的时钟中断路径。

**`need_resched` 在调度过程中的作用：** ① **延迟调度**——时钟中断上下文只置标志，不在中断里切栈；对从用户态陷入的路径，`trap()` 在返回用户态前检查 `!in_kernel && current->need_resched`，满足才调用 `schedule()`。② **合并请求**——一个 tick 内多次置位只触发一次调度，`schedule()` 进入临界区后立刻把 `current->need_resched` 清零（`sched.c:95`）。③ **被动抢占与主动让出共用入口**——时钟耗尽由 `proc_tick`（或 idle 分支）置位，`do_yield()` 设置 `need_resched=1` 后也在返回用户态前的 `trap()` 中触发调度；`do_wait()/do_exit()/lock()` 等阻塞或主动让出路径则直接调用 `schedule()`，不需要先置该位。④ **限定可抢占点**——`trap()` 只在 `!in_kernel` 时检查 `need_resched`，内核线程不会被时钟中断直接抢走，只能在主动调用 `schedule()` 的地方让出。`wakeup_proc()` 本身不置 `need_resched`，所以包括最终默认的 Stride 和 RR 在内的调度类都不会仅因唤醒而立即抢占当前进程。

##### 6. 添加新调度算法 / 切换到 Stride 要改什么

以新增并切换到 Stride 为例；该切换已由成员 C 在最终代码中完成，下面同时说明“需要改什么”和“最终落在哪里”：

1. **算法实现与导出：** 在 `kern/schedule/default_sched_stride.c` 实现 `proc_stride_comp_f` 及 `stride_init/enqueue/dequeue/pick_next/proc_tick` 五个接口，并定义 `struct sched_class stride_sched_class`（`.name = "stride_scheduler"`）。`default_sched.h:7` 用 `extern` 声明该对象；RR 的 `default_sched_class` 仍保留在 `default_sched.c` 供对照。
2. `Makefile` 的 `KSRCDIR` 已包含 `kern/schedule`（第 156 行），该目录下的 `.c` 由 `listf_cc` 自动收集参与编译，新文件不需要改 Makefile。
3. **切换绑定（已完成）：** `sched.c:55` 现在先取 `sched_class = &stride_sched_class`，第 57 行再调用 `sched_class_override(sched_class)`。`other_sched.c:271-289` 在没有定义任何 `USE_SCHED_*` 宏时原样返回传入的默认指针，因此最终默认是 Stride；定义 `USE_SCHED_RR` 时返回 `&default_sched_class`，定义 `USE_SCHED_STRIDE` 时返回 `&stride_sched_class`（FIFO/SJF/PRIO/MLFQ 同理）。所以强制选 Stride 可以用 `make DEFS+=-DUSE_SCHED_STRIDE qemu`，对照 RR 用 `make DEFS+=-DUSE_SCHED_RR qemu`；不加宏则直接运行最终默认 Stride，不再需要把默认绑定从 RR 改过来。
4. `run_queue`、`proc_struct` 的字段已预留好（`lab6_run_pool/lab6_stride/lab6_priority/time_slice`），不需要改结构体；`schedule()/wakeup_proc()/sched_class_proc_tick()/trap.c` 全部不用动，具体算法只填五个回调。

**为什么这种设计便于切换算法：** ① 绑定入口集中——用哪个算法只由 `sched_init()` 里的那两行决定：先给出最终默认的 Stride，再由 `sched_class_override()` 按编译期宏覆盖；② 接口固定——五个函数签名由 `struct sched_class` 规定，编译器帮查错；③ 数据结构预留——PCB 和 `run_queue` 同时有链表与斜堆所需字段，算法只填实现；④ 可共存、可单测——RR 与 Stride 可同时链接，`test_lab6.c` 分别直接调用两个调度类；换调度类只改变 `sched_class` 指向的回调集合，模块一实现的时钟派发、`schedule()` 主流程和其他框架代码均无需改动。C 把默认绑定从 RR 换成 Stride 时实际只改了 `sched.c:55` 这一行，模块一的两处实现和通用调度流程都保持不变。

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

<span style="color:">`make grade` 输出：</span>

![make grade 输出](images/stride_make_grade.png)




在 QEMU 中运行默认的 `priority` 程序（调度类为 `RR_scheduler`），5 个子进程的优先级依次设置为 1~5：

```text
child pid 3, acc 860000, time 2010
child pid 4, acc 844000, time 2010
child pid 5, acc 844000, time 2010
child pid 6, acc 844000, time 2010
child pid 7, acc 844000, time 2010
sched result: 1 1 1 1 1
```

五个进程的累计值只相差约 2%（第一个进程略多，推测是因为它最先被调度），“sched result”一行五个数都是 1。这说明 RR 完全不看优先级，每个进程拿到的 CPU 份额几乎相同。这一点正是后面的 Stride 调度要解决的问题：Stride 下这一行会按优先级成比例。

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
![各调度算法对比测试](images/sched_bench_result.png)

时间单位 ms

| 算法 | A:平均周转 | A:平均等待 | A:平均响应 | A:总时长 | B:交互平均延迟 | B:交互最大延迟 | B:交互平均完成 | B:密集平均完成 | B:总时长 | A完成顺序(作业号) |
|---|---|---|---|---|---|---|---|---|---|---|
| FIFO | 1580 | 1138 | 1136 | 2220 | 18 | 20 | 1440 | 865 | 1440 | 0 1 2 3 4 |
| RR | 1352 | 910 | 100 | 2220 | 108 | 120 | 1357 | 1400 | 1440 | 3 1 4 2 0 |
| SJF | 906 | 464 | 462 | 2220 | 18 | 20 | 290 | 1150 | 1440 | 3 1 4 2 0 |
| PRIO | 906 | 464 | 462 | 2220 | 17 | 20 | 287 | 1425 | 1440 | 3 1 4 2 0 |
| MLFQ | 1358 | 916 | 40 | 2220 | 46 | 180 | 880 | 1440 | 1440 | 3 1 4 2 0 |
| STRIDE | 1098 | 656 | 100 | 2220 | 62 | 130 | 860 | 1440 | 1440 | 3 1 4 2 0 |

> **说明：** `PRIO` 与 `SJF` 在场景 A 的数值完全相同，是因为测试程序给“越短的作业越高的优先级”，两者选择顺序一致；差别主要体现在场景 B 的密集作业平均完成时间（`1150ms` vs `1425ms`），因为 `SJF` 非抢占，而 `PRIO` 在同优先级密集作业间按时间片轮转。

#### 结果分析

1. **FIFO 的护航效应：** 最长的 0 号作业最先执行，其余 4 个作业全部被它阻塞，平均周转时间高达 `1580ms`，比 `SJF`（`906ms`）高出约 `74%`；平均响应时间达到 `1136ms`，后续作业必须等前面的作业全部运行结束才能启动。
2. **SJF 的平均周转最优：** 作业按由短到长的顺序（`3 1 4 2 0`）依次完成，等待时间之和最小（平均等待 `464ms`、平均周转 `906ms`）。其代价是需要预先获知作业运行时间（本测试中由进程自己声明），并且会明显推迟长/密集作业——场景 B 中密集作业平均完成时间为 `1150ms`（`PRIO` 为 `1425ms`），而 `FIFO` 为 `865ms`，极端情况下长作业可能发生饥饿。
3. **RR 与 MLFQ 的响应最优：** 场景 A 中 `RR` 平均响应时间为 `100ms`，`MLFQ` 进一步降到 `40ms`，远优于 `FIFO`（`1136ms`）和 `SJF/PRIO`（`462ms`）。`MLFQ` 更快是因为新进程进入最高优先级队列且时间片更短（仅 2 个 tick），能更快轮流获得首次调度；但两者的平均周转时间不如 `SJF`（`RR` 为 `1352ms`、`MLFQ` 为 `1358ms`，对比 `SJF` 为 `906ms`）。
4. **场景 B 交互作业对比：**
   - `SJF / PRIO` 借助先验的短作业/高优先级信息，使交互作业在 `290ms / 287ms` 内即完成。
   - `MLFQ` 不依赖任何先验信息，通过运行行为识别交互任务，交互平均延迟低至 `46ms`（显著优于 `RR` 的 `108ms`），交互平均完成时间 `880ms` 也明显优于 `RR`（`1357ms`）和 `FIFO`（`1440ms`）；但由于队列降级或等待提升的影响，偶发最大 `yield` 延迟达到 `180ms`。
   - `RR` 交互平均完成时间为 `1357ms`，接近 `FIFO` 的 `1440ms`，因为交互作业每次 `yield` 后都要排到队列末尾，等待 CPU 密集作业用完时间片（交互平均延迟 `108ms`、最大延迟 `120ms`）。
   - `FIFO` 的 `yield` 延迟极低（平均 `18ms`、最大 `20ms`）只是假象：交互作业实际上一直等到密集作业全部跑完才开始集中执行，因此衡量交互体验应看“交互平均完成时间”（`1440ms`）。
5. **总时长不变：** 6 种算法的总时长完全一致（场景 A 均为 `2220ms`，场景 B 均为 `1440ms`），说明在当前规模下上下文切换开销可以忽略，调度算法决定的是任务完成顺序与 CPU 分配公平性，而非总工作量。
6. **Stride 的折中与按比例调度特性：** 场景 A 中 `STRIDE` 的平均周转（`1098ms`）与平均等待（`656ms`）均介于 `SJF`（`906ms / 464ms`）与 `RR`（`1352ms / 910ms`）之间，平均响应（`100ms`）与 `RR` 持平；场景 B 中，因高优先级交互任务步长更小、获得更高比例的 CPU 份额，交互平均延迟降至 `62ms`、最大延迟 `130ms`，交互平均完成时间达到 `860ms`（与 `MLFQ` 的 `880ms` 接近，大幅优于 `RR` 的 `1357ms`），同时又不像 `SJF` 那样完全阻塞低优先级/密集型作业，兼顾了响应效率与公平性。

#### 各算法适用范围

| 算法 | 适用场景 | 不适用场景 |
| --- | --- | --- |
| FIFO | 作业长度相近的批处理场景，追求实现简单、极低调度与切换开销 | 长短作业混合（易产生护航效应）以及对响应时间敏感的交互式系统 |
| SJF | 运行时间已知或可准确预估的批处理系统，追求最小平均周转时间 | 无法预知作业运行时长的场景；长作业在持续短作业到达时易发生饥饿 |
| PRIO（静态优先级） | 任务重要性区分明显的系统（如实时控制任务、关键内核任务） | 缺乏老化（Aging）机制时，低优先级进程容易长期得不到调度而饥饿 |
| RR | 通用分时系统，注重基础公平性与较快的交互响应 | 对平均周转时间要求苛刻，或需要按优先级差异化分配资源的场景 |
| MLFQ | 交互型与计算密集型混合的通用系统，且无需预先获知任务运行时间 | 参数（队列层数、各级时间片、优先级提升周期）调优复杂；若无限制，易被“在时间片耗尽前刻意主动 `yield`”的进程利用 |
| STRIDE | 需要按权重/优先级成比例分配 CPU 资源、同时避免低优先级任务饥饿的场景 | 追求绝对最短平均周转时间的场景 |

#### 局限

抢占仅发生在时钟节拍边界： `wakeup_proc()` 唤醒更高优先级进程时不会立即触发抢占，因此当前的 `PRIO` 实际表现为“时间片/节拍边界处抢占”，高优先级任务就绪后仍需等到节拍边界才能完成切换。

单核与时钟精度限制： 实验运行在单核环境下，且时钟中断精度为 `10ms`，既无法考察多核环境下的负载均衡与核间迁移开销，也无法刻画低于 `10ms` 粒度的细微调度延迟。

进程控制块字段复用： 为保持与原有实验框架兼容，未修改 `struct proc_struct` 结构，测试所需的提示值直接复用了原有的 `lab6_priority` 和 `lab6_stride` 字段。

调度器覆盖范围有限： 目前完成了 `FIFO`、`RR`、`SJF`、`PRIO`、`MLFQ` 与 `STRIDE` 的实现与对比，尚未进一步实现抢占式的最短剩余时间优先调度（`SRTF`）或完全公平调度器（`CFS`）。



### <span style="color:">功能模块三：Stride 调度算法</span>

**负责人：2411570-何美璇**

#### 模块功能描述

<span style="color:">**需要实现/修改的函数（均在 `kern/schedule/default_sched_stride.c`，另在 `sched.c` 中改一行）：**</span>

```c
static int proc_stride_comp_f(void *a, void *b);
static void stride_init(struct run_queue *rq);
static void stride_enqueue(struct run_queue *rq, struct proc_struct *proc);
static void stride_dequeue(struct run_queue *rq, struct proc_struct *proc);
static struct proc_struct *stride_pick_next(struct run_queue *rq);
static void stride_proc_tick(struct run_queue *rq, struct proc_struct *proc);
struct sched_class stride_sched_class;   // 把上面五个接口函数接入通用调度框架
```

<span style="color:">**功能说明：**</span>

<span style="color:">**1）总体思路：** 调度框架 `sched.c` 和 RR 一样不需要改，Stride 只是换了运行队列的组织方式和选人规则。每个进程有一个 stride，每次选 stride 最小的进程运行，被选中后 stride 加上步长 `BIG_STRIDE / priority`。优先级越大步长越小，stride 增长越慢，被选中的次数越多。运行队列用斜堆保存，堆顶就是 stride 最小的进程，不需要每次扫描整个队列。</span>

<span style="color:">**2）各文件修改：** `kern/schedule/default_sched_stride.c` 实现六个函数并定义 `stride_sched_class`；`kern/schedule/sched.c` 的 `sched_init` 里把默认调度类换成 `stride_sched_class`。</span>

<span style="color:">**3）关键逻辑：** stride 只在 `stride_pick_next` 里增加；比较函数用有符号差值处理回绕；`proc_num`、`proc->rq` 和堆的内容保持一致。下面按代码分段说明每一段做什么、为什么这样写。</span>

<span style="color:">**实现代码：**</span>

<span style="color:">**（1）`default_sched_stride.c`：数据结构约定、`BIG_STRIDE` 和比较函数。** 比较函数决定斜堆的顺序，要在 stride 回绕后仍然正确。</span>

```c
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
```

<span style="color">说明：`BIG_STRIDE` 取 `0x7FFFFFFF`，因为最大步长就是 `BIG_STRIDE`（优先级最小按 1 处理），队列里任意两个进程的 stride 之差不超过最大步长，差值小于 2^31 才能用 `int32_t` 表示。比较时要先做无符号减法再转成 `int32_t`，直接比较两个 `uint32_t` 的话，回绕后较小的值会被当成最大。返回值只能是 -1、0、1，因为 `skew_heap_merge` 里判断的是 `comp(a, b) == -1`。</span>

<span style="color:">**（2）`default_sched_stride.c`：`stride_init`、`stride_enqueue`、`stride_dequeue`。** 这三个函数维护斜堆和运行队列的状态。</span>

```c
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
```

<span style="color:">说明：`stride_init` 把堆根置空、`proc_num` 置 0，并自己设置 `max_time_slice`，评分测试会先把 `run_queue` 清零再调用 `init`。`stride_enqueue` 用 `assert(proc->rq == NULL)` 防止重复入队，时间片只在为 0 或越界时重置，中途 yield 回来的进程保留剩余时间片，入队时不改 stride。`stride_dequeue` 用 `skew_heap_remove` 摘除任意位置的节点并接收新的堆根，之后用 `skew_heap_init` 把节点恢复为空节点，再次入队时不会带着旧的指针；`proc->rq`、`proc_num` 与堆同步变化。</span>

<span style="color:">**（3）`default_sched_stride.c`：`stride_pick_next` 和 `stride_proc_tick`。** 选出 stride 最小的进程并更新它的 stride，每个时钟节拍消耗一个时间片。</span>

```c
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
```

<span style="color:">说明：`stride_pick_next` 只看堆顶、不摘除，摘除由 `schedule()` 紧接着调用的 `dequeue` 完成；队列为空返回 `NULL`，框架会切换到 `idleproc`。优先级为 0 时按 1 处理，避免除以 0。stride 在这里更新时进程还在堆里，这是安全的：`skew_heap_remove` 只使用被删节点的 `parent`、`left`、`right`，不会再比较它的 stride。`stride_proc_tick` 与 RR 相同，先判断 `time_slice > 0` 再减，避免下溢。</span>

<span style="color:">**（4）`default_sched_stride.c`：定义 `stride_sched_class`。** 把上面的函数接入调度框架，`name` 必须是 `"stride_scheduler"`，评分测试会检查。</span>

```c
struct sched_class stride_sched_class = {
    .name = "stride_scheduler",
    .init = stride_init,
    .enqueue = stride_enqueue,
    .dequeue = stride_dequeue,
    .pick_next = stride_pick_next,
    .proc_tick = stride_proc_tick,
};
```

<span style="color:">**（5）`sched.c`：切换调度类。** `sched_init` 中的修改只有一行（其后保留 Challenge 1 的 `sched_class_override`）：</span>

```diff
-    sched_class = &default_sched_class;
+    sched_class = &stride_sched_class; // lab6 function3：默认调度类由 RR 换成 Stride
```

<span style="color:">说明：不做这一步，系统运行的仍是 RR，`sched class:` 一行会显示 `RR_scheduler`，Stride 的代码不会被用到。`sched_class_override` 在没有定义 `USE_SCHED_*` 宏时原样返回，所以默认运行 Stride，用 `-DUSE_SCHED_RR` 仍可切回 RR。</span>

#### 最终提示词

````markdown
[PROMPT]
任务：修改文件 kern/schedule/default_sched_stride.c，实现 lab6 的“Stride 调度类”功能模块。位置是带 “//lab6 function3 YOUR CODE” 的标记处。需要实现的函数有 proc_stride_comp_f、stride_init、stride_enqueue、stride_dequeue、stride_pick_next、stride_proc_tick，并在文件末尾定义 struct sched_class stride_sched_class（name 必须是 "stride_scheduler"），把五个调度接口接入通用调度框架。另外修改 kern/schedule/sched.c：只把 sched_init 里的 sched_class = &default_sched_class; 改成 sched_class = &stride_sched_class;，其余不动。

操作要求：你必须在项目中修改实际文件，而不是仅展示代码。保留文件开头已有的 #include；只改动标记处；不要修改 default_sched.c（RR，成员 B 负责）、other_sched.c（Challenge 1）、proc.h、proc.c、trap.c，以及 sched.c 中上述一行以外的内容；把标记中的 “YOUR CODE” 替换为学号 2411570。default_sched_stride.c 保持原有的 LF 换行，sched.c 保持 CRLF 换行，沿用原有代码风格与缩进。除 stride_sched_class 外不得新增对外可见的全局符号，其余函数都用 static。

输出要求：直接进行文件操作，使用下面 [RELY]、[GUARANTEE]、[SPECIFICATION] 部分的信息，以工程真实代码为准，不要引入无关功能（不要加多核锁，不要实现 stride 的重置或老化）。完成后用 make 确认可以编译，运行 priority 程序并给出 sched result，最后用简短文字说明每个函数处理了哪些边界情况。

[RELY]
1) Stride 调度规则：每个可运行进程有一个 stride 和一个步长 pass = BIG_STRIDE / priority；每次调度选择 stride 最小的进程，选中后把它的 stride 加上 pass；优先级越大步长越小，被选中的次数越多，时间片数与优先级成正比。
2) 斜堆（libs/skew_heap.h）是最小堆：skew_heap_init(a)；skew_heap_insert(a, b, comp) 把节点 b 插入以 a 为根的堆并返回新根；skew_heap_remove(a, b, comp) 从以 a 为根的堆中删除节点 b 并返回新根，b 可以在堆中任意位置，删除时只使用 b 的 parent、left、right，不会再比较 b 的 stride；compare_f 的类型是 int (*)(void *a, void *b)，skew_heap_merge 内部用 comp(a, b) == -1 判断 a 是否作为堆根，所以比较函数只能返回 -1、0、1。
   struct run_queue { list_entry_t run_list; unsigned int proc_num; int max_time_slice; skew_heap_entry_t *lab6_run_pool; };   // lab6_run_pool 是堆根，队列为空时为 NULL
   struct proc_struct 中与调度有关的字段：skew_heap_entry_t lab6_run_pool（进程在堆中的节点）、uint32_t lab6_stride、uint32_t lab6_priority、int time_slice、struct run_queue *rq、volatile bool need_resched。成员 A 的 alloc_proc 已把新进程初始化为 rq=NULL、time_slice=0、skew_heap_init(&proc->lab6_run_pool)、lab6_stride=0、lab6_priority=0。lab6_priority 由用户态 lab6_setpriority 设置，设置之前为 0。le2proc(le, member) 由链表或堆节点还原 proc_struct 指针。
3) 框架如何调用这五个接口（sched.c，由成员 A 保证）：
   - sched_init：rq->max_time_slice = MAX_TIME_SLICE 后调用 init(rq)；紧接着 Challenge 1 的 sched_class_override 会被调用，未定义 USE_SCHED_* 宏时原样返回，不要改动；
   - schedule()：need_resched=0；若 current 仍是 RUNNABLE 则 enqueue(current)（idleproc 不入队）；next = pick_next()，非空则 dequeue(next)，为空则运行 idleproc。也就是先 pick_next 再 dequeue，pick_next 执行时进程还在堆里；
   - wakeup_proc：被唤醒且不是 current 的进程调用 enqueue；
   - 时钟中断每个 tick 调用 sched_class_proc_tick(current)，idleproc 由框架直接置 need_resched=1，其余进程才会调到 proc_tick。
4) 评分注入测试（tools/test_lab6.c）对 Stride 的检查：stride_sched_class.name 等于 "stride_scheduler" 且五个函数指针都非空；对一个被 memset 清零的 run_queue 调用 init 后，proc_num==0 且 lab6_run_pool==NULL；两个 mock 进程（pid 101，优先级 1，stride 0；pid 102，优先级 2，stride 100，节点都已 skew_heap_init）依次入队后，proc_num==2 且 lab6_run_pool 非空；pick_next 返回 pid 101，且 101 的 lab6_stride 大于 0；time_slice 为 1 时调用 proc_tick 后 time_slice==0 且 need_resched==1；再依次 dequeue 两个进程后，proc_num==0 且 lab6_run_pool==NULL。
5) user/priority.c：父进程优先级设为 6，fork 出 5 个子进程，子进程各自把优先级设为 1 到 5，运行到 gettime_msec 超过 2000 后退出；最后按各子进程累计值与第一个子进程的比值打印 sched result。指导书给出的参考输出中，累计值约为 316000、460000、620000、788000、944000，随优先级递增。
6) 单核系统；enqueue、dequeue、pick_next 都在关中断的临界区内被调用，Stride 内部不需要加锁。

[GUARANTEE]
- 函数签名必须与 sched_class 中的函数指针类型一致：
  static int proc_stride_comp_f(void *a, void *b);
  static void stride_init(struct run_queue *rq);
  static void stride_enqueue(struct run_queue *rq, struct proc_struct *proc);
  static void stride_dequeue(struct run_queue *rq, struct proc_struct *proc);
  static struct proc_struct *stride_pick_next(struct run_queue *rq);
  static void stride_proc_tick(struct run_queue *rq, struct proc_struct *proc);
  struct sched_class stride_sched_class = { .name = "stride_scheduler", .init = stride_init, ... };
- BIG_STRIDE 在 default_sched_stride.c 内用 #define 定义为 0x7FFFFFFF。步长最大为 BIG_STRIDE（优先级最小按 1 处理），队列中任意两个进程的 stride 之差不超过最大步长，所以差值小于 2^31，可以用 int32_t 表示；
- 状态一致性：任意时刻 rq->proc_num 等于堆中的进程节点数；进程在堆中 ⇔ proc->rq == rq；
- 只修改 lab6_stride、lab6_run_pool、time_slice、rq 和 need_resched，不得修改 lab6_priority。

[SPECIFICATION]
## proc_stride_comp_f
Pre-Condition: a、b 分别是两个进程的 lab6_run_pool 节点指针。
Post-Condition: a 的 stride 小于 b 返回 -1，相等返回 0，大于返回 1。
Requirements: 先做无符号减法，再把差值转成 int32_t，用差值的符号判断；不得直接比较两个 uint32_t（stride 回绕后顺序会反）；不得直接返回差值本身（skew_heap_merge 只认 -1）。
## stride_init
Pre-Condition: rq 指向一个存储空间有效的 run_queue（内容可能是随机值或全 0）。
Post-Condition: run_list 为空链表，lab6_run_pool==NULL，proc_num==0，max_time_slice==MAX_TIME_SLICE。
Requirements: max_time_slice 在 init 内部设置，不依赖调用者事先赋值。
## stride_enqueue
Pre-Condition: proc 当前不在任何队列中（proc->rq==NULL）。
Post-Condition: proc 的堆节点已插入 rq->lab6_run_pool，并更新堆根；proc->rq==rq；proc_num 加 1；proc->time_slice 属于 [1, max_time_slice]。
  Case 1: proc->rq 不为 NULL（重复入队）→ assert 失败。
  Case 2: proc->time_slice==0（刚创建或刚用完）或大于 max_time_slice（异常值）→ 重置为 max_time_slice。
  Case 3: 0 < time_slice <= max_time_slice（例如进程中途 yield）→ 保持原值，不得重新装满。
Requirements: 不得在这里修改 lab6_stride，stride 只在 pick_next 里增加。
## stride_dequeue
Pre-Condition: proc 在 rq 中。
Post-Condition: proc 的节点已从堆中摘除并更新堆根，节点恢复为空节点（skew_heap_init）；proc->rq==NULL；proc_num 减 1；最后一个进程摘除后 lab6_run_pool==NULL。
  Case 1: proc 不在 rq 中（proc->rq 不等于 rq，或 proc_num 为 0）→ assert 失败。
Requirements: 摘除堆中任意位置的节点都要用 skew_heap_remove，并接收它返回的新根。
## stride_pick_next
Pre-Condition: 无。
Post-Condition: 返回堆顶进程（用 le2proc 还原），并把它的 lab6_stride 加上步长；不摘除，不改变其他字段。
  Case 1: 队列为空（lab6_run_pool==NULL）→ 返回 NULL。
  Case 2: lab6_priority==0 → 按优先级 1 处理，stride 加 BIG_STRIDE，不得做除以 0。
  Case 3: lab6_priority>0 → stride 加 BIG_STRIDE / lab6_priority。
Requirements: stride 只能在这里更新；返回的进程仍在堆里，由 schedule() 随后调用 dequeue 摘除。
## stride_proc_tick
Pre-Condition: proc 是当前正在运行的非 idle 进程。
Post-Condition: time_slice 大于 0 时减 1；减到 0 时置 need_resched=1。
  Case 1: time_slice 已经是 0 → 不得下溢成负数，仍保持 need_resched=1。
Requirements: 不在这里直接调用 schedule()；重新调度由 trap() 在返回前检查 need_resched 触发。
## stride_sched_class 与 sched_init
stride_sched_class 的 name 为 "stride_scheduler"，五个函数指针依次指向上面的五个函数。sched_init 中只把默认调度类改为 &stride_sched_class，启动时应输出 sched class: stride_scheduler。

````

#### 实现迭代过程

<span style="color:">本模块共经历 1 轮迭代。</span>

##### 第一次迭代

<span style="color:">**遇到的问题：**</span>

1. <span style="color:">stride 更新位置：指导书要求在 `pick_next` 里更新 stride，评分测试在一次 `pick_next` 之后断言 `mock_proc1.lab6_stride > 0`，并且选择顺序以入队时的 stride 为准。对照实验把“加步长”放到 `enqueue` 里，评分测试在 `test_lab6.c` 第 104 行断言失败（`p != NULL && p->pid == 101`）。</span>
2. <span style="color:">优先级为 0：`alloc_proc` 把新进程的 `lab6_priority` 设为 0，用户进程运行后才通过系统调用设置优先级，所以 `pick_next` 可能遇到优先级为 0 的进程。RISC-V 的整数除以 0 不会触发异常，无符号除法得到全 1（`0xFFFFFFFF`），stride 加上它相当于减 1，而不是加一个大步长。对照实验去掉这一处理后，`priority` 的输出没有变化（`sched result` 仍是 `1 2 3 3 4`），说明这个测试发现不了该问题，只能靠提示词明确写出。</span>
3. <span style="color:">`pick_next` 修改的是仍在堆里的进程的 stride：`schedule()` 先 `pick_next` 再 `dequeue`，担心修改 stride 会破坏堆的顺序。阅读 `skew_heap_remove` 后确认它只使用被删节点的 `parent`、`left`、`right`，不再比较该节点的 stride，所以在 `pick_next` 里更新是安全的。</span>

<span style="color:">**问题解决策略：**</span>

1. <span style="color:">在 `[RELY]` 第 4 条列出评分注入测试对 Stride 的检查，在 `stride_pick_next` 的 Requirements 中规定 stride 只能在 `pick_next` 里更新，`stride_enqueue` 不得修改 stride。</span>
2. <span style="color:">在 `stride_pick_next` 的 Case 2 写明优先级为 0 按 1 处理，不得做除以 0。</span>
3. <span style="color:">在 `[RELY]` 第 2、3 条写明 `skew_heap_remove` 的行为和 `schedule()` 先 `pick_next` 再 `dequeue` 的顺序。</span>

#### 指导书要求的分析

<span style="color:">**1. 为什么经过足够多的时间片后，每个进程分到的时间片数与优先级成正比**</span>

<span style="color:">设进程 i 的优先级为 P_i，步长 pass_i = BIG_STRIDE / P_i，到某一时刻共被选中 n_i 次，stride 初值为 0，则它的 stride 等于 n_i × pass_i。</span>

<span style="color:">先说明一个结论：任何时刻，运行队列中最大的 stride 与最小的 stride 之差不超过 PASS_MAX（最大的步长），证明见 2. 提问 1。</span>

<span style="color:">由这个结论，任意两个进程 i、j 满足：|n_i × pass_i - n_j × pass_j| ≤ PASS_MAX。右边是常数，而左边的两项随时间不断增大，所以相对误差趋于 0，也就是 n_i × pass_i ≈ n_j × pass_j，得到 n_i : n_j ≈ pass_j : pass_i = P_i : P_j。因此时间片数与优先级成正比。这里假设进程一直处于可运行状态，并且每次都用完时间片。</span>

<span style="color:">对应到 `priority` 程序：运行 2 秒时 `sched result` 为 `1 2 3 3 4`，运行 20 秒时为 `1 2 3 4 5`，时间越长越接近 1:2:3:4:5，与上面的结论一致。</span>

<span style="color:">**2. 指导书中关于溢出的两个提问**</span>

提问 1（如何证明 STRIDE_MAX - STRIDE_MIN ≤ PASS_MAX）：用归纳法：开始时所有 stride 都是 0，结论成立。每次调度选的是 stride 最小的进程，把它的 stride 加上它的步长（不超过 PASS_MAX）。调度后新的最小值不会比原来的最小值小。如果新的最大值是刚被选中的进程，它等于旧的最小值加上一个步长，与新的最小值之差不超过 PASS_MAX；否则最大值没有变，最小值没有变小，差值不会变大。所以差值始终不超过 PASS_MAX。

提问 2（32 位无符号 stride 下 BIG_STRIDE 取多少才能保证比较正确）：优先级最小为 1，最大步长就是 BIG_STRIDE，任意两个 stride 之差不超过 BIG_STRIDE，要让这个差值用 `int32_t` 表示不出错，必须小于 2^31，所以 BIG_STRIDE 最大取 `0x7FFFFFFF`，本实验就取这个值。

## 五、测试与验证

### 5.1 测试执行与结果

**模块一（成员 A）RR 验证细节：** 在 WSL 下执行 `make clean && make -j4`，编译、链接通过；仅有 `user/testbss.c:29` 的数组越界告警，这是该测试用例故意越界写 BSS，不是错误。`make qemu` 默认调度类输出 `sched class: RR_scheduler`。`priority` 的 5 个子进程（优先级依次设为 1~5）运行约 2010ms 后结果如下：

| pid | acc | time(ms) |
| --- | --- | --- |
| 3 | 808000 | 2010 |
| 4 | 852000 | 2010 |
| 5 | 776000 | 2010 |
| 6 | 820000 | 2010 |
| 7 | 808000 | 2010 |

主进程输出 `sched result: 1 1 1 1 1`，五个子进程的 `acc` 在 776000~852000 之间、均值 812800，虽优先级不同但获得的 CPU 时间基本均等（各进程相对均值偏差约 ±5%），说明 `RR_proc_tick` 每 tick 的时间片递减和轮转已经生效；最后正常输出 `all user-mode processes have quit.` 与 `init check memory pass.`，末尾 `initproc exit.` 的 panic 是正常收尾。

<span style="color:">**模块三（成员 C）Stride 调度验证：** 以下测试在模块三合入后的完整工程上运行，命令都在 `code` 目录下执行。</span>

| <span style="color:">编号</span> | <span style="color:">测试内容</span> | <span style="color:">运行命令</span> | <span style="color:">预期结果</span> | <span style="color:">截图</span> |
| --- | --- | --- | --- | --- |
| <span style="color:">1</span> | <span style="color:">评分测试（含 RR、Stride 注入测试和 priority 等用户程序检查）</span> | <span style="color:">`make grade`</span> | <span style="color:">输出 `RR Scheduler: OK`、`Stride Scheduler: OK`、`check output: OK`，最后一行 `Total Score: 60/60`</span> | <span style="color:">图 5-1</span> |
| <span style="color:">2</span> | <span style="color:">priority 默认运行（Stride）</span> | <span style="color:">`make qemu`</span> | <span style="color:">输出 `sched class: stride_scheduler`；五个子进程累计值随优先级递增；`sched result: 1 2 3 3 4`</span> | <span style="color:">图 5-2</span> |
| <span style="color:">3</span> | <span style="color:">延长运行时间的对照</span> | <span style="color:">把 `user/priority.c` 的 `MAX_TIME` 改为 20000，`make clean` 后 `make qemu`</span> | <span style="color:">累计值之比接近 1:2:3:4:5，`sched result: 1 2 3 4 5`；验证后改回 2000</span> | <span style="color:">图 5-3</span> |
| <span style="color:">4</span> | <span style="color:">RR 对照</span> | <span style="color:">`make clean` 后 `make DEFS+=-DUSE_SCHED_RR qemu`</span> | <span style="color:">输出 `sched class: RR_scheduler`；`sched result: 1 1 1 1 1`</span> | <span style="color:">图 5-4</span> |

<span style="color:">结果分析：Stride 下优先级越高的进程累计值越大，RR 下五个进程的累计值基本相同，说明 Stride 按优先级分配了 CPU。2 秒的测试里总共只有约 40 个时间片，`sched result` 为 `1 2 3 3 4`；运行时间延长到 20 秒后变为 `1 2 3 4 5`，更接近优先级之比。累计值的具体数值与机器速度有关，请以截图为准。</span>

### 5.2 关键测试截图展示

**1. 模块一：默认 RR 下 priority 测试（成员 A）：**

![RR priority QEMU 输出（一）：启动到 priority 就绪，可见 sched class: RR_scheduler](images/lab6_priority_rr_1.png)

![RR priority QEMU 输出（二）：priority 的完整输出，可见 sched result: 1 1 1 1 1 与正常收尾](images/lab6_priority_rr_2.png)

注：以上为默认 RR 下的 QEMU 验证；完整 `make grade` 的 60/60、Stride 调度现象与对应截图需等成员 C 完成 Stride 后再补。

**2. 模块三：Stride 调度与 RR 对照测试（成员 C）：**

<span style="color:">make grade 输出：（图 5-1）</span>

![make grade 输出（图 5-1）](images/stride_make_grade.png)

<span style="color:">priority 在 Stride 下的运行结果：（图 5-2）</span>

<img src="images/stride_priority.png" alt="priority 在 Stride 下的运行结果（图 5-2）" width="500">

<span style="color:">MAX_TIME 改为 20000 后的运行结果：（图 5-3）</span>

<img src="images/stride_priority_20s.png" alt="MAX_TIME 改为 20000 后的运行结果（图 5-3，可选）" width="500">

<span style="color:">切回 RR 后的运行结果：（图 5-4）</span>

<img src="images/rr_priority_compare.png" alt="切回 RR 后的运行结果（图 5-4）" width="500">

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
| 先来先服务（FIFO）与护航效应| 在 Challenge 1 中实现非抢占式 FIFO 调度，并通过“长作业先于短作业提交”的基准场景定量复现了原理中的护航效应（Convoy Effect）：长作业阻塞后续所有短作业，导致平均周转时间与平均响应时间显著恶化。 |
| 短作业优先（SJF） | 在 Challenge 1 中通过进程主动声明预估长度实现非抢占式 SJF，定量验证了原理结论：在批处理场景下能够取得最低的平均周转时间和平均等待时间，但依赖作业长度先验信息且容易推迟长作业。 |
| 多级反馈队列（MLFQ） | 在 Challenge 1 中实现了 3 层队列（时间片分别为 2 / 4 / 8 tick）的 MLFQ：新进程入最高层、耗尽时间片降级、主动让出保持层级，并引入每 100 tick 的全局优先级提升（Priority Boost）防止饥饿，体现了无需先验知识即可兼顾交互响应与长作业吞吐的自适应调度思想。 |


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

这次最大的体会是先把调度框架的契约读清楚，再把约束写进提示词：`alloc_proc` 不能只靠 `memset`，必须显式 `list_init`/`skew_heap_init`；时钟中断要把节拍交给 `sched_class_proc_tick(current)`，不能沿用 100 tick，也不能直接置 `need_resched` 或调用 `schedule()`。用 [RELY] 给出真实字段与调用链、用 [GUARANTEE] 写禁止项、用 [SPECIFICATION] 写清边界与可执行验收，能明显减少 AI 生成“看起来能跑但不合框架”的代码；同时严格不改 B/C 的文件，保留原始占位标记并在实现处标注学号，收尾逐项核对标记位置、边界条件与注释归属，保证多人合并时边界清晰。

**成员 B（李烁菲2411433）：**
在本次 AI 协作开发过程中，我体会到高质量的提示词要建立在“先读懂真实工程约束”的基础上：编写提示词前先梳理 `sched.c`、`proc.c` 与 `tools/test_lab6.c` 的调用契约，将清零初始化、`list_del_init` 自环复位、`yield` 保留剩余时间片等边界拆解为明确的 `[RELY]` 与 `[SPECIFICATION]`，使核心调度模块得以一次性通过编译与 `make grade`。同时，在多人协作中通过提示词严格限定可修改的文件范围与禁止改动公共结构体，有效避免了代码合入冲突；而在 Challenge 基准测试中，AI 高效完成了多调度器与自动化统计脚本的编写，开发者则重点把关“时钟精度校准”、“父进程轮询干扰”及“完成时间与延迟指标误导”等语义问题，通过实机运行与 `-icount` 可复现日志完成闭环验证，大幅提升了开发与对比分析效率。

**成员 C（何美璇 2411570）：**

<span style="color:">在本次 AI 协作开发中，我体会到提示词里的每一条约束最好都能对应一个可以验证的现象。写提示词之前，我先读了 `tools/test_lab6.c`、`libs/skew_heap.h` 和指导书中的 Stride 部分，把评分测试对 stride 更新位置、队列清零后初始化等要求写进 `[RELY]` 和 `[SPECIFICATION]`。之后用对照实验确认这些约束确实必要：把 stride 放到入队时更新，评分测试断言失败。这样出错时能很快判断问题出在哪一条约束。另外，2 秒的 `priority` 测试只有约 40 个时间片，`sched result` 是 `1 2 3 3 4`，需要自己判断是实现有错还是测试时间太短；把运行时间延长到 20 秒后结果变成 `1 2 3 4 5`，才确认实现是正确的。AI 生成代码之后，开发者仍要自己设计验证方法并判断输出是否合理。</span>
