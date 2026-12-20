#!/usr/bin/env python3
"""汇总 sched_bench 在各调度算法下的 QEMU 输出。
用法: python3 tools/sched_analyze.py logs/FIFO.log logs/SJF.log ...   (文件名即算法名)
指标（时间单位 ms，时钟分辨率 10ms）:
  场景 A：平均周转时间 / 平均等待时间 / 平均响应时间 / 总完成时间(makespan)
          周转 = 完成 - 提交；等待 = 周转 - 纯运行时间(用校准值 units*cal 估计)；响应 = 首次开始工作 - 提交
  场景 B：交互作业平均 yield 延迟、最大 yield 延迟、交互作业平均完成时间、CPU 密集作业平均完成时间
"""
import re, sys, os

def parse(path):
    d = {'A': [], 'BH': [], 'BI': []}
    for line in open(path, errors='ignore'):
        t = line.split()
        if not t: continue
        try:
            if t[0] == 'CAL10': d['cal10'] = int(t[1])
            elif t[0] == 'A_T0': d['a0'] = int(t[1])
            elif t[0] == 'B_T0': d['b0'] = int(t[1])
            elif t[0] == 'A' and len(t) == 5: d['A'].append(list(map(int, t[1:])))
            elif t[0] == 'BH' and len(t) == 4: d['BH'].append(list(map(int, t[1:])))
            elif t[0] == 'BI' and len(t) == 6: d['BI'].append(list(map(int, t[1:])))
        except ValueError:
            pass
    return d

def avg(x): return sum(x) / len(x) if x else float('nan')

def main(files):
    rows = []
    for f in files:
        name = os.path.splitext(os.path.basename(f))[0]
        d = parse(f)
        ok = len(d['A']) == 5 and len(d['BH']) == 2 and len(d['BI']) == 3 and 'cal10' in d
        if not ok:
            print(f'[warn] {name}: 数据不完整（输出可能被交错或超时），请重跑', file=sys.stderr)
            continue
        cal = d['cal10'] / 10.0           # ms / 工作单位
        a0 = d['a0']
        ta = [fin - a0 for _, u, st, fin in d['A']]
        wa = [(fin - a0) - u * cal for _, u, st, fin in d['A']]
        ra = [st - a0 for _, u, st, fin in d['A']]
        mk = max(fin for *_, fin in d['A']) - a0
        b0 = d['b0']
        lat = avg([tot / 10.0 for _, tot, mx, st, fin in d['BI']])
        mxl = max(mx for _, tot, mx, st, fin in d['BI'])
        ic = avg([fin - b0 for *_, fin in d['BI']])
        hc = avg([fin - b0 for _, st, fin in d['BH']])
        bm = max([fin for *_, fin in d['BI']] + [fin for *_, fin in d['BH']]) - b0
        order = ' '.join(str(i) for i, *_ in sorted(d['A'], key=lambda r: r[3]))
        rows.append((name, avg(ta), avg(wa), avg(ra), mk, lat, mxl, ic, hc, bm, order))
    hdr = ['算法', 'A:平均周转', 'A:平均等待', 'A:平均响应', 'A:总时长', 'B:交互平均延迟', 'B:交互最大延迟', 'B:交互平均完成', 'B:密集平均完成', 'B:总时长', 'A完成顺序(作业号)']
    print('| ' + ' | '.join(hdr) + ' |')
    print('|' + '---|' * len(hdr))
    for r in rows:
        print('| ' + ' | '.join([r[0]] + [f'{v:.0f}' if isinstance(v, float) else str(v) for v in r[1:-1]] + [r[-1]]) + ' |')

if __name__ == '__main__':
    main(sys.argv[1:])
