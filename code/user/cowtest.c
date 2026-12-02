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
