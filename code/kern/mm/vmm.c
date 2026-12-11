#include <vmm.h>
#include <sync.h>
#include <string.h>
#include <assert.h>
#include <stdio.h>
#include <error.h>
#include <pmm.h>
#include <riscv.h>
#include <kmalloc.h>

/*
  vmm design include two parts: mm_struct (mm) & vma_struct (vma)
  mm is the memory manager for the set of continuous virtual memory
  area which have the same PDT. vma is a continuous virtual memory area.
  There a linear link list for vma & a redblack link list for vma in mm.
---------------
  mm related functions:
   golbal functions
     struct mm_struct * mm_create(void)
     void mm_destroy(struct mm_struct *mm)
     int do_pgfault(struct mm_struct *mm, uint32_t error_code, uintptr_t addr)
--------------
  vma related functions:
   global functions
     struct vma_struct * vma_create (uintptr_t vm_start, uintptr_t vm_end,...)
     void insert_vma_struct(struct mm_struct *mm, struct vma_struct *vma)
     struct vma_struct * find_vma(struct mm_struct *mm, uintptr_t addr)
   local functions
     inline void check_vma_overlap(struct vma_struct *prev, struct vma_struct *next)
---------------
   check correctness functions
     void check_vmm(void);
     void check_vma_struct(void);
     void check_pgfault(void);
*/

static void check_vmm(void);
static void check_vma_struct(void);

// mm_create -  alloc a mm_struct & initialize it.
struct mm_struct *
mm_create(void)
{
    struct mm_struct *mm = kmalloc(sizeof(struct mm_struct));

    if (mm != NULL)
    {
        list_init(&(mm->mmap_list));
        mm->mmap_cache = NULL;
        mm->pgdir = NULL;
        mm->map_count = 0;

        mm->sm_priv = NULL;

        set_mm_count(mm, 0);
        lock_init(&(mm->mm_lock));
    }
    return mm;
}

// vma_create - alloc a vma_struct & initialize it. (addr range: vm_start~vm_end)
struct vma_struct *
vma_create(uintptr_t vm_start, uintptr_t vm_end, uint32_t vm_flags)
{
    struct vma_struct *vma = kmalloc(sizeof(struct vma_struct));

    if (vma != NULL)
    {
        vma->vm_start = vm_start;
        vma->vm_end = vm_end;
        vma->vm_flags = vm_flags;
    }
    return vma;
}

// find_vma - find a vma  (vma->vm_start <= addr <= vma_vm_end)
struct vma_struct *
find_vma(struct mm_struct *mm, uintptr_t addr)
{
    struct vma_struct *vma = NULL;
    if (mm != NULL)
    {
        vma = mm->mmap_cache;
        if (!(vma != NULL && vma->vm_start <= addr && vma->vm_end > addr))
        {
            bool found = 0;
            list_entry_t *list = &(mm->mmap_list), *le = list;
            while ((le = list_next(le)) != list)
            {
                vma = le2vma(le, list_link);
                if (vma->vm_start <= addr && addr < vma->vm_end)
                {
                    found = 1;
                    break;
                }
            }
            if (!found)
            {
                vma = NULL;
            }
        }
        if (vma != NULL)
        {
            mm->mmap_cache = vma;
        }
    }
    return vma;
}

// check_vma_overlap - check if vma1 overlaps vma2 ?
static inline void
check_vma_overlap(struct vma_struct *prev, struct vma_struct *next)
{
    assert(prev->vm_start < prev->vm_end);
    assert(prev->vm_end <= next->vm_start);
    assert(next->vm_start < next->vm_end);
}

// insert_vma_struct -insert vma in mm's list link
void insert_vma_struct(struct mm_struct *mm, struct vma_struct *vma)
{
    assert(vma->vm_start < vma->vm_end);
    list_entry_t *list = &(mm->mmap_list);
    list_entry_t *le_prev = list, *le_next;

    list_entry_t *le = list;
    while ((le = list_next(le)) != list)
    {
        struct vma_struct *mmap_prev = le2vma(le, list_link);
        if (mmap_prev->vm_start > vma->vm_start)
        {
            break;
        }
        le_prev = le;
    }

    le_next = list_next(le_prev);

    /* check overlap */
    if (le_prev != list)
    {
        check_vma_overlap(le2vma(le_prev, list_link), vma);
    }
    if (le_next != list)
    {
        check_vma_overlap(vma, le2vma(le_next, list_link));
    }

    vma->vm_mm = mm;
    list_add_after(le_prev, &(vma->list_link));

    mm->map_count++;
}

// mm_destroy - free mm and mm internal fields
void mm_destroy(struct mm_struct *mm)
{
    assert(mm_count(mm) == 0);

    list_entry_t *list = &(mm->mmap_list), *le;
    while ((le = list_next(list)) != list)
    {
        list_del(le);
        kfree(le2vma(le, list_link)); // kfree vma
    }
    kfree(mm); // kfree mm
    mm = NULL;
}

int mm_map(struct mm_struct *mm, uintptr_t addr, size_t len, uint32_t vm_flags,
           struct vma_struct **vma_store)
{
    uintptr_t start = ROUNDDOWN(addr, PGSIZE), end = ROUNDUP(addr + len, PGSIZE);
    if (!USER_ACCESS(start, end))
    {
        return -E_INVAL;
    }

    assert(mm != NULL);

    int ret = -E_INVAL;

    struct vma_struct *vma;
    if ((vma = find_vma(mm, start)) != NULL && end > vma->vm_start)
    {
        goto out;
    }
    ret = -E_NO_MEM;

    if ((vma = vma_create(start, end, vm_flags)) == NULL)
    {
        goto out;
    }
    insert_vma_struct(mm, vma);
    if (vma_store != NULL)
    {
        *vma_store = vma;
    }
    ret = 0;

out:
    return ret;
}

//lab5 function3 2411570
// COW 相关开关（可以直接改这里的值，或者在编译选项里 -DCOW_ENABLE=0）
//   COW_ENABLE   1: fork 时父子共享物理页，写时再复制（Challenge）
//                0: fork 时立即复制全部用户页（模块三的基础版）
//   COW_DEBUG    定义后，每次处理 COW 缺页都打印一行，便于演示
//   COW_DIRTY_SIM 定义后，do_cow_fault 会按 Dirty COW 的方式“带着漏洞”运行，用来做漏洞模拟
#ifndef COW_ENABLE
#define COW_ENABLE 1
#endif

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

#ifdef COW_DIRTY_SIM
// 漏洞模拟用：记住“刚刚做过一次 COW 的地址”，对应 Dirty COW 里 fork 后被清掉的写标志
static uintptr_t cow_sim_done_la = 0;
#endif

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



void exit_mmap(struct mm_struct *mm)
{
    assert(mm != NULL && mm_count(mm) == 0);
    pde_t *pgdir = mm->pgdir;
    list_entry_t *list = &(mm->mmap_list), *le = list;
    while ((le = list_next(le)) != list)
    {
        struct vma_struct *vma = le2vma(le, list_link);
        unmap_range(pgdir, vma->vm_start, vma->vm_end);
    }
    while ((le = list_next(le)) != list)
    {
        struct vma_struct *vma = le2vma(le, list_link);
        exit_range(pgdir, vma->vm_start, vma->vm_end);
    }
}

bool copy_from_user(struct mm_struct *mm, void *dst, const void *src, size_t len, bool writable)
{
    if (!user_mem_check(mm, (uintptr_t)src, len, writable))
    {
        return 0;
    }
    memcpy(dst, src, len);
    return 1;
}

bool copy_to_user(struct mm_struct *mm, void *dst, const void *src, size_t len)
{
    if (!user_mem_check(mm, (uintptr_t)dst, len, 1))
    {
        return 0;
    }
    memcpy(dst, src, len);
    return 1;
}

// vmm_init - initialize virtual memory management
//          - now just call check_vmm to check correctness of vmm
void vmm_init(void)
{
    check_vmm();
}

// check_vmm - check correctness of vmm
static void
check_vmm(void)
{
    // size_t nr_free_pages_store = nr_free_pages();

    check_vma_struct();
    // check_pgfault();

    cprintf("check_vmm() succeeded.\n");
}

static void
check_vma_struct(void)
{
    // size_t nr_free_pages_store = nr_free_pages();

    struct mm_struct *mm = mm_create();
    assert(mm != NULL);

    int step1 = 10, step2 = step1 * 10;

    int i;
    for (i = step1; i >= 1; i--)
    {
        struct vma_struct *vma = vma_create(i * 5, i * 5 + 2, 0);
        assert(vma != NULL);
        insert_vma_struct(mm, vma);
    }

    for (i = step1 + 1; i <= step2; i++)
    {
        struct vma_struct *vma = vma_create(i * 5, i * 5 + 2, 0);
        assert(vma != NULL);
        insert_vma_struct(mm, vma);
    }

    list_entry_t *le = list_next(&(mm->mmap_list));

    for (i = 1; i <= step2; i++)
    {
        assert(le != &(mm->mmap_list));
        struct vma_struct *mmap = le2vma(le, list_link);
        assert(mmap->vm_start == i * 5 && mmap->vm_end == i * 5 + 2);
        le = list_next(le);
    }

    for (i = 5; i <= 5 * step2; i += 5)
    {
        struct vma_struct *vma1 = find_vma(mm, i);
        assert(vma1 != NULL);
        struct vma_struct *vma2 = find_vma(mm, i + 1);
        assert(vma2 != NULL);
        struct vma_struct *vma3 = find_vma(mm, i + 2);
        assert(vma3 == NULL);
        struct vma_struct *vma4 = find_vma(mm, i + 3);
        assert(vma4 == NULL);
        struct vma_struct *vma5 = find_vma(mm, i + 4);
        assert(vma5 == NULL);

        assert(vma1->vm_start == i && vma1->vm_end == i + 2);
        assert(vma2->vm_start == i && vma2->vm_end == i + 2);
    }

    for (i = 4; i >= 0; i--)
    {
        struct vma_struct *vma_below_5 = find_vma(mm, i);
        if (vma_below_5 != NULL)
        {
            cprintf("vma_below_5: i %x, start %x, end %x\n", i, vma_below_5->vm_start, vma_below_5->vm_end);
        }
        assert(vma_below_5 == NULL);
    }

    mm_destroy(mm);

    cprintf("check_vma_struct() succeeded!\n");
}
bool user_mem_check(struct mm_struct *mm, uintptr_t addr, size_t len, bool write)
{
    if (mm != NULL)
    {
        if (!USER_ACCESS(addr, addr + len))
        {
            return 0;
        }
        struct vma_struct *vma;
        uintptr_t start = addr, end = addr + len;
        while (start < end)
        {
            if ((vma = find_vma(mm, start)) == NULL || start < vma->vm_start)
            {
                return 0;
            }
            if (!(vma->vm_flags & ((write) ? VM_WRITE : VM_READ)))
            {
                return 0;
            }
            if (write && (vma->vm_flags & VM_STACK))
            {
                if (start < vma->vm_start + PGSIZE)
                { // check stack start & size
                    return 0;
                }
            }
            start = vma->vm_end;
        }
        return 1;
    }
    return KERN_ACCESS(addr, addr + len);
}
