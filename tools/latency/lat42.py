"""Observed outcomes, not inferred wire losses. Keep parser families separate."""
from collections import Counter, defaultdict
import re
import math
from lat41 import histogram_stats

GROUP = ['source', 'segment', 'legacy_epoch', 'build', 'variant']
STAGES = ['task_us', 'mutex_at_us', 'start_us', 'ready_us', 'back_us', 'si', 's1', 's2', 'sf', 'so', 'wt', 'nv', 'ri', 'rf', 'sc', 'sq']
OUTPUTS = ['response_outcomes.csv', 'response_failures.csv', 'deadline_events.csv', 'controller_outcomes.csv', 'comparison_exclusions.csv']


def basic_tables(events):
    outcomes = defaultdict(Counter)
    failures = Counter()
    controllers = defaultdict(Counter)
    deadlines = []
    excluded = Counter()
    modern = {(r['source'], r['line']) for r in events if r['kind'] == 'RDMCTL'}
    for r in events:
        group = tuple(r.get(k, '') for k in GROUP)
        if 'r_2_interrupted' in str(r['source']).lower() or 'r_2_interrupted' in str(r.get('variant', '')).lower():
            excluded[group] += 1
            continue
        kind = r['kind']
        result = r.get('result', '')
        pid = str(r.get('pid', '')).upper()
        cc = r.get('cc', '')
        if kind == 'K14R':
            if r.get('inconsistent') or result not in ('YES', 'NO'):
                excluded[group] += 1
                continue
            key = group + (cc, pid, r.get('target', ''), r.get('sub', ''))
            outcomes[key][result] += 1
            if result == 'NO':
                failures[key + (r.get('exit_code', ''), r.get('reason', 'unknown'), r.get('send_exit', 'unknown'))] += 1
        if kind in ('K14R', 'K15-loss') and (r.get('reason') == 'expired' or r.get('send_exit') in ('deadline', 'final_expired')):
            deadlines.append([*group, kind, r.get('line', ''), r.get('req', ''), r.get('t_ms', ''), r.get('log_time', ''), cc, pid, result, r.get('reason', ''), r.get('send_exit', ''), r.get('invalid', 0), r.get('inconsistent', 0), *[r.get(k, '') for k in STAGES]])
        if kind == 'CTL' and (r['source'], r['line']) in modern:
            continue
        if kind in ('CTL', 'RDMCTL') and result in ('ACK', 'NACK', 'NONE', 'ACK_TIMER', 'ACK_OVERFLOW'):
            desc = str(r.get('command', r.get('description', '')))
            op = r.get('operation') or desc.split(' ')[0]
            if 'SUPPORTED_PARAMETERS' in desc: op = 'SUPPORTED_PARAMETERS'; pid = '0X0050'
            if 'DEVICE_INFO' in desc: op = 'DEVICE_INFO'; pid = '0X0060'
            if not pid:
                match = re.search(r'0x[0-9a-f]+', desc, re.I)
                if match: pid = match[0].upper()
            controllers[group + (kind, op, pid)][result] += 1
    header = GROUP + ['cc', 'pid', 'target', 'sub']
    return {
        OUTPUTS[0]: [header + ['yes', 'no', 'observed', 'no_pct']] + [[*k, c['YES'], c['NO'], sum(c.values()), round(100*c['NO']/sum(c.values()), 6)] for k,c in outcomes.items()],
        OUTPUTS[1]: [header + ['exit_code', 'reason', 'send_exit', 'count']] + [[*k,n] for k,n in failures.items()],
        OUTPUTS[2]: [GROUP + ['kind', 'line', 'req', 't_ms', 'log_time', 'cc', 'pid', 'result', 'reason', 'send_exit', 'invalid_timing', 'inconsistent'] + STAGES] + deadlines,
        OUTPUTS[3]: [GROUP + ['kind', 'operation', 'pid', 'ack', 'nack', 'none', 'ack_timer', 'ack_overflow', 'observed', 'none_pct']] + [[*k,*[c[x] for x in ('ACK','NACK','NONE','ACK_TIMER','ACK_OVERFLOW')],sum(c.values()),round(100*c['NONE']/sum(c.values()),6)] for k,c in controllers.items()],
        OUTPUTS[4]: [GROUP + ['excluded_records']] + [[*k,n] for k,n in excluded.items()],
    }


EXTRA_OUTPUTS = ['loss_latency.csv', 'deadline_correlation.csv', 'capture_completeness.csv', 'functional_results.csv']
OUTPUTS += EXTRA_OUTPUTS + ['controller_capture_totals.csv']

def functional(line):
    m = re.search(r"\bRDMFKT\b[: ]+(.+)", line)
    if not m:
        return None
    payload = m[1]
    status = re.match(r"(PASS|FAIL|SUMMARY|INFO|MAPWIN|SYNC)\b", payload)
    if not status:
        return None
    row = dict(kind='RDMFKT', result=status[1], functional_payload=payload, expected_silence=int('no answer expected' in payload))
    for key, value in re.findall(r"\b(requests|lost|passed|failed|pass|fail)\s*[:=]\s*(\d+)\b", payload):
        row['functional_'+{'pass':'passed','fail':'failed'}.get(key,key)] = int(value)
    return row

def wilson(k, n):
    if not n:
        return ['', '']
    z = 1.959963984540054
    p = k/n
    d = 1+z*z/n
    c = (p+z*z/(2*n))/d
    h = z*math.sqrt(p*(1-p)/n+z*z/(4*n*n))/d
    return [round(100*max(0,c-h),6), round(100*min(1,c+h),6)]

def group(r):
    return tuple(r.get(k,'') for k in GROUP)

def interrupted(r):
    return any('r_2_interrupted' in str(r.get(k,'')).lower() for k in ('source','variant'))

def tables(events):
    events = list(events)
    result = basic_tables(events)
    modern_lines = {(r["source"],r["line"]) for r in events if r["kind"]=="RDMCTL"}
    counts = defaultdict(Counter)
    hist = defaultdict(Counter)
    identities = defaultdict(list)
    snapshots = defaultdict(dict)
    functional_rows = []
    for r in events:
        if interrupted(r):
            continue
        g = group(r)
        kind = r['kind']
        if kind == 'RDMFKT':
            functional_rows.append([*g,r.get('line',''),r.get('result',''),*[r.get('functional_'+k,'') for k in ('requests','lost','passed','failed')],r.get('expected_silence',0),r.get('functional_payload','')])
        if kind in ('K15Z','K16N'):
            snapshots[g][kind] = r
        if kind != 'K14R' or r.get('inconsistent') or r.get('result') not in ('YES','NO'):
            continue
        cc,pid = r.get('cc',''),str(r.get('pid','')).upper()
        op = 'SUPPORTED_PARAMETERS' if cc=='GET' and pid=='0X0050' else cc
        key = g+(op,pid,r.get('target',''),r.get('sub',''))
        counts[key][r['result']] += 1
        if r['result']=='YES' and not r.get('invalid') and isinstance(r.get('ready_us'),int):
            hist[key][r['ready_us']] += 1
        if r.get('req') is not None:
            identities[g+(r['req'],)].append(r)
    rows = []
    for key,c in counts.items():
        n = sum(c.values()); no = c['NO']; h = hist[key]
        observed = sum(h.values())
        # NO is not necessarily a response-eligible request. Do not impute latency.
        rows.append([*key,c['YES'],no,n,round(100*no/n,6),*wilson(no,n),*histogram_stats(h),c['YES']-observed])
    result['loss_latency.csv'] = [GROUP+['operation','pid','target','sub','yes','no','observed','no_pct','no_ci95_low','no_ci95_high','ready_yes_n','ready_yes_p50','ready_yes_p95','ready_yes_p99','ready_yes_max','yes_missing_timing']]+rows
    corr=[]
    for r in events:
        if interrupted(r) or r['kind'] not in ('K14R','K15-loss'):
            continue
        if r.get('reason')!='expired' and r.get('send_exit') not in ('deadline','final_expired'):
            continue
        g=group(r); candidates=identities.get(g+(r.get('req'),),[]) if r.get('req') is not None else []
        # A published loss table is not automatically the same capture as a raw record.
        status='raw_observation' if r['kind']=='K14R' else 'unlinked_loss_table'
        corr.append([*g,r['kind'],r.get('line',''),r.get('req',''),r.get('t_ms',''),r.get('log_time',''),r.get('reason',''),r.get('send_exit',''),status,len(candidates),*[r.get(k,'') for k in STAGES]])
    result['deadline_correlation.csv']=[GROUP+['kind','line','req','t_ms','log_time','reason','send_exit','status','same_capture_request_candidates']+STAGES]+corr
    completeness=[]
    raw=Counter(group(r) for r in events if r['kind']=='K14R' and not interrupted(r))
    for g in raw.keys() | snapshots.keys():
        z=snapshots[g].get('K15Z',{}); n=snapshots[g].get('K16N',{})
        completeness.append([*g,raw[g],z.get('calls',''),z.get('expired',''),n.get('calls',''),n.get('deadline',''),n.get('final_expired',''), 'cumulative snapshots; capture boundaries not proven'])
    result['capture_completeness.csv']=[GROUP+['k14r_records','k15z_calls','k15z_expired','k16n_calls','k16n_deadline','k16n_final_expired','note']]+completeness
    result['functional_results.csv']=[GROUP+['line','status','requests','lost','passed','failed','expected_silence','payload']]+functional_rows
    capture = defaultdict(Counter)
    for r in events:
        if interrupted(r) or r['kind'] not in ('CTL', 'RDMCTL'):
            continue
        if r['kind']=='CTL' and (r['source'],r['line']) in modern_lines:
            continue
        if r.get('result') in ('ACK','NACK','NONE','ACK_TIMER','ACK_OVERFLOW','INVALID'):
            capture[group(r)][r['result']] += 1
    result['controller_capture_totals.csv'] = [GROUP+['requests','none','invalid','loss','loss_pct','ci95_low','ci95_high']] + [[*g,sum(c.values()),c['NONE'],c['INVALID'],c['NONE']+c['INVALID'],100*(c['NONE']+c['INVALID'])/sum(c.values()),*wilson(c['NONE']+c['INVALID'],sum(c.values()))] for g,c in sorted(capture.items())]
    return result
