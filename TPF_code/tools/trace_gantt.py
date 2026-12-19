#!/usr/bin/env python3
"""
trace_gantt.py - Gantt chart of the execution trace of the TPF (G2, iteration 6).

The console command "traza" dumps the events recorded by the firmware
(context switches, ISR entry/exit, OS ticks, DMA transfers, flash commands,
sleep periods, application marks) between the lines
    -----BEGIN TPF TRACE-----   and   -----END TPF TRACE-----
This script reads that text (a saved terminal log, or directly the serial
port), rebuilds who used the CPU and when, and draws one row per task, per
interrupt, the DMA channel, the flash and the sleeping core.

    python trace_gantt.py log.txt                    -> log.png + summary
    python trace_gantt.py log.txt -o traza.svg --desde 10 --hasta 60
    python trace_gantt.py --puerto COM5 --cmd "traza 300"        (needs pyserial)
    python trace_gantt.py --puerto /dev/ttyACM0 --cmd "traza 2000 tarjeta lite"

Needs matplotlib (pip install matplotlib; pyserial for --puerto).
"""
import argparse
import re
import sys

TR_TASK, TR_ISR_IN, TR_ISR_OUT, TR_TICK, TR_DMA_ON, TR_DMA_OFF, TR_FLASH_ON, TR_FLASH_OFF, \
    TR_SLEEP, TR_WAKE, TR_MARK = range(1, 12)

# Colors by kind of row (fixed order, colorblind-friendly)
COLORS = {'task': '#0072B2', 'isr': '#E69F00', 'dma': '#009E73', 'flash': '#CC79A7',
          'sleep': '#9AA0A6', 'tick': '#56B4E9', 'mark': '#D55E00'}
KIND_LABEL = {'task': 'tarea', 'isr': 'interrupcion', 'dma': 'DMA', 'flash': 'flash (FTFE)',
              'sleep': 'CPU dormida (WFI)', 'tick': 'tick del OS'}


# ----------------------------------------------------------------------------- input
def read_dump(text):
    """Header and events of the LAST trace in the text."""
    start = text.rfind('-----BEGIN TPF TRACE-----')
    end = text.find('-----END TPF TRACE-----', start)
    if start < 0 or end < 0:
        raise SystemExit('no complete trace (BEGIN/END) in the input')
    hdr = {'hz': 50_000_000, 'flags': 0, 'tasks': {}, 'irqs': {}, 'marks': {}}
    events = []
    for line in text[start:end].splitlines()[1:]:
        line = line.strip()
        if not line:
            continue
        if re.fullmatch(r'[0-9a-fA-F]{16}', line):
            events.append((int(line[0:8], 16), int(line[8:10], 16), int(line[10:12], 16), int(line[12:16], 16)))
            continue
        key, _, rest = line.partition(' ')
        if key in ('hz', 'flags', 'events'):
            hdr[key] = int(rest)
        elif key in ('tasks', 'irqs', 'marks'):
            for item in rest.split():
                k, _, v = item.partition('=')
                hdr[key][int(k)] = v
    return hdr, events


def read_serial(port, cmd, baud=115200, timeout_s=120):
    import serial                                  # pyserial
    with serial.Serial(port, baud, timeout=0.5) as s:
        s.write((cmd + '\r').encode())
        buf = b''
        import time
        t0 = time.time()
        while time.time() - t0 < timeout_s:
            buf += s.read(4096)
            if b'-----END TPF TRACE-----' in buf:
                break
        return buf.decode('latin-1')


# ----------------------------------------------------------------------------- model
def build(hdr, events):
    """Intervals [(row, t0, t1)] in microseconds since the first event, marks, ticks."""
    if not events:
        raise SystemExit('the trace has no events')
    hz = hdr['hz']
    base = events[0][0]
    t_ext = 0
    last = base
    times = []
    for ts, *_ in events:                          # unwrap the 32-bit counter
        t_ext += (ts - last) & 0xFFFFFFFF
        last = ts
        times.append(t_ext * 1e6 / hz)
    t_end = times[-1]

    rows = {}                                      # name -> kind
    spans = []
    marks, ticks = [], []

    def task_row(i):
        name = hdr['tasks'].get(i, 'tarea %d' % i)
        rows.setdefault(name, 'task')
        return name

    def isr_row(e):
        name = '%s (%d)' % (hdr['irqs'].get(e, 'IRQ'), e)
        rows.setdefault(name, 'isr')
        return name

    cur_task, task_t0 = None, None
    isr_stack = []                                 # [(row, t0)]
    dma_on, flash_on, sleep_on = {}, None, None
    # time not spent in ISRs is attributed to the running task
    for (ts, typ, ident, arg), t in zip(events, times):
        if typ == TR_TASK:
            if cur_task is not None and not isr_stack and task_t0 is not None:
                spans.append((task_row(cur_task), task_t0, t))
            cur_task, task_t0 = ident, t
        elif typ == TR_ISR_IN:
            if not isr_stack and cur_task is not None and task_t0 is not None:
                spans.append((task_row(cur_task), task_t0, t))
            if isr_stack:                          # nested: close the outer slice
                r, t0 = isr_stack[-1]
                spans.append((r, t0, t))
            isr_stack.append((isr_row(ident), t))
        elif typ == TR_ISR_OUT:
            if isr_stack:
                r, t0 = isr_stack.pop()
                spans.append((r, t0, t))
                if isr_stack:
                    isr_stack[-1] = (isr_stack[-1][0], t)
                else:
                    task_t0 = t
        elif typ == TR_TICK:
            ticks.append(t)
        elif typ == TR_DMA_ON:
            dma_on[ident] = t
        elif typ == TR_DMA_OFF:
            if ident in dma_on:
                name = 'DMA canal %d' % ident
                rows.setdefault(name, 'dma')
                spans.append((name, dma_on.pop(ident), t))
        elif typ == TR_FLASH_ON:
            flash_on = t
        elif typ == TR_FLASH_OFF:
            if flash_on is not None:
                rows.setdefault('Flash (FTFE)', 'flash')
                spans.append(('Flash (FTFE)', flash_on, t))
                flash_on = None
        elif typ == TR_SLEEP:
            sleep_on = t
        elif typ == TR_WAKE:
            if sleep_on is not None:
                rows.setdefault('CPU dormida (WFI)', 'sleep')
                spans.append(('CPU dormida (WFI)', sleep_on, t))
                sleep_on = None
        elif typ == TR_MARK:
            marks.append((t, hdr['marks'].get(ident, 'marca %d' % ident), arg))
    if cur_task is not None and not isr_stack and task_t0 is not None:
        spans.append((task_row(cur_task), task_t0, t_end))
    return rows, spans, marks, ticks, t_end


def summary(rows, spans, t_end, ticks):
    tot = {}
    cnt = {}
    mx = {}
    for r, a, b in spans:
        tot[r] = tot.get(r, 0) + (b - a)
        cnt[r] = cnt.get(r, 0) + 1
        mx[r] = max(mx.get(r, 0), b - a)
    lines = ['Traza de %.1f ms, %d ticks del OS' % (t_end / 1000, len(ticks)),
             '%-26s %-18s %9s %7s %10s %10s' % ('fila', 'tipo', 'total us', '%', 'veces', 'max us')]
    short = {'sleep': 'bajo consumo'}
    for r in order_rows(rows):
        lines.append('%-26s %-18s %9.0f %6.2f%% %10d %10.1f' % (r, short.get(rows[r], KIND_LABEL[rows[r]]), tot.get(r, 0),
                     100 * tot.get(r, 0) / t_end if t_end else 0, cnt.get(r, 0), mx.get(r, 0)))
    return '\n'.join(lines)


def order_rows(rows):
    kind_order = {'task': 0, 'isr': 1, 'dma': 2, 'flash': 3, 'sleep': 4}
    # by priority: tick 1, start/monitor 2, App 3, Vis 4, Console 5, timer/stat 11, idle 31
    task_order = ['Tick', 'Start', 'Monitor', 'App', 'Vis', 'Consola', 'Timer', 'Stat', 'Idle']
    def key(r):
        k = rows[r]
        if k == 'task':
            return (0, task_order.index(r) if r in task_order else 50, r)
        return (kind_order[k], 0, r)
    return sorted(rows, key=key)


# ----------------------------------------------------------------------------- drawing
def draw(rows, spans, marks, ticks, t_end, out, t_from=None, t_to=None, title=None):
    import matplotlib
    matplotlib.use('Agg')
    import matplotlib.pyplot as plt
    from matplotlib.patches import Patch

    t0 = (t_from or 0) * 1000
    t1 = (t_to * 1000) if t_to is not None else t_end
    names = order_rows(rows)
    y = {n: i for i, n in enumerate(names)}
    h = 0.6
    fig_h = 1.2 + 0.32 * (len(names) + 1)
    fig, ax = plt.subplots(figsize=(13, fig_h), dpi=130)

    # A span shorter than ~1 pixel would disappear: it is drawn 1 pixel wide
    # (the table above has the real times).
    min_w = max(0.3, (t1 - t0) / 1400.0)
    by_row = {}
    for r, a, b in spans:
        if b < t0 or a > t1:
            continue
        by_row.setdefault(r, []).append((a / 1000, max(b - a, min_w) / 1000))   # ms
    for r, segs in by_row.items():
        ax.broken_barh(segs, (y[r] - h / 2, h), facecolors=COLORS[rows[r]], edgecolor='none')

    tick_y = len(names)
    tk = [t / 1000 for t in ticks if t0 <= t <= t1]
    if tk:
        ax.vlines(tk, tick_y - 0.3, tick_y + 0.3, color=COLORS['tick'], linewidth=0.6)
    for t, label, arg in marks:
        if t0 <= t <= t1:
            ax.axvline(t / 1000, color=COLORS['mark'], linewidth=0.8, linestyle='--', alpha=0.8)
            ax.text(t / 1000, -0.9, ' ' + label, rotation=90, va='top', ha='left', fontsize=7,
                    color=COLORS['mark'])

    ax.set_yticks(list(range(len(names))) + [tick_y])
    ax.set_yticklabels(names + ['tick (SysTick)'], fontsize=8)
    ax.set_ylim(len(names) + 0.8, -1.6 if marks else -0.8)
    ax.set_xlim(t0 / 1000, t1 / 1000)
    ax.set_xlabel('tiempo (ms)')
    ax.grid(axis='x', color='#E3E3E3', linewidth=0.6)
    ax.set_axisbelow(True)
    for s in ('top', 'right'):
        ax.spines[s].set_visible(False)
    kinds = [k for k in ('task', 'isr', 'dma', 'flash', 'sleep') if k in rows.values()]
    ax.legend(handles=[Patch(color=COLORS[k], label=KIND_LABEL[k]) for k in kinds],
              loc='upper right', fontsize=7, frameon=False, ncol=len(kinds), bbox_to_anchor=(1, 1.08))
    ax.set_title(title or 'TPF G2 - traza de ejecucion (uC/OS-III, FRDM-K64F)', fontsize=10, loc='left')
    fig.tight_layout()
    fig.savefig(out)
    plt.close(fig)


def main(argv):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('log', nargs='?', help='terminal log with the trace dump')
    ap.add_argument('-o', '--out', help='image (.png, .svg, .pdf); default: <log>.png')
    ap.add_argument('--desde', type=float, help='start of the window (ms)')
    ap.add_argument('--hasta', type=float, help='end of the window (ms)')
    ap.add_argument('--puerto', help='serial port: send --cmd and read the dump')
    ap.add_argument('--cmd', default='traza 300', help='console command (with --puerto)')
    ap.add_argument('--titulo', help='title of the chart')
    a = ap.parse_args(argv)

    if a.puerto:
        text = read_serial(a.puerto, a.cmd)
        log_name = 'traza.txt'
        open(log_name, 'w').write(text)
    elif a.log:
        text = open(a.log, encoding='latin-1').read()
        log_name = a.log
    else:
        ap.print_help()
        return 2

    hdr, events = read_dump(text)
    rows, spans, marks, ticks, t_end = build(hdr, events)
    print(summary(rows, spans, t_end, ticks))
    out = a.out or (log_name.rsplit('.', 1)[0] + '.png')
    draw(rows, spans, marks, ticks, t_end, out, a.desde, a.hasta, a.titulo)
    print('grafico: %s' % out)
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
