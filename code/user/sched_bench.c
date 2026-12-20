#include <ulib.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

/*
 * 调度算法对比基准（Challenge 1）。内核端用 make DEFS+=-DUSE_SCHED_xxx 切换算法，
 * 本程序在同一份用户态代码中跑两个场景，并把原始数据打印出来，由 tools/sched_analyze.py 汇总：
 *
 *  场景 A（批处理）：5 个 CPU 密集作业同时到达，长度 10/2/6/1/4 个“工作单位”，故意把最长的放在最先 fork，
 *                    用来观察 FIFO 的护航效应（convoy effect）与 SJF 的最优平均周转时间。
 *  场景 B（交互+批处理）：2 个 CPU 密集作业 + 3 个交互型作业（反复“计算一小会儿 -> yield”），
 *                    统计交互作业每次 yield 后重新拿到 CPU 的等待时间（响应延迟）。
 *
 * 提示值（lab6_setpriority）：SJF 传预估运行时间，其余算法传“越短越大”的优先级，见 other_sched.c 开头。
 */

#define UNIT_ITERS 80000 /* 一个“工作单位”的 spin 次数 */
#define MAXU 11

#if defined(USE_SCHED_SJF)
#define HINT(units) (units)
#define PARENT_HINT 1
#else
#define HINT(units) (MAXU - (units)) /* 越短越大；units=1 -> 10 */
#define PARENT_HINT 100
#endif

static void
spin_delay(void)
{
    int i;
    volatile int j = 0;
    for (i = 0; i != 200; ++i)
    {
        j = !j;
    }
}

static void
work(int iters)
{
    int i;
    for (i = 0; i < iters; i++)
    {
        spin_delay();
    }
}

#define NA 5
static const int a_units[NA] = {10, 2, 6, 1, 4};

#define NH 2 /* 场景 B：CPU 密集作业数 */
#define NI 3 /* 场景 B：交互作业数 */
#define H_UNITS 6
#define I_BURSTS 10
#define I_BURST_ITERS 8000 /* 约 1/10 个工作单位 */

static void
wait_all(int n)
{
    int i;
    for (i = 0; i < n; i++)
    {
        wait();
    }
}

static void
scenario_a(void)
{
    int i;
    unsigned int t0 = gettime_msec();
    cprintf("A_T0 %u\n", t0);
    for (i = 0; i < NA; i++)
    {
        if (fork() == 0)
        {
            int units = a_units[i];
            lab6_setpriority(HINT(units)); /* 声明提示值 */
            yield();                       /* 让调度器按提示值重新排序 */
            unsigned int start = gettime_msec();
            work(units * UNIT_ITERS);
            unsigned int finish = gettime_msec();
            cprintf("A %d %d %u %u\n", i, units, start, finish);
            exit(0);
        }
    }
    wait_all(NA);
}

static void
scenario_b(void)
{
    int i;
    unsigned int t0 = gettime_msec();
    cprintf("B_T0 %u\n", t0);
    for (i = 0; i < NH; i++)
    {
        if (fork() == 0)
        {
            lab6_setpriority(HINT(H_UNITS));
            yield();
            unsigned int start = gettime_msec();
            work(H_UNITS * UNIT_ITERS);
            cprintf("BH %d %u %u\n", i, start, gettime_msec());
            exit(0);
        }
    }
    for (i = 0; i < NI; i++)
    {
        if (fork() == 0)
        {
            int b;
            unsigned int total = 0, maxlat = 0;
            lab6_setpriority(HINT(1));
            yield();
            unsigned int start = gettime_msec();
            for (b = 0; b < I_BURSTS; b++)
            {
                work(I_BURST_ITERS);
                unsigned int s = gettime_msec();
                yield();
                unsigned int lat = gettime_msec() - s;
                total += lat;
                if (lat > maxlat)
                {
                    maxlat = lat;
                }
            }
            cprintf("BI %d %u %u %u %u\n", i, total, maxlat, start, gettime_msec());
            exit(0);
        }
    }
    wait_all(NH + NI);
}

int main(void)
{
    unsigned int c0, c1;
    lab6_setpriority(PARENT_HINT);

    /* 单进程独占 CPU 时校准：10 个工作单位用了多少毫秒 */
    c0 = gettime_msec();
    work(10 * UNIT_ITERS);
    c1 = gettime_msec();
    cprintf("CAL10 %u\n", c1 - c0);

    scenario_a();
    scenario_b();
    cprintf("BENCH_DONE\n");
    return 0;
}
