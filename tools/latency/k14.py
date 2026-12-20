"""Decode RamsetTV K14 instrumentation and the separate published loss table."""
from bisect import bisect_right
from collections import defaultdict
import re

RX = re.compile(r'\bK14([RLWS]) #(\d{1,10})\b')
LOSS = re.compile(
    r'^\s*(K14[ab])\s+(\d+)\s+n=(\d+)\s+(\w+) pid (0x[\da-fA-F]+) sub (\d+)\s+'
    r'(lost|silent)\s+core ([01]{2}[01-][01]) \| rx\s+(-?\d+) mx\s+(-?\d+) '
    r'he\s+(-?\d+) hr\s+(-?\d+) dn\s+(-?\d+) \| (.+)$')
WRAP = re.compile(
    r': definitions wrapped: (\d+) unique, (\d+) entries replaced, (\d+) failed, '
    r'(\d+) us \| rdm_rx core affinity (-?\d+) priority (\d+) \| sub-devices (\d+) \| ring (\d+) records')
SUMMARY = re.compile(
    r': records (\d+) \(n (\d+)\.\.(\d+)\), ring overflow (\d+), batch max (\d+) us '
    r'\| loop max us: total (\d+) rxcb (\d+) drain (\d+) reg (\d+) s2n (\d+) n2s (\d+) '
    r'wrap (\d+) tmo (\d+) pub (\d+) \| long loops (\d+) \(not stored (\d+)\)')
STAGES = 'task_us mutex_at_us start_us ready_us back_us'.split()
SECTIONS = 'rxcb drain reg s2n n2s wrap tmo pub'.split()
RESPONSES = {0:'NONE', 1:'ACK', 2:'ACK_TIMER', 3:'NACK', 4:'ACK_OVERFLOW', 16:'DUB'}


def timing(d, values):
    for k, v in zip(STAGES, values):
        if int(v) >= 0:
            d[k] = int(v)
    for i, key in enumerate(('wait_us', 'dispatch_us', 'handler_us', 'return_us')):
        a, b = STAGES[i:i+2]
        if a in d and b in d and d[b] >= d[a]:
            d[key] = d[b]-d[a]
    for k, c in zip(('core_rx','core_before','core_entry','core_after'), d['cores']):
        d[k] = c if c != '-' else ''
    if d['cores'][2] == '-' and 'mutex_at_us' in d and 'back_us' in d:
        d['without_handler_us'] = d['back_us']-d['mutex_at_us']
    return d


def parse(line):
    m = LOSS.match(line)
    if m:
        run, count, req, cc, pid, sub, result, cores, *rest = m.groups()
        d = dict(kind='K14-loss', run=run, devices=count, req=int(req), cc=cc,
                 pid=pid, sub=sub, result=result, cores=cores, label=rest[-1],
                 target=run+'/'+count)
        return timing(d, rest[:-1])
    m = RX.search(line)
    if not m:
        return None
    kind, seq = m.groups()
    d = dict(kind='K14'+kind, seq=int(seq))
    s = line[m.end():]
    if kind in 'WS':
        if kind == 'W':
            match = WRAP.match(s)
            keys = 'unique replaced failed wrap_time affinity priority devices capacity'
        else:
            match = SUMMARY.match(s)
            keys = ('records first last overflow batch_max loop_max rxcb_max drain_max reg_max '
                    's2n_max n2s_max wrap_max tmo_max pub_max long_total not_stored')
        if not match:
            return None
        d.update(zip(keys.split(), map(int, match.groups())))
        return d
    keys = ('n t cc pid sub tn dst sent rsp nack hsz core hc fl rx mx he hr dn' if kind == 'R'
            else 't total rxcb drain reg s2n n2s wrap tmo pub new upd s2nrun timeout').split()
    pairs = re.findall(r'\b(\w+)=([-\w]+)', s)
    fields = dict(pairs)
    if set(fields) != set(keys) or len(pairs) != len(keys):
        return None
    for k,v in fields.items():
        if k in ('cc','pid','fl','core','dst'):
            continue
        if not re.fullmatch(r'-?\d{1,10}', v):
            return None
        fields[k] = int(v)
    if fields['t'] < 0:
        return None
    d['t_ms'] = fields.pop('t')
    if kind == 'L':
        if any(v < 0 for v in fields.values()) or not fields['total']:
            return None
        d.update(fields)
        d['pub_pct'] = round(100*d['pub']/d['total'], 3)
        return d
    f = fields
    if not (re.fullmatch('[01]{2}[01-][01]', f['core']) and
            re.fullmatch('[ABO-]', f['dst']) and f['sent'] in (0,1) and
            f['hc'] in (0,1,2) and 0 <= f['tn'] <= 255 and 0 <= f['sub'] <= 65535 and
            all(re.fullmatch('[0-9a-fA-F]{%d}' % size, f[k])
                for k,size in [('cc',2),('pid',4),('fl',2)])):
        return None
    flags = int(f['fl'],16)
    d.update(req=f['n'], pid='0x'+f['pid'].upper(), sub=str(f['sub']), tn=f['tn'],
             cc={'10':'DISC','20':'GET','30':'SET'}.get(f['cc'], f['cc']),
             target=f['dst'], result='YES' if f['sent'] else 'NO', cores=f['core'],
             buffer_rsp=RESPONSES.get(f['rsp'],'UNKNOWN'), nack=f['nack'], hsz=f['hsz'],
             hc=f['hc'], flags=f['fl'], valid=int(bool(flags & 32)), own=int(bool(flags & 64)),
             rx_error=int(bool(flags & 128)), wrapped=int(bool(flags & 16)))
    if bool(flags & 8) != bool(f['hc']) or flags & 1 != f['sent'] or bool(f['hc']) == (f['core'][2]=='-'):
        d['inconsistent'] = 1
    if min(f['rx'],f['mx'],f['dn']) < 0 or (f['hc'] and min(f['he'],f['hr']) < 0):
        d['invalid'] = 1
    return timing(d, [f[k] for k in ('rx','mx','he','hr','dn')])


def check(rows, notes):
    """Match device times after reading the file. Printed order is not event order."""
    loops = sorted((r['t_ms'], r['total'], r['seq']) for r in rows if r['kind']=='K14L')
    starts = [l[0] for l in loops]
    batch = []
    prev = None
    for d in rows:
        kind = d['kind']
        def warn(msg):
            notes.append(f"L{d['line']} {msg}")
        if kind == 'K14W' and d['failed']:
            warn("wrapper failures: "+str(d['failed']))
        elif kind == 'K14L' and sum(d[k] for k in SECTIONS) != d['total']:
            warn("loop section sum differs from total")
        elif kind == 'K14S':
            if d['overflow'] or d['not_stored']:
                warn(f"ring overflow {d['overflow']}, loops not stored {d['not_stored']}")
            if len(batch) != d['records'] or (batch and (batch[0], batch[-1]) != (d['first'], d['last'])):
                warn("incomplete or inconsistent K14S batch")
            batch = []
        elif kind == 'K14R':
            if d.get('inconsistent'):
                d['invalid'] = 1
                warn('flags differ from sent or handler fields')
            if d.get('invalid'):
                warn('missing or invalid timing')
            if d['hc'] == 2:
                warn('multiple handlers; only last invocation timed')
            if prev is not None and d['req'] != prev+1:
                warn(f"request n={prev} → {d['req']}")
            prev = d['req']
            batch.append(prev)
            # Both t values are floored to ms. The difference has <1 ms uncertainty.
            t = d['t_ms']
            i = bisect_right(starts, t)-1
            d['loop_match'] = 'unobserved'
            if i >= 0 and not d.get('invalid'):
                start, duration, seq = loops[i]
                delta = (t-start)*1000
                if delta < duration+1000:
                    d['loop_seq'] = seq
                    d['loop_match'] = 'inside' if 1000 <= delta <= duration-1000 else 'boundary'
    if batch:
        notes.append('K14R without closing K14S (excerpt or incomplete batch)')


def report(events, table, stats):
    raw, misses, loops, meta, groups = [], [], [], [], defaultdict(list)
    for r in events:
        k = r['kind']
        if k == 'K14-loss':
            groups[r['source'], r['run'], r['devices']].append(r)
        elif k == 'K14R':
            raw.append(r)
        elif k == 'K14L':
            loops.append(r)
        elif k in ('K14S','K14W'):
            meta.append(r)
    if not (raw or groups or loops or meta):
        return ''
    out = '<h2>K14 · meetgegevens</h2>'
    if groups:
        out += ('<p>De gepubliceerde verlieslijst bevat alleen missers. De aantallen geven geen verliespercentage. '
                'Voorbeelden uit de ruwe logs kunnen ook in deze lijst staan.</p>')
        for key,rs in sorted(groups.items()):
            silent = [r for r in rs if r['result']=='silent']
            misses.append([*key,len(rs),len(silent),sum(r.get('mutex_at_us',-1)>=2000 for r in silent),
                           sum('ready_us' in r for r in rs),sum(r['core_before']=='0' for r in rs)])
        out += table(['Bestand','Proef','Subdevices','Gemist','Stil','Stil, mx ≥ 2 ms','Met handler','Core 0 vóór aanroep'],misses)
        out += '<details><summary>Alle geselecteerde missers · µs</summary>'
        out += table(['Bestand','Proef','Subdevices','n','PID','Sub','CC','Status','Cores','RX','MX','HE','HR','DN'],
                     [[r.get(k,'') for k in 'source run devices req pid sub cc result cores task_us mutex_at_us start_us ready_us back_us'.split()]
                      for rs in groups.values() for r in rs])+'</details>'
    if meta:
        out += table('Bestand Type # Affiniteit Prioriteit Subdevices Wrapfouten Records Overloop Loopverlies'.split(),
                     [[r.get(k,'') for k in 'source kind seq affinity priority devices failed records overflow not_stored'.split()]
                      for r in meta[:50]])
    if loops:
        summary = []
        for name in sorted({r['source'] for r in loops}):
            rs = [r for r in loops if r['source']==name]
            share = 100*sum(r['pub'] for r in rs)/sum(r['total'] for r in rs)
            summary.append([name,*stats([r['total'] for r in rs]),f'{share:.2f}%'])
        out += '<h3>Gelogde lange loops · µs</h3>'+table('Bestand n P50 P95 P99 Max Publicatie'.split(),summary)
    if raw:
        out += ('<h3>Verzoeken op het apparaat</h3><p>YES en NO tonen de retourwaarde van rdm_send_response(). '
                'Een ACK in de TX-buffer bewijst geen verzending. Stilte kan verwacht zijn bij broadcasts en discovery. '
                'De kolom Loop vergelijkt apparaattijden met geregistreerde lange loops. '
                'boundary is onzeker door afronding, unobserved betekent geen waargenomen overlap.</p>')
        pairs = defaultdict(list)
        for r in raw:
            pairs[r['source'],r['target'],r['loop_match']].append(r)
        out += table(['Bestand','Doel','Loop','Records','YES','NO','NO zonder handler'],
                     [[*key,len(rs),sum(r['result']=='YES' for r in rs),sum(r['result']=='NO' for r in rs),
                       sum(r['result']=='NO' and not r['hc'] for r in rs)] for key,rs in sorted(pairs.items())])
        core_groups = defaultdict(list)
        for r in raw:
            core_groups[r['source'], r['target'], r['core_before'], r['result']].append(r)
        timings = []
        for key,rs in sorted(core_groups.items()):
            for field in ('task_us','ready_us'):
                samples = [r[field] for r in rs if field in r and not r.get('invalid')]
                if samples:
                    timings.append([*key,field,*stats(samples)])
        out += '<details><summary>Core vóór de verzendaanroep · alle PID’s samen · µs</summary>'
        out += table('Bestand Doel Core Result Meetpunt n P50 P95 P99 Max'.split(),timings)+'</details>'
        out += '<h3>Eerste 100 K14R-regels · µs</h3>'+table(
            'Bestand n PID Sub CC Doel Result TX-buffer Cores Loop RX MX HE HR DN'.split(),
            [[r.get(k,'') for k in 'source req pid sub cc target result buffer_rsp cores loop_match task_us mutex_at_us start_us ready_us back_us'.split()]
             for r in raw[:100]])
    return out
