#!/usr/bin/env python3
"""
stack_usage.py - worst-case stack of each task, from what GCC reports.

Compile with  -fstack-usage -fcallgraph-info=su  (MCUXpresso: Properties >
C/C++ Build > Settings > MCU C Compiler > Miscellaneous > Other flags).
GCC then writes, next to every .o, a .ci file with the call graph and the
stack frame of every function. This script reads them all, follows the calls
from each task function and adds the frames along the deepest path.

    python3 stack_usage.py Debug/source            (the folder with the .ci)
    python3 stack_usage.py Debug/source --tareas App_Task Vis_Task

Limits (said in the output too):
  - calls through function pointers are not in the graph;
  - functions without a .ci (newlib, assembler) count as 0 bytes;
  - recursion is reported and cut.
To the result the script adds what is not a C frame: the exception frame
that the hardware pushes on the task stack when an interrupt arrives
(26 words with the FPU in use) and the context that uC/OS-III saves on a
task switch (R4-R11, 8 words, plus S16-S31 if the task used the FPU).
"""
import argparse
import glob
import os
import re
import sys

DEFAULT_TASKS = {
    'App_Task': ('App', 1024),
    'Vis_Task': ('Vis', 512),
    'Console_Task': ('Consola', 768),
    'Monitor_Task': ('Monitor', 384),
    'TaskStart': ('Arranque', 512),
}
EXC_FRAME = 26 * 4          # R0-R3, R12, LR, PC, xPSR + S0-S15, FPSCR, reserved
OS_CONTEXT = (8 + 16) * 4   # R4-R11 + S16-S31 (EXC_RETURN with the FPU)

NODE = re.compile(r'node: \{ title: "([^"]+)" label: "([^"]*)"')
EDGE = re.compile(r'edge: \{ sourcename: "([^"]+)" targetname: "([^"]+)"')
SIZE = re.compile(r'\\n(\d+) bytes \((static|dynamic[^)]*)\)')


def load(folder):
    frames, kinds, calls = {}, {}, {}
    for ci in glob.glob(os.path.join(folder, '**', '*.ci'), recursive=True):
        for line in open(ci, errors='replace'):
            m = NODE.search(line)
            if m:
                s = SIZE.search(m.group(2))
                if s:
                    frames[m.group(1)] = int(s.group(1))
                    kinds[m.group(1)] = s.group(2)
                continue
            m = EDGE.search(line)
            if m:
                calls.setdefault(m.group(1), set()).add(m.group(2))
    return frames, kinds, calls


def short(name):
    return name.rsplit(':', 1)[-1]


def worst(fn, frames, calls, memo, path, notes):
    if fn in memo:
        return memo[fn]
    if fn in path:
        notes.add('recursion: ' + ' -> '.join(short(x) for x in path[path.index(fn):] + [fn]))
        return 0, []
    path.append(fn)
    best, chain = 0, []
    for callee in calls.get(fn, ()):
        d, c = worst(callee, frames, calls, memo, path, notes)
        if d > best:
            best, chain = d, c
    path.pop()
    own = frames.get(fn, 0)
    if fn not in frames and fn not in calls:
        notes.add('no data: ' + short(fn))
    memo[fn] = (own + best, [(fn, own)] + chain)
    return memo[fn]


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('carpeta', help='folder with the .ci files (searched recursively)')
    ap.add_argument('--tareas', nargs='*', help='task functions (default: the TPF tasks)')
    ap.add_argument('--camino', action='store_true', help='print the deepest path of each task')
    a = ap.parse_args()
    frames, kinds, calls = load(a.carpeta)
    if not frames:
        sys.exit('no .ci files with stack data in %s (compile with -fstack-usage -fcallgraph-info=su)' % a.carpeta)
    tasks = {t: DEFAULT_TASKS.get(t, (t, 0)) for t in a.tareas} if a.tareas else DEFAULT_TASKS
    memo, notes = {}, set()
    print('%-10s %-14s %8s %8s %8s %8s' % ('tarea', 'funcion', 'C', '+marcos', 'pila', 'margen'))
    for fn, (label, words) in tasks.items():
        cand = [k for k in set(frames) | set(calls) if short(k) == fn]
        if not cand:
            print('%-10s %-14s   (not found)' % (label, fn))
            continue
        d, chain = max((worst(c, frames, calls, memo, [], notes) for c in cand), key=lambda x: x[0])
        total = d + EXC_FRAME + OS_CONTEXT
        size = words * 4
        print('%-10s %-14s %8d %8d %8d %7.0f%%' % (label, fn, d, total, size, 100.0 * (size - total) / size if size else 0))
        if a.camino:
            for f, own in chain:
                dyn = '' if kinds.get(f, 'static') == 'static' else '  (' + kinds[f] + ')'
                print('             %6d  %s%s' % (own, short(f), dyn))
    dyn = sorted(short(f) for f, k in kinds.items() if k != 'static')
    if dyn:
        print('\nframes that are not fixed (alloca/VLA): ' + ', '.join(dyn))
    if notes:
        print('\nnotes: calls through pointers are not followed')
        for n in sorted(notes)[:12]:
            print('  ' + n)
        if len(notes) > 12:
            print('  ... (%d more)' % (len(notes) - 12))
    print('\n+marcos = C + %d (exception frame with FPU) + %d (uC/OS-III context with FPU)' % (EXC_FRAME, OS_CONTEXT))


if __name__ == '__main__':
    main()
