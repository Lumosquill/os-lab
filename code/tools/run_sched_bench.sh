#!/bin/bash
# Challenge 1：依次用 FIFO/RR/SJF/PRIO/MLFQ/STRIDE 编译并运行 sched_bench，保存日志并汇总。
# 用法（在 code/ 目录下）：bash tools/run_sched_bench.sh [算法...]     例如：bash tools/run_sched_bench.sh FIFO SJF
# 使用 QEMU 的 -icount 让虚拟时间只取决于执行的指令数，结果可复现、不受宿主机负载影响。
QEMU_BIN=${QEMU:-qemu-system-riscv64}
ALGOS=${@:-FIFO RR SJF PRIO MLFQ STRIDE}
mkdir -p sched_logs
for A in $ALGOS; do
    make clean >/dev/null 2>&1
    make build-sched_bench DEFS+="-DUSE_SCHED_$A" >/dev/null 2>&1 || { echo "build $A failed"; exit 1; }
    timeout --foreground 300 $QEMU_BIN -machine virt -nographic -bios default \
        -device loader,file=bin/ucore.img,addr=0x80200000 -icount shift=0,sleep=off < /dev/null 2>&1 \
        | tr -d '\r' | sed -n '/sched class/,/BENCH_DONE/p' > sched_logs/$A.log
    echo "$A: $(grep -c BENCH_DONE sched_logs/$A.log) done"
done
make clean >/dev/null 2>&1
python3 tools/sched_analyze.py $(for A in $ALGOS; do echo sched_logs/$A.log; done)
