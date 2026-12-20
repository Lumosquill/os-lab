# Lab 6 提示词

## 2410699 张欣妍（成员 A）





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
