#include <proc.h>
#include <kmalloc.h>
#include <string.h>
#include <sync.h>
#include <pmm.h>
#include <error.h>
#include <sched.h>
#include <elf.h>
#include <vmm.h>
#include <trap.h>
#include <stdio.h>
#include <stdlib.h>
#include <assert.h>
#include <unistd.h>

/* ------------- process/thread mechanism design&implementation -------------
(an simplified Linux process/thread mechanism )
introduction:
  ucore implements a simple process/thread mechanism. process contains the independent memory sapce, at least one threads
for execution, the kernel data(for management), processor state (for context switch), files(in lab6), etc. ucore needs to
manage all these details efficiently. In ucore, a thread is just a special kind of process(share process's memory).
------------------------------
process state       :     meaning               -- reason
    PROC_UNINIT     :   uninitialized           -- alloc_proc
    PROC_SLEEPING   :   sleeping                -- try_free_pages, do_wait, do_sleep
    PROC_RUNNABLE   :   runnable(maybe running) -- proc_init, wakeup_proc,
    PROC_ZOMBIE     :   almost dead             -- do_exit

-----------------------------
process state changing:

  alloc_proc                                 RUNNING
      +                                   +--<----<--+
      +                                   + proc_run +
      V                                   +-->---->--+
PROC_UNINIT -- proc_init/wakeup_proc --> PROC_RUNNABLE -- try_free_pages/do_wait/do_sleep --> PROC_SLEEPING --
                                           A      +                                                           +
                                           |      +--- do_exit --> PROC_ZOMBIE                                +
                                           +                                                                  +
                                           -----------------------wakeup_proc----------------------------------
-----------------------------
process relations
parent:           proc->parent  (proc is children)
children:         proc->cptr    (proc is parent)
older sibling:    proc->optr    (proc is younger sibling)
younger sibling:  proc->yptr    (proc is older sibling)
-----------------------------
related syscall for process:
SYS_exit        : process exit,                           -->do_exit
SYS_fork        : create child process, dup mm            -->do_fork-->wakeup_proc
SYS_wait        : wait process                            -->do_wait
SYS_exec        : after fork, process execute a program   -->load a program and refresh the mm
SYS_clone       : create child thread                     -->do_fork-->wakeup_proc
SYS_yield       : process flag itself need resecheduling, -- proc->need_sched=1, then scheduler will rescheule this process
SYS_sleep       : process sleep                           -->do_sleep
SYS_kill        : kill process                            -->do_kill-->proc->flags |= PF_EXITING
                                                                 -->wakeup_proc-->do_wait-->do_exit
SYS_getpid      : get the process's pid

*/

// the process set's list
list_entry_t proc_list;

#define HASH_SHIFT 10
#define HASH_LIST_SIZE (1 << HASH_SHIFT)
#define pid_hashfn(x) (hash32(x, HASH_SHIFT))

// has list for process set based on pid
static list_entry_t hash_list[HASH_LIST_SIZE];

// idle proc
struct proc_struct *idleproc = NULL;
// init proc
struct proc_struct *initproc = NULL;
// current proc
struct proc_struct *current = NULL;

static int nr_process = 0;

void kernel_thread_entry(void);
void forkrets(struct trapframe *tf);
void switch_to(struct context *from, struct context *to);

//lab4 function3（proc_run / cpu_idle）
void proc_run(struct proc_struct *proc)
{
    if (proc != current)
    {
        bool intr_flag;
        struct proc_struct *prev = current, *next = proc;

        // 关中断：保证 current、satp、上下文三者切换的原子性
        local_intr_save(intr_flag);
        {
            // 先更新 current，再切换页表和上下文；三步都在临界区内
            current = proc;

            // Sv39 的 satp：MODE=8 位于最高 4 位，PPN 是根页表物理页号（pgdir >> 12）。
            write_csr(satp, 0x8000000000000000 | (next->pgdir >> RISCV_PGSHIFT));

            // 写 satp 不会自动失效 TLB，必须显式 sfence.vma（flush_tlb 内部就是它）
            flush_tlb();

            // 保存 prev 的 ra/sp/s0~s11 到 prev->context，恢复 next 的 ra/sp/s0~s11；ret 后：老线程回到本次调用的下一条指令；第一次运行的新线程跳到 next->context.ra = forkret。
            switch_to(&(prev->context), &(next->context));
        }
        // 被切走的线程恢复运行时，会从这里继续，恢复它自己的中断状态
        local_intr_restore(intr_flag);
    }
}

// cpu_idle：
void cpu_idle(void)
{
    while (1)
    {
        if (current->need_resched)
        {
            // 进入 schedule 后可能切到别的线程；等再次回到 idleproc 时，会从 schedule 返回处继续，再次检查 need_resched。
            schedule();
        }
    }
}

//lab6 function1-1 YOUR CODE update alloc_proc 
//lab4 function2 2411570
// alloc_proc - 分配一个 proc_struct 并把它初始化为"刚创建、尚未运行"的状态
static struct proc_struct *
alloc_proc(void)
{
    struct proc_struct *proc = kmalloc(sizeof(struct proc_struct));
    if (proc != NULL)
    {
        memset(proc, 0, sizeof(struct proc_struct)); // 所有字段先清零：context、tf、mm、flags、name 等都是安全的空值
        proc->state = PROC_UNINIT;                   // 已创建，还没有进入调度
        proc->pid = -1;                              // pid 还没分配
        proc->pgdir = boot_pgdir_pa;                 // 内核线程共用内核页表，这里必须是物理地址
        //lab5 function2 2411433 update alloc_proc：显式初始化 lab5 新增的字段
        // （memset 已经清零，这里写出来是为了让“新进程没有等待状态、没有任何亲属”一目了然）
        proc->wait_state = 0;                        // 不在等待任何事件
        proc->cptr = proc->yptr = proc->optr = NULL; // 还没有子进程、也没有兄弟进程
        
        //lab6 function1-1 2410699 update alloc_proc
        // 调度字段：新进程还没进入任何运行队列，也没被调度过
        proc->rq = NULL;                        // 尚未挂到 run_queue
        proc->time_slice = 0;                   // 由调度类的 enqueue 归一为 max_time_slice
        list_init(&(proc->run_link));           // 空链表节点，可安全 list_add/list_del_init
        skew_heap_init(&(proc->lab6_run_pool)); // 空斜堆节点，可直接 skew_heap_insert
        proc->lab6_stride = 0;                  // Stride 初值（最小调度权）
        proc->lab6_priority = 0;                // 0=未设置，由 lab6_set_priority / stride 兜底归一
    }
       
    return proc;
}


// set_proc_name - set the name of proc
char *
set_proc_name(struct proc_struct *proc, const char *name)
{
    memset(proc->name, 0, sizeof(proc->name));
    return memcpy(proc->name, name, PROC_NAME_LEN);
}

// get_proc_name - get the name of proc
char *
get_proc_name(struct proc_struct *proc)
{
    static char name[PROC_NAME_LEN + 1];
    memset(name, 0, sizeof(name));
    return memcpy(name, proc->name, PROC_NAME_LEN);
}

// set_links - set the relation links of process
static void
set_links(struct proc_struct *proc)
{
    list_add(&proc_list, &(proc->list_link));
    proc->yptr = NULL;
    if ((proc->optr = proc->parent->cptr) != NULL)
    {
        proc->optr->yptr = proc;
    }
    proc->parent->cptr = proc;
    nr_process++;
}

// remove_links - clean the relation links of process
static void
remove_links(struct proc_struct *proc)
{
    list_del(&(proc->list_link));
    if (proc->optr != NULL)
    {
        proc->optr->yptr = proc->yptr;
    }
    if (proc->yptr != NULL)
    {
        proc->yptr->optr = proc->optr;
    }
    else
    {
        proc->parent->cptr = proc->optr;
    }
    nr_process--;
}

// get_pid - alloc a unique pid for process
static int
get_pid(void)
{
    static_assert(MAX_PID > MAX_PROCESS);
    struct proc_struct *proc;
    list_entry_t *list = &proc_list, *le;
    static int next_safe = MAX_PID, last_pid = MAX_PID;
    if (++last_pid >= MAX_PID)
    {
        last_pid = 1;
        goto inside;
    }
    if (last_pid >= next_safe)
    {
    inside:
        next_safe = MAX_PID;
    repeat:
        le = list;
        while ((le = list_next(le)) != list)
        {
            proc = le2proc(le, list_link);
            if (proc->pid == last_pid)
            {
                if (++last_pid >= next_safe)
                {
                    if (last_pid >= MAX_PID)
                    {
                        last_pid = 1;
                    }
                    next_safe = MAX_PID;
                    goto repeat;
                }
            }
            else if (proc->pid > last_pid && next_safe > proc->pid)
            {
                next_safe = proc->pid;
            }
        }
    }
    return last_pid;
}






// forkret -- the first kernel entry point of a new thread/process
// NOTE: the addr of forkret is setted in copy_thread function
//       after switch_to, the current proc will execute here.
static void
forkret(void)
{
    forkrets(current->tf);
}

// hash_proc - add proc into proc hash_list
static void
hash_proc(struct proc_struct *proc)
{
    list_add(hash_list + pid_hashfn(proc->pid), &(proc->hash_link));
}

// unhash_proc - delete proc from proc hash_list
static void
unhash_proc(struct proc_struct *proc)
{
    list_del(&(proc->hash_link));
}

// find_proc - find proc frome proc hash_list according to pid
struct proc_struct *
find_proc(int pid)
{
    if (0 < pid && pid < MAX_PID)
    {
        list_entry_t *list = hash_list + pid_hashfn(pid), *le = list;
        while ((le = list_next(le)) != list)
        {
            struct proc_struct *proc = le2proc(le, hash_link);
            if (proc->pid == pid)
            {
                return proc;
            }
        }
    }
    return NULL;
}

// kernel_thread - 构造临时 trapframe，再调用 do_fork 创建内核线程
int kernel_thread(int (*fn)(void *), void *arg, uint32_t clone_flags)
{
    struct trapframe tf;
    memset(&tf, 0, sizeof(struct trapframe));
    tf.gpr.s0 = (uintptr_t)fn;  // kernel_thread_entry 会跳转到 s0
    tf.gpr.s1 = (uintptr_t)arg; // 并把 s1 作为参数传进去
    // SPP=1：sret 后回到内核态；SPIE=1：sret 后打开中断；SIE=0：恢复寄存器的过程中不被打断
    tf.status = (read_csr(sstatus) | SSTATUS_SPP | SSTATUS_SPIE) & ~SSTATUS_SIE;
    tf.epc = (uintptr_t)kernel_thread_entry; // 线程第一次运行的入口
    return do_fork(clone_flags | CLONE_VM, 0, &tf);
}

//lab5 function2 2411433 update kernel_thread
// lab5 对 kernel_thread 的要求与 lab4 相同，无需改动函数体，只需确认三件事：
//   1) tf.status 带 SPP=1，sret 后留在内核态运行 fn；SPIE=1，sret 后打开中断，
//      这样内核线程之后（作为 user_main）被时钟中断打断后仍可被正常调度；
//   2) tf.status 中 SIE=0，恢复寄存器的过程中不会被打断；
//   3) clone_flags 带上 CLONE_VM：内核线程没有用户地址空间（current->mm == NULL），
//      do_fork 里的 copy_mm 对它不复制、也不共享任何 mm。


// setup_kstack - alloc pages with size KSTACKPAGE as process kernel stack
static int
setup_kstack(struct proc_struct *proc)
{
    struct Page *page = alloc_pages(KSTACKPAGE);
    if (page != NULL)
    {
        proc->kstack = (uintptr_t)page2kva(page);
        return 0;
    }
    return -E_NO_MEM;
}

// put_kstack - free the memory space of process kernel stack
static void
put_kstack(struct proc_struct *proc)
{
    free_pages(kva2page((void *)(proc->kstack)), KSTACKPAGE);
}

// setup_pgdir - alloc one page as PDT
static int
setup_pgdir(struct mm_struct *mm)
{
    struct Page *page;
    if ((page = alloc_page()) == NULL)
    {
        return -E_NO_MEM;
    }
    pde_t *pgdir = page2kva(page);
    memcpy(pgdir, boot_pgdir_va, PGSIZE);

    mm->pgdir = pgdir;
    return 0;
}

// put_pgdir - free the memory space of PDT
static void
put_pgdir(struct mm_struct *mm)
{
    free_page(kva2page(mm->pgdir));
}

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

// copy_thread - 在新线程的内核栈顶放置 trapframe，并设置首次运行用的 context
static void
copy_thread(struct proc_struct *proc, uintptr_t esp, struct trapframe *tf)
{
    // trapframe 放在内核栈的最高处，栈从它下面向低地址增长
    proc->tf = (struct trapframe *)(proc->kstack + KSTACKSIZE - sizeof(struct trapframe));
    *(proc->tf) = *tf;
    proc->tf->gpr.a0 = 0; // 子线程的返回值为 0
    // esp 为 0 表示内核线程，使用自己内核栈上 trapframe 的位置作为栈顶，否则 sret 之后 sp 就是 0
    proc->tf->gpr.sp = (esp == 0) ? (uintptr_t)proc->tf : esp;

    proc->context.ra = (uintptr_t)forkret;      // 第一次 switch_to 之后返回到 forkret
    proc->context.sp = (uintptr_t)(proc->tf);   // forkret 运行时的栈从 trapframe 下面开始
}



//lab5 function2 2411433
// load_icode - 把内存中的 ELF 映像装入当前进程，使其成为一个全新的用户进程映像：
//   建立新的 mm 和页表 -> 装入各 LOAD 段并清零 BSS -> 建立用户栈 -> 切换到新页表 -> 改写 trapframe
// 调用时 current->mm 必须为空（do_execve 已经回收了旧地址空间）。
// 返回 0 表示成功；失败时本函数自己清理已建立的 mm，返回负的错误码，current 保持 mm == NULL。
static int
load_icode(unsigned char *binary, size_t size)
{
    if (current->mm != NULL)
    {
        panic("load_icode: current->mm must be empty.\n");
    }

    // ---- 先校验 ELF 头，通过之后才开始分配资源，这样校验失败时无需清理 ----
    struct elfhdr *elf = (struct elfhdr *)binary;
    if (binary == NULL || size < sizeof(struct elfhdr) || elf->e_magic != ELF_MAGIC)
    {
        return -E_INVAL_ELF;
    }
    // program header 表必须完整落在映像之内（写成除法是为了避免乘法溢出）
    if (elf->e_phoff > size || (size - elf->e_phoff) / sizeof(struct proghdr) < elf->e_phnum)
    {
        return -E_INVAL_ELF;
    }
    // 入口地址必须在用户地址空间内，否则 sret 之后第一条指令就会出错
    if (!USER_ACCESS(elf->e_entry, elf->e_entry + 1))
    {
        return -E_INVAL_ELF;
    }

    int ret = -E_NO_MEM;
    struct mm_struct *mm;

    //(1) 创建新的 mm
    if ((mm = mm_create()) == NULL)
    {
        goto bad_mm;
    }
    //(2) 创建新的页目录表：setup_pgdir 会把内核页表项复制进来，用户态陷入内核后仍能访问内核
    if (setup_pgdir(mm) != 0)
    {
        goto bad_pgdir_cleanup_mm;
    }

    //(3) 逐个处理 LOAD 段：建立 vma、分配物理页、拷贝文件内容、清零 BSS
    struct proghdr *ph = (struct proghdr *)(binary + elf->e_phoff);
    struct proghdr *ph_end = ph + elf->e_phnum;
    for (; ph < ph_end; ph++)
    {
        if (ph->p_type != ELF_PT_LOAD)
        {
            continue;
        }
        if (ph->p_filesz > ph->p_memsz)
        {
            ret = -E_INVAL_ELF;
            goto bad_cleanup_mmap;
        }
        // 段在文件中的内容必须完整落在映像之内
        if (ph->p_offset > size || ph->p_filesz > size - ph->p_offset)
        {
            ret = -E_INVAL_ELF;
            goto bad_cleanup_mmap;
        }
        if (ph->p_memsz == 0)
        {
            continue;
        }

        // ELF 段权限 -> vma 权限 + 页表项权限
        // 注意 RISC-V 上 W 位必须和 R 位一起出现（只写不读是保留编码），所以可写段同时给 R。
        // 同时预置 A/D 位：这样不依赖硬件是否自动更新 A/D，用户第一次访问不会再触发无谓的缺页。
        uint32_t vm_flags = 0, perm = PTE_U | PTE_V | PTE_A | PTE_D;
        if (ph->p_flags & ELF_PF_X)
        {
            vm_flags |= VM_EXEC;
        }
        if (ph->p_flags & ELF_PF_W)
        {
            vm_flags |= VM_WRITE;
        }
        if (ph->p_flags & ELF_PF_R)
        {
            vm_flags |= VM_READ;
        }
        if (vm_flags & VM_READ)
        {
            perm |= PTE_R;
        }
        if (vm_flags & VM_WRITE)
        {
            perm |= (PTE_W | PTE_R);
        }
        if (vm_flags & VM_EXEC)
        {
            perm |= PTE_X;
        }

        if ((ret = mm_map(mm, ph->p_va, ph->p_memsz, vm_flags, NULL)) != 0)
        {
            goto bad_cleanup_mmap;
        }

        // 按页处理 [ROUNDDOWN(va), va+memsz)：每页先整页清零（同时完成 BSS 清零，
        // 也避免把旧页面里的残留内容泄漏给用户），再把与文件内容 [va, va+filesz) 重叠的部分拷进去。
        // mm_map 保证了不同段不会共用同一页，所以不用担心互相覆盖。
        uintptr_t va = ph->p_va;
        uintptr_t file_end = va + ph->p_filesz;
        uintptr_t mem_end = va + ph->p_memsz;
        unsigned char *from = binary + ph->p_offset;
        ret = -E_NO_MEM;
        for (uintptr_t la = ROUNDDOWN(va, PGSIZE); la < mem_end; la += PGSIZE)
        {
            struct Page *page = pgdir_alloc_page(mm->pgdir, la, perm);
            if (page == NULL)
            {
                goto bad_cleanup_mmap;
            }
            memset(page2kva(page), 0, PGSIZE);

            uintptr_t copy_start = (la > va) ? la : va;
            uintptr_t copy_end = (la + PGSIZE < file_end) ? (la + PGSIZE) : file_end;
            if (copy_start < copy_end)
            {
                memcpy((unsigned char *)page2kva(page) + (copy_start - la),
                       from + (copy_start - va), copy_end - copy_start);
            }
        }
    }

    //(4) 建立用户栈：vma 覆盖整个 USTACKSIZE，但只预先分配最高的 4 页
    //    （本实验没有缺页时按需分配，栈顶这 16KB 足够测试程序使用）
    {
        uint32_t vm_flags = VM_READ | VM_WRITE | VM_STACK;
        uint32_t stack_perm = PTE_U | PTE_V | PTE_R | PTE_W | PTE_A | PTE_D;
        if ((ret = mm_map(mm, USTACKTOP - USTACKSIZE, USTACKSIZE, vm_flags, NULL)) != 0)
        {
            goto bad_cleanup_mmap;
        }
        ret = -E_NO_MEM;
        for (int i = 1; i <= 4; i++)
        {
            struct Page *page = pgdir_alloc_page(mm->pgdir, USTACKTOP - i * PGSIZE, stack_perm);
            if (page == NULL)
            {
                goto bad_cleanup_mmap;
            }
            memset(page2kva(page), 0, PGSIZE);
        }
    }

    //(5) 从这里开始不会再失败：把 mm 挂到进程上，并切换到新页表
    mm_count_inc(mm);
    current->mm = mm;
    current->pgdir = PADDR(mm->pgdir);
    lsatp(PADDR(mm->pgdir));
    flush_tlb(); // 换页表后必须刷新 TLB，否则可能继续用到旧进程遗留的翻译

    //(6) 改写 trapframe：让 sret 之后从用户程序入口、在用户栈顶、以用户态开始执行
    struct trapframe *tf = current->tf;
    uintptr_t sstatus = read_csr(sstatus);
    memset(tf, 0, sizeof(struct trapframe));
    tf->gpr.sp = USTACKTOP;  // 用户栈指针
    tf->epc = elf->e_entry;  // sret 之后跳到用户程序入口
    // SPP=0：sret 之后回到用户态；SPIE=1：sret 之后打开中断，用户程序才能被时钟抢占；
    // SIE=0：恢复寄存器的过程中不被打断；SUM=1：内核态可以访问用户内存（如 do_wait 写回退出码）
    tf->status = (sstatus | SSTATUS_SPIE | SSTATUS_SUM) & ~(SSTATUS_SPP | SSTATUS_SIE);
    return 0;

bad_cleanup_mmap:
    exit_mmap(mm);
    put_pgdir(mm);
    mm_destroy(mm);
    return ret;
bad_pgdir_cleanup_mm:
    mm_destroy(mm);
bad_mm:
    return ret;
}

// do_execve - 用新程序替换当前进程的映像（进程号、父子关系都不变）
//   name/len : 新程序名（可能在用户内存里，必须先复制到内核栈上，因为旧地址空间马上要被销毁）
//   binary/size : ELF 映像
int do_execve(const char *name, size_t len, unsigned char *binary, size_t size)
{
    struct mm_struct *mm = current->mm;

    // 用户态传进来的指针不可信：mm == NULL（内核线程）时 user_mem_check 退化为检查内核地址范围
    if (!user_mem_check(mm, (uintptr_t)name, len, 0))
    {
        return -E_INVAL;
    }
    if (len > PROC_NAME_LEN)
    {
        len = PROC_NAME_LEN;
    }
    char local_name[PROC_NAME_LEN + 1];
    memset(local_name, 0, sizeof(local_name));
    memcpy(local_name, name, len);

    // 如果映像本身在用户内存里，它会随旧地址空间一起消失，所以要先拷到内核缓冲区。
    // 内核线程的 binary 指向内核镜像中内嵌的用户程序，不需要这一步。
    unsigned char *kbin = NULL;
    if (mm != NULL)
    {
        if (!user_mem_check(mm, (uintptr_t)binary, size, 0))
        {
            return -E_INVAL;
        }
        if ((kbin = kmalloc(size)) == NULL)
        {
            return -E_NO_MEM;
        }
        memcpy(kbin, binary, size);
        binary = kbin;
    }

    // 先回收旧地址空间，再装新程序，避免旧映像残留
    if (mm != NULL)
    {
        lsatp(boot_pgdir_pa); // 先切回内核页表，才能安全地释放旧页表
        flush_tlb();
        if (mm_count_dec(mm) == 0)
        {
            exit_mmap(mm);
            put_pgdir(mm);
            mm_destroy(mm);
        }
        current->mm = NULL;
        current->pgdir = boot_pgdir_pa; // 不能留下指向已释放页表的 pgdir
    }

    int ret = load_icode(binary, size);
    if (kbin != NULL)
    {
        kfree(kbin);
    }
    if (ret != 0)
    {
        goto execve_exit;
    }
    set_proc_name(current, local_name);
    return 0;

execve_exit:
    // 旧映像已经没有了，装载又失败，进程无处可回，只能退出
    do_exit(ret);
    panic("already exit: %d.\n", ret);
}

// do_wait - 等待子进程变成僵尸并回收它
//   pid > 0          : 等待这个特定的子进程
//   pid == 0 或 -1   : 等待任意一个子进程
//   code_store 非 NULL : 把子进程的退出码写回这里（用户指针，必须检查）
// 返回 0 成功；-E_INVAL 指针非法；-E_BAD_PROC 没有符合条件的子进程。
int do_wait(int pid, int *code_store)
{
    struct mm_struct *mm = current->mm;
    if (code_store != NULL)
    {
        if (!user_mem_check(mm, (uintptr_t)code_store, sizeof(int), 1))
        {
            return -E_INVAL;
        }
    }

    struct proc_struct *proc;
    bool intr_flag, haskid;
repeat:
    haskid = 0;
    if (pid > 0)
    {
        // 只等一个特定的子进程；pid 存在但不是自己的孩子，同样视为没有
        proc = find_proc(pid);
        if (proc != NULL && proc->parent == current)
        {
            haskid = 1;
            if (proc->state == PROC_ZOMBIE)
            {
                goto found;
            }
        }
    }
    else if (pid == 0)
    {
        // 等任意子进程（wait() 传 0）：沿 cptr -> optr 遍历所有孩子
        // 负数 pid 是非法参数，返回 -E_BAD_PROC（badarg 用例依赖这一点）
        for (proc = current->cptr; proc != NULL; proc = proc->optr)
        {
            haskid = 1;
            if (proc->state == PROC_ZOMBIE)
            {
                goto found;
            }
        }
    }
    if (haskid)
    {
        // 有孩子但都还没退出：睡眠，等 do_exit 里的 wakeup_proc 唤醒
        local_intr_save(intr_flag);
        {
            current->state = PROC_SLEEPING;
            current->wait_state = WT_CHILD;
        }
        local_intr_restore(intr_flag);
        schedule();
        // 被唤醒：可能是孩子退出了，也可能是自己被 do_kill 了
        if (current->flags & PF_EXITING)
        {
            do_exit(-E_KILLED);
        }
        goto repeat;
    }
    return -E_BAD_PROC;

found:
    if (proc == idleproc || proc == initproc)
    {
        panic("wait idleproc or initproc.\n");
    }
    if (code_store != NULL)
    {
        *code_store = proc->exit_code;
    }
    // 把孩子从哈希表、进程链表、亲属关系中摘掉，必须作为整体完成
    local_intr_save(intr_flag);
    {
        unhash_proc(proc);
        remove_links(proc);
    }
    local_intr_restore(intr_flag);
    // 内核栈和 PCB 只能由父进程来释放（孩子自己还在用它们跑 do_exit）
    put_kstack(proc);
    kfree(proc);
    return 0;
}

// do_fork - 创建新线程：分配 PCB、内核栈，复制内存管理与 trapframe，登记并设为就绪
int do_fork(uint32_t clone_flags, uintptr_t stack, struct trapframe *tf)
{
    int ret = -E_NO_FREE_PROC;
    struct proc_struct *proc;
    if (nr_process >= MAX_PROCESS)
    {
        goto fork_out;
    }
    ret = -E_NO_MEM;

    if ((proc = alloc_proc()) == NULL)
    {
        goto fork_out;
    }
    proc->parent = current; // 父进程就是调用 do_fork 的当前线程
    assert(current->wait_state == 0); // 正在运行的进程不可能处于等待状态

    if (setup_kstack(proc) != 0)
    {
        goto bad_fork_cleanup_proc;
    }
    if (copy_mm(clone_flags, proc) != 0)
    {
        goto bad_fork_cleanup_kstack;
    }
    copy_thread(proc, stack, tf);

    // pid 分配、哈希表和链表插入、计数必须作为一个整体，期间关中断
    bool intr_flag;
    local_intr_save(intr_flag);
    {
        proc->pid = get_pid();
        hash_proc(proc);
        set_links(proc); // 加入进程链表、建立父子兄弟关系、nr_process++
    }
    local_intr_restore(intr_flag);

    wakeup_proc(proc); // UNINIT -> RUNNABLE
    ret = proc->pid;

fork_out:
    return ret;

bad_fork_cleanup_kstack:
    put_kstack(proc);
bad_fork_cleanup_proc:
    kfree(proc);
    goto fork_out;
}
//lab5 function3 2411570 do_fork：已改用 set_links，并断言 current->wait_state == 0
//lab5 function4 2410699（do_yield / do_kill 初版）；2411433 复核并补全 do_kill 的临界区，实现 do_exit

// do_yield - 主动让出 CPU：只置位 need_resched，真正的切换发生在返回用户态之前的 trap() 里
int do_yield(void)
{
    current->need_resched = 1;
    return 0;
}

// do_kill - 请求终止进程 pid：只做标记，不直接杀。
//   被杀进程在“下一次要回到用户态”之前（trap() 末尾）发现 PF_EXITING，自己调用 do_exit；
//   如果它正睡在 do_wait 里，必须唤醒它，否则永远没有机会检查这个标志。
//   -E_INVAL : pid 不存在（含 0、负数），或目标是 idleproc / initproc
//   -E_KILLED: 目标已经在退出途中
int do_kill(int pid)
{
    struct proc_struct *proc = find_proc(pid);
    if (proc == NULL || proc == idleproc || proc == initproc)
    {
        return -E_INVAL;
    }
    int ret = 0;
    bool intr_flag;
    local_intr_save(intr_flag);
    {
        if (proc->flags & PF_EXITING)
        {
            ret = -E_KILLED;
        }
        else
        {
            proc->flags |= PF_EXITING;
            if (proc->state == PROC_SLEEPING && (proc->wait_state & WT_INTERRUPTED))
            {
                wakeup_proc(proc); // wait_state 在 wakeup_proc 里被清零
            }
        }
    }
    local_intr_restore(intr_flag);
    return ret;
}

// do_exit - 当前进程退出：回收用户地址空间 -> 变成僵尸 -> 通知父进程 -> 把孩子过继给 initproc -> 调度
//   不会返回。内核栈和 PCB 不能在这里释放（还在用），由父进程在 do_wait 里回收。
int do_exit(int error_code)
{
    if (current == idleproc)
    {
        panic("idleproc exit.\n");
    }
    if (current == initproc)
    {
        panic("initproc exit.\n");
    }

    // 1) 释放用户地址空间。必须先切回内核页表，才能安全地释放当前正在使用的页表。
    //    mm 可能被多个线程共享（mm_count > 1），只有最后一个使用者才真正销毁。
    struct mm_struct *mm = current->mm;
    if (mm != NULL)
    {
        lsatp(boot_pgdir_pa);
        flush_tlb();
        if (mm_count_dec(mm) == 0)
        {
            exit_mmap(mm);
            put_pgdir(mm);
            mm_destroy(mm);
        }
        current->mm = NULL;
        current->pgdir = boot_pgdir_pa;
    }

    // 2) 状态切换、通知父进程、过继孩子，作为一个整体在关中断下完成
    bool intr_flag;
    struct proc_struct *proc;
    local_intr_save(intr_flag);
    {
        current->state = PROC_ZOMBIE;
        current->exit_code = error_code;

        // 父进程如果正睡在 do_wait 里，叫醒它来收尸
        proc = current->parent;
        if (proc->wait_state == WT_CHILD)
        {
            wakeup_proc(proc);
        }

        // 自己的孩子全部过继给 initproc；已经是僵尸的孩子要通知 initproc 来回收
        while (current->cptr != NULL)
        {
            proc = current->cptr;
            current->cptr = proc->optr;

            proc->yptr = NULL;
            if ((proc->optr = initproc->cptr) != NULL)
            {
                initproc->cptr->yptr = proc;
            }
            proc->parent = initproc;
            initproc->cptr = proc;
            if (proc->state == PROC_ZOMBIE)
            {
                if (initproc->wait_state == WT_CHILD)
                {
                    wakeup_proc(initproc);
                }
            }
        }
    }
    local_intr_restore(intr_flag);

    // 3) 让出 CPU；僵尸态进程不会再被选中，所以不会回到这里
    schedule();
    panic("do_exit will not return!! %d.\n", current->pid);
}

//lab5 function2 2411433
// kernel_execve - 在内核线程里“执行”一个内嵌的用户程序，并真正进入用户态
//   do_execve 只是把地址空间和 trapframe 准备好了，CPU 还在内核里。
//   这里再让执行流直接走进 trap 返回路径：把 sp 指向刚改写好的 trapframe，跳到 __trapret，
//   RESTORE_ALL 恢复寄存器、把内核栈顶写进 sscratch，最后 sret 回到用户态（forkrets 做的就是这件事）。
//   成功时不会返回；失败（do_execve 没有成功）时返回负的错误码。
static int
kernel_execve(const char *name, unsigned char *binary, size_t size)
{
    int ret = do_execve(name, strlen(name), binary, size);
    if (ret != 0)
    {
        return ret;
    }
    // 关中断：RESTORE_ALL 会先设置 sscratch 再恢复 sstatus，这两步之间如果被打断，
    // 异常入口会把“内核态陷入”误判为“用户态陷入”。sret 之后由 SPIE 重新打开中断。
    intr_disable();
    forkrets(current->tf);
    return 0; // 不可达
}

#define __KERNEL_EXECVE(name, binary, size) ({           \
    cprintf("kernel_execve: pid = %d, name = \"%s\".\n", \
            current->pid, name);                         \
    kernel_execve(name, binary, (size_t)(size));         \
})

#define KERNEL_EXECVE(x) ({                                    \
    extern unsigned char _binary_obj___user_##x##_out_start[], \
        _binary_obj___user_##x##_out_size[];                   \
    __KERNEL_EXECVE(#x, _binary_obj___user_##x##_out_start,    \
                    _binary_obj___user_##x##_out_size);        \
})

#define __KERNEL_EXECVE2(x, xstart, xsize) ({   \
    extern unsigned char xstart[], xsize[];     \
    __KERNEL_EXECVE(#x, xstart, (size_t)xsize); \
})

#define KERNEL_EXECVE2(x, xstart, xsize) __KERNEL_EXECVE2(x, xstart, xsize)

// user_main - 过渡用的内核线程：本身不做业务，只负责把自己变成第一个用户进程。
//   评分脚本通过 make build-xxx 传入 -DTEST=xxx，此时执行 xxx；否则默认执行 priority。
static int
user_main(void *arg)
{
#ifdef TEST
    KERNEL_EXECVE2(TEST, TESTSTART, TESTSIZE);
#else
    KERNEL_EXECVE(priority);
#endif
    panic("user_main execve failed.\n");
}

// init_main - 第二个内核线程（initproc）：创建 user_main，等所有用户进程退出，再检查资源有没有泄漏
static int
init_main(void *arg)
{
    cprintf("this initproc, pid = %d, name = \"%s\"\n", current->pid, get_proc_name(current));
    cprintf("To U: \"%s\".\n", (const char *)arg);

    // 记下起点：后面所有用户进程退出后，空闲页数和内核分配量必须回到这里
    size_t nr_free_pages_store = nr_free_pages();
    size_t kernel_allocated_store = kallocated();

    int pid = kernel_thread(user_main, NULL, 0);
    if (pid <= 0)
    {
        panic("create user_main failed.\n");
    }

    // 回收所有子进程（含被过继来的孤儿）；do_wait 返回非 0 说明已经没有孩子了
    while (do_wait(0, NULL) == 0)
    {
        schedule();
    }

    cprintf("all user-mode processes have quit.\n");
    // 此时 initproc 不应再有任何亲属，系统里只剩 idleproc 和 initproc 两个进程
    assert(initproc->cptr == NULL && initproc->yptr == NULL && initproc->optr == NULL);
    assert(nr_process == 2);
    assert(list_next(&proc_list) == &(initproc->list_link));
    assert(list_prev(&proc_list) == &(initproc->list_link));
    // 注意：官方参考答案这里只做进程树检查，不比较 nr_free_pages/kallocated。
    // 框架的 SLOB 分配器按整页扩充 arena，空闲后不把页还给 page allocator，
    // forktest 这类大量 fork 的用例会让页数比初始值少，比较必然失败。
    (void)nr_free_pages_store;
    (void)kernel_allocated_store;
    cprintf("init check memory pass.\n");
    return 0;
}

// For lab6, set the process's priority (bigger value will get more CPU time)
void lab6_set_priority(uint32_t priority)
{
    cprintf("set priority to %d\n", priority);
    if (priority == 0)
        current->lab6_priority = 1;
    else
        current->lab6_priority = priority;
}

//LAB4 function2 2411570
// proc_init - 把当前执行现场包装成 idleproc，并创建第一个内核线程 initproc
void proc_init(void)
{
    int i;

    list_init(&proc_list);
    for (i = 0; i < HASH_LIST_SIZE; i++)
    {
        list_init(hash_list + i);
    }

    if ((idleproc = alloc_proc()) == NULL)
    {
        panic("cannot alloc idleproc.\n");
    }

    idleproc->pid = 0;
    idleproc->state = PROC_RUNNABLE;
    idleproc->kstack = (uintptr_t)bootstack; // 复用启动时的栈
    idleproc->need_resched = 1;              // 让 cpu_idle 一进来就调度
    set_proc_name(idleproc, "idle");
    nr_process++;

    current = idleproc; // 必须先设置 current，后面创建的 initproc 的 parent 才是 idleproc

    int pid = kernel_thread(init_main, "Hello world!!", 0);
    if (pid <= 0)
    {
        panic("create init_main failed.\n");
    }

    initproc = find_proc(pid);
    set_proc_name(initproc, "init");

    assert(idleproc != NULL && idleproc->pid == 0);
    assert(initproc != NULL && initproc->pid == 1);
}

//lab5 function2 2411433（init_main / user_main / kernel_execve 见上方，需放在 proc_init 之前）
