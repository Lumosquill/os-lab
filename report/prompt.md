# Lab 6 提示词

## 2410699 张欣妍（成员 A）

### 功能模块一提示词（任务 1-1：alloc_proc 补齐 Lab6 调度字段）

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

### 功能模块一提示词（任务 1-2：interrupt_handler 每 tick 派发节拍）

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

## 2411433 李烁菲（成员 B）

### 功能模块二提示词（Round Robin）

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

[ITERATION]
编写提示词前先读了 tools/test_lab6.c，发现评分注入测试会把 run_queue 整个 memset 清零后直接调用 init，再断言 max_time_slice==MAX_TIME_SLICE。标准 ucore 的 RR_init 只做 list_init 和 proc_num=0，把 max_time_slice 留给 sched_init 去设置；按那种写法这条断言会失败。因此把“max_time_slice 必须由 init 自己设置”写进了 [RELY] 第 5 条和 [SPECIFICATION] 的 RR_init Requirements。
把 RR_enqueue 的时间片规则拆成了 Case 2 / Case 3 两条：time_slice 为 0 或超过上限才重置，中途 yield 回来的进程保留剩余时间片，避免 AI 写成“入队一律装满时间片”，那会让反复 yield 的进程获得不公平的额外 CPU。
RR_dequeue 的 Requirements 里单独强调 list_del_init：schedule() 摘除的进程之后还会再入队，如果只 list_del，节点的 prev/next 不会复位，重复入队断言就无法判断它是否还在链表中。
实现一次通过编译和 make grade，没有返工。
````

### Challenge 1 提示词（FIFO / SJF / 静态优先级 / MLFQ 与定量对比）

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



## 2411570 何美璇（成员 C）

### 功能模块三提示词（Stride 调度算法）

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
