"""Parse Fix21 meter records and isolate contiguous observed runs."""
import re
import hashlib
from datetime import date, datetime, time, timedelta

ANSI = re.compile(r'\x1b\[[0-?]*[ -/]*[@-~]')
METER = re.compile(r'F21 run=(\S+) build=(\S+) cfg=(\S+) phase=(\S+) seq=(\d+) up=(\d+) target=(\d+) heap=(\d+) min=(\d+)')
RDM = re.compile(r'RDMCTL (GET|SET|SETSAME|SETALLREP|PERSIST) (.*?): ret=(-?\d+) (ACK_TIMER|ACK_OVERFLOW|ACK|NACK|NONE)(?=\W|$)(.*)')
SUMMARY = re.compile(r'RDMCTL SUMMARY round (\d+): (.*)')
STREAM = re.compile(r'RDMCTL STREAM frames=(\d+) uptime (\d+) ms heap=(\d+)')


def read(path):
    rows, checks = [], []
    current = None
    segment = 0
    previous = None
    last_stream = None
    digest = hashlib.sha256()
    match = re.search(r"(\d{4}-\d{2}-\d{2})", path.name)
    day = date.fromisoformat(match[1]) if match else None
    last_clock = None
    with path.open('rb') as f:
        for number, raw in enumerate(f, 1):
            digest.update(raw)
            line = ANSI.sub('', raw.decode('utf-8', errors='replace'))
            first = len(rows)
            stamp = re.match(r"^\[(\d{2}:\d{2}:\d{2}(?:\.\d{1,6})?)\]", line)
            if stamp:
                clock = time.fromisoformat(stamp[1])
                if last_clock is not None and clock < last_clock:
                    if last_clock.hour >= 23 and clock.hour == 0 and day is not None:
                        day += timedelta(days=1)
                    else:
                        checks.append((number, 'Capture clock reversal; association suspended'))
                        current, previous, last_stream = None, None, None
                last_clock = clock
            m = METER.search(line)
            if m:
                run, build, cfg, phase = m.groups()[:4]
                seq, up, target, heap, minimum = map(int, m.groups()[4:])
                identity = (run, build, cfg, phase, target)
                if identity != current or (previous and (seq < previous[0] or up < previous[1])):
                    segment += 1
                    current, previous, last_stream = identity, None, None
                if previous and seq == previous[0]:
                    checks.append((number, 'Repeated meter sequence; skipped'))
                    continue
                if previous and seq != previous[0] + 1:
                    checks.append((number, 'Meter sequence gap'))
                previous = (seq, up)
                rows.append(dict(line=number, segment=segment, kind='F21', run=run, build=build, cfg=cfg, phase=phase, target=target, seq=seq, up_s=up, heap=heap, min_heap=minimum))
            elif current and (m := STREAM.search(line)):
                frames, ms, heap = map(int, m.groups())
                if (last_stream and (frames < last_stream[0] or ms <= last_stream[1])) or ms < previous[1]*1000-2000:
                    checks.append((number, 'Stream clock/counter discontinuity; association suspended until next meter'))
                    current, previous, last_stream = None, None, None
                    continue
                run, build, cfg, phase, target = current
                rows.append(dict(line=number, segment=segment, kind='STREAM', run=run, build=build, cfg=cfg, phase=phase, target=target, frames=frames, up_ms=ms, heap=heap))
                last_stream = (frames, ms)
            elif current and (m := RDM.search(line)):
                op, description, ret, result, detail = m.groups()
                run, build, cfg, phase, target = current
                row = dict(line=number, segment=segment, kind='RDMCTL', run=run, build=build, cfg=cfg, phase=phase, target=target, operation=op, description=description, ret=int(ret), result=result)
                for key, pattern in [('pid', r'pid=(0x[0-9a-fA-F]+)'), ('sub', r'\bsub (\d+)'), ('reason', r'reason=(0x[0-9a-fA-F]+)'), ('sub_device_count', r'sub_device_count=(\d+)')]:
                    match = re.search(pattern, description + ' ' + detail)
                    if match:
                        row[key] = match.group(1)
                rows.append(row)
            elif current and (m := re.search(r'RDMCTL (FAIL) (.+)', line)):
                run, build, cfg, phase, target = current
                rows.append(dict(line=number, segment=segment, kind='RDMCTL_FAIL', run=run, build=build, cfg=cfg, phase=phase, target=target, description=m[2].strip()))
            elif current and (m := re.search(r'RDMCTL ((?:DISC branch|DISC mute|DIAG \d+).*?)(?::| ->) (ACK|NONE|NACK)(?=\W|$)', line)):
                run, build, cfg, phase, target = current
                rows.append(dict(line=number, segment=segment, kind='RDMCTL_DISC', run=run, build=build, cfg=cfg, phase=phase, target=target, description=m[1], result=m[2]))
            elif current and (m := SUMMARY.search(line)):
                run, build, cfg, phase, target = current
                row = dict(line=number, segment=segment, kind='RDMCTL_SUMMARY', run=run, build=build, cfg=cfg, phase=phase, target=target, round=int(m[1]))
                row.update({k:int(v) for k,v in re.findall(r'(\w+)=(\d+)', m[2])})
                rows.append(row)
            if len(rows) > first:
                stamp = re.match(r"^\[(\d{2}:\d{2}:\d{2}(?:\.\d{1,6})?)\]", line)
                if stamp:
                    rows[-1]["log_time"] = stamp[1]
                    if day is not None:
                        rows[-1]["log_datetime"] = datetime.combine(day, clock).isoformat()
    return rows, checks, digest.hexdigest()


def rdm_report(events):
    """Observed replies and completed-round snapshots, never pooled."""
    from collections import defaultdict, Counter
    groups = defaultdict(list)
    for row in events:
        if row['kind'] in ('RDMCTL', 'RDMCTL_SUMMARY'):
            groups[(row['source'], row['segment'], row['run'])].append(row)
    replies, rounds = [], []
    for key, rows in groups.items():
        ops = defaultdict(Counter)
        for row in rows:
            if row['kind'] == 'RDMCTL':
                ops[row['operation']][row['result']] += 1
            else:
                rounds.append([*key, row['round'], *[row.get(k, '') for k in ('checks','fail','requests','noresp','total_req','total_noresp')]])
        for op, counts in sorted(ops.items()):
            replies.append([*key, op, *[counts[k] for k in ('ACK','NACK','NONE','ACK_TIMER','ACK_OVERFLOW')]])
    return replies, rounds


def outcome_report(events):
    """Separate functional checks, discovery silence and directed observations."""
    from collections import defaultdict, Counter
    groups = defaultdict(Counter)
    for row in events:
        kind = row['kind']
        if kind not in ('RDMCTL', 'RDMCTL_DISC', 'RDMCTL_FAIL'):
            continue
        counts = groups[(row['source'], row['segment'], row['run'])]
        if kind == 'RDMCTL_FAIL':
            counts['functional_fail'] += 1
        elif kind == 'RDMCTL_DISC':
            counts['discovery_' + row['result']] += 1
        elif row['result'] == 'NONE':
            counts['directed_none'] += 1
        else:
            counts['directed_reply'] += 1
    return [[*key, *[c[k] for k in ('directed_reply','directed_none','discovery_ACK','discovery_NONE','discovery_NACK','functional_fail')]] for key,c in groups.items()]


def windows(events):
    """Uptime-based target split; do not infer missing boundary samples."""
    from collections import defaultdict
    groups = defaultdict(list)
    for r in events:
        if r['kind'] in ('F21', 'STREAM'):
            groups[(r['source'], r['segment'], r['run'])].append(r)
    result = []
    for key, rows in groups.items():
        meters = [r for r in rows if r['kind'] == 'F21']
        if not meters:
            continue
        target = meters[0]['target']
        for name, inside in [('planned uptime', lambda ms: ms <= target*1000),
                             ('extended uptime', lambda ms: ms > target*1000)]:
            m = [r for r in meters if inside(r['up_s']*1000)]
            s = [r for r in rows if r['kind']=='STREAM' and inside(r['up_ms'])]
            if not m and not s:
                continue
            fps = ''
            if len(s)>1 and s[-1]['up_ms']>s[0]['up_ms']:
                fps = round(1000*(s[-1]['frames']-s[0]['frames'])/(s[-1]['up_ms']-s[0]['up_ms']),3)
            result.append([*key,name,target,m[0]['up_s'] if m else '',m[-1]['up_s'] if m else '',len(m),min((r['heap'] for r in m),default=''),len(s),fps])
    return result


def cumulative_report(events):
    """Check adjacent snapshots; gaps are aggregates, never invented rounds."""
    previous = {}
    result = []
    fields = ('checks', 'fail', 'requests', 'noresp')
    totals = ('total_checks', 'total_fail', 'total_req', 'total_noresp')
    for row in events:
        if row['kind'] != 'RDMCTL_SUMMARY':
            continue
        key = (row['source'], row['segment'], row['run'])
        old = previous.get(key)
        previous[key] = row
        if not all(k in row for k in fields + totals):
            result.append([*key, row['round'], '', '', '', '', '', 'Incomplete counters'])
            continue
        if old is None:
            delta = [row[k] for k in totals]
            span = row['round']
        elif all(k in old for k in totals):
            delta = [row[k]-old[k] for k in totals]
            span = row['round']-old['round']
        else:
            result.append([*key, row['round'], '', '', '', '', '', 'Previous counters incomplete'])
            continue
        local = [row[k] for k in fields]
        if span < 1 or any(d < v for d,v in zip(delta, local)) or delta[1]>delta[0] or delta[3]>delta[2] or local[1]>local[0] or local[3]>local[2]:
            status = 'Counter inconsistency'
        elif span == 1:
            status = 'OK' if delta == local else 'Counter mismatch'
        else:
            status = 'Gap: aggregate only'
        result.append([*key, row['round'], span, *delta, status])
    return result


def detail_report(events):
    """Count observed NACK reasons and literal FAIL descriptions separately."""
    from collections import Counter
    nack, fail = Counter(), Counter()
    for r in events:
        key = (r['source'], r['segment'], r['run']) if r['kind'] in ('RDMCTL', 'RDMCTL_FAIL') else None
        if r['kind'] == 'RDMCTL' and r['result'] == 'NACK':
            nack[(*key, r['operation'], r.get('pid', '').lower(), r.get('reason', 'unknown').lower())] += 1
        elif r['kind'] == 'RDMCTL_FAIL':
            fail[(*key, r['description'])] += 1
    return ([list(k)+[v] for k,v in sorted(nack.items())],
            [list(k)+[v] for k,v in sorted(fail.items())])


def official_windows(events, start, end):
    """Explicit same-day capture-clock window; never align device uptimes."""
    from datetime import time
    from collections import defaultdict, Counter
    def seconds(value):
        t = time.fromisoformat(value)
        if t.tzinfo is not None:
            raise ValueError('Use local capture clock without timezone')
        return t.hour*3600+t.minute*60+t.second+t.microsecond/1e6
    dated = 'T' in start or 'T' in end
    def parse(value):
        if not dated:
            return seconds(value)
        t = datetime.fromisoformat(value)
        if t.tzinfo is not None:
            raise ValueError('Use local capture clock without timezone')
        return t
    lo, hi = parse(start), parse(end)
    field = 'log_datetime' if dated else 'log_time'
    if hi <= lo:
        raise ValueError('Official window must end after start on the same day')
    groups = defaultdict(list)
    for r in events:
        if 'segment' in r and 'run' in r:
            groups[(r['source'],r['segment'],r['run'])].append(r)
    result = []
    for key, rows in groups.items():
        bins = defaultdict(list)
        previous = None
        for r in rows:
            if field not in r:
                bins['untimed'].append(r)
                continue
            t = parse(r[field])
            if previous is not None and t < previous:
                raise ValueError('Capture clock moved backwards within run: '+str(key))
            previous = t
            bins['startup' if t < lo else 'official' if t < hi else 'extended'].append(r)
        for name in ('startup','official','extended','untimed'):
            subset = bins[name]
            if not subset:
                continue
            counts = Counter(r['result'] for r in subset if r['kind']=='RDMCTL')
            meters = [r for r in subset if r['kind']=='F21']
            streams = [r for r in subset if r['kind']=='STREAM']
            fps = ''
            if len(streams)>1 and streams[-1]['up_ms']>streams[0]['up_ms']:
                fps = round(1000*(streams[-1]['frames']-streams[0]['frames'])/(streams[-1]['up_ms']-streams[0]['up_ms']),3)
            result.append([*key,name,subset[0].get(field,''),subset[-1].get(field,''),len(meters),min((r['heap'] for r in meters),default=''),len(streams),fps,sum(counts.values())-counts['NONE'],counts['NONE']])
    return result
