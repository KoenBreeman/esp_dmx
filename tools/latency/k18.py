"""K17 trace record inventory and K18 main-loop counters; no wire-loss inference."""
import re
from collections import defaultdict, Counter


def parse(line):
    m = re.search(r'\b(K17HEAP|K18DMX|K17[ACEHISTV])(?::| #([0-9]+))\s+(.*)', line)
    if not m:
        return None
    kind, seq, payload = m.groups()
    d = dict(kind=kind, trace_seq=seq or '', payload=payload)
    for key, value in re.findall(r'\b(\w+)=([^\s]+)', payload):
        d['k17_' + key] = value
    if kind == 'K17E':
        d['trace_words'] = len(re.findall(r'\b[0-9a-fA-F]{16}\b', payload))
    return d


def report(events, table):
    groups = defaultdict(list)
    for e in events:
        if e['kind'].startswith(('K17','K18')):
            groups[e['source']].append(e)
    if not groups:
        return ''
    inventory, counters, heaps = [], [], []
    for source, rows in groups.items():
        inventory.extend([source,k,n] for k,n in sorted(Counter(e['kind'] for e in rows).items()))
        for kind, fields in [('K18DMX', ('up','seen','lost','unclear','events','maxdt')), ('K17HEAP', ('up','h8','min8','lb8','iram'))]:
            segments = []
            for e in rows:
                if e['kind'] != kind:
                    continue
                try:
                    v = tuple(int(e['k17_'+k]) for k in fields)
                except (KeyError, ValueError):
                    continue
                if not segments or v[0] <= segments[-1][-1][0] or (kind=='K18DMX' and any(a<b for a,b in zip(v[1:5],segments[-1][-1][1:5]))):
                    segments.append([])
                segments[-1].append(v)
            for i, seg in enumerate(segments,1):
                a,b=seg[0],seg[-1]
                if kind=='K18DMX':
                    counters.append([source,i,len(seg),(b[0]-a[0])/1000,*([b[j]-a[j] for j in range(1,5)] if len(seg)>1 else ['unknown']*4),max(v[5] for v in seg),'not measured'])
                else:
                    heaps.append([source,i,len(seg),min(v[1] for v in seg),min(v[2] for v in seg),min(v[3] for v in seg),min(v[4] for v in seg)])
    return ('<h2>K17/K18 record inventory</h2><p>Trace records retained verbatim; no cycle reconstruction or causal inference.</p>'+table(['File','Kind','Records'],inventory)
        + ('<h2>K18 main-loop observation</h2><p>Lost and unclear are gaps in observed frame numbers, not driver drops. Deltas between first and last sample; no cross-board alignment.</p>'+table(['File','Segment','Samples','Seconds','Seen delta','Lost label delta','Unclear delta','Gap events delta','Max check pause ms','Driver drops'],counters) if counters else '')
        + ('<h2>K17 heap samples</h2>'+table(['File','Segment','Samples','Min sampled free','Min since boot','Min largest block','Min IRAM'],heaps) if heaps else ''))


def trace_rows(events):
    """Decode snapshot words in capture order, without cross-core clock inference."""
    snapshots = {}
    calibrations = defaultdict(list)
    for e in events:
        if e["kind"] == "K17C":
            for c in (0,1):
                try:
                    t, cc, w = (int(e[f"k17_c{c}{k}"]) for k in ("t","c","w"))
                    if t > 0 and 0 <= cc < 2**32 and 0 <= w < 2**31:
                        calibrations[e["source"],c].append((t,cc,w))
                except (KeyError,ValueError):
                    pass
    output, checks = [], []
    names = {1:'task',2:'isr_enter',3:'isr_exit',4:'isr_sched',5:'priority',6:'mark',7:'xin',8:'xout'}
    for e in events:
        kind = e['kind']
        if kind not in ('K17H','K17E'):
            continue
        source = e['source']
        try:
            s = int(e['k17_s'])
            key = source,s
            if kind == 'K17H':
                if key in snapshots:
                    checks.append((source, f"L{e['line']} repeated trace snapshot {s}"))
                snapshots[key] = (e, [0,0], [None,None])
                continue
            c,i = int(e['k17_c']),int(e['k17_i'])
            if c not in (0,1) or key not in snapshots:
                raise ValueError('missing header or invalid core')
            h, offsets, previous = snapshots[key]
            if i != offsets[c]:
                checks.append((source,f"L{e['line']} trace snapshot {s} core {c} offset {i}, expected {offsets[c]}"))
            words = re.findall(r'\b[0-9a-fA-F]{16}\b',e['payload'])
            for j,word in enumerate(words):
                cycle, code = int(word[:8],16),int(word[8:],16)
                delta = (cycle-previous[c]) & 0xffffffff if previous[c] is not None and (j or i == offsets[c]) else ''
                anchor = h.get('k17_ccs'+str(c))
                relative = snapshot_relative_us(cycle, int(anchor), 240) if anchor and anchor.isdigit() else ''
                estimate, width = calibrated_time(cycle, h, c, calibrations[source,c])
                output.append([source,s,h.get('k17_n',''),c,i+j,cycle,delta,names.get(code>>28,'unknown'),code & 0xfffffff,word,relative,estimate,width])
                previous[c]=cycle
            offsets[c]=i+len(words)
        except (KeyError,ValueError) as exc:
            checks.append((source,f"L{e['line']} invalid trace: {exc}"))
    for (source,s),(h,offsets,_) in snapshots.items():
        for c in (0,1):
            if str(offsets[c]) != h.get('k17_n'+str(c)):
                checks.append((source,f"trace snapshot {s} core {c}: {offsets[c]} words, expected {h.get('k17_n'+str(c))}"))
    return output,checks


def signed_cycle_delta(cycle, reference):
    """Signed modular difference, valid within half a counter period."""
    return ((cycle - reference + (1 << 31)) & 0xffffffff) - (1 << 31)


def snapshot_relative_us(cycle, anchor_cycle, mhz):
    """Per-core relative time only; does not synchronize different cores."""
    if mhz <= 0:
        raise ValueError('CPU frequency must be positive')
    return signed_cycle_delta(cycle, anchor_cycle) / mhz


def calibrated_time(cycle, header, core, calibrations):
    """Use snapshot anchor to disambiguate wraps; reject distant calibration.
    Width is calibration sampling width only, not a total error bound.
    """
    try:
        ts = int(header['k17_ts'])
        anchor = int(header['k17_ccs'+str(core)])
    except (KeyError, ValueError):
        return '', ''
    if not calibrations:
        return '', ''
    t, cc, w = min(calibrations, key=lambda x: abs(x[0]-ts))
    if abs(t-ts) > 90_000_000:
        return '', ''
    period = 2**32 / 240
    raw = t + signed_cycle_delta(anchor, cc)/240
    anchor_time = raw + round((ts-raw)/period)*period
    if abs(anchor_time-ts) > 100_000:
        return '', ''
    return round(anchor_time + signed_cycle_delta(cycle,anchor)/240,3), round(w/240,3)


def task_intervals(trace):
    """Observed switch-to-switch spans, inclusive of interrupts, never CPU runtime.
    Break continuity at missing indices or time reversals; do not extrapolate tails.
    """
    previous, active, result = {}, {}, []
    for r in trace:
        key = tuple(r[:4])
        p = previous.get(key)
        t = r[10]
        if p is None or r[4] != p[4]+1 or t == '' or p[10] == '' or t < p[10]:
            active.pop(key, None)
        previous[key] = r
        if r[7] != 'task' or t == '':
            continue
        old = active.get(key)
        if old is not None:
            result.append(list(key)+[old[4],r[4],old[8]&0xfffff,(old[8]>>20)&31,old[10],t,round(t-old[10],3)])
        active[key] = r
    return result


def interrupt_intervals(trace):
    """Pair observed nested ISR entries/exits within contiguous core snapshots."""
    previous, stacks, result = {}, {}, []
    for r in trace:
        key = tuple(r[:4])
        p = previous.get(key)
        t = r[10]
        stack = stacks.setdefault(key, [])
        if p is None or r[4] != p[4]+1 or t == '' or p[10] == '' or t < p[10]:
            stack.clear()
        previous[key] = r
        if t == '':
            continue
        if r[7] == 'isr_enter':
            stack.append(r)
        elif r[7] in ('isr_exit', 'isr_sched') and stack:
            old = stack.pop()
            result.append(list(key)+[old[4],r[4],old[8]&255,len(stack)+1,old[10],t,round(t-old[10],3),r[7]])
    return result


def combined_intervals(trace):
    """Subtract union of observed ISR spans, not inferred CPU runtime.
    Unmatched ISR boundaries make the affected snapshot/core uncertain.
    """
    tasks = task_intervals(trace)
    irqs = interrupt_intervals(trace)
    by_key = defaultdict(list)
    for r in irqs:
        by_key[tuple(r[:4])].append(r)
    matched = {(tuple(r[:4]), i) for r in irqs for i in r[4:6]}
    uncertain = {tuple(r[:4]) for r in trace if r[7] in ('isr_enter','isr_exit','isr_sched') and (tuple(r[:4]),r[4]) not in matched}
    result = []
    for r in tasks:
        key = tuple(r[:4]); a,b = r[8:10]
        pieces = sorted((max(a,x[8]),min(b,x[9])) for x in by_key[key] if x[8]<b and x[9]>a)
        total = 0; end = a
        for lo,hi in pieces:
            total += max(0,hi-max(lo,end)); end = max(end,hi)
        result.append(r+[round(total,3), '' if key in uncertain else round(max(0,b-a-total),3), 'unmatched ISR boundary' if key in uncertain else 'observed spans only'])
    return result
