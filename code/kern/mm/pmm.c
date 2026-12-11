#include <default_pmm.h>
#include <defs.h>
#include <error.h>
#include <kmalloc.h>
#include <memlayout.h>
#include <mmu.h>
#include <pmm.h>
#include <proc.h>
#include <sbi.h>
#include <dtb.h>
#include <stdio.h>
#include <string.h>
#include <sync.h>
#include <vmm.h>
#include <riscv.h>

// virtual address of physical page array
struct Page *pages;
// amount of physical memory (in pages)
size_t npage = 0;
// The kernel image is mapped at VA=KERNBASE and PA=info.base
uint_t va_pa_offset;
// memory starts at 0x80000000 in RISC-V
const size_t nbase = DRAM_BASE / PGSIZE;

// virtual address of boot-time page directory
pde_t *boot_pgdir_va = NULL;
// physical address of boot-time page directory
uintptr_t boot_pgdir_pa;

// physical memory management
const struct pmm_manager *pmm_manager;

static void check_alloc_page(void);
static void check_pgdir(void);
static void check_boot_pgdir(void);

// init_pmm_manager - initialize a pmm_manager instance
static void init_pmm_manager(void)
{
    pmm_manager = &default_pmm_manager;
    cprintf("memory management: %s\n", pmm_manager->name);
    pmm_manager->init();
}

// init_memmap - call pmm->init_memmap to build Page struct for free memory
static void init_memmap(struct Page *base, size_t n)
{
    pmm_manager->init_memmap(base, n);
}

// alloc_pages - call pmm->alloc_pages to allocate a continuous n*PAGESIZE
// memory
struct Page *alloc_pages(size_t n)
{
    struct Page *page = NULL;
    bool intr_flag;
    local_intr_save(intr_flag);
    {
        page = pmm_manager->alloc_pages(n);
    }
    local_intr_restore(intr_flag);
    return page;
}

// free_pages - call pmm->free_pages to free a continuous n*PAGESIZE memory
void free_pages(struct Page *base, size_t n)
{
    bool intr_flag;
    local_intr_save(intr_flag);
    {
        pmm_manager->free_pages(base, n);
    }
    local_intr_restore(intr_flag);
}

// nr_free_pages - call pmm->nr_free_pages to get the size (nr*PAGESIZE)
// of current free memory
size_t nr_free_pages(void)
{
    size_t ret;
    bool intr_flag;
    local_intr_save(intr_flag);
    {
        ret = pmm_manager->nr_free_pages();
    }
    local_intr_restore(intr_flag);
    return ret;
}

// PHYSICAL_MEMORY_END：框架可管理的物理内存上界（DRAM_BASE + 128MB）。
// lab4 的 memlayout.h 没有定义它，这里补一个同值的保护性定义。
#ifndef PHYSICAL_MEMORY_END
#define PHYSICAL_MEMORY_END 0x88000000
#endif

//lab2 function1 学号：2411570
/* page_init - 探测物理内存、建立 Page 描述符数组，并把空闲页交给 pmm_manager
 *
 * 地址的四种“身份”（务必区分）：
 *   - 物理地址 PA      ：设备树给出的 [mem_begin, mem_end)，以及 free_begin/free_end
 *   - 虚拟地址 VA      ：内核里的指针，如 end、pages（= PA + va_pa_offset）
 *   - 物理页号 PPN     ：PA >> PGSHIFT；npage 是“上界”页号，nbase 是 DRAM 起始页号
 *   - Page 描述符地址  ：pages[PPN - nbase] 的地址，由 pa2page()/page2pa() 转换
 */
static void page_init(void) {
    extern char end[];  // 链接脚本 kernel.ld 定义：内核镜像（含 BSS）的结束虚拟地址

    // 1. 内核虚拟地址 = 物理地址 + va_pa_offset，必须最先设置，后面的 PADDR() 依赖它
    va_pa_offset = PHYSICAL_MEMORY_OFFSET;

    // 2. 从设备树解析结果中取得物理内存范围；无效则无法继续
    uint64_t mem_begin = get_memory_base();
    uint64_t mem_size = get_memory_size();
    if (mem_size == 0 || mem_begin == 0) {
        panic("page_init: invalid physical memory info from device tree");
    }
    // nbase 在本框架中固定为 DRAM_BASE / PGSIZE，描述符数组按它下标，基址不符就无法正确管理
    if (mem_begin != DRAM_BASE) {
        panic("page_init: memory base 0x%lx != DRAM_BASE 0x%lx", mem_begin, (uint64_t)DRAM_BASE);
    }
    uint64_t mem_end = mem_begin + mem_size;  // 开区间上界（物理地址）

    cprintf("physical memory map:\n");
    cprintf("  memory: 0x%016lx, [0x%016lx, 0x%016lx].\n", mem_size, mem_begin, mem_end - 1);

    // 3. 总页数上界：对未对齐的 mem_end 向下取整（PPN 本身就是右移，天然向下取整）
    npage = PPN(mem_end);
    if (npage <= nbase) {
        panic("page_init: no physical pages above DRAM base");
    }
    size_t page_cnt = npage - nbase;  // 描述符数组的元素个数

    // 4. Page 描述符数组紧跟在内核镜像之后，起点按页对齐
    pages = (struct Page *)ROUNDUP((uintptr_t)end, PGSIZE);

    // 5. 先把整个数组清零（不依赖内存初值），再统一标记为“保留”。
    //    这一步使内核镜像、OpenSBI、数组自身所在的页都保持 Reserved；
    //    之后只有交给 init_memmap 的页才会被管理器清掉 Reserved（default/best-fit 的 init_memmap 里有 assert(PageReserved(p))）
    memset(pages, 0, sizeof(struct Page) * page_cnt);
    for (size_t i = 0; i < page_cnt; i++) {
        SetPageReserved(pages + i);
    }

    // 6. 可管理空闲区的物理区间：
    //    起点 = 描述符数组末尾（此时已在内核之后）向上对齐；
    //    终点 = min(mem_end, PHYSICAL_MEMORY_END) 向下对齐。
    //    framework 声明的可管理物理内存上界是 PHYSICAL_MEMORY_END；设备树报告的内存若更大
    //    （例如 QEMU 加了 -m 256M），超出的部分不交给管理器。npage 仍按设备树的真实上界计算，
    //    描述符数组照常覆盖这些页（它们保持 Reserved）。
    uintptr_t freemem = PADDR((uintptr_t)(pages + page_cnt));
    uintptr_t free_begin = ROUNDUP(freemem, PGSIZE);
    uintptr_t managed_end = mem_end < PHYSICAL_MEMORY_END ? mem_end : (uintptr_t)PHYSICAL_MEMORY_END;
    uintptr_t free_end = ROUNDDOWN(managed_end, PGSIZE);

    // 7. 只有确有完整空闲页时才交给管理器，否则不能调用 init_memmap（n 必须 > 0）
    if (free_begin < free_end) {
        init_memmap(pa2page(free_begin), (free_end - free_begin) / PGSIZE);
    }
}

static void enable_paging(void)
{
    write_csr(satp, 0x8000000000000000 | (boot_pgdir_pa >> RISCV_PGSHIFT));
}


// boot_map_segment - setup&enable the paging mechanism
// parameters
//  la:   linear address of this memory need to map (after x86 segment map)
//  size: memory size
//  pa:   physical address of this memory
//  perm: permission of this memory
static void boot_map_segment(pde_t *pgdir, uintptr_t la, size_t size,
                             uintptr_t pa, uint32_t perm)
{
    assert(PGOFF(la) == PGOFF(pa));
    size_t n = ROUNDUP(size + PGOFF(la), PGSIZE) / PGSIZE;
    la = ROUNDDOWN(la, PGSIZE);
    pa = ROUNDDOWN(pa, PGSIZE);
    for (; n > 0; n--, la += PGSIZE, pa += PGSIZE)
    {
        pte_t *ptep = get_pte(pgdir, la, 1);
        assert(ptep != NULL);
        *ptep = pte_create(pa >> PGSHIFT, PTE_V | perm);
    }
}

// boot_alloc_page - allocate one page using pmm->alloc_pages(1)
// return value: the kernel virtual address of this allocated page
// note: this function is used to get the memory for PDT(Page Directory
// Table)&PT(Page Table)
static void *boot_alloc_page(void)
{
    struct Page *p = alloc_page();
    if (p == NULL)
    {
        panic("boot_alloc_page failed.\n");
    }
    return page2kva(p);
}

// pmm_init - setup a pmm to manage physical memory, build PDT&PT to setup
// paging mechanism
//         - check the correctness of pmm & paging mechanism, print PDT&PT
void pmm_init(void)
{
    // We need to alloc/free the physical memory (granularity is 4KB or other
    // size).
    // So a framework of physical memory manager (struct pmm_manager)is defined
    // in pmm.h
    // First we should init a physical memory manager(pmm) based on the
    // framework.
    // Then pmm can alloc/free the physical memory.
    // Now the first_fit/best_fit/worst_fit/buddy_system pmm are available.
    init_pmm_manager();

    // detect physical memory space, reserve already used memory,
    // then use pmm->init_memmap to create free page list
    page_init();

    // use pmm->check to verify the correctness of the alloc/free function in a
    // pmm
    check_alloc_page();

    // create boot_pgdir, an initial page directory(Page Directory Table, PDT)
    extern char boot_page_table_sv39[];
    boot_pgdir_va = (pte_t *)boot_page_table_sv39;
    boot_pgdir_pa = PADDR(boot_pgdir_va);

    check_pgdir();

    static_assert(KERNBASE % PTSIZE == 0 && KERNTOP % PTSIZE == 0);

    // now the basic virtual memory map(see memalyout.h) is established.
    // check the correctness of the basic virtual memory map.
    check_boot_pgdir();

    kmalloc_init();
}

// get_pte - get pte and return the kernel virtual address of this pte for la
//        - if the PT contians this pte didn't exist, alloc a page for PT
// parameter:
//  pgdir:  the kernel virtual base address of PDT
//  la:     the linear address need to map
//  create: a logical value to decide if alloc a page for PT
// return vaule: the kernel virtual address of this pte
pte_t *get_pte(pde_t *pgdir, uintptr_t la, bool create)
{
    pde_t *pdep1 = &pgdir[PDX1(la)];
    if (!(*pdep1 & PTE_V))
    {
        struct Page *page;
        if (!create || (page = alloc_page()) == NULL)
        {
            return NULL;
        }
        set_page_ref(page, 1);
        uintptr_t pa = page2pa(page);
        memset(KADDR(pa), 0, PGSIZE);
        *pdep1 = pte_create(page2ppn(page), PTE_U | PTE_V);
    }

    pde_t *pdep0 = &((pde_t *)KADDR(PDE_ADDR(*pdep1)))[PDX0(la)];
    if (!(*pdep0 & PTE_V))
    {
        struct Page *page;
        if (!create || (page = alloc_page()) == NULL)
        {
            return NULL;
        }
        set_page_ref(page, 1);
        uintptr_t pa = page2pa(page);
        memset(KADDR(pa), 0, PGSIZE);
        *pdep0 = pte_create(page2ppn(page), PTE_U | PTE_V);
    }
    return &((pte_t *)KADDR(PDE_ADDR(*pdep0)))[PTX(la)];
}

// get_page - get related Page struct for linear address la using PDT pgdir
struct Page *get_page(pde_t *pgdir, uintptr_t la, pte_t **ptep_store)
{
    pte_t *ptep = get_pte(pgdir, la, 0);
    if (ptep_store != NULL)
    {
        *ptep_store = ptep;
    }
    if (ptep != NULL && *ptep & PTE_V)
    {
        return pte2page(*ptep);
    }
    return NULL;
}

// page_remove_pte - free an Page sturct which is related linear address la
//                - and clean(invalidate) pte which is related linear address la
// note: PT is changed, so the TLB need to be invalidate
static inline void page_remove_pte(pde_t *pgdir, uintptr_t la, pte_t *ptep)
{
    if (*ptep & PTE_V)
    {
        struct Page *page = pte2page(*ptep);
        page_ref_dec(page);
        if (page_ref(page) == 0)
        {
            free_page(page);
        }
        *ptep = 0;
        tlb_invalidate(pgdir, la);
    }
}

void unmap_range(pde_t *pgdir, uintptr_t start, uintptr_t end)
{
    assert(start % PGSIZE == 0 && end % PGSIZE == 0);
    assert(USER_ACCESS(start, end));

    do
    {
        pte_t *ptep = get_pte(pgdir, start, 0);
        if (ptep == NULL)
        {
            start = ROUNDDOWN(start + PTSIZE, PTSIZE);
            continue;
        }
        if (*ptep != 0)
        {
            page_remove_pte(pgdir, start, ptep);
        }
        start += PGSIZE;
    } while (start != 0 && start < end);
}

void exit_range(pde_t *pgdir, uintptr_t start, uintptr_t end)
{
    assert(start % PGSIZE == 0 && end % PGSIZE == 0);
    assert(USER_ACCESS(start, end));

    uintptr_t d1start, d0start;
    int free_pt, free_pd0;
    pde_t *pd0, *pt, pde1, pde0;
    d1start = ROUNDDOWN(start, PDSIZE);
    d0start = ROUNDDOWN(start, PTSIZE);
    do
    {
        // level 1 page directory entry
        pde1 = pgdir[PDX1(d1start)];
        // if there is a valid entry, get into level 0
        // and try to free all page tables pointed to by
        // all valid entries in level 0 page directory,
        // then try to free this level 0 page directory
        // and update level 1 entry
        if (pde1 & PTE_V)
        {
            pd0 = page2kva(pde2page(pde1));
            // try to free all page tables
            //free_pd0 = 1;
            do
            {
                pde0 = pd0[PDX0(d0start)];
                if (pde0 & PTE_V)
                {
                    pt = page2kva(pde2page(pde0));
                    // try to free page table
                    free_pt = 1;
                    for (int i = 0; i < NPTEENTRY; i++)
                        if (pt[i] & PTE_V)
                        {
                            free_pt = 0;
                            break;
                        }
                    // free it only when all entry are already invalid
                    if (free_pt)
                    {
                        free_page(pde2page(pde0));
                        pd0[PDX0(d0start)] = 0;
                    }
                }
                //else
                //    free_pd0 = 0;
                d0start += PTSIZE;
            } while (d0start != 0 && d0start < d1start + PDSIZE && d0start < end);
            // free level 0 page directory only when all pde0s in it are already invalid
            // free level 0 page directory only when ALL 512 pde0s in it are invalid.
            // (原写法只看本 vma 范围内的表项：同一个 pd0 下还有别的 vma 的页表时，
            //  会把 pd0 提前释放，导致其余页表页泄漏；testbss 的大 BSS 会触发它)
            free_pd0 = 1;
            for (int i = 0; i < NPDEENTRY; i++)
            {
                if (pd0[i] & PTE_V)
                {
                    free_pd0 = 0;
                    break;
                }
            }
            if (free_pd0)
            {
                free_page(pde2page(pde1));
                pgdir[PDX1(d1start)] = 0;
            }
        }
        d1start += PDSIZE;
        d0start = d1start;
    } while (d1start != 0 && d1start < end);
}


//lab5 function3 2411570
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


//LAB4 function1 2411433
int page_insert(pde_t *pgdir, struct Page *page, uintptr_t la, uint32_t perm)
{
    pte_t *ptep = get_pte(pgdir, la, 1);
    if (ptep == NULL)
    {
        return -E_NO_MEM;
    }
    page_ref_inc(page);              // 先加引用，防止旧映射就是同一页时被误释放
    if (*ptep & PTE_V)
    {
        struct Page *old = pte2page(*ptep);
        if (old == page)
        {
            page_ref_dec(page);      // 同一物理页：只更新权限，抵消多加的引用
        }
        else
        {
            page_remove_pte(pgdir, la, ptep);   // 别的物理页：先撤销旧映射
        }
    }
    *ptep = pte_create(page2ppn(page), PTE_V | perm);
    tlb_invalidate(pgdir, la);
    return 0;
}

void page_remove(pde_t *pgdir, uintptr_t la)
{
    pte_t *ptep = get_pte(pgdir, la, 0);   // create=0，删除时不分配页表页
    if (ptep != NULL)
    {
        page_remove_pte(pgdir, la, ptep);
    }
}


// invalidate a TLB entry, but only if the page tables being
// edited are the ones currently in use by the processor.
void tlb_invalidate(pde_t *pgdir, uintptr_t la)
{
    asm volatile("sfence.vma %0" : : "r"(la));
}

// pgdir_alloc_page - call alloc_page & page_insert functions to
//                  - allocate a page size memory & setup an addr map
//                  - pa<->la with linear address la and the PDT pgdir
struct Page *pgdir_alloc_page(pde_t *pgdir, uintptr_t la, uint32_t perm)
{
    struct Page *page = alloc_page();
    if (page != NULL)
    {
        if (page_insert(pgdir, page, la, perm) != 0)
        {
            free_page(page);
            return NULL;
        }
        // swap_map_swappable(check_mm_struct, la, page, 0);
        page->pra_vaddr = la;
        assert(page_ref(page) == 1);
        // cprintf("get No. %d  page: pra_vaddr %x, pra_link.prev %x,
        // pra_link_next %x in pgdir_alloc_page\n", (page-pages),
        // page->pra_vaddr,page->pra_page_link.prev,
        // page->pra_page_link.next);
    }

    return page;
}

static void check_alloc_page(void)
{
    pmm_manager->check();
    cprintf("check_alloc_page() succeeded!\n");
}

static void check_pgdir(void)
{
    // assert(npage <= KMEMSIZE / PGSIZE);
    // The memory starts at 2GB in RISC-V
    // so npage is always larger than KMEMSIZE / PGSIZE
    size_t nr_free_store;

    nr_free_store = nr_free_pages();

    assert(npage <= KERNTOP / PGSIZE);
    assert(boot_pgdir_va != NULL && (uint32_t)PGOFF(boot_pgdir_va) == 0);
    assert(get_page(boot_pgdir_va, 0x0, NULL) == NULL);

    struct Page *p1, *p2;
    p1 = alloc_page();
    assert(page_insert(boot_pgdir_va, p1, 0x0, 0) == 0);

    pte_t *ptep;
    assert((ptep = get_pte(boot_pgdir_va, 0x0, 0)) != NULL);
    assert(pte2page(*ptep) == p1);
    assert(page_ref(p1) == 1);

    ptep = (pte_t *)KADDR(PDE_ADDR(boot_pgdir_va[0]));
    ptep = (pte_t *)KADDR(PDE_ADDR(ptep[0])) + 1;
    assert(get_pte(boot_pgdir_va, PGSIZE, 0) == ptep);

    p2 = alloc_page();
    assert(page_insert(boot_pgdir_va, p2, PGSIZE, PTE_U | PTE_W) == 0);
    assert((ptep = get_pte(boot_pgdir_va, PGSIZE, 0)) != NULL);
    assert(*ptep & PTE_U);
    assert(*ptep & PTE_W);
    assert(boot_pgdir_va[0] & PTE_U);
    assert(page_ref(p2) == 1);

    assert(page_insert(boot_pgdir_va, p1, PGSIZE, 0) == 0);
    assert(page_ref(p1) == 2);
    assert(page_ref(p2) == 0);
    assert((ptep = get_pte(boot_pgdir_va, PGSIZE, 0)) != NULL);
    assert(pte2page(*ptep) == p1);
    assert((*ptep & PTE_U) == 0);

    page_remove(boot_pgdir_va, 0x0);
    assert(page_ref(p1) == 1);
    assert(page_ref(p2) == 0);

    page_remove(boot_pgdir_va, PGSIZE);
    assert(page_ref(p1) == 0);
    assert(page_ref(p2) == 0);

    assert(page_ref(pde2page(boot_pgdir_va[0])) == 1);

    pde_t *pd1 = boot_pgdir_va, *pd0 = page2kva(pde2page(boot_pgdir_va[0]));
    free_page(pde2page(pd0[0]));
    free_page(pde2page(pd1[0]));
    boot_pgdir_va[0] = 0;
    flush_tlb();

    assert(nr_free_store == nr_free_pages());

    cprintf("check_pgdir() succeeded!\n");
}

static void check_boot_pgdir(void)
{
    size_t nr_free_store;
    pte_t *ptep;
    int i;

    nr_free_store = nr_free_pages();

    for (i = ROUNDDOWN(KERNBASE, PGSIZE); i < npage * PGSIZE; i += PGSIZE)
    {
        assert((ptep = get_pte(boot_pgdir_va, (uintptr_t)KADDR(i), 0)) != NULL);
        assert(PTE_ADDR(*ptep) == i);
    }

    assert(boot_pgdir_va[0] == 0);

    struct Page *p;
    p = alloc_page();
    assert(page_insert(boot_pgdir_va, p, 0x100, PTE_W | PTE_R) == 0);
    assert(page_ref(p) == 1);
    assert(page_insert(boot_pgdir_va, p, 0x100 + PGSIZE, PTE_W | PTE_R) == 0);
    assert(page_ref(p) == 2);

    const char *str = "ucore: Hello world!!";
    strcpy((void *)0x100, str);
    assert(strcmp((void *)0x100, (void *)(0x100 + PGSIZE)) == 0);

    *(char *)(page2kva(p) + 0x100) = '\0';
    assert(strlen((const char *)0x100) == 0);

    pde_t *pd1 = boot_pgdir_va, *pd0 = page2kva(pde2page(boot_pgdir_va[0]));
    free_page(p);
    free_page(pde2page(pd0[0]));
    free_page(pde2page(pd1[0]));
    boot_pgdir_va[0] = 0;
    flush_tlb();

    assert(nr_free_store == nr_free_pages());

    cprintf("check_boot_pgdir() succeeded!\n");
}

// perm2str - use string 'u,r,w,-' to present the permission
static const char *perm2str(int perm)
{
    static char str[4];
    str[0] = (perm & PTE_U) ? 'u' : '-';
    str[1] = 'r';
    str[2] = (perm & PTE_W) ? 'w' : '-';
    str[3] = '\0';
    return str;
}

// get_pgtable_items - In [left, right] range of PDT or PT, find a continuous
// linear addr space
//                  - (left_store*X_SIZE~right_store*X_SIZE) for PDT or PT
//                  - X_SIZE=PTSIZE=4M, if PDT; X_SIZE=PGSIZE=4K, if PT
// paramemters:
//  left:        no use ???
//  right:       the high side of table's range
//  start:       the low side of table's range
//  table:       the beginning addr of table
//  left_store:  the pointer of the high side of table's next range
//  right_store: the pointer of the low side of table's next range
//  return value: 0 - not a invalid item range, perm - a valid item range with
//  perm permission
static int get_pgtable_items(size_t left, size_t right, size_t start,
                             uintptr_t *table, size_t *left_store,
                             size_t *right_store)
{
    if (start >= right)
    {
        return 0;
    }
    while (start < right && !(table[start] & PTE_V))
    {
        start++;
    }
    if (start < right)
    {
        if (left_store != NULL)
        {
            *left_store = start;
        }
        int perm = (table[start++] & PTE_USER);
        while (start < right && (table[start] & PTE_USER) == perm)
        {
            start++;
        }
        if (right_store != NULL)
        {
            *right_store = start;
        }
        return perm;
    }
    return 0;
}

//lab5 function1 2410699 print_pgdir
//只读遍历当前地址空间的页表：1GB 叶子页单独打印，其余按 4KB 区间合并打印
void print_pgdir(void) {
    cprintf("-------------------- BEGIN --------------------\n");
    pde_t *pgdir = (current->mm != NULL && current->mm->pgdir != NULL)
                       ? current->mm->pgdir : boot_pgdir_va;
    for (size_t i = 0; i < NPDEENTRY; i++) 
    {
        if (!(pgdir[i] & PTE_V)) 
        {
            continue;
        }
        if (pgdir[i] & (PTE_R | PTE_W | PTE_X)) 
        {     
            // 1GB 叶子页（boot 页表第 511 项）
            cprintf("  |-- PDE(%s) %016lx-%016lx\n", perm2str(pgdir[i] & PTE_USER),
                    PGADDR(i, 0, 0, 0), PGADDR(i + 1, 0, 0, 0) - 1);
            continue;                                  
        }
        pde_t *pd0 = (pde_t *)KADDR(PDE_ADDR(pgdir[i]));
        for (size_t j = 0; j < NPDEENTRY; j++) 
        {
            if (!(pd0[j] & PTE_V)) 
            {
                continue;
            }
            pte_t *pt = (pte_t *)KADDR(PDE_ADDR(pd0[j]));
            size_t start = 0, left, right;
            int perm;
            while ((perm = get_pgtable_items(0, NPTEENTRY, start, pt, &left, &right)) != 0) 
            {
                cprintf("  |-- PTE(%s) %016lx-%016lx\n", perm2str(perm),
                        PGADDR(i, j, left, 0), PGADDR(i, j, right, 0) - 1);
                // 合并连续同权限页
                start = right;                         
            }
        }
    }
    cprintf("-------------------- END --------------------\n");
}
