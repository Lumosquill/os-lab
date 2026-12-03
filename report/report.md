# OSLab5 实验报告

## 实验基本信息

| 项目       | 内容                                  |
| -------- | ----------------------------------- |
| **实验名称** | Lab 5: 用户环境与系统调用                    |
| **小组成员** | 2411570-何美璇、2410699-张欣妍、2411433-李烁菲 |
| **完成日期** | 2026-11-26                          |

### 小组分工

**练习分工**

| 成员          | 负责的模块                            | 额外任务                  |
| ----------- | -------------------------------- | --------------------- |
| 2410699-张欣妍 | 功能模块一：用户态系统调用功能                  | Challenge 思考题 1、分支任务（双重 gdb） |
| 2411433-李烁菲 | 功能模块二：创建加载第一个用户进程；功能模块四：退出/让出/终止 | —                     |
| 2411570-何美璇 | 功能模块三：复制用户进程                     | Challenge：COW 机制       |

**报告分工**

| 成员          | 负责的报告部分                                              |
| ----------- | ---------------------------------------------------- |
| 2410699-张欣妍 | 实验目的、实验环境、整体逻辑分析、功能模块一、Challenge 思考题 1、分支任务 gdb、测试汇总 |
| 2411433-李烁菲 | 功能模块二、功能模块四，相关测试截图                                    |
| 2411570-何美璇 | 功能模块三、COW Challenge，相关测试截图                            |

## 一、实验目的

1. 理解 RISC-V 的三级特权级（M/S/U）与用户态/内核态的切换过程，掌握 `ecall` 主动陷入、`sret` 降权返回这一对硬件机制。
2. 掌握系统调用框架的实现：用户库封装 → 异常入口 → 系统调用分发 → 内核语义落地 → 返回值写回用户寄存器，理解 `trapframe` 在其中的载体作用。
3. 了解第一个用户进程的创建与装载：用户程序如何被链接进内核镜像、`kernel_execve` 如何借助异常返回路径第一次进入 U 态、`load_icode` 如何按 ELF 建立用户地址空间。
4. 了解 `fork/exec/wait/exit/yield/kill` 在 ucore 中的实现方式，把“内核线程”推进到“用户进程的完整生命周期”。
5. 练习以“规格（spec）+ 提示词”的方式与 AI 协作开发操作系统核心代码，并对生成结果做编译、反汇编、自测与联调验证。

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

Lab4 结束时，系统里只有运行在 S 态的内核线程；Lab5 要完成的是“让用户程序真正在 U 态跑起来，并且能通过系统调用获得内核服务”。整章可以概括成一条从内核启动一直到用户程序系统调用返回的完整链路：

```text
kern_init
  → pmm_init / vmm_init
  → proc_init（idleproc、initproc）
  → cpu_idle → schedule → proc_run
  → init_main
  → user_main
  → kernel_execve
  → do_execve → load_icode（解析 ELF、建用户地址空间、填 trapframe）
  → __trapret → RESTORE_ALL → sret          ← 第一次从 S 态进入 U 态
  → 用户程序执行
  → syscall() 封装：a0=调用号、a1~a5=参数、ecall
  → __alltraps → SAVE_ALL                    ← 从 U 态陷入 S 态
  → trap → exception_handler（tf->epc += 4）
  → syscall()（读 tf->gpr.a0，参数基址 &tf->gpr.a1）
  → sys_exit / sys_fork / sys_wait / sys_exec / sys_yield / sys_kill / sys_getpid / sys_putc / sys_pgdir
  → do_exit / do_fork / do_wait / do_execve / do_yield / do_kill / print_pgdir
  → 返回值写回 tf->gpr.a0
  → __trapret → RESTORE_ALL → sret          ← 从 S 态返回 U 态
  → 用户程序继续执行
```

沿着这条链路，可以看到三个必须同时成立的“边界”：

1. **特权级边界**：用户程序不能直接调用内核函数，只能把请求放进约定寄存器后执行 `ecall`。硬件负责把 `sepc/scause/stvec` 填好、把特权级切到 S 态；软件负责越过 `ecall`（`epc += 4`）、分发、返回。
2. **地址空间边界**：用户进程有自己的页表（`mm_struct`、`vma_struct`），内核态访问用户指针必须先过 `user_mem_check`，不能拿用户传来的地址直接解引用。
3. **进程生命周期边界**：`fork` 复制执行环境，`exec` 替换映像，`exit` 回收资源并变僵尸，`wait` 由父进程完成最终回收，`kill` 只是置退出标志。四者共用 `alloc_proc/do_fork/do_wait/do_exit` 这套进程状态机。

因此本章不是四个孤立练习，而是“入口（模块一）→ 第一个进程（模块二）→ 复制（模块三）→ 收尾（模块四）”的一条闭环。

### 3.2 功能的逐步实现

本章按“先有入口、再有进程、然后复制、最后收尾”的顺序推进，这个顺序由依赖关系决定：

1. **功能模块一：用户态系统调用功能。** `exception_handler` 识别 `CAUSE_USER_ECALL` 并把控制权交给 `syscall()`，`syscall()` 从 `trapframe` 取号与参数并分发到 9 个 `sys_*`，返回值再写回 `a0`；同时 `print_pgdir` 为 `SYS_pgdir` 提供内核实现，`trapentry.S` 要能正确处理用户态/内核态两个方向的返回。没有这个入口，后面模块二/三/四写好的 `do_*` 根本不会被用户程序触发。
2. **功能模块二：创建加载第一个用户进程。** `alloc_proc` 补齐 `wait_state/cptr/yptr/optr` 等字段，`init_main` 创建 `user_main` 并等待其结束，`user_main` 通过 `KERNEL_EXECVE` 宏选中镜像中的用户程序，`kernel_execve` 手工构造 `trapframe` 并走 `__trapret/sret`，`do_execve/load_icode` 解析 ELF、建立用户地址空间、创建用户栈。没有这一步，系统里没有 U 态程序，模块一的系统调用无从验证。
3. **功能模块三：复制用户进程。** `do_fork` 要维护 `parent/cptr/yptr/optr` 与 `wait_state`，`copy_mm` 根据 `clone_flags` 决定共享还是复制 `mm`，`dup_mmap` 按 `vma` 复制区间，`copy_range` 按页复制内容并建立映射。`fork` 是 `exec/wait/exit` 能被“父子进程”场景验证的前提，`testbss/forktest/exit` 等用例都依赖它。
4. **功能模块四：其余系统调用。** `do_exit` 回收地址空间、置僵尸、唤醒父进程；`do_yield` 置 `need_resched`；`do_kill` 置 `PF_EXITING` 并在下次陷入返回时退出。这是生命周期的收尾，必须和 `do_wait` 的等待/唤醒逻辑严格对齐。

联调顺序同样是这个依赖：先保证模块一编译通过并能通过注入的 `[Test Syscall]`；等模块二让 `hello` 跑起来，才能看到真实的 `ecall/sret`；再用模块三让 `exit/forktest` 跑通；最后靠模块四让 `exit/spin/waitkill` 收敛。

## 四、实验内容与实现

### 功能模块一：用户态系统调用功能

**负责人：2410699-张欣妍**

#### 模块功能描述

**需要实现/修改的函数：**

```c
// kern/syscall/syscall.c
void syscall(void);
static int sys_exit(uint64_t arg[]);
static int sys_fork(uint64_t arg[]);
static int sys_wait(uint64_t arg[]);
static int sys_exec(uint64_t arg[]);
static int sys_yield(uint64_t arg[]);
static int sys_kill(uint64_t arg[]);
static int sys_getpid(uint64_t arg[]);
static int sys_putc(uint64_t arg[]);
static int sys_pgdir(uint64_t arg[]);

// kern/trap/trap.c
void exception_handler(struct trapframe *tf);

// kern/mm/pmm.c（pmm.h 已声明，未实现，不补会链接失败）
void print_pgdir(void);

// kern/process/proc.c（分工表分配的两处占位）
int do_yield(void);
int do_kill(int pid);
```

**功能说明：**

本模块是用户态获得内核服务的唯一入口。用户程序在用户库里把系统调用号和参数放进 `a0`、`a1~a5`，执行 `ecall`；硬件把 `sepc` 指向 `ecall`、`scause` 置 `8`（`CAUSE_USER_ECALL`）、跳到 `stvec` 并切到 S 态；`trapentry.S` 保存现场后，`exception_handler` 把 `epc` 前进 4 字节并调用 `syscall()`；`syscall()` 从当前进程的 `trapframe` 取号、分发、把结果写回 `a0`；最后 `sret` 把控制权交还用户程序。`print_pgdir` 与 `do_yield/do_kill` 分别补上了 `SYS_pgdir` 和 `SYS_yield/SYS_kill` 的内核实现。

**1. `syscall()` 的分发逻辑**

```c
//lab5 function1 2410699
static int sys_exit(uint64_t arg[]) { return do_exit((int)arg[0]); }

static int sys_fork(uint64_t arg[]) {
    struct trapframe *tf = current->tf;              // 本次 ecall 的 trapframe
    return do_fork(0, (uintptr_t)tf->gpr.sp, tf);    // 子进程用父进程的用户栈
}

static int sys_wait(uint64_t arg[]) {
    return do_wait((int)arg[0], (int *)arg[1]);
}

static int sys_exec(uint64_t arg[]) {
    return do_execve((const char *)arg[0], (size_t)arg[1],
                     (unsigned char *)arg[2], (size_t)arg[3]);
}

static int sys_yield(uint64_t arg[]) { return do_yield(); }
static int sys_kill(uint64_t arg[])  { return do_kill((int)arg[0]); }
static int sys_getpid(uint64_t arg[]) { return current->pid; }

static int sys_putc(uint64_t arg[]) {
    cputchar((int)arg[0]);
    return 0;
}

static int sys_pgdir(uint64_t arg[]) {
    print_pgdir();
    return 0;
}

void syscall(void) {
    struct trapframe *tf = current->tf;
    uint64_t num = tf->gpr.a0;                       // 本实验：a0 = 调用号
    if (num < NUM_SYSCALLS && syscalls[num] != NULL) {
        // pushregs 里 a1..a7 连续，&a1 就是参数数组首地址（a1..a5 共 5 个）
        tf->gpr.a0 = (uintptr_t)syscalls[num]((uint64_t *)&tf->gpr.a1);
    } else {
        tf->gpr.a0 = (uintptr_t)-E_INVAL;            // 非法编号
    }
}
```

要点：

- 调用号读 `tf->gpr.a0`（不是 Linux 习惯的 `a7`），参数从 `a1` 开始，`&tf->gpr.a1` 直接当作 `uint64_t arg[]` 用，这是由 `struct pushregs` 的字段顺序保证的。
- 越界或表项为 `NULL` 一律返回 `-E_INVAL`，不能拿非法编号去索引函数指针数组。
- 返回值写回 `a0`；负错误码按 64 位补码写回，用户库按 `int` 读低 32 位即可。
- `sys_exit` 和成功的 `sys_exec` 都不返回，走的是进程上下文替换/退出路径，不会执行到写回语句。

**2. 九个 `sys_*` 的语义**

| 系统调用 | 编号 | 参数（a1 起） | 内核动作 | 返回 |
| --- | --- | --- | --- | --- |
| `sys_exit` | 1 | `error_code` | `do_exit`：回收 `mm`、置 `PROC_ZOMBIE`、唤醒父进程 | 不返回 |
| `sys_fork` | 2 | 无 | `do_fork(0, tf->gpr.sp, tf)`：复制当前进程 | 父进程得子 pid；子进程 `a0=0` |
| `sys_wait` | 3 | `pid`、`code_store` | `do_wait`：睡眠等待子进程、回收僵尸 | 0 / `-E_BAD_PROC` / `-E_INVAL` |
| `sys_exec` | 4 | `name,len,binary,size` | `do_execve`：替换当前进程映像 | 成功不返回 |
| `sys_yield` | 10 | 无 | `do_yield`：置 `need_resched` | 0 |
| `sys_kill` | 12 | `pid` | `do_kill`：置目标 `PF_EXITING` 并唤醒 | 0 / `-E_INVAL` |
| `sys_getpid` | 18 | 无 | 读 `current->pid` | pid |
| `sys_putc` | 30 | `c` | `cputchar`：走 SBI 输出字符 | 0 |
| `sys_pgdir` | 31 | 无 | `print_pgdir`：打印页表 | 0 |

- `fork` 的返回值由两部分组成：父进程的 `a0` 是 `syscall()` 写回的 `do_fork` 返回值（子 pid），子进程的 `a0=0` 是 `copy_thread` 复制 `trapframe` 时置的，A 不能在 `sys_fork` 里清 `a0`。
- `wait` 的 `code_store` 是用户指针，`do_wait` 内部要用 `copy_to_user`/`user_mem_check` 校验；非法指针（如 `0xC0000000`）应返回 `-E_INVAL` 而不是 panic，`badarg` 用例依赖这一点。
- `exec` 在本实验没有用户库封装：第一个用户程序由内核 `kernel_execve` 直接调 `do_execve`；`sys_exec` 仍按指导书实现，保证接口完整，其 `name` 指针的合法性检查放在 `do_execve` 里（`current->mm == NULL` 时 `user_mem_check` 退化为 `KERN_ACCESS`，内核指针也能通过）。

**3. `exception_handler` 的异常分流**

```c
//lab5 function1 2410699 exception_handler
void exception_handler(struct trapframe *tf) {
    switch (tf->cause) {
        case CAUSE_ILLEGAL_INSTRUCTION:
            cprintf("Illegal instruction at 0x%08x\n", tf->epc);
            if (trap_in_kernel(tf)) {
                tf->epc += insn_length(tf->epc);     // 内核态：越过出错指令
            } else {
                do_exit(-E_KILLED);                  // 用户态跑飞：杀进程
            }
            break;
        case CAUSE_BREAKPOINT:
            cprintf("Breakpoint at 0x%08x\n", tf->epc);
            // 不要杀进程：gdb 在用户程序里下断点靠 ebreak
            tf->epc += insn_length(tf->epc);
            break;
        case CAUSE_USER_ECALL:
            tf->epc += 4;                            // ecall 固定 4 字节
            syscall();
            break;
        case CAUSE_MISALIGNED_FETCH:
        case CAUSE_FETCH_ACCESS:
        case CAUSE_MISALIGNED_LOAD:
        case CAUSE_LOAD_ACCESS:
        case CAUSE_MISALIGNED_STORE:
        case CAUSE_STORE_ACCESS:
        case CAUSE_FETCH_PAGE_FAULT:
        case CAUSE_LOAD_PAGE_FAULT:
        case CAUSE_STORE_PAGE_FAULT:
            /* [C 的 COW 接入点] 只对 STORE_PAGE_FAULT 有意义：
             * if (tf->cause == CAUSE_STORE_PAGE_FAULT && cow_pgfault(tf) == 0) break;
             */
            if (trap_in_kernel(tf)) {
                print_trapframe(tf);
                panic("unexpected trap in kernel.\n");
            }
            print_trapframe(tf);
            do_exit(-E_KILLED);                      // 用户态缺页：终止，不能返回
            break;
        default:
            if (trap_in_kernel(tf)) {
                print_trapframe(tf);
                break;                               // 保持 lab4 行为：只打印
            }
            print_trapframe(tf);
            do_exit(-E_KILLED);
            break;
    }
}
```

设计理由：

- `ecall` 必须 `+4`：RISC-V 硬件在 `ecall` 陷入时把 `sepc` 设成 `ecall` 自己的地址，不会自动跳过；不 `+4`，`sret` 会回到同一条 `ecall`，形成死循环。`ecall` 没有压缩形式，固定 4 字节，比用 `insn_length` 更直接。
- 用户态缺页必须终止进程：`faultread` 读地址 0、`faultreadkernel` 读 `0xfac00000` 都会触发 load page fault；如果只 `print_trapframe` 后返回，`sret` 会再次执行同一条出错指令，串口会无限刷 `trapframe`。`do_exit(-E_KILLED)` 让进程回收、父进程能 `wait` 到它，内核本身不受影响。
- 用户态断点不能杀进程：gdb 在用户程序里下断点、`ebreak` 调试都依赖断点异常；如果这里 `do_exit`，第 6 节的双重 gdb 调试会在第一个断点处把进程杀掉。所以断点分支只前进 `epc`。
- 给 C 留 COW 接入点：COW 在 `store page fault` 时可能合法地“拷贝一页后继续”，因此在这一组 case 的开头保留了带注释的插入点，C 只需要加 1~2 行 `cow_pgfault` 调用，不需要改 A 的分支结构。

**4. `print_pgdir()` 的实现**

```c
//lab5 function1 2410699 print_pgdir
void print_pgdir(void) {
    cprintf("-------------------- BEGIN --------------------\n");
    pde_t *pgdir = (current->mm != NULL && current->mm->pgdir != NULL)
                       ? current->mm->pgdir : boot_pgdir_va;
    for (size_t i = 0; i < NPDEENTRY; i++) {
        if (!(pgdir[i] & PTE_V)) continue;
        if (pgdir[i] & (PTE_R | PTE_W | PTE_X)) {     // 1GB 叶子页（boot 页表第 511 项）
            cprintf("  |-- PDE(%s) %016lx-%016lx\n", perm2str(pgdir[i] & PTE_USER),
                    PGADDR(i, 0, 0, 0), PGADDR(i + 1, 0, 0, 0) - 1);
            continue;                                  // 绝不能当二级页表下钻
        }
        pde_t *pd0 = (pde_t *)KADDR(PDE_ADDR(pgdir[i]));
        for (size_t j = 0; j < NPDEENTRY; j++) {
            if (!(pd0[j] & PTE_V)) continue;
            pte_t *pt = (pte_t *)KADDR(PDE_ADDR(pd0[j]));
            size_t start = 0, left, right;
            int perm;
            while ((perm = get_pgtable_items(0, NPTEENTRY, start, pt, &left, &right)) != 0) {
                cprintf("  |-- PTE(%s) %016lx-%016lx\n", perm2str(perm),
                        PGADDR(i, j, left, 0), PGADDR(i, j, right, 0) - 1);
                start = right;
            }
        }
    }
    cprintf("-------------------- END --------------------\n");
}
```

要点：

- 用 `current->mm->pgdir`（内核虚拟地址）而不是 `current->pgdir`（物理地址，给 `satp` 用）；内核线程 `mm == NULL` 时退回 `boot_pgdir_va`。
- Sv39 允许 level-1 表项直接映射 1GB（boot 页表第 511 项就是 `0x80000000` 的 1GB 叶子页），这种表项 `R/W/X` 至少一位为 1；如果把它当二级页表下钻，会读到物理内存里的任意数据当 PTE，输出乱码甚至 panic。
- 4KB 页用 `get_pgtable_items` 按“连续同权限”合并区间，避免 512×512 全表打印把串口刷爆；`perm2str` 输出 `u/r/w` 权限，`PGADDR` 还原区间首尾地址。

**5. `trapentry.S` 双向返回核对**

| 场景 | 进入时 `sscratch` | `SAVE_ALL` 后 slot2（x2 槽） | `RESTORE_ALL` 的 SPP | 是否写 `sscratch` | `sret` 后 |
| --- | --- | --- | --- | --- | --- |
| 内核态陷入 | 0 | 陷入前的内核 `sp` | 1 | 否（保持 0） | 回 S 态，`sp=slot2` |
| 用户态陷入 | 内核栈顶 | 用户 `sp` | 0 | 是，`sp+36*8` = 内核栈顶 | 回 U 态，`sp=用户 sp` |
| 新进程首次经 `forkrets` | 0 | `a0` 指向的 tf 的 slot2 | 由 `load_icode` 置 0 | 是，`tf+288` = 内核栈顶 | 回 U 态，入口由 `tf->epc` 决定 |
| `kernel_execve` 成功返回 | 0（内核线程） | 同上 | 0 | 同上 | 回 U 态，执行用户入口 |
| 系统调用返回 | 用户态进入时已存内核栈顶 | 用户 `sp` | 0 | 是 | 回 U 态，`a0` 为返回值 |

核对结论：当前 `RESTORE_ALL` 已由 lab4 扩展为“按 `SSTATUS_SPP` 双向恢复”：返回用户态时把“弹出 trapframe 后的内核栈顶”写回 `sscratch`，返回内核态时保持 `sscratch=0`。`trapframe` 大小为 `32*8 + 4*8 = 288 = 36*REGBYTES`，与 `addi sp, sp, -36*REGBYTES`、`sp+36*REGBYTES` 一致。本模块只核对，不修改 `trapentry.S`。

**6. `do_yield` / `do_kill`（分工表分配的两处占位）**

```c
//lab5 function4 2410699（do_yield / do_kill；do_exit 由 B 接着写）
int do_yield(void) {
    current->need_resched = 1;
    return 0;
}

int do_kill(int pid) {
    struct proc_struct *proc = find_proc(pid);
    if (proc == NULL || proc == idleproc || proc == initproc) {
        return -E_INVAL;
    }
    proc->flags |= PF_EXITING;
    if (proc->state == PROC_SLEEPING) {
        wakeup_proc(proc);
    }
    return 0;
}
```

- `do_yield` 只置 `need_resched`，不直接调 `schedule()`：`trap()` 在返回用户态前会检查 `need_resched` 并调度，直接切栈会打乱系统调用的返回路径。
- `do_kill` 不直接 `do_exit`（杀的是别的进程），只置 `PF_EXITING` 并唤醒睡眠目标；目标进程下一次从内核返回用户态时，由 `trap()` 里的 `PF_EXITING` 分支退出。`spin` 用例（父进程杀自旋的子进程）依赖的正是这条路径。
- `test_lab5_process_control` 的断言 `do_kill(-1) == -E_INVAL` 由 `find_proc` 返回 `NULL` 保证；`idleproc/initproc` 不允许被杀。

#### 最终提示词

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

proc.c 两处占位的提示词：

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

#### 实现迭代过程

本模块共经历 3 轮主要迭代。

##### 第一次迭代：函数体放在分发表之后导致编译失败

**遇到的问题：**

- `syscalls[]` 在文件顶部就引用了 `sys_exit` 等函数，而函数体按提示词写在了表后面。C 语言要求“先声明后使用”，编译报 `'sys_exit' undeclared`（一堆同类错误）。
- 第一版提示词只写了“实现 `syscall` 和 9 个 `sys_*`”，没有说明分发表的位置，AI 自然把函数体追加在标记处。

**问题解决策略：**

- 在 `static int (*syscalls[])(uint64_t arg[])` 之前补 9 行 `static` 函数原型，函数体仍放标记处；把“分发表在表顶部、必须补原型”写进 `[PROMPT]` 的“操作要求”。
- 同时补上 `<error.h>`（`-E_INVAL` 需要），并把 `syscalls[num] != NULL` 的边界检查写进 `[GUARANTEE]`。

##### 第二次迭代：构建环境把 `-Wint-conversion` 当 error

**遇到的问题：**

- `make` 在 `kern/mm/kmalloc.c:92` 报 `passing argument 1 of 'kva2page' makes pointer from integer without a cast [-Wint-conversion]`，整树编译中断。`kva` 是 `unsigned long`，`kva2page` 形参是 `void *`；GCC 14 起该警告默认就是 error。

**问题解决策略：**

- 按 lab4 在 `proc.c:320` 的同样修法，改成 `free_pages(kva2page((void *)kva), 1 << order);`，并把这条作为“框架构建兼容性修复”单独记录、单独提交，避免和 A 的功能代码混在一起。
- 没有用 `-Wno-int-conversion` 全局关闭：那会掩盖真正的指针类型错误，且会影响另外两位成员的构建。

##### 第三次迭代：用户态断点被当成“跑飞”杀掉

**遇到的问题：**

- 第一版 `exception_handler` 把用户态 `CAUSE_BREAKPOINT` 和非法指令一样处理成 `do_exit(-E_KILLED)`。这样第 6 节的双重 gdb 在 `user/libs/syscall.c` 下断点时，进程会在第一个断点处被杀掉，根本无法继续单步到 `ecall`。
- 同时 `print_pgdir` 第一版把 boot 页表第 511 项的 1GB 叶子页当成二级页表下钻，打印出乱码（读物理内存当 PTE）。

**问题解决策略：**

- 把断点分支改成“两种模式都只打印 + `tf->epc += insn_length(tf->epc)`”，并把这个约束写进 `[SPECIFICATION]` 的 `exception_handler` Case 2。
- `print_pgdir` 增加叶子页判断：`pgdir[i] & (PTE_R|PTE_W|PTE_X)` 为真就按 GB 区间打印并 `continue`，不再 `KADDR` 下钻；页表指针改用 `current->mm->pgdir`（虚拟地址）。




### 功能模块二：创建加载第一个用户进程功能

**负责人：2411433-李烁菲**

#### 模块功能描述

**需要实现/修改的函数（均在 `kern/process/proc.c`）**

```c
static struct proc_struct *alloc_proc(void);
int kernel_thread(int (*fn)(void *), void *arg, uint32_t clone_flags);
static int init_main(void *arg);
static int user_main(void *arg);
static int kernel_execve(const char *name, unsigned char *binary, size_t size);
int do_wait(int pid, int *code_store);
int do_execve(const char *name, size_t len, unsigned char *binary, size_t size);
static int load_icode(unsigned char *binary, size_t size);
```

这一模块把系统从“只有内核线程”推进到“第一个用户程序在用户态开始运行”，启动链是：`proc_init` 建 `idleproc` → `init_main`（initproc）创建 `user_main` 线程 → `user_main` 通过内嵌的用户程序二进制符号调用 `kernel_execve` → `do_execve` 回收旧地址空间 → `load_icode` 解析 ELF、建 mm 与页表、装入各 LOAD 段、建用户栈、改写 trapframe → 经 trap 返回路径 `sret` 到用户态。`init_main` 同时负责 `do_wait` 回收所有用户进程，并在最后检查进程数、亲属关系和内存是否复原。

**功能说明**

`kernel_execve` 在 `do_execve` 成功后关中断，再调用 `forkrets(current->tf)`，直接复用 `__trapret` / `RESTORE_ALL` 的用户态返回路径。`RESTORE_ALL` 根据保存的 `sstatus.SPP` 决定是否把内核栈顶写入 `sscratch`，所以 `load_icode` 必须把 `SPP` 清零。这条路径不依赖 `exception_handler` 的任何特殊处理。

`load_icode` 先校验 ELF 头（魔数、程序头表、段内容、入口地址），通过后才分配资源；每个 LOAD 段按页分配、整页清零后再拷贝文件内容，这样 BSS 和页内空隙天然为零；用户栈 vma 覆盖 `USTACKSIZE`，预先分配栈顶 4 页；全部成功后才切换 `satp`、刷新 TLB、改写 trapframe（`sp=USTACKTOP`、`epc=e_entry`、`SPP=0`、`SPIE=1`、`SIE=0`、`SUM=1`）。任一失败路径都会释放已建立的 mm、页表和物理页。

`do_execve` 先把程序名复制到内核栈（旧地址空间随后被销毁），若映像在用户内存里也先拷到内核缓冲区，再切回内核页表、销毁旧 mm，最后装载；装载失败时进程只能 `do_exit`。

`do_wait` 支持特定 pid 与“任意子进程”（pid 为 0 或 -1），对 `code_store` 做 `user_mem_check`；有孩子但都没退出时睡眠并置 `WT_CHILD`，醒来后若发现自己带 `PF_EXITING` 则退出；回收时在关中断下摘除哈希表、进程链表与亲属关系，再释放内核栈和 PCB。

`init_main` 在创建 `user_main` 之前记录空闲页数，循环 `do_wait` 回收全部孩子后断言：`initproc` 没有亲属、`nr_process == 2`、进程链表只剩 `initproc`、空闲页数和内核堆分配量与起点一致。

#### 最终提示词

````markdown
[PROMPT]

任务：修改文件 kern/process/proc.c，实现“创建并加载第一个用户进程”功能模块。该模块把系统从“只有内核线程”推进到“第一个用户程序在用户态开始运行”：initproc 创建 user_main 线程并等待所有用户进程结束；user_main 选定内嵌在内核镜像中的用户程序，把自己变成用户进程；kernel_execve / do_execve / load_icode 完成地址空间替换、ELF 装载、用户栈建立和回到用户态所需的执行上下文；do_wait 负责回收子进程。需要补全的位置是文件中带 “//lab5 function2 YOUR CODE” 的几处（alloc_proc 后、kernel_thread 后、do_fork 之前、文件末尾）以及旧版 init_main。

操作要求：你必须在项目中修改实际文件，而不是仅展示代码。保留现有代码，只在标记位置补全或替换旧版 init_main；不要修改 do_fork / copy_mm / copy_thread（属于成员 C）、不要修改 syscall.c / trap.c / trapentry.S（属于成员 A）、不要修改 do_exit / do_yield / do_kill（属于功能模块四）；把标记中的 “YOUR CODE” 替换为学号 2411433。文件使用 CRLF 换行，保持原有代码风格与缩进。允许新增 static 辅助函数。注意 C 语言的定义顺序：宏 KERNEL_EXECVE / KERNEL_EXECVE2 要在 user_main 之前，kernel_execve、user_main 要在 init_main 之前。

输出要求：直接进行文件操作，使用下面 [RELY]、[GUARANTEE]、[SPECIFICATION] 部分的信息，以工程真实代码为准，不要引入无关功能。完成后用 gcc -fsyntax-only 或 make 确认可以编译。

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

static struct proc_struct *alloc_proc(void);   // 更新：显式初始化 lab5 新增字段
int kernel_thread(int (*fn)(void *), void *arg, uint32_t clone_flags);   // 复核/更新
static int init_main(void *arg);                // 替换 lab4 简单版本
static int user_main(void *arg);
static int kernel_execve(const char *name, unsigned char *binary, size_t size);
int do_wait(int pid, int *code_store);
int do_execve(const char *name, size_t len, unsigned char *binary, size_t size);
static int load_icode(unsigned char *binary, size_t size);


你可以根据需要添加：
- 辅助函数（建议设为 static）
- 内部使用的宏定义
- 模块内部的静态变量
签名必须与 proc.h 中的声明一致；不得新增对外可见的全局符号。

[SPECIFICATION]
## alloc_proc
Pre-Condition: 内核堆已可用。
Post-Condition: 返回的 PCB 处于“刚创建、未调度”状态：状态为 UNINIT，pid 为无效值，使用内核页表，没有地址空间、没有 trapframe、没有等待状态，没有父子/兄弟关系。
  Case 1: 内存不足 → 返回 NULL。
Requirements: 所有字段都必须有确定初值，不能留下堆上的随机内容。

## kernel_thread
Pre-Condition: fn 为内核函数，arg 为其参数。
Post-Condition: 创建的内核线程第一次被调度后在内核态运行 fn(arg)，fn 返回后线程以其返回值退出；创建失败时返回负错误码，成功返回新线程 pid。
Requirements: 新线程首次返回时必须留在内核态且打开中断，但在恢复寄存器的过程中不能被打断；内核线程没有自己的用户地址空间。

## init_main
Pre-Condition: 作为 initproc 运行，系统中只有 idleproc 和自己。
Post-Condition: 所有用户进程（含被过继的孤儿）都已被回收；系统中只剩 idleproc 和 initproc；空闲物理页数和内核堆分配量与开始时一致；依次打印 all user-mode processes have quit. 和 init check memory pass.
  Case 1: 创建 user_main 失败 → panic。
  Case 2: 仍有子进程未结束 → 持续等待并让出 CPU，不得提前打印收尾信息。
  Case 3: 所有子进程回收完毕后若亲属关系、进程计数、进程链表或内存统计不符 → 断言失败。
Requirements: 开始统计内存的时刻必须早于创建 user_main。

## user_main
Pre-Condition: 作为 initproc 的子线程运行，没有用户地址空间。
Post-Condition: 成功时不再返回（已变成用户进程）。
  Case 1: 构建时指定了测试程序 → 执行该程序。
  Case 2: 未指定 → 执行默认程序 exit。
  Case 3: 执行失败返回 → panic。

## kernel_execve
Pre-Condition: 在内核线程上下文中调用；binary/size 指向内核镜像中的 ELF 映像。
Post-Condition: 成功时不返回，控制权经 trap 返回路径落到用户程序入口；失败时返回 do_execve 的错误码，进程状态不变。
Requirements: 必须真正进入 trap 返回路径，只调用 do_execve 不够；在进入返回路径前必须关闭中断，防止返回路径中途被中断导致内核/用户态陷入来源被误判；不得依赖 exception_handler 的特殊处理。

## do_wait
Pre-Condition: current 为任意进程；pid > 0 表示等待特定子进程，pid 为 0 或 -1 表示等待任意子进程。
Post-Condition: 成功回收一个僵尸子进程后返回 0，并把它从哈希表、进程链表、亲属关系中摘除，释放其内核栈和 PCB；若 code_store 非空则写入其退出码。
  Case 1: code_store 非空但不是当前进程可写的合法用户地址 → 返回 -E_INVAL，不做任何修改，不得 panic。
  Case 2: 没有符合条件的子进程（含 pid 不存在或不是自己的孩子）→ 返回 -E_BAD_PROC。
  Case 3: 有符合条件的孩子但都未结束 → 进入睡眠并标记等待子进程，被唤醒后重新检查；若被唤醒的原因是自己被杀，则不再等待而是退出。
  Case 4: 找到僵尸子进程是 idleproc 或 initproc → panic。
Requirements: 摘除亲属关系必须在关中断下完成；内核栈与 PCB 只能由父进程在此释放；睡眠状态与等待标记必须一起设置。

## do_execve
Pre-Condition: name/len 描述新程序名；binary/size 描述 ELF 映像；current 可以是内核线程（无 mm）或用户进程（有 mm）
Post-Condition: 成功返回 0：当前进程的旧地址空间已被回收，新程序已装入，进程名已更新为新程序名，trapframe 已指向新程序入口。
  Case 1: name 不是合法内存（用户进程按其地址空间检查，内核线程按内核地址范围检查）→ -E_INVAL，旧映像保持不变。
  Case 2: 调用者是用户进程且映像在用户内存中 → 映像必须先复制到内核缓冲区，且指针要先校验，因为旧地址空间即将销毁；校验失败 -E_INVAL，内存不足 -E_NO_MEM。
  Case 3: 调用者有旧 mm → 先切回内核页表并刷新 TLB，再在引用计数归零时销毁旧 mm；旧 mm 被多个线程共享时只减引用。
  Case 4: 装载失败（旧映像已销毁，无法恢复）→ 进程以该错误码退出，不再返回。
*Requirements: 先回收旧地址空间再装新程序；程序名必须在旧地址空间销毁之前复制到内核；回收后 pgdir 不得指向已释放的页表。

## load_icode
Pre-Condition: current 没有地址空间；binary/size 描述一个 ELF 映像。
Post-Condition: 成功返回 0：current 拥有新建的 mm 和页表；每个 LOAD 段按其 ELF 权限映射并装入内容，段内超出文件的部分（BSS）为零；用户栈已映射在 USTACKTOP 之下，栈顶若干页已分配并清零；satp 已切到新页表且 TLB 已刷新；trapframe 被清零后设置为：用户栈指针=USTACKTOP，epc=ELF 入口，sstatus 的 SPP=0（返回用户态）、SPIE=1（返回后开中断）、SIE=0、SUM=1（内核可访问用户内存）。
  Case 1: ELF 头无效（魔数不对、程序头表或段内容越出映像、入口不在用户空间、段文件长度大于内存长度）→ -E_INVAL_ELF。
  Case 2: 内存不足、vma 冲突或越界 → 返回相应错误码。
  Case 3: 任何失败路径 → 已建立的页表、物理页、vma、mm 全部释放，current 仍没有 mm。
Requirements: 可写段必须同时具有可读权限（RISC-V 不允许只写）；页内未被文件内容覆盖的部分、BSS 和栈都必须清零，不能把旧页面残留内容暴露给用户；页表项预置 A/D 位；不能在尚未保证成功之前就修改 current 的 mm、pgdir 和 trapframe。
````

#### 实现迭代过程

本模块共 1 轮主要迭代：把一份简略的提示词，改成带边界、带 Case 的四段式提示词。

##### 第一次迭代：从粗提示词到带边界的四段式提示词

初版提示词有这几类问题：

`kernel_execve` 的边界没有写。 一句“调用 `do_execve` 并进入用户态”，AI 最容易照搬标准 ucore 的做法：`ebreak` + `a7 = 10`，再由 `exception_handler` 调用 `kernel_execve_ret`。但读 A 负责的 `trap.c` 后发现，当前 `CAUSE_BREAKPOINT` 分支只前进 `epc`，并不处理这个约定；照搬就必须同时改 A 的 `trap.c` 和 `trapentry.S`，既越界，也会让模块二依赖别人的实现。

`load_icode` 的规格太粗。 “设置 trapframe”没有说清 `sp`、`epc`、`sstatus` 的 `SPP / SPIE / SIE / SUM` 各自该是什么，也没说 BSS、栈要清零、可写段必须同时可读（RISC-V 不允许只写）、失败路径要回滚。这些遗漏分别对应：`sret` 回不到用户态、内核读写用户内存出错、旧页面内容泄漏给用户、失败后内存泄漏。

结构性约束缺失。没写 `KERNEL_EXECVE` 宏必须在 `user_main` 之前、`kernel_execve` 与 `user_main` 必须在 `init_main` 之前（C 语言要求先定义后使用）；没写 `tools/inject.py` 会在 `init_main` 开头注入测试调用、`do_wait(-1, NULL)` 此时必须返回 `-E_BAD_PROC`；没写不能改 `do_fork`、`syscall.c`、`trap.c`。


运行验证时又暴露了两个第一版没覆盖的依赖：

`make qemu` 报 `assertion failed: nr_process == 2`：`do_fork` 还是 lab4 版本，没有 `set_links`，`user_main` 没挂到 `initproc->cptr` 下，`do_wait` 看不到孩子。

`testbss` 报 `nr_free_pages_store == nr_free_pages()`：`testbss` 的 4MB BSS 跨 3 个二级页表，`pmm.c` 里 `exit_range` 只看当前 vma 范围就提前释放了共用的页目录页，其余页表页泄漏。

**问题解决策略：**

补边界。`[RELY]` 增加 trap 机制的事实（`RESTORE_ALL` 靠 `SPP` 决定是否写 `sscratch`、`forkrets` 的作用、trapframe 位于内核栈最高处）和“A 的 `ebreak` 分支不处理 execve”；`[PROMPT]` 明确不得修改 `do_fork`、`syscall.c`、`trap.c`、`trapentry.S`；`[SPECIFICATION]` 中 `kernel_execve` 的 Requirements 写成“必须真正进入 trap 返回路径、进入前必须关中断、不得依赖 `exception_handler` 的特殊处理”。最终实现因此选用 `forkrets(current->tf)`。

把规格拆成 Pre/Post/Case。 `load_icode` 的 Post 逐项列出 trapframe 各字段和各位；Case 区分“ELF 头无效”“内存不足或 vma 冲突”“任意失败路径的回滚”；Requirements 补上权限位、清零、A/D 位和“成功前不得修改 `current`”。`do_wait`、`do_execve` 同样按 Case 拆开。

补结构与测试约束。`[PROMPT]` 写入定义顺序；`[RELY]` 写入注入钩子的位置和 `do_wait(-1, NULL)` 的期望，以及评分要求的输出行。

把运行时发现的依赖写回提示词。 `[RELY]` 说明 `do_fork` 由 C 负责且需 `set_links`，并说明 `exit_range` 已修为“页目录页 512 项全无效才释放”；验收一句话里注明哪些用例要等 C 合入才能通过。

验证情况： 最终版在 `hello`、`yield`、`faultread`、`divzero`、`badsegment`、`softint` 上均打印 `kernel_execve: pid = 2, name = "…".` 并以 `all user-mode processes have quit.` 与 `init check memory pass.` 收尾；`testbss` 在 `exit_range` 修正后应同样通过。依赖 `fork` 的用例（`exit`、`forktest`、`spin`、`waitkill`、`badarg`）需等成员 C 的 `copy_mm`、`dup_mmap`、`copy_range` 合入后验证。

### <font color="">功能模块三：复制用户进程功能</font>

<font color="">**负责人：2411570-何美璇**</font>

#### <font color="">模块功能描述</font>

<font color="">**需要实现/修改的函数：**</font>

```c
// kern/process/proc.c
static int copy_mm(uint32_t clone_flags, struct proc_struct *proc);
int do_fork(uint32_t clone_flags, uintptr_t stack, struct trapframe *tf);
// kern/mm/vmm.c
int dup_mmap(struct mm_struct *to, struct mm_struct *from);
// kern/mm/pmm.c
int copy_range(pde_t *to, pde_t *from, uintptr_t start, uintptr_t end, bool share);
```

<font color="">**总体思路：**</font>

1. <font color="">`fork` 要产生一个用户地址空间内容和父进程相同、但互相独立的子进程，所以要复制三样东西：进程控制块和亲属关系、地址空间的描述（`mm_struct` 与 `vma_struct`）、地址空间里的页面内容。</font>
2. <font color="">调用链是 `sys_fork → do_fork → copy_mm → dup_mmap → copy_range`，每一层负责做一件事情：`do_fork` 管进程控制块、内核栈、pid 和亲属关系；`copy_mm` 按 `clone_flags` 决定共享还是复制 `mm`；`dup_mmap` 按 `vma` 逐段复制；`copy_range` 以页为单位复制内容并建立映射。</font>
3. <font color="">复制页面的方式由 `copy_range` 的 `share` 参数决定：`share` 为 0 时每个有效页都分配新页并拷贝，这是本模块的基础版；`share` 为 1 时父子共享物理页，写的时候再复制，这是 Challenge 的 COW（见 Challenge 题目 2）。两种方式用同一套函数，由 `vmm.c` 里 `dup_mmap` 前面的 `COW_ENABLE` 开关切换，本模块验证时把它设为 0。</font>
4. <font color="">`copy_thread` ：子进程 trapframe 从父进程复制，`a0` 置 0 作为 `fork` 在子进程里的返回值，`sp` 取 `sys_fork` 传来的用户栈指针。</font>

<font color="">**各文件修改：**</font>

1. <font color="">`kern/process/proc.c`：`copy_mm`。lab4 里这个函数只断言当前是内核线程，lab5 要让它支持用户进程：当前没有 `mm` 就直接返回，带 `CLONE_VM` 就共享，否则创建新的 `mm` 和页表并调用 `dup_mmap`。</font>

```c
// copy_mm - 根据 clone_flags 为新进程准备地址空间
//   current 没有 mm：当前是内核线程，没有用户地址空间可复制，直接返回
//   CLONE_VM：新进程和当前进程共享同一个 mm，只把引用计数 +1
//   否则：创建新的 mm 和页表，用 dup_mmap 把父进程的地址空间复制过来
//lab5 function3 2411570
static int
copy_mm(uint32_t clone_flags, struct proc_struct *proc)
{
    struct mm_struct *mm, *oldmm = current->mm;

    if (oldmm == NULL)
    {
        return 0;
    }

    int ret = 0;
    if (clone_flags & CLONE_VM)
    {
        mm = oldmm;
        goto good_mm;
    }

    ret = -E_NO_MEM;
    if ((mm = mm_create()) == NULL)
    {
        goto bad_mm;
    }
    if (setup_pgdir(mm) != 0)
    {
        goto bad_pgdir_cleanup_mm;
    }

    // 复制期间父进程的 mm 不能被别人改动
    lock_mm(oldmm);
    {
        ret = dup_mmap(mm, oldmm);
    }
    unlock_mm(oldmm);

    if (ret != 0)
    {
        goto bad_dup_cleanup_mmap;
    }

good_mm:
    mm_count_inc(mm);
    proc->mm = mm;
    proc->pgdir = PADDR(mm->pgdir);
    return 0;

bad_dup_cleanup_mmap:
    exit_mmap(mm);   // mm_count 仍为 0，满足 exit_mmap 的断言；已经复制的页在这里被回收
    put_pgdir(mm);
bad_pgdir_cleanup_mm:
    mm_destroy(mm);
bad_mm:
    return ret;
}
```

<font color="">说明：</font>

- <font color="">`oldmm == NULL` 表示当前是内核线程（如 `kernel_thread` 创建 `user_main` 时），没有用户地址空间可复制，直接返回 0。</font>
- <font color="">`mm_count_inc` 放在 `good_mm` 之后，失败路径上新 `mm` 的 `mm_count` 仍为 0，这样调用 `exit_mmap` 时不会触发它内部的 `mm_count == 0` 断言。</font>
- <font color="">`lock_mm(oldmm)` 保护复制过程，期间父进程的 `vma` 链表不会被别人改动。</font>
- <font color="">`proc->pgdir` 保存的是页目录的物理地址（供 `satp` 使用），所以用 `PADDR(mm->pgdir)`；`mm->pgdir` 本身是内核虚拟地址。</font>
- <font color="">失败时的回收顺序是 `exit_mmap`（释放已经复制的页）、`put_pgdir`（释放页目录页）、`mm_destroy`（释放 `mm`），和创建顺序相反。</font>

2. <font color="">`kern/process/proc.c`：`do_fork`。主体沿用 lab4，加上了两处改动：一是加上 `wait_state` 的断言，二是把 `list_add` 加 `nr_process++` 换成 `set_links`。</font>

```c
    proc->parent = current; // 父进程就是调用 do_fork 的当前线程
    assert(current->wait_state == 0); // 正在运行的进程不可能处于等待状态
    ...
        proc->pid = get_pid();
        hash_proc(proc);
        set_links(proc); // 加入进程链表、建立父子兄弟关系、nr_process++
```

<font color="">说明：</font>

- <font color="">`assert(current->wait_state == 0)`：正在调用 `fork` 的进程一定在运行，不可能处于等待状态，写出来可以尽早发现状态被改乱的问题。</font>
- <font color="">`set_links` 除了加入进程链表并让 `nr_process` 加 1，还会维护 `parent`、`cptr`（最年轻的孩子）、`yptr`、`optr` 这几个兄弟指针，成员 B 的 `do_wait` 和 `do_exit` 都靠它们找子进程、把孤儿过继给 `initproc`。</font>
- <font color="">`pid` 分配、`hash_proc` 和 `set_links` 放在关中断的区间内，避免被时钟中断打断后进程链表处于不一致状态。</font>
- <font color="">成功时返回子进程的 pid，由 `sys_fork` 写进父进程 trapframe 的 `a0`；子进程的返回值 0 在 `copy_thread` 里设置。</font>

3. <font color="">`kern/mm/vmm.c`：`dup_mmap`。把父进程的每个 `vma` 在子进程里建立同样范围、同样权限的 `vma`，再调用 `copy_range` 复制这段范围里的页。</font>

```c
// dup_mmap - 把 from 的地址空间复制到 to：逐个复制 vma，再复制 vma 范围内的页
//   to 是刚创建、还是空的 mm（pgdir 已由 setup_pgdir 建好）；from 是父进程的 mm
//   返回 0 成功，失败返回 -E_NO_MEM（已复制的部分由调用者 copy_mm 用 exit_mmap 回收）
int dup_mmap(struct mm_struct *to, struct mm_struct *from)
{
    assert(to != NULL && from != NULL);

    list_entry_t *list = &(from->mmap_list), *le = list;
    while ((le = list_next(le)) != list)
    {
        struct vma_struct *vma, *nvma;
        vma = le2vma(le, list_link);
        // 新 vma 的范围和权限与父进程完全一致
        nvma = vma_create(vma->vm_start, vma->vm_end, vma->vm_flags);
        if (nvma == NULL)
        {
            return -E_NO_MEM;
        }
        insert_vma_struct(to, nvma);

        // share = 1 表示不复制物理页，父子共享并设为写时复制
        bool share = COW_ENABLE;
        if (copy_range(to->pgdir, from->pgdir, vma->vm_start, vma->vm_end, share) != 0)
        {
            return -E_NO_MEM;
        }
    }
    return 0;
}
```

<font color="">说明：</font>

- <font color="">新 `vma` 的 `vm_start`、`vm_end`、`vm_flags` 与父进程完全一致，保证子进程缺页和 `user_mem_check` 的判断结果与父进程相同。</font>
- <font color="">`insert_vma_struct` 会按起始地址保持链表有序，所以遍历顺序不影响结果。</font>
- <font color="">`share` 由 `COW_ENABLE` 决定，基础版为 0。任何一步失败都返回 `-E_NO_MEM`，已经复制的部分由 `copy_mm` 调用 `exit_mmap` 回收。</font>

4. <font color="">`kern/mm/pmm.c`：`copy_range`。以页为单位复制 `[start, end)` 范围内的页。本模块只用到 `share == 0` 的分支，`share == 1` 的分支在 Challenge 题目 2 里说明。</font>

```c
// copy_range - 把 from 页表里 [start, end) 范围内的用户页复制到 to 页表
//   share = 0: 为每个有效页分配新物理页，拷贝内容，建立映射（普通 fork）
//   share = 1: 不拷贝，父子映射同一个物理页，引用计数 +1；原本可写的页父子都改成
//              只读并打上 PTE_COW 标记，等到有人写的时候再由 do_cow_fault 复制（COW）
//   两个页表都必须是用户地址范围，start、end 按页对齐。成功返回 0，内存不足返回 -E_NO_MEM。
int copy_range(pde_t *to, pde_t *from, uintptr_t start, uintptr_t end, bool share)
{
    assert(start % PGSIZE == 0 && end % PGSIZE == 0);
    assert(USER_ACCESS(start, end));

    do
    {
        // 找父进程这一页的页表项；整张页表都不存在就跳到下一张页表
        pte_t *ptep = get_pte(from, start, 0);
        if (ptep == NULL)
        {
            start = ROUNDDOWN(start + PTSIZE, PTSIZE);
            continue;
        }
        if (*ptep & PTE_V)
        {
            struct Page *page = pte2page(*ptep);
            // 子进程页表项的基本权限：沿用父进程的 R/W/X/U，并预置 A/D
            uint32_t perm = (*ptep & (PTE_R | PTE_W | PTE_X | PTE_U)) | PTE_A | PTE_D;
            int ret;

            if (share)
            {
                // 可写页，或者本来就是 COW 页（fork 的 fork）：父子都变成只读 + COW
                if (*ptep & (PTE_W | PTE_COW))
                {
                    perm = (perm & ~PTE_W) | PTE_COW;
                }
                // 先建立子进程映射（page_insert 会把引用计数 +1），成功后再改父进程的页表项，
                // 这样中途失败时父进程的页表不会被改动
                ret = page_insert(to, page, start, perm);
                if (ret != 0)
                {
                    return ret;
                }
                if (perm & PTE_COW)
                {
                    *ptep = (*ptep & ~PTE_W) | PTE_COW;
                    tlb_invalidate(from, start); // 父进程的映射变了，刷新 TLB
                }
            }
            else
            {
                // 普通复制：父进程的 COW 页对子进程来说是一份私有的、可写的页
                if (*ptep & PTE_COW)
                {
                    perm |= PTE_W;
                }
                struct Page *npage = alloc_page();
                if (npage == NULL)
                {
                    return -E_NO_MEM;
                }
                memcpy(page2kva(npage), page2kva(page), PGSIZE);
                ret = page_insert(to, npage, start, perm);
                if (ret != 0)
                {
                    free_page(npage);
                    return ret;
                }
            }
        }
        start += PGSIZE;
    } while (start != 0 && start < end);
    return 0;
}
```

<font color="">说明：</font>

- <font color="">`get_pte(from, start, 0)` 返回 `NULL` 说明这一段地址对应的整张页表都不存在，直接跳到下一个页表覆盖的范围，不用逐页检查。</font>
- <font color="">只复制 `PTE_V` 有效的页：分配新页，用 `memcpy` 拷贝 4096 字节，再用 `page_insert` 建立映射。`page_insert` 会把新页的引用计数加到 1。</font>
- <font color="">子进程页的权限取父进程的 `R/W/X/U`，并预置 `PTE_A`、`PTE_D`。这样的做法不需要依赖硬件是否自动更新访问位和脏位。</font>
- <font color="">`page_insert` 失败时要把刚分配的新页释放，否则这一页就泄漏了。</font>

<font color="">**关键逻辑：**</font>

1. <font color="">**父子独立靠“先分配、再拷贝、再映射”**：基础版里子进程的每一页都是新分配的物理页，内容拷贝自父进程，之后双方的写互不影响。</font>
2. <font color="red">**mm 的引用计数与回收配套**：`copy_mm` 成功才让 `mm_count` 加 1，`do_exit`在 `mm_count` 减到 0 时才调用 `exit_mmap`、`put_pgdir`、`mm_destroy`。两边配套，`init_main` 末尾的“空闲页数不变”检查才能通过。</font>
3. <font color="">**亲属关系决定 `do_wait` 能不能工作**：`do_fork` 里 `parent = current` 加 `set_links`， `do_wait` 才能通过 `cptr/optr` 找到子进程，`init_main` 里的 `nr_process == 2` 断言才成立。</font>
4. <font color="">**fork 的两个返回值**：父进程拿到子 pid（`do_fork` 的返回值），子进程拿到 0（`copy_thread` 设置的 `a0`），子进程从 `forkret` 经 `__trapret` 回到用户态时继续执行 `fork` 之后的代码。</font>

#### <font color="">最终提示词（模块三）</font>

```markdown
[PROMPT]
任务：修改 lab5 的 kern/process/proc.c、kern/mm/vmm.c、kern/mm/pmm.c，实现“复制用户进程”功能模块。该模块让 sys_fork 能产生一个地址空间内容与父进程相同、但互相独立的子进程。需要补全或替换的位置共四处：
(1) proc.c 中带 “//lab5 function3 YOUR CODE update copy_mm” 的位置：把 lab4 的 copy_mm 改成同时支持内核线程和用户进程；
(2) proc.c 的 do_fork：把 list_add 加 nr_process++ 改为 set_links，并加上 current->wait_state == 0 的断言；
(3) vmm.c 中带 “//lab5 function3 YOUR CODE” 的位置：实现 dup_mmap；
(4) pmm.c 中带 “//lab5 function3 YOUR CODE” 的位置：实现 copy_range，本模块只实现 share == 0 的逐页复制，share == 1 留给后面的 COW 提示词。
操作要求：你必须在项目中修改实际文件，而不是仅展示代码。保留现有代码；只改上述四处；不要修改 alloc_proc / kernel_thread / copy_thread（lab4 代码，复核即可）、不要修改 function2 与 function4 标记处的函数（成员 B 负责）、不要修改 syscall.c / trap.c / trapentry.S（成员 A 负责）；把标记中的 “YOUR CODE” 替换为学号 2411570。proc.c 与 pmm.c 使用 CRLF 换行，vmm.c 使用 LF 换行，各自保持原有风格和缩进。
输出要求：直接完成文件修改，最后用简短文字说明改了哪些文件、哪些函数，以及你对失败路径回收顺序的处理。

[RELY]
1) 调用链：sys_fork（A）调用 do_fork(0, tf->gpr.sp, tf)；kernel_thread 以 clone_flags | CLONE_VM 调用 do_fork，此时 current->mm 为 NULL（内核线程）。
2) proc.h 中 do_fork 的签名为 int do_fork(uint32_t clone_flags, uintptr_t stack, struct trapframe *tf)，CLONE_VM 是 clone_flags 的一位；proc_struct 中有 mm、pgdir（物理地址，供 satp 使用）、parent、wait_state、cptr/yptr/optr。
3) vmm.h：struct mm_struct 含 mmap_list、pgdir（内核虚拟地址）、map_count、mm_count、mm_lock；mm_create（mm_count 初值为 0）、mm_destroy、mm_count_inc、lock_mm / unlock_mm、vma_create(start, end, flags)、insert_vma_struct、le2vma、exit_mmap（内部断言 mm_count == 0，先 unmap_range 再 exit_range）。
4) proc.c 已有 static 辅助：setup_pgdir(mm)、put_pgdir(mm)、set_links、get_pid、hash_proc、setup_kstack、put_kstack、copy_thread、wakeup_proc（sched.h）；copy_thread 会把父 tf 复制到子进程内核栈顶，a0 置 0，sp 取传入的 stack。
5) pmm.c 已有：get_pte(pgdir, la, create)、page_insert(pgdir, page, la, perm)（新页引用计数加 1，若原来有别的页则对旧页减 1）、alloc_page / free_page、page2kva、pte2page、tlb_invalidate；mmu.h 中 PTE_USER 只含 R/W/X/U/V，不含 A/D；memlayout.h 中 USER_ACCESS(start, end)。
6) 成员 B 的 load_icode 对所有用户页预置 PTE_A | PTE_D；do_exit 在 mm_count_dec 为 0 时依次 exit_mmap、put_pgdir、mm_destroy；init_main 在所有子进程回收后断言 nr_process == 2 且空闲页数、内核堆分配量与起点一致。
7) 错误码：内存不足统一返回 -E_NO_MEM（error.h）。

[GUARANTEE]
- 所有函数签名保持不变；修改只发生在上述四处。
- copy_mm：current->mm 为 NULL 时返回 0；clone_flags 含 CLONE_VM 时共享同一个 mm，mm_count 加 1；否则新建 mm 和页目录，在 lock_mm(oldmm) 保护下调用 dup_mmap，成功后 mm_count 加 1，设置 proc->mm 和 proc->pgdir = PADDR(mm->pgdir)；失败时按 exit_mmap、put_pgdir、mm_destroy 的顺序回收，返回非 0。
- do_fork：proc->parent = current；断言 current->wait_state == 0；pid 分配、hash_proc、set_links 在关中断区间内完成；成功返回子进程 pid；失败时 copy_mm 之前创建的内核栈和 proc_struct 要释放。
- dup_mmap：遍历 from 的每个 vma，在 to 中建立范围、权限相同的 vma 并插入，再调用 copy_range；任一步失败返回 -E_NO_MEM。
- copy_range（share == 0）：按页处理 [start, end)；get_pte 返回 NULL 时跳到下一个页表覆盖的范围；对每个有效页分配新页、拷贝内容、用 page_insert 建立映射，权限取父进程的 R/W/X/U 并预置 A/D；若父页带 PTE_COW，子页是私有页，要补 PTE_W、不继承 COW 标记；page_insert 失败要释放新页；不修改父进程的页表。

[SPECIFICATION]
## copy_mm
Pre: current 为发起 fork 的进程；proc 为新建的 proc_struct；clone_flags 来自 do_fork。
Post: 成功时 proc->mm、proc->pgdir 就绪（或保持 NULL / 初值，若 current 为内核线程）；失败时没有任何资源泄漏。
Cases:
- current->mm == NULL：返回 0，不改 proc。
- CLONE_VM：proc->mm = current->mm，mm_count 加 1。
- 否则：创建 mm 与页目录，dup_mmap 成功后 mm_count 加 1。
- mm_create 失败、setup_pgdir 失败、dup_mmap 失败：分别回收到对应层次，返回 -E_NO_MEM 或 dup_mmap 的返回值。
Requirements: 失败路径上调用 exit_mmap 时 mm_count 必须仍为 0。
## do_fork
Pre: 在 syscall 或 kernel_thread 上下文中调用，current 在运行。
Post: 成功时新进程进入 RUNNABLE，加入进程链表并建立亲属关系，返回子 pid。
Requirements: 使用 set_links，不使用 list_add 加 nr_process++；断言 current->wait_state == 0。
## dup_mmap
Pre: to 是刚创建的空 mm 且 pgdir 已建好；from 是父进程 mm 且调用者已持有 mm_lock。
Post: to 的 vma 链表与 from 一一对应，范围内的页已复制。
## copy_range
Pre: start、end 按页对齐，且 USER_ACCESS(start, end)。
Post: 对 from 中每个有效页，to 中有内容相同的独立物理页。
Requirements: 子进程页预置 A/D；失败时释放新分配的页；不泄漏页引用计数。

验收：修改后能编译；fork 类用例 exit、badarg、forktest、spin、waitkill 能运行（COW_ENABLE 设为 0）；所有用例结尾 init check memory pass. 仍然成立（空闲页数、内核堆分配量和 nr_process 复原）。
```

#### <font color="">实现迭代过程（模块三）</font>

<font color="">本模块共 1 轮主要迭代：第一版能编译，但 fork 用例在 `do_fork` 处失败；复核 `copy_range` 时又补上了权限和失败路径的边界。</font>

##### <font color="">第一次迭代：fork 用例失败，补 do_fork 亲属关系和 copy_range 边界</font>

<font color="">**遇到的问题：**</font>

<font color="">第一版实现时，在进程关系和页权限上的说明不够完整，能编译但 fork 类用例跑不通：</font>

1. <font color="">**`do_fork` 没有建立亲属关系**：第一版用 `list_add + nr_process++` 把新进程挂进链表，没有维护 `parent/cptr/yptr/optr`。`do_wait` 沿 `cptr` 找不到孩子，`nr_process == 2` 断言失败，fork 出来的子进程无法被回收。</font>
2. <font color="">**`copy_range` 子页缺少 A/D**：直接按 `PTE_USER` 抄父页权限，而 `PTE_USER` 只含 R/W/X/U/V，不含 A/D。在不自动更新 A/D 的实现上，子进程第一次读写自己的页会缺页，异常处理把它当成非法访问，进程被杀。</font>
3. <font color="">**失败路径和页表遍历不完整**：`page_insert` 失败时没有释放刚分配的 `npage`；`dup_mmap` 中途失败时，已建立的 vma 和页要由 `copy_mm` 回收，且 `mm_count_inc` 只能放在 `dup_mmap` 成功之后；`get_pte` 返回 NULL 时应该直接跳到下一个页表覆盖的范围，而不是逐页跳过。</font>

<font color="">**问题解决策略：**</font>

<font color="">- `[RELY]` 写明：`PTE_USER` 只含 R/W/X/U/V，用户页要预置 A/D；`exit_mmap` 内部断言 `mm_count == 0`；`set_links` 维护 `parent/cptr/yptr/optr`；`page_insert` 会旧页减引用、新页加引用；`get_pte == NULL` 表示整张页表不存在。</font>
<font color="">- `[SPECIFICATION]`：`do_fork` 改用 `set_links`，并断言 `current->wait_state == 0`；`copy_range` 权限写成 `(*ptep & (PTE_R | PTE_W | PTE_X | PTE_U)) | PTE_A | PTE_D`，`page_insert` 失败释放新页；`copy_mm` 只在 `dup_mmap` 成功后 `mm_count_inc`，失败按 `exit_mmap → put_pgdir → mm_destroy` 回收；`get_pte == NULL` 时 `start = ROUNDDOWN(start + PTSIZE, PTSIZE)`。</font>
<font color="">- `[PROMPT]` 限定只改 `copy_mm`、`do_fork`、`dup_mmap`、`copy_range` 四处，保留各文件换行和缩进。</font>

<font color="">**验证情况：** 改完后 `exit`、`badarg`、`forktest`、`spin`、`waitkill` 都能跑通，`init check memory pass.` 正常输出；`COW_ENABLE=0` 和 `COW_ENABLE=1` 两种构建都能编译，`cowtest` 的三种模式也符合预期，截图见 5.2。</font>

### 功能模块四：其余系统调用功能

**负责人：2411433-李烁菲**

#### 模块功能描述

**需要实现/修改的函数（均在 `kern/process/proc.c`）**

```c
int do_exit(int error_code);
int do_yield(void);
int do_kill(int pid);
```

这一模块把用户态系统调用中最常见的三类进程控制动作落到内核：进程退出、主动让出 CPU、终止指定进程，它们与模块二里的 `do_wait`、调度器共同构成进程状态机的闭环。

**功能说明**

1. `do_exit`：`idleproc` / `initproc` 不允许退出（`panic`）；先把页表切回 `boot_pgdir_pa` 并刷新 TLB，再在 `mm_count` 归零时依次 `exit_mmap`、`put_pgdir`、`mm_destroy`（mm 被多个线程共享时只减引用），并把 `current->mm` 置空、`current->pgdir` 指回内核页表；随后在关中断下完成“置 `PROC_ZOMBIE` 与 `exit_code`、若父进程在 `WT_CHILD` 则唤醒、把自己所有孩子过继给 `initproc`（已是僵尸的孩子要唤醒 `initproc`）”；最后 `schedule()`。内核栈和 PCB 不在这里释放，留给父进程的 `do_wait`。

2. `do_yield`：只置 `need_resched = 1` 并返回 0，真正的切换发生在返回用户态之前的 `trap()` 里，避免在系统调用中途切栈。

3. `do_kill`：`pid` 不存在、为 0 或负数、或目标是 `idleproc` / `initproc` 返回 `-E_INVAL`；目标已带 `PF_EXITING` 返回 `-E_KILLED`；否则在关中断下置 `PF_EXITING`，并且仅当目标正在睡眠且睡眠可被打断（`wait_state & WT_INTERRUPTED`）时才唤醒它，使它有机会检查退出标志；被杀进程在下次返回用户态之前由 `trap()` 自行 `do_exit(-E_KILLED)`。

#### 最终提示词

````markdown
[PROMPT]

任务：修改文件 kern/process/proc.c，实现“其余系统调用”功能模块：do_exit（进程退出与资源回收）、do_yield（主动让出 CPU）、do_kill（请求终止指定进程）。三者合起来构成用户进程生命周期中“结束、让出、终止”这条控制线，并与 do_wait、调度器共同闭合进程状态机。位置在 “//lab5 function4” 标记之后；其中 do_yield / do_kill 已有成员 A 写的占位版本，请就地复核并改成符合下面规格的版本。

操作要求：你必须在项目中修改实际文件，而不是仅展示代码。保留现有代码，只改动 do_yield / do_kill 的函数体并在其后新增 do_exit；不要修改 do_fork、do_wait、load_icode 等其他函数；不要修改 syscall.c / trap.c；允许新增 static 辅助函数。文件使用 CRLF 换行，保持原有代码风格。

输出要求：直接进行文件操作，使用下面 [RELY]、[GUARANTEE]、[SPECIFICATION] 部分的信息，以工程真实代码为准，不要引入无关功能。完成后用 gcc -fsyntax-only 或 make 确认可以编译。

[RELY]

1) 进程结构与状态：struct proc_struct { state; pid; need_resched; parent; mm; pgdir（物理地址）; flags; exit_code; wait_state; cptr, yptr, optr; list_link; hash_link; }；状态 PROC_RUNNABLE / SLEEPING / ZOMBIE；PF_EXITING；WT_CHILD、WT_INTERRUPTED（WT_CHILD 已包含 WT_INTERRUPTED 位）。cptr 指向最年轻的孩子，optr 指向更年长的兄弟，yptr 指向更年轻的兄弟。

2) 全局量与查找：current、idleproc、initproc；struct proc_struct *find_proc(int pid)（pid 必须在 (0, MAX_PID) 内，否则返回 NULL）。

3) 调度：void schedule(void)（清除 current 的 need_resched，选下一个 RUNNABLE 进程，找不到则回到 idleproc；ZOMBIE 不会被选中）；void wakeup_proc(struct proc_struct *)（对 ZOMBIE 会断言失败；对非 RUNNABLE 进程置为 RUNNABLE 并清零 wait_state；对已是 RUNNABLE 的进程只告警)。

4) 临界区：local_intr_save(flag) / local_intr_restore(flag)，可嵌套。

5) 地址空间回收：struct mm_struct *current->mm；mm_count_dec(mm)（返回递减后的值）；exit_mmap(mm)（要求 mm_count==0，释放所有用户页和页表页；内部 exit_range 已修正为整页目录页 512 项全无效才释放）；put_pgdir(mm)（本文件 static，释放页目录页）；mm_destroy(mm)（要求 mm_count==0，释放 vma 和 mm 结构）；lsatp(pa) 切换页表；flush_tlb()；boot_pgdir_pa（内核页表物理地址）。

6) 与其他代码的耦合：trap() 在返回用户态之前检查 current->flags 的 PF_EXITING，若置位则调用 do_exit(-E_KILLED)；若 need_resched 置位则调用 schedule()。do_wait（模块二）通过睡眠 + wait_state == WT_CHILD 等待子进程，并只回收 ZOMBIE 状态的孩子；回收时释放孩子的内核栈和 PCB，所以 do_exit 绝不能释放它们。

7) 错误码：E_INVAL、E_KILLED。

8) 调用方：sys_exit→do_exit(error_code)；sys_yield→do_yield()；sys_kill→do_kill(pid)。测试断言：do_yield() 返回 0 且 current->need_resched 为真；do_kill(-1) 返回 -E_INVAL；spin 用例要求 do_kill 返回 0 且被杀的用户进程自旋时能被终止。

[GUARANTEE]
必须实现或修改的主要接口：

int do_exit(int error_code);
int do_yield(void);
int do_kill(int pid);


你可以根据需要添加：
    辅助函数（建议设为 static）
    内部使用的宏定义
签名必须与 proc.h 一致。

[SPECIFICATION]
## do_exit
Pre-Condition: current 为一个正在运行的进程。
Post-Condition: 函数不返回。current 的用户地址空间已被释放（若有），状态为 ZOMBIE 且 exit_code 为 error_code；父进程若正在等待子进程则已被唤醒；current 原有的所有孩子都已过继给 initproc，其中已是 ZOMBIE 的孩子会使正在等待的 initproc 被唤醒；最后已经让出 CPU。
  Case 1: current 是 idleproc 或 initproc → panic，不允许它们退出。
  Case 2: current 没有 mm（内核线程）→ 跳过地址空间回收，其余流程不变。
  Case 3: current 的 mm 仍被其他线程共享 → 只减引用计数，不销毁。
  Case 4: current 的 mm 引用归零 → 先把页表切回内核页表并刷新 TLB，再依次释放用户页与页表页、页目录页和 mm 结构；回收后进程不得留下指向已释放页表的 pgdir 和 mm。

Requirements: 地址空间必须在变成僵尸之前回收完成；状态变化、通知父进程、过继孩子必须作为一个整体在关中断下完成，不能留下“已是僵尸但父进程未被通知”的半更新状态；进程自己的内核栈和 PCB 不能在这里释放；函数末尾的调度调用之后不应该再被执行到（用 panic 兜底）。

## do_yield
Pre-Condition: current 为有效进程。
Post-Condition: current 被标记为需要重新调度，返回 0；本函数内部不发生进程切换。
Requirements: 真正的切换由返回用户态之前的 trap() 触发，不要在这里直接调度。

## do_kill
Pre-Condition: pid 为任意整数。
Post-Condition: 目标进程被标记为“正在退出”；它会在下一次要回到用户态之前自行完成退出流程；本函数不直接让它退出。
  Case 1: pid 不存在（含 0、负数）或目标是 idleproc / initproc → 返回 -E_INVAL，不做任何修改。
  Case 2: 目标已经处于“正在退出”状态 → 返回 -E_KILLED，不重复处理。
  Case 3: 目标正在睡眠且其睡眠可被打断 → 标记后必须立即唤醒它，否则它永远没有机会检查退出标记；唤醒前后等待状态必须一致。
  Case 4: 其他情况（目标正在运行或就绪）→ 只打标记，返回 0。
Requirements: 检查标志、设置标志与唤醒睡眠目标必须在同一临界区内完成；目标是 current 自己时同样只打标记（由返回用户态前的检查来执行退出）。

验收：make 编译通过；[Test Process Control] PASS；exit / spin / forktest 用例中不出现“僵尸无人回收”“父进程永久睡眠”；最终 init check memory pass.（说明页面没有泄漏）。
````

#### 实现迭代过程

本模块共 1 轮主要迭代

##### 第一次迭代：补全时序、临界区和与相邻模块的约定

初版提示词没有说明“先后顺序”和“和谁配合”，有这些问题：

没说 `do_yield` / `do_kill` 已有占位版本。成员 A 为了让整棵树能链接，已经在 `proc.c` 里写了这两个函数。第一版只说“实现”，AI 要么重复定义导致链接错误，要么不敢改而直接沿用占位代码。

`do_exit` 只有流程，没有时序与归属。
  没写“必须先切回内核页表再释放旧页表”，否则释放的是正在使用的页表。

  没写“状态变化、通知父进程、过继孩子必须在关中断下整体完成”，否则可能留下“已是僵尸但父进程没被通知”的半更新状态。

  没写“内核栈和 PCB 由父进程在 `do_wait` 里释放”。AI 很容易在 `do_exit` 里顺手 `put_kstack` / `kfree(current)`，造成自己还在用却已被释放的 use-after-free，同时与 `do_wait` 的释放重复。

  没写 mm 可能被共享，只能在引用归零时销毁。

`do_kill` 的 Case 不全。没写目标已在退出时该返回什么、`idleproc` / `initproc` 不可杀、只有“可被打断的睡眠”才唤醒。A 的占位版本因此对任何睡眠目标都无条件唤醒、对重复 kill 也返回 0、没有放在临界区里。

没有给出与相邻模块的契约。`trap()` 在返回用户态前检查 `PF_EXITING`、`do_wait` 只回收 `ZOMBIE`、`wakeup_proc` 对 `ZOMBIE` 会断言失败并会清零 `wait_state`，这些在第一版里都没有出现，AI 无从判断“唤醒父进程”该写成什么条件。

回收细节不完整。`testbss` 暴露了 `exit_mmap` 内部 `exit_range` 的页表泄漏，说明 `do_exit` 依赖的回收函数本身也需要在提示词里交代前提。

**问题解决策略：**

`[PROMPT]` / `[GUARANTEE]`：明确“`do_yield` / `do_kill` 已有成员 A 的占位版本，就地复核并改写，不要重复定义”，并限定不得改动 `do_wait`、`do_fork`、`syscall.c`、`trap.c`。

`[RELY]` 补契约：写入 `trap()` 对 `PF_EXITING` 的检查、`do_wait` 只回收 `ZOMBIE` 且负责释放内核栈和 PCB、`wakeup_proc` 的断言与清零语义、`WT_CHILD` 已包含 `WT_INTERRUPTED` 位、`find_proc` 的 pid 范围，以及 `exit_range` 已修正的事实。

`[SPECIFICATION]` 拆 Case 并写 Requirements：

`do_exit` 拆成“idle/init 退出”“无 mm”“mm 共享”“mm 引用归零”四个 Case；Requirements 写明“先回收地址空间再变僵尸”“状态切换、通知、过继整体在关中断下完成”“不得释放自己的内核栈和 PCB”“`schedule()` 之后用 `panic` 兜底”。

`do_kill` 拆成“pid 非法或目标是 idle/init”“目标已在退出”“目标睡眠且可打断”“其他”四个 Case；Requirements 写明检查、置位、唤醒在同一临界区内。

`do_yield` 的 Requirements 写明“不在这里直接调度”。

验收写进提示词：`[Test Process Control]` 中 `do_yield` 返回 0 且 `need_resched` 为真、`do_kill(-1)` 返回 `-E_INVAL`；`exit` / `spin` / `forktest` 里不出现僵尸无人回收或父进程永久睡眠。

验证情况：`hello`、`yield` 走 `sys_exit` → `do_exit` → 僵尸态唤醒 `init_main` → `do_wait` 回收，最后 `init check memory pass.` 说明页面和进程计数都复原；`faultread` 走“用户态异常 → `do_exit(-E_KILLED)`”这条异常路径同样被正确回收。`do_kill` 的睡眠唤醒路径需要 `spin` / `waitkill`（依赖 `fork`），待成员 C 合入后验证。





### Challenge 题目 1：说明该用户程序是何时被预先加载到内存中的？与我们常用操作系统的加载有何区别，原因是什么？

**负责人：2410699-张欣妍**

**（1）构建时：用户程序被链接进内核镜像**

`Makefile` 在内核链接阶段使用了：

```make
$(LD) $(LDFLAGS) -T tools/kernel.ld -o $@ $(KOBJS) --format=binary $(USER_BINS) --format=default
```

`--format=binary` 让链接器把 `obj/__user_xxx.out` 当成“二进制大数组”直接嵌进 `bin/kernel`，并为每个文件生成 `_binary_obj___user_xxx_out_start`、`_binary_obj___user_xxx_out_size` 等符号（分别表示数组首地址和长度）。`proc.c` 里的 `KERNEL_EXECVE(x)` 宏正是用这两个符号拿到用户程序的镜像地址和大小，交给 `kernel_execve`。也就是说，在编译链接阶段，用户程序的机器码就已经“在内存里”了——以字节数组的形式存在于内核镜像中。

**（2）启动时：随内核镜像进入物理内存**

QEMU 的启动命令是：

```text
qemu-system-riscv64 -machine virt -nographic -bios default \
    -device loader,file=bin/ucore.img,addr=0x80200000
```

`-device loader` 把整个 `ucore.img`（包含内核代码、数据以及嵌入的用户程序字节）搬到物理地址 `0x80200000`；OpenSBI 从 `0x80000000` 启动后跳到 `0x80200000` 执行 `kern_entry`。因此，内核还没开始执行时，用户程序的字节已经躺在物理内存里了。

**（3）运行时：`load_icode` 把它“搬”进用户地址空间**

真正的“加载”发生在 `init_main → user_main → kernel_execve → do_execve → load_icode`：`load_icode` 把内存中的 ELF 头解析出来，按 `proghdr` 分配物理页、拷贝代码段/数据段/`bss`，用 `mm_map` 登记 `vma`，建好用户栈，填好 `trapframe` 的入口地址、用户栈顶和 `sstatus`，最后经 `__trapret/sret` 进入 U 态。这一步没有任何磁盘 I/O，本质是“从内核镜像的一块内存拷贝到用户地址空间的另一块内存”。

**与常用操作系统的区别：**

| 方面 | ucore lab5 | 常用 OS（Linux） |
| --- | --- | --- |
| 可执行文件存放 | 无文件系统，链接进内核镜像 | 存放在磁盘文件系统（ext4 等） |
| 进入内存的时机 | 构建时嵌入 + 启动时随内核镜像进物理内存 | `execve` 时才通过 VFS 从磁盘读入 |
| 链接方式 | 静态链接，固定地址 `0x800020`（`tools/user.ld`） | 支持 PIE/ASLR、动态链接器、共享库 |
| 装载粒度 | `load_icode` 一次性映射全部段 | 按需分页，首次访问触发 page fault |
| 程序数量 | 一次启动一个测试程序（`-DTEST=xxx`） | 任意多程序，按路径 `exec` |
| 共享库 | 无 | `.so` 共享映射、`ld.so` 重定位 |

**原因：**

Lab5 的重点是特权级切换、系统调用和进程复制，此时还没有文件系统，也没有按需分页；如果用“磁盘 + 文件系统 + 按需调页”的完整加载路径，会引入大量与本章目标无关的复杂度。链接进内核镜像让构建链最简单、镜像自包含、实验可复现；`--format=binary` 还能直接给出起止符号，方便 `kernel_execve` 取镜像。代价是内核体积变大、不能运行任意程序、没有 ASLR，而且调试用户程序时要手动 `add-symbol-file`（见第 6 节）——因为内核镜像里只有用户程序的裸字节，没有它的 ELF 符号表。

### Challenge 题目 2：实现 Copy on Write（COW）机制

**负责人：2411570-何美璇**

#### 题目要求与实现思路

<font color="">**题目要求：**</font>

1. <font color="">在 `fork` 时让父子进程共享物理页并把它们设为只读，任何一方写的时候触发缺页，再复制出自己的页，即写时复制（COW）。</font>
2. <font color="">提交实现代码、测试用例，以及描述 COW 状态转换的设计说明。</font>
3. <font color="">参考 dirtycow.ninja，尝试在 ucore 的 COW 实现中模拟这个漏洞，并给出解决方案和解释。</font>

<font color="">**实现思路：**</font>

1. <font color="">基础版 `fork` 要复制父进程的全部用户页，而子进程经常很快就 `exec` 或者只读不写，这些复制是浪费的。COW 把复制推迟到真正有人写的时候。</font>
2. <font color="">`fork` 时不拷贝页面：子进程的页表项指向和父进程相同的物理页，父子双方的页表项都清掉 `PTE_W` 并置上 `PTE_COW` 标记，物理页的引用计数加 1。</font>
3. <font color="">之后任何一方写这个页，硬件会触发 store page fault（`scause` 为 15），处理函数 `do_cow_fault` 根据引用计数决定是复制新页还是直接恢复写权限，处理完返回，硬件重新执行那条 store 指令。</font>

<font color="">**页面状态与状态转换：**</font>

<font color="">一个用户物理页在某个进程页表里的状态，由页表项上的 `W` 位、`COW` 位和物理页引用计数共同决定：</font>

| <font color="">状态</font> | <font color="">W</font> | <font color="">COW</font> | <font color="">引用计数</font> | <font color="">读</font> | <font color="">写</font> |
|---|---|---|---|---|---|
| <font color="">A 独占可写</font> | <font color="">1</font> | <font color="">0</font> | <font color="">1</font> | <font color="">成功</font> | <font color="">成功</font> |
| <font color="">B 共享只读</font> | <font color="">0</font> | <font color="">1</font> | <font color="">大于 1</font> | <font color="">成功</font> | <font color="">缺页：复制新页，换成新页的独占可写映射，旧页引用计数减 1，转到 A</font> |
| <font color="">C 最后一个持有者</font> | <font color="">0</font> | <font color="">1</font> | <font color="">1</font> | <font color="">成功</font> | <font color="">缺页：不复制，直接打开 `W` 并清 `COW`，转到 A</font> |
| <font color="">D 只读共享（如代码段）</font> | <font color="">0</font> | <font color="">0</font> | <font color="">大于等于 1</font> | <font color="">成功</font> | <font color="">所在 `vma` 没有写权限，是真正的非法写，进程被杀</font> |

<font color="">状态转换：</font>

1. <font color="">`fork`：A 变成 B，父子双方的页表项同时变化，引用计数加 1。已经是 B 的页再次 `fork`（fork 的 fork）仍然是 B，只是引用计数再加 1。</font>
2. <font color="">写 B：写的一方得到自己的新页，进入 A；原来那个页的引用计数减 1，如果减到 1，剩下的那个持有者就从 B 变成 C。</font>
3. <font color="">持有者退出：`exit_mmap` 对每个页减引用计数，B 里剩下一个持有者时同样变成 C。</font>
4. <font color="">写 C：直接转到 A，不分配新页。</font>
5. <font color="">代码段等只读页（D）不带 `COW` 标记，`fork` 时只共享、不改权限。</font>

<img src="images/cow_state_machine.png" alt="COW 页面状态转换" style="zoom: 40%;" />

<font color="">**各文件修改：**</font>

1. `kern/mm/mmu.h`：新增 `PTE_COW`，使用页表项的软件保留位（RSW）的最低位，硬件会忽略这一位。有了`PTE_COW` ，缺页处理才能区分“因为 COW 而只读”和“本来就只读”。

```c
// lab5 Challenge(COW)：使用软件保留位的最低位标记“写时复制页”。
// 带 PTE_COW 的 PTE 必须满足 PTE_W == 0 ，写它会触发 store page fault，由 do_cow_fault 处理。
#define PTE_COW 0x100
```

2. <font color="">`kern/mm/pmm.c`：`copy_range` 的 `share == 1` 分支。</font>

```c
            if (share)
            {
                // 可写页，或者本来就是 COW 页（fork 的 fork）：父子都变成只读 + COW
                if (*ptep & (PTE_W | PTE_COW))
                {
                    perm = (perm & ~PTE_W) | PTE_COW;
                }
                // 先建立子进程映射（page_insert 会把引用计数 +1），成功后再改父进程的页表项，
                // 这样中途失败时父进程的页表不会被改动
                ret = page_insert(to, page, start, perm);
                if (ret != 0)
                {
                    return ret;
                }
                if (perm & PTE_COW)
                {
                    *ptep = (*ptep & ~PTE_W) | PTE_COW;
                    tlb_invalidate(from, start); // 父进程的映射变了，刷新 TLB
                }
            }
```

<font color="">说明：</font>

- <font color="">可写页或者已经带 `COW` 标记的页（fork 的 fork），子进程页表项的权限去掉 `W` 并加上 `COW`；只读页保持原权限，不加 `COW`。</font>
- <font color="">先用 `page_insert` 建立子进程的映射（引用计数加 1），成功之后才修改父进程的页表项，这样中途失败时父进程的页表没有被改动。</font>
- <font color="">父进程页表项改过之后要调用 `tlb_invalidate`，否则父进程的 TLB 里可能还留着带写权限的旧映射。</font>
- <font color="">`share == 0` 的分支里，如果父进程的页是 COW 页（只读加 `COW`），子进程拿到的是私有页，要补上 `PTE_W`，否则这个子进程之后写自己的页会找不到 `COW` 标记而被杀。</font>

3. <font color="">`kern/mm/vmm.c`：新增 `do_cow_fault`，并在 `vmm.h` 中声明；`dup_mmap` 中的 `share` 取 `COW_ENABLE`（见模块三）。</font>

```c
// do_cow_fault - 处理写时复制引起的写缺页（store page fault）
//   mm   : 出错进程的 mm（用户态写、内核态替用户写，都是 current->mm）
//   addr : 出错地址（trapframe 里的 tval）
//   返回 0 表示已经处理好，调用者直接返回，硬件会重新执行那条 store 指令；
//   返回负数表示这不是一个 COW 缺页（非法访问），调用者按原来的方式处理（杀进程或 panic）。
//
// 页面的三种状态（PTE 上的 W、COW 位 + 物理页引用计数 ref）：
//   独占可写   : W=1, COW=0, ref=1   写：直接成功
//   共享只读   : W=0, COW=1, ref>1   写：缺页，复制一份新页，换成独占可写，旧页 ref-1
//   最后一个持有者: W=0, COW=1, ref=1 写：缺页，不用复制，直接把 W 打开
int do_cow_fault(struct mm_struct *mm, uintptr_t addr)
{
    if (mm == NULL)
    {
        return -E_INVAL;
    }
    uintptr_t la = ROUNDDOWN(addr, PGSIZE);
    if (!USER_ACCESS(la, la + PGSIZE))
    {
        return -E_INVAL;
    }

    // 1) 这个地址必须落在一个可写的 vma 里：只读 vma（代码段等）上的写是真正的非法访问
    struct vma_struct *vma = find_vma(mm, la);
    if (vma == NULL || vma->vm_start > la || !(vma->vm_flags & VM_WRITE))
    {
        return -E_INVAL;
    }

    // 2) 页表项必须有效，并且带 COW 标记：否则不是 COW 造成的缺页
    pte_t *ptep = get_pte(mm->pgdir, la, 0);
    if (ptep == NULL || (*ptep & (PTE_V | PTE_COW)) != (PTE_V | PTE_COW))
    {
        return -E_INVAL;
    }

    struct Page *page = pte2page(*ptep);
    // 复制/恢复之后的权限：保留 R/X/U，打开 W，A/D 预置（与 load_icode 的做法一致）
    uint32_t perm = (*ptep & (PTE_R | PTE_X | PTE_U)) | PTE_W | PTE_A | PTE_D;

#ifdef COW_DEBUG
    cprintf("cow: pid %d store fault at 0x%016lx, page ref = %d\n",
            current->pid, (unsigned long)addr, page_ref(page));
#endif

    /* 此处省略 COW_DIRTY_SIM 漏洞模拟部分，见后文 Dirty COW 一节，默认不编译 */

    // 3) 引用计数为 1：只剩我一个在用这个页，不用复制，把写权限还给它
    if (page_ref(page) == 1)
    {
        *ptep = (*ptep & ~PTE_COW) | PTE_W | PTE_A | PTE_D;
        tlb_invalidate(mm->pgdir, la);
        return 0;
    }

    // 4) 仍被别人共享：复制一份新页，用 page_insert 换掉映射
    //    page_insert 会让新页 ref 变成 1，并对旧页执行 ref-1（减到 0 才会真正释放）
    struct Page *npage = alloc_page();
    if (npage == NULL)
    {
        return -E_NO_MEM;
    }
    memcpy(page2kva(npage), page2kva(page), PGSIZE);
    int ret = page_insert(mm->pgdir, npage, la, perm);
    if (ret != 0)
    {
        free_page(npage);
        return ret;
    }
    return 0;
}
```

<font color="">说明：</font>

- <font color="">前三步是检查：地址必须在用户空间；所在 `vma` 必须有 `VM_WRITE`；页表项必须有效且带 `COW` 标记。任何一步不满足都返回 `-E_INVAL`，调用者按原来异常处理逻辑杀进程或 panic。</font>
- <font color="">引用计数为 1 时不复制，只把 `W` 打开、`COW` 清掉，并预置 A/D 位。</font>
- <font color="">引用计数大于 1 时分配新页、拷贝 4096 字节，再用 `page_insert` 把页表项换成新页。`page_insert` 会让新页引用计数变成 1，同时对旧页做减 1，减到 0 才会释放。</font>
- <font color="">返回 0 表示已经处理好，调用者直接返回，不修改 `epc`。</font>

4. <font color="">`kern/trap/trap.c`：在成员 A 留好的 COW 接入点调用 `do_cow_fault`。</font>

```c
            //lab5 function3 2411570 COW 接入点：写缺页先按写时复制处理。
            // 用户态的写和内核态替用户写（如 sys_wait 往用户栈上的 code_store 写）都可能碰到 COW 页；
            // 处理成功就直接 break，epc 不变，返回后硬件会重新执行出错的那条 store 指令。
            if (tf->cause == CAUSE_STORE_PAGE_FAULT && current != NULL && current->mm != NULL
                && do_cow_fault(current->mm, tf->tval) == 0)
            {
                break;
            }
```

<font color="">说明：只对 store page fault 尝试 COW，读缺页和取指缺页不会由 COW 引起。用户态的写和内核态替用户写（例如 `sys_wait` 往用户栈上的 `code_store` 写退出码）都走这里。`do_cow_fault` 返回非 0 时继续走原来的分支。</font>

<font color="">**关键逻辑：**</font>

1. <font color="">**两个标记各有分工**：清掉 `W` 是为了让写触发缺页；`COW` 位用来说明这个缺页是 COW 造成的。状态是逐页的，同一个 `vma` 里有的页已经复制过、有的页还在共享，所以标记只能放在页表项上，不能放在 `vma` 上。</font>
2. <font color="">**引用计数既决定复制，也决定释放**：`exit_mmap` 通过 `page_remove_pte` 对每个页减引用计数，减到 0 才释放，所以一个进程退出不会把还在被别人使用的共享页释放掉，也不会漏释放。</font>
3. <font color="">**内核态写也会触发 COW 缺页**：`sys_wait` 通过 `copy_to_user` 在内核态写用户内存，如果目标页还是共享的，缺页发生在 S 态。接入点没有限定用户态，内核态的写缺页同样被处理。</font>
4. <font color="">**不保存“已经处理过”的状态**：每次缺页都只根据页表项的 `W`、`COW` 位和引用计数重新判断，处理完由硬件重新执行 store 指令，硬件会再次检查页表项的权限。这一点和后面的 Dirty COW 有关。</font>
5. <font color="">**单核加陷入时关中断**：进入 trap 时硬件清了 `sstatus.SIE`，处理期间不会被时钟中断切走，检查引用计数和修改页表项之间不会插入别的进程。</font>

#### <font color="">测试用例设计（cowtest）</font>

<font color="">测试程序 `cowtest` 用一个跨 4 页的全局数组 `buf` 和一个栈上变量 `local`，覆盖 COW 的几种情况；最后一列是每个用例想验证的性质。</font>

| <font color="">测试点</font> | <font color="">操作</font> | <font color="">预期</font> | <font color="">测什么</font> |
|---|---|---|---|
| <font color="">子进程先写共享页</font> | <font color="">子进程写 `buf[0]` 和 `local`</font> | <font color="">父进程看到的仍是原值 100 和 7</font> | <font color="">基础 COW 的触发与隔离</font> |
| <font color="">父进程后写（最后一个持有者）</font> | <font color="">子进程写过之后，父进程写 `buf[0]`</font> | <font color="">父进程写成功，子进程看到的仍是自己的 200</font> | <font color="">ref=1 时原地恢复写权限，不复制</font> |
| <font color="">父进程先写仍共享的页</font> | <font color="">父进程写 `buf[PGINTS]`</font> | <font color="">子进程看到的仍是原值 101</font> | <font color="">按页独立触发，不影响其他页</font> |
| <font color="">内核态替用户写</font> | <font color="">`waitpid(pid, &buf[2 * PGINTS])`</font> | <font color="">退出码 0x11 被正确写入，内核不 panic</font> | <font color="">内核态写缺页也能处理 COW</font> |
| <font color="">栈上变量</font> | <font color="">`local` 在父子进程中分别改成 9 和 8</font> | <font color="">互不影响</font> | <font color="">用户栈页同样参与 COW</font> |
| <font color="">fork 的 fork</font> | <font color="">子进程写 `buf[3 * PGINTS]` 后再 `fork`，孙进程再写</font> | <font color="">子进程看到 400，孙进程看到 500，父进程仍是 103，互不影响</font> | <font color="">多级共享的引用计数变化</font> |
| <font color="">内存回收</font> | <font color="">所有进程退出</font> | <font color="">`init check memory pass.`，没有页泄漏</font> | <font color="">引用计数与 `exit_mmap` 闭环</font> |

<font color="">测试程序如下：</font>

```c
#include <stdio.h>
#include <ulib.h>

// COW 测试：检查 fork 之后父子进程的内存互相隔离，并覆盖三种写缺页：
//   1) 子进程先写共享页（需要复制）  2) 父进程先写仍被共享的页（需要复制）
//   3) 内核替用户写（waitpid 往用户内存里存退出码）
// 数组 buf 跨 4 页，下标相差 PGINTS 的元素一定在不同的页上。
#define PGINTS 1024 // 一页有多少个 int

static int buf[4 * PGINTS];

int
main(void) {
    int pid, code, i;
    int local = 7; // 放在用户栈上的变量，栈页同样会被共享

    for (i = 0; i < 4; i ++) {
        buf[i * PGINTS] = 100 + i;
    }

    cprintf("cowtest: parent %d forks child 1.\n", getpid());
    if ((pid = fork()) == 0) {
        // 子进程：读到的是 fork 时的值
        assert(buf[0] == 100 && buf[PGINTS] == 101 && local == 7);
        buf[0] = 200;   // 子进程先写页 0：该页仍被父进程共享，需要复制
        local = 8;
        yield();        // 让父进程运行
        assert(buf[0] == 200 && local == 8);
        assert(buf[PGINTS] == 101); // 父进程写了页 1，这里看到的仍然是旧值
        exit(0x11);
    }
    assert(pid > 0);

    yield();            // 让子进程先写
    assert(buf[0] == 100 && local == 7); // 子进程的写不能被父进程看到
    buf[0] = 300;       // 页 0 此时只剩父进程在用，不需要复制，直接恢复可写
    local = 9;
    buf[PGINTS] = 301;  // 页 1 还被子进程共享，父进程写时需要复制
    yield();            // 让子进程做检查并退出

    // 内核替用户写：页 2 从未被任何一方写过，这次写发生在内核态
    assert(waitpid(pid, &buf[2 * PGINTS]) == 0);
    assert(buf[2 * PGINTS] == 0x11);
    assert(buf[0] == 300 && buf[PGINTS] == 301 && local == 9);
    cprintf("cowtest: parent/child isolation ok.\n");

    // fork 的 fork：页 3 先被孙进程共享，再各自写
    if ((pid = fork()) == 0) {
        int gpid;
        buf[3 * PGINTS] = 400;
        if ((gpid = fork()) == 0) {
            assert(buf[3 * PGINTS] == 400);
            buf[3 * PGINTS] = 500;
            yield();
            assert(buf[3 * PGINTS] == 500);
            exit(0x33);
        }
        assert(gpid > 0);
        yield();
        assert(buf[3 * PGINTS] == 400); // 孙进程的写不影响子进程
        assert(waitpid(gpid, &code) == 0 && code == 0x33);
        exit(0x22);
    }
    assert(pid > 0);
    assert(waitpid(pid, &code) == 0 && code == 0x22);
    assert(buf[3 * PGINTS] == 103);     // 子孙进程的写都不影响父进程
    cprintf("cowtest: fork of fork ok.\n");

    cprintf("cowtest pass.\n");
    return 0;
}
```

<font color="">`COW_ENABLE` 设为 0 时，`cowtest` 同样应该通过，区别只是不会出现 COW 缺页；设为 1 并打开 `COW_DEBUG`，每次 COW 缺页会打印一行，可以直观看到缺页发生的位置和这一页当时的引用计数。</font>

#### <font color="">最终提示词（COW）</font>

```markdown
[PROMPT]
任务：在已经完成的“复制用户进程”基础上，为 lab5 实现 Copy on Write（COW）：fork 时父子共享用户物理页并设为只读，写时才复制。需要改以下位置，必须修改实际文件：
(1) kern/mm/mmu.h：新增 PTE_COW（软件位）；
(2) kern/mm/pmm.c 的 copy_range：实现 share == 1 的分支；
(3) kern/mm/vmm.c：dup_mmap 里 share 由 COW_ENABLE 开关决定；新增 do_cow_fault，并在 vmm.h 中声明；
(4) kern/trap/trap.c：在 exception_handler 里成员 A 留下的 “COW 接入点” 位置接入 do_cow_fault；
(5) 新增 user/cowtest.c 作为测试程序。
操作要求：保留现有代码；只改上述位置；不要修改 syscall.c、trapentry.S，也不要修改 trap.c 里 A 写的其他分支；把标记中的 “YOUR CODE” 或 “C 的 COW 接入点” 处替换为带学号 2411570 的注释。proc.c、pmm.c、trap.c 使用 CRLF 换行，vmm.c、vmm.h、mmu.h 使用 LF 换行。
输出要求：直接完成文件修改，最后说明改了哪些文件、do_cow_fault 的判断顺序，以及内核态写缺页如何处理。

[RELY]
1) trap.c 的 exception_handler 中，A 把 CAUSE_FETCH_PAGE_FAULT / CAUSE_LOAD_PAGE_FAULT / CAUSE_STORE_PAGE_FAULT 放在同一个分支，注释位置写着 “C 的 COW 接入点”；用户态缺页原本是 print_trapframe 后杀进程，内核态缺页是 panic。trapframe 里用 tf->cause 取原因、tf->tval 取出错地址。
2) sys_wait 经 copy_to_user 在内核态往用户内存写 code_store；若该页是共享页，缺页发生在 S 态。trap() 对内核态陷入不做调度检查。
3) 页表项：PTE_W、PTE_A、PTE_D 等定义在 mmu.h，PTE_SOFT（0x300）保留给软件；RISC-V 要求带 W 的页必须带 R；成员 B 的 load_icode 对所有用户页预置 A/D。
4) page_insert(pgdir, page, la, perm)：先让新页引用计数加 1，若原来有别的页则对旧页执行 page_remove_pte（减 1，为 0 才释放），再写入新的页表项并刷新 TLB。unmap_range / exit_mmap 经 page_remove_pte 减引用计数。
5) vma：find_vma、VM_WRITE；USER_ACCESS(start, end)；alloc_page / free_page / page_ref / page2kva / pte2page / tlb_invalidate。
6) 进入 trap 时硬件清 sstatus.SIE，处理期间不会被时钟中断打断；本系统为单核。
7) vmm.c 里没有 do_pgfault，需要新增函数；用户态程序可以用 fork、yield、waitpid、getpid、exit、assert、cprintf（user/libs/ulib.h）。

[GUARANTEE]
- int do_cow_fault(struct mm_struct *mm, uintptr_t addr)：返回 0 表示已处理，返回 -E_INVAL 表示不是 COW 缺页，返回 -E_NO_MEM 表示分配失败。
- copy_range 的 share == 1 分支：对有效页不拷贝，用 page_insert 让子进程映射同一物理页（引用计数加 1）；可写页或已带 PTE_COW 的页，父子页表项均清 W、置 COW；只读页只共享，不加 COW；先建立子进程映射，成功后再修改父进程页表项，并 tlb_invalidate。
- copy_range 的 share == 0 分支：父进程的页若带 COW，子进程的私有页要可写。
- do_cow_fault：依次检查地址在用户空间、所在 vma 有 VM_WRITE、页表项有效且带 PTE_COW；引用计数为 1 时直接打开 W 并清 COW；否则分配新页、拷贝、用 page_insert 换映射；成功不修改 epc。
- 用户态和内核态的 store page fault 都要处理；非 COW 缺页仍走 A 原来的逻辑；COW_ENABLE 为 0 时回到基础复制版。
- 不保存“已经处理过”的状态，每次缺页只根据页表项和引用计数判断。

[SPECIFICATION]
## do_cow_fault
Pre: mm 为出错进程的 mm；addr 是 tval。
Post: 返回 0 时该页对应的页表项带 W、不带 COW，且内容与处理前一致；旧页引用计数相应减少。
Cases:
- mm == NULL、地址不在用户空间、vma 不存在或无 VM_WRITE：返回 -E_INVAL。
- 页表项无效或不带 PTE_COW：返回 -E_INVAL。
- 引用计数为 1：原地恢复写权限。
- 引用计数大于 1：复制到新页并换映射。
- alloc_page 失败：返回 -E_NO_MEM，不改页表。
Requirements: 处理成功后不得再次因同一次写而缺页；不得泄漏页。
## copy_range（share == 1）
Pre: start、end 页对齐且在用户空间。
Post: 子进程对每个有效页有映射，物理页引用计数加 1；可写页父子均变为只读加 COW。
## trap.c 接入
Pre: tf->cause 为 CAUSE_STORE_PAGE_FAULT 且 current->mm 非空。
Post: do_cow_fault 返回 0 就 break，其余情况保持原有处理。
## cowtest
覆盖：子进程先写、父进程后写、父进程先写仍共享的页、内核态 waitpid 写用户内存、栈变量、fork 的 fork；结尾输出 cowtest pass.。

验收：能编译；COW_ENABLE 为 0 和 1 时 cowtest 都输出 cowtest pass.；exit、badarg、forktest、spin 仍通过；init check memory pass. 仍然成立。
```

#### <font color="">实现迭代过程（COW）</font>

<font color="">本部分的提示词迭代了 1 次：初版没有说明缺页可能发生在 S 态、COW 页再次 fork 时权限怎么继承、父进程页表项什么时候改、Dirty COW 模拟要不要排除栈页。第一版代码能编译，但跑 `cowtest` 暴露了若干问题；第二版按问题现象补规格。</font>

##### <font color="">第一次迭代：内核态写缺页导致 panic，COW 页再复制和栈页模拟出错</font>

<font color="">**遇到的问题：**</font>

1. <font color="">**`waitpid` 处内核 panic**：`cowtest` 用 `waitpid(pid, &buf[2 * PGINTS])` 让内核把退出码写进父进程用户栈，这是 S 态的写。第一版只处理用户态缺页，内核态写共享页时走到 `panic("unexpected trap in kernel.")`，`cowtest` 在 `waitpid` 处直接崩。</font>
2. <font color="">**fork 的 fork 时子进程被杀**：孙进程写 `buf[3 * PGINTS]` 时，第一版按父页权限给子页只读页，又没有保留 COW 标记；写缺页进 `do_cow_fault` 后因为找不到 `PTE_COW` 返回 `-E_INVAL`，进程被 `do_exit(-E_KILLED)`，父进程的 `waitpid` 拿到异常退出码。</font>
3. <font color="">**父进程写共享页不触发缺页**：第一版改完父进程页表项后没有 `tlb_invalidate`，父进程 TLB 里还留着可写映射；`fork` 后父进程写 `buf[PGINTS]` 没有触发 COW，子进程读到了父进程的新值，隔离断言失败。同时页表项是先把父进程改成只读、再 `page_insert` 建子进程映射，`page_insert` 失败时父进程页表已经被改坏。</font>
4. <font color="">**Dirty COW 模拟把父子栈写穿**：打开 `COW_DIRTY_SIM` 后，漏洞模拟对栈页也生效，父子进程的栈互相写穿，`cowtest` 在到达 `buf[0] == 100` 断言之前就崩，控制台看不到预期的 `user panic at user/cowtest.c:35`。修复是只对 `!(vma->vm_flags & VM_STACK)` 的数据页做模拟，栈页仍走正常 COW。</font>

<font color="">**问题解决策略：**</font>

<font color="">`[RELY]` 加入“内核态替用户写会触发 S 态缺页”“`page_insert` 对旧页减引用计数”“`COW` 标记要占用软件保留位”“Dirty COW 模拟只针对数据页”等事实；`[GUARANTEE]` 和 `[SPECIFICATION]` 写明 `do_cow_fault` 同时接受 U/S 态的写缺页、COW 页再次 fork 时保持 COW、`copy_range` 先建子进程映射再改父进程并 `tlb_invalidate`、`COW_DIRTY_SIM` 用 `!(vma->vm_flags & VM_STACK)` 排除栈页；`[PROMPT]` 要求输出里说明内核态写缺页和栈页的处理，便于检查。</font>

#### <font color="">Dirty COW 漏洞的说明与模拟</font>

<font color="">**1）漏洞原理（Linux）：**</font>

1. <font color="">Dirty COW 的编号是 CVE-2016-5195，2016 年 10 月公开。它是内核在处理私有只读映射的写时复制时出现的竞态：本地用户可以借此写入本来只读的内存映射，例如以只读方式映射的可执行文件。</font>
2. <font color="">触发条件是一个线程让内核替用户写这块只读映射（内核走 `get_user_pages` 这条路径，需要写权限），另一个线程反复用 `madvise(MADV_DONTNEED)` 丢弃这个映射的私有副本。</font>
3. <font color="">内核第一次发现页不可写，会走一遍 COW 流程生成私有副本，然后为了重试，把“要求写”的标志去掉，再按只读的方式去找页面。如果就在这个间隙里，私有副本被 `madvise` 丢掉了，重试找到的是原来那个只读的页，因为此时已经不要求写权限，检查通过，接下来的写就落在了原来的只读页上。</font>
4. <font color="">Linux 的修复（2016 年 10 月，提交 19be0eaffa3a）是不再去掉“要求写”的标志，改用新的 `FOLL_COW` 标志记录“已经做过 COW”，并且用页表项的脏位校验这个标志仍然有效。原则是：不能仅凭“之前做过一次 COW”就放行写入，写权限必须在每次访问时重新验证。</font>

<font color="">**2）和 ucore 的对应关系：**</font>

| <font color="">Linux 中的环节</font> | <font color="">ucore 中的对应</font> |
|---|---|
| <font color="">内核替用户写内存（`get_user_pages`）</font> | <font color="">`sys_wait` 里 `copy_to_user` 在 S 态直接写用户地址，硬件检查页表项权限</font> |
| <font color="">`madvise(MADV_DONTNEED)` 丢弃私有副本</font> | <font color="">ucore 没有 `madvise` 和用户线程，模拟时在处理函数里用 `page_remove` 撤销私有映射</font> |
| <font color="">去掉“要求写”的标志后重试</font> | <font color="">模拟时记住刚做过 COW 的地址，下一次缺页直接放行写入</font> |
| <font color="">`FOLL_COW` 加脏位校验</font> | <font color="">默认实现：不记住任何状态，每次缺页根据页表项和引用计数重新判断</font> |

<font color="">**3）模拟方法：**在 `vmm.c` 文件开头加上 `#define COW_DIRTY_SIM` 重新编译，`do_cow_fault` 就按漏洞版本运行。代码如下：</font>

```c
#ifdef COW_DIRTY_SIM
// 漏洞模拟用：记住“刚刚做过一次 COW 的地址”，对应 Dirty COW 里 fork 后被清掉的写标志
static uintptr_t cow_sim_done_la = 0;
#endif

#ifdef COW_DIRTY_SIM
    // ---- 漏洞版本（仅用于模拟 Dirty COW，默认不编译）----
    // 漏洞的本质：做完一次 COW 之后，处理流程“记住了已经 COW 过”，之后不再检查 PTE 和引用计数，
    // 直接放行写入。这里的做法是：
    //   第一次缺页：正常复制，随后模拟“另一个线程把私有页丢弃（madvise DONTNEED）”：
    //               撤销私有映射，把原来的共享页以只读+COW 的形式映射回来，并记下 la
    //   第二次缺页：发现 la 是“刚做过 COW 的地址”，就信任它，直接把共享页改成可写 -> 写到了共享页上
    // 为了让现象集中在数据页上，栈所在的 vma 仍按正常流程处理，否则父子的栈互相写穿，
    // 程序会在测试断言之前就崩溃
    if (!(vma->vm_flags & VM_STACK))
    {
        if (cow_sim_done_la == la)
        {
            cow_sim_done_la = 0;
            *ptep = (*ptep & ~PTE_COW) | PTE_W | PTE_A | PTE_D; // 没有复制，直接可写
            tlb_invalidate(mm->pgdir, la);
            return 0;
        }
        struct Page *np = alloc_page();
        if (np == NULL)
        {
            return -E_NO_MEM;
        }
        memcpy(page2kva(np), page2kva(page), PGSIZE);
        if (page_insert(mm->pgdir, np, la, perm) != 0)
        {
            free_page(np);
            return -E_NO_MEM;
        }
        // 模拟“私有页被丢弃，共享页被重新映射成只读”
        page_remove(mm->pgdir, la);
        page_insert(mm->pgdir, page, la, (perm & ~PTE_W) | PTE_COW);
        cow_sim_done_la = la;
        return 0;
    }
#endif
```

<font color="">说明：</font>

- <font color="">第一次写缺页时先正常复制出私有页，然后模拟“私有页被丢弃”：撤销私有映射，把原来的共享页以只读加 `COW` 的方式映射回来，并记下这个地址。</font>
- <font color="">用户程序重新执行 store 指令，又缺页一次。这次处理函数看到地址等于记下的地址，就认为“已经做过 COW”，直接把共享页改成可写，没有复制。</font>
- <font color="">结果是写落在了父子共享的页上，父进程的数据被子进程改掉，这对应 Dirty COW 里写进了原来只读页的效果。</font>
- <font color="">为了让现象集中在数据页上，栈所在的 `vma`（带 `VM_STACK`）仍按正常流程处理，否则父子的栈互相写穿，程序会在测试断言之前就崩溃。</font>

<font color="">**4）模拟结果：**同一个场景（父进程某页内容为 0x11，fork 后子进程写入 0xee）下对比三种版本：</font>

| <font color="">版本</font> | <font color="">子进程这次写经过的缺页次数</font> | <font color="">写完后父进程读到的值</font> | <font color="">结论</font> |
|---|---|---|---|
| <font color="">默认（COW）</font> | <font color="">1</font> | <font color="">0x11</font> | <font color="">父子隔离正确</font> |
| <font color="">`COW_DIRTY_SIM`</font> | <font color="">2</font> | <font color="">0xee</font> | <font color="">父进程的数据被子进程写穿，复现了漏洞的效果</font> |
| <font color="">`COW_ENABLE=0`（基础复制）</font> | <font color="">0</font> | <font color="">0x11</font> | <font color="">父子隔离正确</font> |

<font color="">以上是在宿主机上用 `pmm.c`、`vmm.c` 验证的结果。</font>

#### <font color="">验证情况（COW）</font>

1. <font color="">宿主机逻辑验证：用真实的 `pmm.c`、`vmm.c` 加上 `copy_range`、`do_cow_fault`，模拟物理页，检查了共享后只多出页表页、写缺页复制与引用计数变化、引用计数为 1 时不复制、fork 的 fork、非法写被拒绝，以及全部退出后空闲页数回到初始值；Dirty COW 三种模式的对比见上表。</font>
2. <font color="">QEMU 实测：`cowtest` 在默认 COW、`COW_DIRTY_SIM`、`COW_ENABLE=0` 三种模式下的结果见 5.1 的测试表和 5.2 的截图。</font>


### 分支任务：gdb 调试系统调用以及返回

**负责人：2410699-张欣妍**

本节按“两重 gdb 观测一次系统调用的完整往返”完成实测：第一重连 QEMU 的 gdbstub 调 ucore，第二重用 `gdb -p` 附加 QEMU 进程看模拟器。被调试程序选 `hello`，它的第一条系统调用就是 `SYS_putc`，链路最短；用户程序符号表为 `obj/__user_hello.out`。

#### 调试目标与两重 gdb 的分工

目标是完整观测一次“U 态 `ecall` 陷入 S 态 → 内核处理 → `sret` 返回 U 态”。`ecall` 和 `sret` 是客户机指令，真正执行它们的是 QEMU 的 C 代码，所以需要两重 gdb：

| 终端 | 连的是什么 | 作用 | 连接方式 |
| --- | --- | --- | --- |
| 左 | QEMU（`-s -S`） | 运行 ucore 虚拟机 | `make debug QEMU=…` |
| 中（第二重） | QEMU 进程本身（本地 ptrace） | 看 QEMU 如何模拟 `ecall`/`sret` | `sudo gdb -p <qemu pid>` |
| 右（第一重） | QEMU 的 gdbstub（`:1234`） | 断点、单步、看寄存器/内存 | `riscv64-unknown-elf-gdb` + `target remote :1234` |

`-s` 等价于 `-gdb tcp::1234`，即 QEMU 在本机 1234 端口上开一个 gdbstub（GDB 远程调试协议的服务端）；`-S` 让 CPU 启动后先冻住，等第一重 gdb 连上再跑。中终端不经过该端口，而是用 ptrace 附加 QEMU 进程本身，所以两者看到的是完全不同的两层。

#### 环境与关键设置

- 第一重用 `riscv64-unknown-elf-gdb`（本机 16.3）；第二重必须附加**带调试符号**的 QEMU（`~/qemu-build/qemu-4.1.1/riscv64-softmmu/qemu-system-riscv64`），`helper_sret`、`riscv_cpu_do_interrupt` 都能解析。4.1.1 **没有** `helper_ecall` 符号：`ecall` 由通用的 `riscv_cpu_do_interrupt` 处理，只有 `sret` 有独立的 `helper_sret`。
- WSL 默认 `ptrace_scope=1`，普通用户 `gdb -p` 会被拒，因此第二重用 `sudo gdb -p`（或先 `sudo sysctl -w kernel.yama.ptrace_scope=0`）。
- 两个 gdb 里必须提前做的设置：

```gdb
set pagination off      # 防止输出分页卡住
set confirm off         # 自动确认 add-symbol-file 的 (y or n)
set remotetimeout unlimited   # 第二重停住 QEMU 时，第一重的请求要一直等
handle SIGINT stop nopass     # 第二重 Ctrl+C 只停 gdb，不把 SIGINT 传给 QEMU
```

`remotetimeout` 的原因是实测出来的：第二重 `Ctrl+C` 停住 QEMU 后，第一重发出的、需要 QEMU 主循环（BQL）的请求（例如插入断点）会一直等待；若不设成无限，就会超时报 `Ignoring packet error, continuing`，两边的包序随之错乱。实测中还有一个细节：此时 `info registers pc` 仍能秒回（读寄存器走 vCPU/gdbstub 线程），而 `break` 会卡住（要拿 BQL 写客户机内存）。

#### 操作步骤

1. **左终端**：`make build-hello` 后 `make debug QEMU=$HOME/qemu-build/qemu-4.1.1/riscv64-softmmu/qemu-system-riscv64`，QEMU 停在 `-S` 等待连接。
2. **右终端**：`riscv64-unknown-elf-gdb -ex 'set pagination off' -ex 'set confirm off' -ex 'file bin/kernel' -ex 'set arch riscv:rv64' -ex 'target remote localhost:1234'` 连上后，先 `add-symbol-file obj/__user_hello.out`，再 `break user/libs/syscall.c:19`。
3. 实测 `break user/libs/syscall.c:19` 落在 `0x80008e`——`break 文件:行号` 断在 C 语句开头，而 `ecall` 在内联汇编的最后一条。因此改为 `delete breakpoints` + `break *0x8000a0`，正好停在 `ecall` 上（见下图）。

![第一重 gdb 停在 ecall](images/lab5_gdb_ecall.png)

4. **中终端**：`pgrep -af qemu-system-riscv64` 会列出两条（`make debug` 与真正的 `qemu-system-riscv64 -machine virt …`），取后者；`sudo gdb -q -p <pid>` 附加后先 `handle SIGINT stop nopass`，再 `break helper_sret`、`c`。注意 `gdb -p` 附加的瞬间会暂停 QEMU 的全部线程，必须执行完这条 `c`，右终端才会继续。
5. **右终端**：`break kern/trap/trapentry.S:140`、`c`，命中 `__trapret` 的 `sret`（`0xffffffffc0200e12`）；此时 `sp=0x7ffffe50` 已是用户栈——`RESTORE_ALL` 的最后一条 `ld sp,16(sp)`（`kern/trap/trapentry.S:123`）已经把 `sp` 恢复成用户栈指针。
6. **右终端** `si` 执行 `sret`，中终端命中 `helper_sret`。中终端依次执行：

```gdb
bt
p/x env->sepc
p env->priv
p/x env->mstatus
until 99
p env->priv
```

实测 `env->sepc=0x8000a4`、`env->priv=1`、`env->mstatus=0x8000000000046020`（SPP=0、SIE=0、SPIE=1）；`until 99` 走到 `riscv_cpu_set_mode(env, prev_priv)` 之后，`env->priv` 变为 `0`。`bt` 的调用链为 `helper_sret ← code_gen_buffer ← cpu_tb_exec ← cpu_loop_exec_tb ← cpu_exec ← qemu_tcg_cpu_thread_fn`（见下图）。

![第二重 gdb 停在 helper_sret](images/lab5_gdb_qemu_sret.png)

7. **中终端** `delete breakpoints`、`c` 放行；**右终端** `info registers pc` 读回 `0x8000a4`（`ecall` 的下一条），随后 `delete breakpoints`、`c`，左终端打印 `hello pass.`。右终端最后出现 `Remote connection closed`（见下图）。

![sret 后回到用户态](images/lab5_gdb_user_return.png)

#### 观察要点

| 时刻 | 关键状态 | 实测值 |
| --- | --- | --- |
| `ecall` 前 | 右终端 `info registers pc a0 a1` | `pc=0x8000a0`、`a0=0x1e`（30 = `SYS_putc`）、`a1=0x48`（'H'） |
| 用户源码断点 | 右终端 `b user/libs/syscall.c:19` | 落在 `0x80008e`（语句开头，非 `ecall`） |
| `ecall` 指令 | 右终端 `x/4i $pc` | `0x8000a0 <syscall+46>: ecall` |
| QEMU 注入 `ecall` | 中终端 `riscv_cpu_do_interrupt` | `sepc` 仍指向 `0x8000a0`，`scause=0x8`（U_ECALL），`pc` 跳 `stvec`（`__alltraps`），`priv` 由 U 变 S |
| `sret` 位置 | 右终端 `b kern/trap/trapentry.S:140` | `0xffffffffc0200e12 <__trapret+86>` |
| `sret` 前 | 右终端 `info registers pc sp` | `pc=0xffffffffc0200e12`、`sp=0x7ffffe50`（用户栈） |
| QEMU 处理 `sret` | 中终端 `helper_sret` | `env->sepc=0x8000a4`、`env->priv=1`、`env->mstatus=0x8000000000046020` |
| `sret` 完成后 | 中终端 `p env->priv` | `0`（U 态） |
| 回到用户 | 右终端 `info registers pc` | `0x8000a4 <syscall+50>`（`ecall` 下一条） |

#### QEMU 源码与 TCG

| 文件 | 关键内容 |
| --- | --- |
| `target/riscv/insn_trans/trans_rvi.c.inc` | `trans_ecall`、`trans_sret`：翻译期把指令变成“调用 helper + 结束当前 TB” |
| `target/riscv/op_helper.c` | `helper_sret`：取 `retpc=env->sepc`，按 `mstatus` 的 SPP/SPIE/SIE 处理，调用 `riscv_cpu_set_mode(env, prev_priv)` |
| `target/riscv/cpu_helper.c` | `riscv_cpu_do_interrupt`：按 `cause` 与 `env->priv` 换算异常号（`ecall_cause_map[PRV_U] = RISCV_EXCP_U_ECALL = 8`），写 `env->scause`、`env->sepc = env->pc`、`env->pc = stvec`，并置 `SPP/SPIE/SIE` |
| `accel/tcg/translate-all.c` | `tb_gen_code`：基本块翻译与缓存 |
| `tcg/tcg.c`、`tcg/tcg-op.c` | TCG IR 到宿主指令；`qemu_ld/qemu_st` 走 softmmu |

4.1.1 的 `ecall` 没有独立 helper，走的是通用异常注入路径（`generate_exception` → `helper_raise_exception` → `riscv_cpu_do_interrupt`），所以第二重 gdb 里能断到的是 `riscv_cpu_do_interrupt` 而不是 `helper_ecall`；`sret` 则有专门的 `helper_sret`。

**TCG**：QEMU 把客户机的基本块（TB）一次性翻译成宿主指令并缓存，同一 TB 下次直接执行。`ecall`/`sret` 在翻译期被翻成“调用 helper + 结束当前 TB”，运行期 helper 修改 `sepc/scause/priv` 后 `cpu_loop_exit` 回主循环，再跳到 `stvec`。第二重 gdb 的 `bt` 里 `code_gen_buffer ← cpu_tb_exec ← cpu_loop_exec_tb` 正是这一机制的体现。

**与 lab2 的关系**：lab2 观测的地址翻译同样发生在 TCG 路径上——客户机 load/store 被翻成 `qemu_ld/qemu_st`，miss 时走 `riscv_cpu_tlb_fill → get_physical_address`。两个实验的双重 gdb 是同一套方法：第一重停在客户机的“必经指令”，第二重停在 QEMU 对应的 C 函数，区别只是 helper 从地址翻译换成了异常注入/返回。

#### 实测中遇到的问题：

1. `b user/libs/syscall.c:19` 报 `No source file named`——用户程序是裸二进制，内核镜像里没有它的 ELF 符号表，需 `add-symbol-file obj/__user_hello.out`。
2. 加完符号后断点落在 `0x80008e` 而不是 `ecall`——`break 文件:行号` 断在 C 语句开头；演示改为 `b *0x8000a0`。
3. QEMU 4.1.1 没有 `helper_ecall` 符号——`ecall` 由 `riscv_cpu_do_interrupt` 统一处理，`sret` 才有独立的 `helper_sret`。
4. 第一重 gdb 读 CSR 失败：`info registers sstatus sepc scause stvec` 报 `remote failure reply '14'`，4.1.1 的 gdbstub 不导出这些寄存器；CSR 一律到第二重 gdb 用 `env->...` 看。
5. `pgrep -af qemu-system-riscv64` 会同时列出 `make debug` 与真正的 QEMU，附加到前者会得到“线程名 `make`、`helper_sret` pending”的假象；要选命令行带 `-machine virt` 的那条。
6. `helper_sret` 断点会命中每一次 `sret`：`hello` 每打印一个字符都要过一次，看完必须立刻 `delete breakpoints`，否则客户机会被拖成逐字符执行（表现为串口只输出一个 `H` 就停住）。另外 `gdb -p` 附加的瞬间会暂停 QEMU，中终端必须在 `break helper_sret` 后 `c`，右终端才会继续。



## 五、测试与验证

### 5.1 测试执行与结果 

本小组完成了各模块的联合调试。测试项执行结果如下：

| 测试项 | 执行命令 | 预期结果 (关键输出) | 实际运行结果 |
| --- | --- | --- | --- |
| 第一个用户程序 | `make build-hello` | `Hello world!!` / `hello pass.` | 已通过 |
| 进程切换 | `make build-yield` | `yield pass.` | 已通过 |
| 除零异常 | `make build-divzero` | `user panic at user/divzero.c:9` | 已通过  |
| 段错误异常 | `make build-badsegment` | `user panic at user/badsegment.c:10` | 已通过 |
| 缺页异常 | `make build-faultread` | `trapframe` 打印 | 已通过 |
| BSS 内存泄漏 | `make build-testbss` | `init check memory pass.` | 已通过 (已修补) |
| <font color="">fork 与等待</font> | `make build-exit` | `exit pass.` | <font color="">已通过</font> |
| <font color="">参数检查</font> | `make build-badarg` | `badarg pass.` | <font color="">已通过</font> |
| <font color="">进程创建压力</font> | `make build-forktest` | `forktest pass.` | <font color="">已通过</font> |
| <font color="">杀进程</font> | `make build-spin` | `spin may pass.` | <font color="">已通过</font> |
| <font color="">等待与杀进程</font> | `make build-waitkill` | `kill parent ok.` / `kill child1 ok.` | <font color="">已通过</font> |
| <font color="">COW 测试（基础复制）</font> | <font color="">`COW_ENABLE` 设为 0（`vmm.c` 中 `dup_mmap` 前的开关），`make build-cowtest`</font> | `cowtest pass.`，开启 `COW_DEBUG` 时没有 `cow:` 输出 | <font color="">已通过</font> |
| <font color="">COW 测试（写时复制）</font> | <font color="">`COW_ENABLE` 设为 1，开启 `COW_DEBUG`，`make build-cowtest`</font> | `cowtest pass.`，并出现 `cow: pid ... store fault ...` 行 | <font color="">已通过</font> |
| <font color="">Dirty COW 模拟</font> | <font color="">另开启 `COW_DIRTY_SIM`，`make build-cowtest`</font> | <font color="">父进程断言失败：`user panic at user/cowtest.c:35`，说明父进程的数据被子进程写穿</font> | <font color="">已通过（断言按预期失败）</font> |

### 5.2 关键测试截图展示

**1. 基础程序测试：**

![hello 测试](images/qemu_hello1.png)
![hello 测试](images/qemu_hello2.png)

说明：运行 `hello` 测试，正确输出结果

**2. 进程调度测试：**

![yield 测试](images/qemu_yield1.png)
![yield 测试](images/qemu_yield2.png)

运行 `yield` 测试，验证进程切换机制

**3. 异常处理测试：**

![divzero 异常](images/qemu_divzero.png)

![badsegment 异常](images/qemu_badsegment.png)

![faultread 异常](images/qemu_faultread1.png)

![faultread 异常](images/qemu_faultread2.png)

各异常测试均成功捕获并触发了用户态 panic，符合预期

**4. 内存管理修复验证：**

![testbss 测试](images/qemu_testbss1.png)

![testbss 测试](images/qemu_testbss2.png)

修复内存泄漏后，`testbss` 成功执行并通过 `init check memory pass` 检查

**5. 其他测试：**

![softint 测试](images/qemu_softint.png)

**6. fork 相关测试（成员 C）：**

![exit 测试](images/qemu_exit.png)

<font color>运行 `exit` 测试：父进程 fork 后调用 `waitpid` 等待子进程，子进程退出码被正确回收，`exit pass.` 与 `init check memory pass.` 均正常输出。</font>

![badarg 测试](images/qemu_badarg.png)

<font color="">运行 `badarg` 测试：`waitpid` 对非法 pid 和非法地址返回错误而不是崩溃，随后仍能正常等待并回收子进程，输出 `badarg pass.`。</font>

![forktest 测试](images/qemu_forktest.png)

<font color="">运行 `forktest` 测试：连续 fork 32 个子进程再逐一 `wait` 回收，输出 `forktest pass.`，退出后进程树和 PCB 全部回收。</font>

![spin 测试](images/qemu_spin.png)

<font color="">运行 `spin` 测试：用 `kill` 终止正在自旋的子进程后 `wait` 正常返回，输出 `kill returns 0`、`wait returns 0` 和 `spin may pass.`。</font>

![waitkill 测试](images/qemu_waitkill.png)

<font color="">运行 `waitkill` 测试：父进程被杀后子进程被过继给 init，两级 `kill`/`wait` 均完成，输出 `kill parent ok.` 和 `kill child1 ok.`。</font>

**7. COW 测试（成员 C）：**

![cowtest 基础复制版](images/qemu_cowtest_basic.png)

<font color="">基础复制版：`COW_ENABLE=0` 时 fork 直接复制用户页，`cowtest` 通过且没有任何 `cow:` 缺页日志，作为 COW 的对照组。</font>

![cowtest COW 版](images/qemu_cowtest_cow.png)

<font color="">COW 版：`COW_ENABLE=1` 时写共享页触发写时复制，日志中可见 `cow: pid ... store fault ...` 和引用计数变化，父子进程互不影响，`cowtest pass.`。</font>

![cowtest Dirty COW 模拟](images/qemu_cowtest_dirty.png)

<font color="">Dirty COW 模拟：开启 `COW_DIRTY_SIM` 后，漏洞版本错误地让父进程复用共享页，父进程读到子进程写入的值，断言失败在 `user/cowtest.c:35`，与 Dirty COW 的现象一致。</font>

<font color="">说明：基础复制版和 COW 版的 `cowtest` 都能通过，区别是 COW 版在写共享页时会触发缺页并打印 `cow:` 行；开启 `COW_DIRTY_SIM` 后，隔离被破坏，用例失败，说明漏洞模拟生效。</font>

## 六、实验总结与收获

### 对操作系统的理解

#### 1. 本实验知识点与 OS 原理知识点的对照

| 实验中的知识点 | 对应 OS 原理中的知识点 | 含义、关系与差异 |
| --- | --- | --- |
| `ecall` + `CAUSE_USER_ECALL` + `sret` | 系统调用 / 陷入与返回 | 实验用 RISC-V 的 `ecall` 主动陷入、`sepc` 保存返回地址，软件 `+4` 越过 `ecall`；原理中的 `int 0x80`/`syscall` 是同类机制，硬件细节不同 |
| `trapframe` | 中断/异常现场、进程上下文 | 实验把 32 个通用寄存器 + `status/epc/tval/cause` 压在内核栈；原理中的“进程上下文”还包括页表、打开文件等 |
| `user_mem_check` | 用户指针校验 / 地址空间隔离 | 实验用 `vma` + `USER_ACCESS` 检查；原理中由 MMU + 内核 `copy_from_user` 共同保证 |
| `print_pgdir` 遍历 Sv39 | 多级页表 / 地址翻译 | 实验三级页表、1GB 叶子页特判；原理中还有 TLB、页表缓存、缺页处理 |
| 用户程序链接进内核 | 程序装载（loader） | 实验是“内存到内存”的 `load_icode`；原理中 loader 从文件系统读 ELF、建立 `mm_struct`、按需调页 |
| `sstatus.SPP/SPIE/SIE`、`sscratch` | 特权级切换 / 内核栈 | 实验用 `sscratch` 一条指令完成用户栈/内核栈交换；原理中 x86 用 TSS/内核栈，机制不同但目标一致 |

#### 2. OS 原理中重要、但本实验没有对应上的知识点

1. **文件系统与可执行文件加载**：本实验的用户程序是链接进内核镜像的，没有 VFS、磁盘 I/O、`execve` 路径、动态链接与共享库。
2. **按需分页与页面置换**：`load_icode` 一次性映射全部页，没有缺页按需调页、页面置换、swap（COW 也只在 Challenge 中模拟）。
3. **进程间通信与同步**：没有管道、共享内存、信号、信号量、死锁处理；本实验只有 `PF_EXITING`、`wait_state` 这种最基础的等待/唤醒。
4. **多核与调度策略**：单核、简单轮转；没有 per-CPU 队列、优先级、CFS、实时调度。
5. **安全与隔离的完整实现**：有 U/S 特权级和 `user_mem_check`，但没有 ASLR、栈保护、能力机制、审计等。

### AI 协作开发的经验

**成员 A（张欣妍 2410699）：**

第一版提示词只写了“实现 syscall 和 9 个 sys_\*”，AI 就把函数体追加在标记处，结果因为分发表在文件顶部、C 要求先声明后使用，直接报 `'sys_exit' undeclared`。后来我把“分发表在表前、必须补 9 个原型”“参数基址是 `&gpr.a1` 而不是 `a0`”“`ecall` 固定 `+4`、测试断言 `0x1004`”这些工程事实写进 `[RELY]`/`[GUARANTEE]`，生成结果一次就过。

此外，本次实验过程中还体会到：规格要写到"可验证"的程度。比如“用户态缺页要杀进程”如果只写“处理用户态异常”，AI 可能只打印现场就返回，现象是同一条指令无限 fault；写成“`print_trapframe` 后 `do_exit(-E_KILLED)`，不得返回，验收标准是 `faultread` 输出无 `user panic at`”，就把行为和测试对上了。再比如“断点不能杀进程”这条，是我在准备 gdb 任务时才意识到——如果按“用户态异常一律杀进程”实现，gdb 在用户程序里下的第一个断点就会把进程杀掉，整个分支任务做不了。这类跨任务的隐含约束，是提示词里最值得写、也最容易被忽略的部分。

**成员 B（李烁菲2411433）：**

在处理 testbss 测试用例导致的物理内存泄漏问题时，我遇到了深层的页表释放逻辑漏洞。通过将错误的断言信息和 proc.c 的核心代码段输入给 AI，AI 帮助我迅速定位到了 exit_range 函数中对目录页（Page Directory Page）释放判断的逻辑缺失，并给出了“全面扫描 512 个页表项”的修复思路，这比我自己查阅文档效率高出许多。

在实验初期，由于本地环境（Windows/WSL）与实验框架（Linux）在换行符格式上的差异，导致 patch 指令多次失败。通过与 AI 交流，我快速排查出这是 CRLF 与 LF 格式不一致导致的，并采用了 AI 推荐的手动修改与重新编译方案，从而绕过了环境配置壁垒。

面对复杂的内核输出日志（如 kernel panic 的堆栈信息），AI 不仅解释了哪些 Panic 是正常的收尾逻辑，还协助我将枯燥的运行结果整理成了逻辑清晰的 Markdown 表格和测试说明，使实验报告的“测试与验证”部分更加专业。

**成员 C（何美璇 2411570）：**

本次实验中，我发现 AI 编写状态机时容易遗漏没有明确列出的异常情况。在实现 `do_cow_fault` 时，我最初只描述了引用计数大于 1 时复制页面、等于 1 时恢复写权限两种情况，AI 也只覆盖了这两条路径，忽略了非 COW 缺页和 `vma` 不可写等情况。后来，我将非 COW 缺页返回 `-E_INVAL`、交回原异常处理作为独立 Case，并通过宿主机模拟补充非法写检查，才完善了状态机。可见对于此类问题的说明，除了正常流程，还必须明确错误状态和回退路径。

另一个体会是，AI 默认只写功能代码，不会主动给内核加观测点。COW 的引用计数、页表项权限和缺页发生在哪个特权级，在串口里都看不见，只看 `cowtest pass.` 无法判断中间状态对不对。后来我要求它在 `do_cow_fault` 里加 `COW_DEBUG`，打印页号、`page ref` 和 PTE 权限；例如 fork 的 fork 那次，日志里引用计数从 3 降到 2、再降到 1，才能确认没有多复制或漏释放。对内核这种内部状态多的代码，让 AI 写“能观测”的代码是非常有助于测试和验证的。
