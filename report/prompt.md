# Lab 5 提示词（prompt.md）

## 2410699 张欣妍（成员 A）

### 1. 功能模块一主提示词（syscall.c + trap.c + pmm.c）

````markdown
[PROMPT]
任务：在 lab5 骨架中实现“用户态系统调用”功能模块，只改三处，必须修改真实文件：
(1) kern/syscall/syscall.c 的 “//lab5 function1 YOUR CODE” 处：实现 void syscall(void) 与 9 个 static sys_*（sys_exit/sys_fork/sys_wait/sys_exec/sys_yield/sys_kill/sys_getpid/sys_putc/sys_pgdir）；
(2) kern/trap/trap.c 的 “//lab5 function1 ... update exception_handler” 处：在 exception_handler 中增加 CAUSE_USER_ECALL 与用户态异常处理；
(3) kern/mm/pmm.c 文件末尾（get_pgtable_items 之后）新增 void print_pgdir(void)，并把注释里的 “YOUR CODE” 替换为 “2410699”。
操作要求：保留 syscalls[] 分发表、NUM_SYSCALLS、所有既有函数与注释；由于分发表在文件顶部、sys_* 定义在表后，必须在表前补 9 个 static 函数原型（否则 'sys_exit' undeclared）；文件是 CRLF 换行，保持原风格；不要修改 proc.c/vmm.c/sched.c/switch.S 等其他成员负责的文件与 “//lab5 function2/3/4” 标记处；不要删除既有逻辑；以工程真实代码为准，不引入无关功能。

[RELY]
1) 系统调用号（libs/unistd.h）：SYS_exit=1, SYS_fork=2, SYS_wait=3, SYS_exec=4, SYS_yield=10, SYS_kill=12, SYS_getpid=18, SYS_putc=30, SYS_pgdir=31。
2) 用户态封装（user/libs/syscall.c）：a0=调用号，a1~a5=参数，ecall 后从 a0 读返回值；用户库未提供 sys_exec 封装。
3) struct pushregs（kern/trap/trap.h）字段顺序：zero,ra,sp,gp,tp,t0,t1,t2,s0,s1,a0,a1,a2,a3,a4,a5,a6,a7,s2..s11,t3..t6；gpr.a1..a7 连续。
4) extern struct proc_struct *current;（proc.h）current->tf 指向本次陷入的 trapframe，current->pid 为进程号。
5) 模块二/四提供（签名以 proc.h 为准）：
   int do_fork(uint32_t clone_flags, uintptr_t stack, struct trapframe *tf);
   int do_wait(int pid, int *code_store);   int do_execve(const char *name, size_t len, unsigned char *binary, size_t size);
   int do_exit(int error_code); int do_yield(void); int do_kill(int pid);
6) void cputchar(int c)（libs/stdio.h）；void print_pgdir(void) 已在 pmm.h 声明但 pmm.c 未实现，由本模块实现。
7) 错误码（libs/error.h）：E_INVAL=3, E_BAD_PROC=2, E_KILLED=9。
8) bool trap_in_kernel(struct trapframe *tf)（trap.c 已有）；libs/riscv.h：CAUSE_USER_ECALL=0x8、CAUSE_ILLEGAL_INSTRUCTION=0x2、CAUSE_BREAKPOINT=0x3、CAUSE_LOAD_PAGE_FAULT=0xd、CAUSE_STORE_PAGE_FAULT=0xf、CAUSE_FETCH_PAGE_FAULT=0xc、SSTATUS_SPP。
9) pmm.c 内已有 static 辅助：const char *perm2str(int perm)、int get_pgtable_items(size_t left,size_t right,size_t start,uintptr_t *table,size_t *left_store,size_t *right_store)；mmu.h：PDX1/PDX0/PTX/PGADDR/PDE_ADDR/PTE_*；pmm.h：KADDR/boot_pgdir_va。
10) struct mm_struct { ... pde_t *pgdir; ... }（vmm.h），mm->pgdir 是页表的内核虚拟地址；current->mm 可能为 NULL（内核线程）。

[GUARANTEE]
- 签名不可改：void syscall(void); static int sys_xxx(uint64_t arg[]); void print_pgdir(void)。
- sys_* 只做参数转换并调用 do_*；不要在里面直接改 PCB 字段（sys_getpid 读 current->pid 除外）。
- syscall：num = tf->gpr.a0；num >= NUM_SYSCALLS 或表项为 NULL → tf->gpr.a0 = -E_INVAL；否则 tf->gpr.a0 = syscalls[num]((uint64_t *)&tf->gpr.a1)。
- exception_handler：CAUSE_USER_ECALL → tf->epc += 4; syscall(); break; 用户态非法指令/缺页/访问错误 → print_trapframe(tf) 后 do_exit(-E_KILLED)（不返回）；用户态断点（ebreak）只前进 epc、不杀进程（gdb 用户态断点依赖它）；内核态异常保持原有 print/panic 行为；用户态 store page fault 处保留注释“[C 的 COW 接入点]”。
- print_pgdir：只读遍历、只 cprintf，不分配、不修改页表、不 panic；1GB 叶子页不再下钻。

[SPECIFICATION]
## syscall
Pre: current != NULL；current->tf 指向本次陷入的 trapframe；a0=调用号，a1..a5=参数。
Post: 有效号时 a0=被调 sys_* 的返回值；否则 a0=-E_INVAL；a1..a5/epc/status 不变。
Cases:
 Case 1 num>=NUM_SYSCALLS 或 syscalls[num]==NULL → -E_INVAL（不得越界访问）。
 Case 2 有效 → 调用并把 int 返回值写回 a0（负错误码按 64 位补码）。
 Case 3 被调函数不返回（sys_exit、sys_exec 成功）→ 不写回，随 trap 返回路径进入新上下文。
Requirements: 参数基址必须是 &tf->gpr.a1；不得用 a7 作调用号；不得修改分发表。

## sys_exit / sys_fork / sys_wait / sys_exec
exit: arg[0]=error_code，调 do_exit((int)arg[0])，不返回。
fork: tf=current->tf，返回 do_fork(0, tf->gpr.sp, tf)；子进程 a0=0 由 copy_thread 保证，父进程 a0=子 pid 由 syscall 写回。
wait: arg[0]=pid（-1 表示任一子进程），arg[1]=用户 int*；返回 do_wait(...)；非法 store 指针由 do_wait 返回 -E_INVAL，不得 panic。
exec: arg[0..3]=name,len,binary,size；返回 do_execve(...)；成功后不返回用户态。

## sys_yield / sys_kill / sys_getpid / sys_putc / sys_pgdir
yield: do_yield()。kill: do_kill((int)arg[0])，对 -1/不存在/idle/init 返回 -E_INVAL。
getpid: current->pid。putc: cputchar((int)arg[0]) 后返回 0。pgdir: print_pgdir() 后返回 0。

## exception_handler
Pre: tf 为当前陷阱帧，cause 最高位为 0（异常）。
Post: 用户 ecall 后 epc 指向 ecall 的下一条并完成系统调用；用户态其它异常使当前进程退出；内核态异常保留现场。
Cases:
 Case 1 CAUSE_USER_ECALL：tf->epc += 4（ecall 固定 4 字节；测试断言 0x1000→0x1004），调用 syscall()。
 Case 2 用户态非法指令/缺页/访问错误：print_trapframe(tf)，然后 do_exit(-E_KILLED)，不得返回；用户态断点（ebreak）例外：只打印并 tf->epc += insn_length(tf->epc)，不杀进程。
 Case 3 内核态异常：保持原有打印/panic，不得按用户态异常静默退出。
 Case 4 用户态 store page fault：在 do_exit 之前保留 COW 接入点注释（C 会插入 1-2 行），本模块不实现 COW。
Requirements: 不改 tf->epc 以外的 CSR；用户态异常分支不得 return。

## print_pgdir
Pre: 任意进程上下文可调用；current->mm 可能为 NULL。
Post: 只读打印当前地址空间的页表映射（GB 级叶子页 + 4KB 页区间与权限），含 BEGIN/END 行；系统状态不变。
Cases:
 Case 1 current->mm==NULL → 打印 boot_pgdir_va（只有 1GB 叶子页）。
 Case 2 一级表项为叶子（PTE_R|PTE_W|PTE_X 任一置位）→ 按 GB 区间打印，不下钻。
 Case 3 一级表项指向二级页表 → 逐项取三级页表，用 get_pgtable_items + perm2str 合并连续同权限页。
 Case 4 表项无效 → 跳过。
Requirements: 只用 KADDR 访问物理页；不得把叶子页当页表；输出行数可控（合并区间）。

验收：make 编译通过；make grade 的 [Test Syscall] PASS；hello/exit/pgdir 正常；faultread/faultreadkernel/testbss 无 "user panic at"。
````

### 2. proc.c 两处占位提示词（do_yield / do_kill）

````markdown
[PROMPT]
任务：只修改 kern/process/proc.c 的 “//lab5 function4 YOUR CODE” 处，实现 do_yield 与 do_kill（do_exit 由 B 负责，不要写）。
操作要求：保留 do_fork、KERNEL_EXECVE 宏、init_main、proc_init 等既有代码；不要动 374/506 行的 function2 标记与 vmm.c/sched.c；把 “YOUR CODE” 替换为 2410699。

[RELY]
current（proc.h）；idleproc/initproc 全局量；find_proc(int)；wakeup_proc（sched.h）；PF_EXITING、PROC_SLEEPING（proc.h）；E_INVAL（error.h）。

[GUARANTEE]
int do_yield(void)：置 current->need_resched = 1，返回 0，不直接调用 schedule()。
int do_kill(int pid)：find_proc(pid)；NULL/idleproc/initproc → -E_INVAL；否则置 PF_EXITING，若目标 SLEEPING 则 wakeup_proc，返回 0；不直接调用 do_exit。

[SPECIFICATION]
do_yield Pre: current 有效。Post: need_resched=1，返回 0，不切换上下文。
do_kill Pre: pid 为任意整数。Post: pid 不存在/-1/idle/init → -E_INVAL，无所改动；否则目标置 PF_EXITING，睡眠目标被唤醒，返回 0。
Cases: do_kill(-1) 必须返回 -E_INVAL（test_lab5_process_control 断言）；自旋中的目标由下一次时钟中断返回用户态前的 trap() 退出（spin 用例）。
验收：make 链接时 do_yield/do_kill 不再报 undefined；[Test Process Control] 中前两条断言通过。
````


---

## 2411433 李烁菲（成员 B）

### 功能模块二提示词
````markdown
[PROMPT]
**任务**：修改文件 kern/process/proc.c，实现“创建并加载第一个用户进程”功能模块。该模块把系统从“只有内核线程”推进到“第一个用户程序在用户态开始运行”：initproc 创建 user_main 线程并等待所有用户进程结束；user_main 选定内嵌在内核镜像中的用户程序，把自己变成用户进程；kernel_execve / do_execve / load_icode 完成地址空间替换、ELF 装载、用户栈建立和回到用户态所需的执行上下文；do_wait 负责回收子进程。需要补全的位置是文件中带 “//lab5 function2 YOUR CODE” 的几处（alloc_proc 后、kernel_thread 后、do_fork 之前、文件末尾）以及旧版 init_main。

**操作要求**：你必须在项目中修改实际文件，而不是仅展示代码。保留现有代码，只在标记位置补全或替换旧版 init_main；不要修改 do_fork / copy_mm / copy_thread（属于成员 C）、不要修改 syscall.c / trap.c / trapentry.S（属于成员 A）、不要修改 do_exit / do_yield / do_kill（属于功能模块四）；把标记中的 “YOUR CODE” 替换为学号 2411433。文件使用 CRLF 换行，保持原有代码风格与缩进。允许新增 static 辅助函数。注意 C 语言的定义顺序：宏 KERNEL_EXECVE / KERNEL_EXECVE2 要在 user_main 之前，kernel_execve、user_main 要在 init_main 之前。

**输出要求**：直接进行文件操作，使用下面 [RELY]、[GUARANTEE]、[SPECIFICATION] 部分的信息，以工程真实代码为准，不要引入无关功能。完成后用 gcc -fsyntax-only 或 make 确认可以编译。

[RELY]

1) 进程结构（proc.h）：struct proc_struct { state; pid; kstack; need_resched; parent; mm; context; tf; pgdir（物理地址，uintptr_t）; flags; name[PROC_NAME_LEN+1]; list_link; hash_link; exit_code; wait_state; cptr, yptr, optr; }。cptr 指向最年轻的孩子，optr 指向更年长的兄弟，yptr 指向更年轻的兄弟。状态 PROC_UNINIT/SLEEPING/RUNNABLE/ZOMBIE；PF_EXITING；WT_CHILD、WT_INTERRUPTED；PROC_NAME_LEN=15。

2) 本文件已有的 static 辅助：setup_pgdir(mm)、put_pgdir(mm)、put_kstack(proc)、unhash_proc、remove_links、set_links、find_proc、set_proc_name、get_proc_name、forkrets(struct trapframe *)（trapentry.S，把 sp 设为参数后跳入 _trapret）；全局 idleproc / initproc / current / proc_list / nr_process（static int）。

3) 内存与进程管理接口：mm_create()、mm_map(mm,addr,len,vm_flags,NULL)（内部做页对齐并检查 USER_ACCESS）、mm_count_inc/mm_count_dec、exit_mmap(mm)（要求 mm_count==0；其内部的 exit_range 只有在页目录页的 512 项全部无效时才释放它，否则会泄漏其余页表页，pmm.c 已按此修正）、mm_destroy(mm)、pgdir_alloc_page(pgdir,la,perm)（返回的页未清零）、page2kva、PADDR、lsatp(pa)、flush_tlb()、boot_pgdir_pa、user_mem_check(mm,addr,len,write)（mm 为 NULL 时检查的是内核地址范围）、kmalloc/kfree、nr_free_pages()、kallocated()、schedule()、intr_disable()、local_intr_save/local_intr_restore。

4) 常量：VM_READ/WRITE/EXEC/STACK；PTE_V/R/W/X/U/A/D；USTACKTOP=0x80000000、USTACKSIZE=256*PGSIZE、USER_ACCESS(start,end)；SSTATUS_SPP/SPIE/SIE/SUM；CLONE_VM；E_INVAL、E_BAD_PROC、E_NO_MEM、E_INVAL_ELF、E_KILLED。

5) ELF（libs/elf.h）：struct elfhdr { e_magic, e_entry, e_phoff, e_phnum, ... }；struct proghdr { p_type, p_flags, p_offset, p_va, p_filesz, p_memsz, ... }；ELF_MAGIC、ELF_PT_LOAD、ELF_PF_X/W/R。

6) trapframe（trap.h）：gpr（含 sp、a0…）、status、epc、tval、cause，共 36 个 8 字节槽。copy_thread 把子线程 trapframe 放在内核栈最高处（kstack+KSTACKSIZE-sizeof(trapframe)）。RESTORE_ALL 根据 tf->status 中的 SPP 判断返回内核态还是用户态：返回用户态时把“trapframe 之上的内核栈顶”写入 sscratch；SAVE_ALL 靠 sscratch 是否为 0 区分来自用户态还是内核态。

7) 用户程序内嵌方式：Makefile 把 obj/_user_<x>.out 以二进制格式链接进内核，符号为 _binary_obj_user_<x>_out_start / _size；评分脚本通过 make build-<x> 传入 -DTEST=<x> -DTESTSTART=… -DTESTSIZE=…。文件中已有宏 _KERNEL_EXECVE / KERNEL_EXECVE / _KERNEL_EXECVE2 / KERNEL_EXECVE2，其中 _KERNEL_EXECVE 会先打印 kernel_execve: pid = %d, name = "%s". 再调用 kernel_execve，必须保留。

8) 与其他成员的边界：exception_handler 中的 ebreak 分支只前进 epc，并不负责“内核线程发起 execve”，所以 kernel_execve 必须自己把执行流送进 trap 返回路径，不能依赖 ebreak + a7 约定。do_fork 由成员 C 负责，其最终版本会用 set_links 维护亲属关系；do_exit 由功能模块四提供，签名见 proc.h。

9) 测试钩子：tools/inject.py 会在 proc_init 末尾与 init_main 函数体开头插入 test_lab5_* 调用，因此函数名 proc_init / init_main 及其“函数体以 { 开头”的形式不得改变；init_main 开头会执行 do_wait(-1, NULL)，此时 initproc 还没有孩子，期望返回 -E_BAD_PROC。

10) 评分期望输出：kernel_execve: pid = 2, name = "<prog>".（user_main 的 pid 必须是 2）、all user-mode processes have quit.、init check memory pass.。

[GUARANTEE]
必须实现或修改的主要接口：
```c
static struct proc_struct *alloc_proc(void);   // 更新：显式初始化 lab5 新增字段
int kernel_thread(int (*fn)(void *), void *arg, uint32_t clone_flags);   // 复核/更新
static int init_main(void *arg);                // 替换 lab4 简单版本
static int user_main(void *arg);
static int kernel_execve(const char *name, unsigned char *binary, size_t size);
int do_wait(int pid, int *code_store);
int do_execve(const char *name, size_t len, unsigned char *binary, size_t size);
static int load_icode(unsigned char *binary, size_t size);
```
你可以根据需要添加：
- 辅助函数（建议设为 static）
- 内部使用的宏定义
- 模块内部的静态变量
签名必须与 proc.h 中的声明一致；不得新增对外可见的全局符号。

[SPECIFICATION]
## alloc_proc
**Pre-Condition**: 内核堆已可用。
**Post-Condition**: 返回的 PCB 处于“刚创建、未调度”状态：状态为 UNINIT，pid 为无效值，使用内核页表，没有地址空间、没有 trapframe、没有等待状态，没有父子/兄弟关系。
  **Case 1**: 内存不足 → 返回 NULL。
**Requirements**: 所有字段都必须有确定初值，不能留下堆上的随机内容。

## kernel_thread
**Pre-Condition**: fn 为内核函数，arg 为其参数。
**Post-Condition**: 创建的内核线程第一次被调度后在内核态运行 fn(arg)，fn 返回后线程以其返回值退出；创建失败时返回负错误码，成功返回新线程 pid。
**Requirements**: 新线程首次返回时必须留在内核态且打开中断，但在恢复寄存器的过程中不能被打断；内核线程没有自己的用户地址空间。

## init_main
**Pre-Condition**: 作为 initproc 运行，系统中只有 idleproc 和自己。
**Post-Condition**: 所有用户进程（含被过继的孤儿）都已被回收；系统中只剩 idleproc 和 initproc；空闲物理页数和内核堆分配量与开始时一致；依次打印 all user-mode processes have quit. 和 init check memory pass.。
  **Case 1**: 创建 user_main 失败 → panic。
  **Case 2**: 仍有子进程未结束 → 持续等待并让出 CPU，不得提前打印收尾信息。
  **Case 3**: 所有子进程回收完毕后若亲属关系、进程计数、进程链表或内存统计不符 → 断言失败。
**Requirements**: 开始统计内存的时刻必须早于创建 user_main。

## user_main
**Pre-Condition**: 作为 initproc 的子线程运行，没有用户地址空间。
**Post-Condition**: 成功时不再返回（已变成用户进程）。
  **Case 1**: 构建时指定了测试程序 → 执行该程序。
  **Case 2**: 未指定 → 执行默认程序 exit。
  **Case 3**: 执行失败返回 → panic。

## kernel_execve
**Pre-Condition**: 在内核线程上下文中调用；binary/size 指向内核镜像中的 ELF 映像。
**Post-Condition**: 成功时不返回，控制权经 trap 返回路径落到用户程序入口；失败时返回 do_execve 的错误码，进程状态不变。
**Requirements**: 必须真正进入 trap 返回路径，只调用 do_execve 不够；在进入返回路径前必须关闭中断，防止返回路径中途被中断导致内核/用户态陷入来源被误判；不得依赖 exception_handler 的特殊处理。

## do_wait
**Pre-Condition**: current 为任意进程；pid > 0 表示等待特定子进程，pid 为 0 或 -1 表示等待任意子进程。
**Post-Condition**: 成功回收一个僵尸子进程后返回 0，并把它从哈希表、进程链表、亲属关系中摘除，释放其内核栈和 PCB；若 code_store 非空则写入其退出码。
  **Case 1**: code_store 非空但不是当前进程可写的合法用户地址 → 返回 -E_INVAL，不做任何修改，不得 panic。
  **Case 2**: 没有符合条件的子进程（含 pid 不存在或不是自己的孩子）→ 返回 -E_BAD_PROC。
  **Case 3**: 有符合条件的孩子但都未结束 → 进入睡眠并标记等待子进程，被唤醒后重新检查；若被唤醒的原因是自己被杀，则不再等待而是退出。
  **Case 4**: 找到僵尸子进程是 idleproc 或 initproc → panic。
**Requirements**: 摘除亲属关系必须在关中断下完成；内核栈与 PCB 只能由父进程在此释放；睡眠状态与等待标记必须一起设置。

## do_execve
**Pre-Condition**: name/len 描述新程序名；binary/size 描述 ELF 映像；current 可以是内核线程（无 mm）或用户进程（有 mm）。
**Post-Condition**: 成功返回 0：当前进程的旧地址空间已被回收，新程序已装入，进程名已更新为新程序名，trapframe 已指向新程序入口。
  **Case 1**: name 不是合法内存（用户进程按其地址空间检查，内核线程按内核地址范围检查）→ -E_INVAL，旧映像保持不变。
  **Case 2**: 调用者是用户进程且映像在用户内存中 → 映像必须先复制到内核缓冲区，且指针要先校验，因为旧地址空间即将销毁；校验失败 -E_INVAL，内存不足 -E_NO_MEM。
  **Case 3**: 调用者有旧 mm → 先切回内核页表并刷新 TLB，再在引用计数归零时销毁旧 mm；旧 mm 被多个线程共享时只减引用。
  **Case 4**: 装载失败（旧映像已销毁，无法恢复）→ 进程以该错误码退出，不再返回。
**Requirements**: 先回收旧地址空间再装新程序；程序名必须在旧地址空间销毁之前复制到内核；回收后 pgdir 不得指向已释放的页表。

## load_icode
**Pre-Condition**: current 没有地址空间；binary/size 描述一个 ELF 映像。
**Post-Condition**: 成功返回 0：current 拥有新建的 mm 和页表；每个 LOAD 段按其 ELF 权限映射并装入内容，段内超出文件的部分（BSS）为零；用户栈已映射在 USTACKTOP 之下，栈顶若干页已分配并清零；satp 已切到新页表且 TLB 已刷新；trapframe 被清零后设置为：用户栈指针=USTACKTOP，epc=ELF 入口，sstatus 的 SPP=0（返回用户态）、SPIE=1（返回后开中断）、SIE=0、SUM=1（内核可访问用户内存）。
  **Case 1**: ELF 头无效（魔数不对、程序头表或段内容越出映像、入口不在用户空间、段文件长度大于内存长度）→ -E_INVAL_ELF。
  **Case 2**: 内存不足、vma 冲突或越界 → 返回相应错误码。
  **Case 3**: 任何失败路径 → 已建立的页表、物理页、vma、mm 全部释放，current 仍没有 mm。
**Requirements**: 可写段必须同时具有可读权限（RISC-V 不允许只写）；页内未被文件内容覆盖的部分、BSS 和栈都必须清零，不能把旧页面残留内容暴露给用户；页表项预置 A/D 位；不能在尚未保证成功之前就修改 current 的 mm、pgdir 和 trapframe。
````

### 功能模块四提示词
````markdown
[PROMPT]
**任务**：修改文件 kern/process/proc.c，实现“其余系统调用”功能模块：do_exit（进程退出与资源回收）、do_yield（主动让出 CPU）、do_kill（请求终止指定进程）。三者合起来构成用户进程生命周期中“结束、让出、终止”这条控制线，并与 do_wait、调度器共同闭合进程状态机。位置在 “//lab5 function4” 标记之后；其中 do_yield / do_kill 已有成员 A 写的占位版本，请就地复核并改成符合下面规格的版本。

**操作要求**：你必须在项目中修改实际文件，而不是仅展示代码。保留现有代码，只改动 do_yield / do_kill 的函数体并在其后新增 do_exit；不要修改 do_fork、do_wait、load_icode 等其他函数；不要修改 syscall.c / trap.c；允许新增 static 辅助函数。文件使用 CRLF 换行，保持原有代码风格。

**输出要求**：直接进行文件操作，使用下面 [RELY]、[GUARANTEE]、[SPECIFICATION] 部分的信息，以工程真实代码为准，不要引入无关功能。完成后用 gcc -fsyntax-only 或 make 确认可以编译。

[RELY]
1) 进程结构与状态：struct proc_struct { state; pid; need_resched; parent; mm; pgdir（物理地址）; flags; exit_code; wait_state; cptr, yptr, optr; list_link; hash_link; }；状态 PROC_RUNNABLE / SLEEPING / ZOMBIE；PF_EXITING；WT_CHILD、WT_INTERRUPTED（WT_CHILD 已包含 WT_INTERRUPTED 位）。cptr 指向最年轻的孩子，optr 指向更年长的兄弟，yptr 指向更年轻的兄弟。
2) 全局量与查找：current、idleproc、initproc；struct proc_struct *find_proc(int pid)（pid 必须在 (0, MAX_PID) 内，否则返回 NULL）。
3) 调度：void schedule(void)（清除 current 的 need_resched，选下一个 RUNNABLE 进程，找不到则回到 idleproc；ZOMBIE 不会被选中）；void wakeup_proc(struct proc_struct *)（对 ZOMBIE 会断言失败；对非 RUNNABLE 进程置为 RUNNABLE 并清零 wait_state；对已是 RUNNABLE 的进程只告警）。
4) 临界区：local_intr_save(flag) / local_intr_restore(flag)，可嵌套。
5) 地址空间回收：struct mm_struct *current->mm；mm_count_dec(mm)（返回递减后的值）；exit_mmap(mm)（要求 mm_count==0，释放所有用户页和页表页；内部 exit_range 已修正为整页目录页 512 项全无效才释放）；put_pgdir(mm)（本文件 static，释放页目录页）；mm_destroy(mm)（要求 mm_count==0，释放 vma 和 mm 结构）；lsatp(pa) 切换页表；flush_tlb()；boot_pgdir_pa（内核页表物理地址）。
6) 与其他代码的耦合：trap() 在返回用户态之前检查 current->flags 的 PF_EXITING，若置位则调用 do_exit(-E_KILLED)；若 need_resched 置位则调用 schedule()。do_wait（模块二）通过睡眠 + wait_state == WT_CHILD 等待子进程，并只回收 ZOMBIE 状态的孩子；回收时释放孩子的内核栈和 PCB，所以 do_exit 绝不能释放它们。
7) 错误码：E_INVAL、E_KILLED。
8) 调用方：sys_exit→do_exit(error_code)；sys_yield→do_yield()；sys_kill→do_kill(pid)。测试断言：do_yield() 返回 0 且 current->need_resched 为真；do_kill(-1) 返回 -E_INVAL；spin 用例要求 do_kill 返回 0 且被杀的用户进程自旋时能被终止。

[GUARANTEE]
必须实现或修改的主要接口：
```c
int do_exit(int error_code);
int do_yield(void);
int do_kill(int pid);
```
你可以根据需要添加：
- 辅助函数（建议设为 static）
- 内部使用的宏定义
签名必须与 proc.h 一致。

[SPECIFICATION]
## do_exit
**Pre-Condition**: current 为一个正在运行的进程。
**Post-Condition**: 函数不返回。current 的用户地址空间已被释放（若有），状态为 ZOMBIE 且 exit_code 为 error_code；父进程若正在等待子进程则已被唤醒；current 原有的所有孩子都已过继给 initproc，其中已是 ZOMBIE 的孩子会使正在等待的 initproc 被唤醒；最后已经让出 CPU。
  **Case 1**: current 是 idleproc 或 initproc → panic，不允许它们退出。
  **Case 2**: current 没有 mm（内核线程）→ 跳过地址空间回收，其余流程不变。
  **Case 3**: current 的 mm 仍被其他线程共享 → 只减引用计数，不销毁。
  **Case 4**: current 的 mm 引用归零 → 先把页表切回内核页表并刷新 TLB，再依次释放用户页与页表页、页目录页和 mm 结构；回收后进程不得留下指向已释放页表的 pgdir 和 mm。
**Requirements**: 地址空间必须在变成僵尸之前回收完成；状态变化、通知父进程、过继孩子必须作为一个整体在关中断下完成，不能留下“已是僵尸但父进程未被通知”的半更新状态；进程自己的内核栈和 PCB 不能在这里释放；函数末尾的调度调用之后不应该再被执行到（用 panic 兜底）。

## do_yield
**Pre-Condition**: current 为有效进程。
**Post-Condition**: current 被标记为需要重新调度，返回 0；本函数内部不发生进程切换。
**Requirements**: 真正的切换由返回用户态之前的 trap() 触发，不要在这里直接调度。

## do_kill
**Pre-Condition**: pid 为任意整数。
**Post-Condition**: 目标进程被标记为“正在退出”；它会在下一次要回到用户态之前自行完成退出流程；本函数不直接让它退出。
  **Case 1**: pid 不存在（含 0、负数）或目标是 idleproc / initproc → 返回 -E_INVAL，不做任何修改。
  **Case 2**: 目标已经处于“正在退出”状态 → 返回 -E_KILLED，不重复处理。
  **Case 3**: 目标正在睡眠且其睡眠可被打断 → 标记后必须立即唤醒它，否则它永远没有机会检查退出标记；唤醒前后等待状态必须一致。
  **Case 4**: 其他情况（目标正在运行或就绪）→ 只打标记，返回 0。
**Requirements**: 检查标志、设置标志与唤醒睡眠目标必须在同一临界区内完成；目标是 current 自己时同样只打标记（由返回用户态前的检查来执行退出）。

验收：make 编译通过；[Test Process Control] PASS；exit / spin / forktest 用例中不出现“僵尸无人回收”“父进程永久睡眠”；最终 init check memory pass.（说明页面没有泄漏）。
````



---

## 2411570 何美璇（成员 C）

> 待补充：功能模块三（`do_fork/copy_mm/dup_mmap/copy_range`）与 Challenge（COW）的最终提示词、spec 与迭代记录。
