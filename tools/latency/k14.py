"""Decode RamsetTV K14/K15 instrumentation and published loss tables."""
from bisect import bisect_right
from collections import Counter, defaultdict
import re

RX = re.compile(r'\b(K14[RLWS]|K15Z|K16N) #(\d{1,10})\b')
LOSS = re.compile(
    r'^\s*(K14[ab]|K15a|K15z(?:max)?)\s+(\d+)\s+n=(\d+)\s+(\w+)\s+pid (0x[\da-fA-F]+) sub (\d+)\s+'
    r'(lost|silent)\s+core ([01]{2}[01-][01]) \| rx\s+(-?\d+) mx\s+(-?\d+) '
    r'he\s+(-?\d+|-) hr\s+(-?\d+|-) dn\s+(-?\d+) \| (?:exit\s+(\w+|-)\s+\| )?(.+)$')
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
# Numeric ex is the enum in the K15z responder.h patch, not a TX failure subreason.
EXITS = ('calls guard mux_busy controller_busy no_pending not_owner lease_invalid not_rdm '
         'stale expired answerless_ineligible not_target no_response send_failed tx_timeout sent').split()


SEND_EXITS = ("none guard mux_busy not_owner wait_sent no_notify too_early deadline "
              "final_disabled final_controller final_stale final_expired final_rx_int final_rx_fifo sent").split()
K16_FIELDS = "si s1 s2 sf so wt nv ri rf sc sq".split()


def timing(d, values):
    for k, v in zip(STAGES, values):
        if v != '-' and int(v) >= 0:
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
        reason = rest[-2]
        if (run.startswith('K15') != bool(reason) or
                reason not in (None, '-', *EXITS[1:]) or
                (run.startswith('K15z') and reason == '-')):
            return None
        d = dict(kind=run[:3]+'-loss', run=run, devices=count, req=int(req), cc=cc,
                 pid='0x'+pid[2:].upper(), sub=sub, result=result, cores=cores, label=rest[-1],
                 target=run+'/'+count)
        if reason and reason != '-':
            d['reason'] = reason
        return timing(d, rest[:-2])
    m = RX.search(line)
    if not m:
        return None
    kind, seq = m.groups()
    d = dict(kind=kind, seq=int(seq))
    kind = kind[-1]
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
    keys = (['up', 'calls']+SEND_EXITS[1:] if kind == 'N' else
            ['up']+EXITS if kind == 'Z' else
            ('n t cc pid sub tn dst sent rsp nack hsz core hc fl rx mx he hr dn' if kind == 'R'
             else 't total rxcb drain reg s2n n2s wrap tmo pub new upd s2nrun timeout').split())
    if not re.fullmatch(r'\s*(?:\w+=[-\w.]+\s*)+', s):
        return None
    pairs = re.findall(r'\b(\w+)=([-\w.]+)', s)
    fields = dict(pairs)
    if kind == 'R' and 'ex' in fields:
        keys.append('ex')
    if kind == 'R' and '.' in fields.get('ex', ''):
        match = re.fullmatch(r'(\d{1,2})\.(\d{1,2})', fields['ex'])
        if not match or int(match[2]) >= len(SEND_EXITS):
            return None
        fields['ex'] = match[1]
        d['send_exit'] = SEND_EXITS[int(match[2])]
        keys += K16_FIELDS
    if set(fields) != set(keys) or len(pairs) != len(keys):
        return None
    for k,v in fields.items():
        if k in K16_FIELDS and v == '-':
            fields[k] = None
            continue
        if k in ('cc','pid','fl','core','dst'):
            continue
        if not re.fullmatch(r'-?\d{1,10}', v):
            return None
        fields[k] = int(v)
    if kind in 'ZN':
        return dict(d, **fields) if all(0 <= v <= 0xffffffff for v in fields.values()) else None
    if not 0 <= fields['t'] <= 0xffffffff:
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
    d.update({k: f[k] for k in K16_FIELDS if k in f and f[k] is not None})
    flags = int(f['fl'],16)
    d.update(req=f['n'], pid='0x'+f['pid'].upper(), sub=str(f['sub']), tn=f['tn'],
             cc={'10':'DISC','20':'GET','30':'SET'}.get(f['cc'], f['cc']),
             target=f['dst'], result='YES' if f['sent'] else 'NO', cores=f['core'],
             buffer_rsp=RESPONSES.get(f['rsp'],'UNKNOWN'), nack=f['nack'], hsz=f['hsz'],
             hc=f['hc'], flags=f['fl'], valid=int(bool(flags & 32)), own=int(bool(flags & 64)),
             rx_error=int(bool(flags & 128)), wrapped=int(bool(flags & 16)))
    if 'ex' in f:
        if not 0 < f['ex'] < len(EXITS):
            return None
        d.update(exit_code=f['ex'], reason=EXITS[f['ex']])
        if (d['reason'] == 'sent') != bool(f['sent']):
            d['inconsistent'] = 1
    if bool(flags & 8) != bool(f['hc']) or flags & 1 != f['sent'] or bool(f['hc']) == (f['core'][2]=='-'):
        d['inconsistent'] = 1
    d['t_ok'] = f['rx'] != -2
    if max(f[k] for k in ('rx','mx','he','hr','dn')) >= 2000000000:
        d['invalid'] = 1
    if (min(f['rx'],f['mx'],f['dn']) < 0 or
            any((f[k] >= 0) != bool(f['hc']) for k in ('he', 'hr'))):
        d['invalid'] = 1
    return timing(d, [f[k] for k in ('rx','mx','he','hr','dn')])


def check(rows, notes):
    """Match device times after reading the file. Printed order is not event order."""
    loops = sorted((r['t_ms'], r['total'], r['seq']) for r in rows if r['kind']=='K14L')
    starts = [l[0] for l in loops]
    batch = []
    prev = None
    counters = {}
    for d in rows:
        kind = d['kind']
        def warn(msg):
            notes.append(f"L{d['line']} {msg}")
        if kind == 'K14W' and d['failed']:
            warn("wrapper failures: "+str(d['failed']))
        elif kind == 'K14L' and sum(d[k] for k in SECTIONS) != d['total']:
            warn("loop section sum differs from total")
        elif kind in ('K15Z', 'K16N'):
            keys = EXITS[1:] if kind == 'K15Z' else SEND_EXITS[1:]
            prior = counters.get(kind)
            if d['calls'] != sum(d[k] for k in keys):
                warn(kind+' calls differ from sum of exits')
                d['invalid'] = 1
            if prior and (d['up'] < prior['up'] or any(d[k] < prior[k] for k in ['calls']+keys)):
                warn(kind+' counters decreased (restart or wrap); do not combine snapshots')
                d['invalid'] = 1
            counters[kind] = d
        elif kind == 'K14S':
            if d['overflow'] or d['not_stored']:
                warn(f"ring overflow {d['overflow']}, loops not stored {d['not_stored']}")
            if len(batch) != d['records'] or (batch and (batch[0], batch[-1]) != (d['first'], d['last'])):
                warn(f"incomplete or inconsistent K14S batch ({len(batch)} records seen, {d['records']} reported)")
            batch = []
        elif kind == 'K14R':
            if d.get('inconsistent'):
                d['invalid'] = 1
                warn('flags or exit code differ from sent or handler fields')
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
            if i >= 0 and d.get('t_ok', True):
                start, duration, seq = loops[i]
                delta = (t-start)*1000
                if delta < duration+1000:
                    d['loop_seq'] = seq
                    d['loop_match'] = 'inside' if 1000 <= delta <= duration-1000 else 'boundary'
    if batch:
        notes.append('K14R without closing K14S (excerpt or incomplete batch)')

    times = [r['t_ms'] for r in rows if 't_ms' in r]
    if times and max(times) - min(times) > 2**31:
        notes.append('device clock: possible 32-bit wrap or restart; loop matching unreliable')


def report(events, table, stats):
    raw, misses, loops, meta, groups = [], [], [], [], defaultdict(list)
    for r in events:
        k = r['kind']
        if k in ('K14-loss', 'K15-loss'):
            groups[r['source'], r['run'], r['devices']].append(r)
        elif k == 'K14R':
            raw.append(r)
        elif k == 'K14L':
            loops.append(r)
        elif k in ('K14S','K14W'):
            meta.append(r)
    snapshots = {r['source']:r for r in events if r['kind']=='K15Z'}
    exits = Counter((r['source'], r['kind'], r['target'] if r['kind']=='K15-loss' else '', r['reason']) for r in events
                    if r['kind'] in ('K14R','K15-loss') and r.get('reason') and not r.get('invalid'))
    send_snapshots = {r['source']:r for r in events if r['kind']=='K16N'}
    if not (raw or groups or loops or meta or snapshots or send_snapshots):
        return ''
    out = '<h2>K14 / K15 / K16 · meetgegevens</h2>'
    if groups:
        out += ('<p>De gepubliceerde verlieslijst bevat alleen missers. De aantallen geven geen verliespercentage. '
                'Voorbeelden uit de ruwe logs kunnen ook in deze lijst staan.</p>')
        for key,rs in sorted(groups.items()):
            silent = [r for r in rs if r['result']=='silent']
            misses.append([*key,len(rs),len(silent),sum(r.get('mutex_at_us',-1)>=2000 for r in silent),
                           sum('ready_us' in r for r in rs),sum(r['core_before']=='0' for r in rs)])
        out += table(['Bestand','Proef','Subdevices','Gemist','Stil','Stil, mx ≥ 2 ms','Met handler','Core 0 vóór aanroep'],misses)
        out += '<details><summary>Alle geselecteerde missers · µs</summary>'
        out += table(['Bestand','Proef','Subdevices','n','PID','Sub','CC','Status','Exit','Cores','RX','MX','HE','HR','DN'],
                     [[r.get(k,'') for k in 'source run devices req pid sub cc result reason cores task_us mutex_at_us start_us ready_us back_us'.split()]
                      for rs in groups.values() for r in rs])+'</details>'
    if exits or snapshots:
        out += ('<h3>K15 · exitcodes</h3><p>Exitcodes van geldige records en cumulatieve tellers sinds boot zijn aparte bronnen. '
                'Tel ze niet op. no_response kan verwachte stilte zijn; send_failed noemt geen specifieke TX-failure-tak.</p>')
        if exits:
            out += table(['Bestand','Type','Proef/subdevices','Exit','Records'], [[*key,count] for key,count in sorted(exits.items())])
        if snapshots:
            out += '<p>Laatste beschikbare K15Z per bestand, niet noodzakelijk het einde van de proef. Controleer Controles bij afwijkingen.</p>'
            out += table(['Bestand','#','Calls','Controle']+EXITS[1:],
                         [[r['source'],r['seq'],r['calls'],'Afwijking' if r.get('invalid') else 'OK']+
                          [r[k] for k in EXITS[1:]] for r in snapshots.values()])
    if send_snapshots:
        out += '<h3>K16 · laatste cumulatieve send-tellers</h3><p>Geen verliespercentage; niet optellen bij K15Z of losse records.</p>'
        out += table(['Bestand','Calls','Controle']+SEND_EXITS[1:],
                     [[r['source'],r['calls'],'Afwijking' if r.get('invalid') else 'OK']+
                      [r[k] for k in SEND_EXITS[1:]] for r in send_snapshots.values()])
    if meta:
        out += table('Bestand Type # Affiniteit Prioriteit Subdevices Wrapfouten Records Overloop Loopverlies'.split(),
                     [[r.get(k,'') for k in 'source kind seq affinity priority devices failed records overflow not_stored'.split()]
                      for r in meta[:50]])
        if len(meta) > 50:
            out += f'<p>Eerste 50 van {len(meta)} K14W/K14S-regels. Alle regels staan in events.csv.</p>'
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
                'De kolom Loop vergelijkt de ontvangstobservatie met geregistreerde lange loops. '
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
            'Bestand n PID Sub CC Doel Result Exit Send-exit TX-buffer Cores Loop RX MX HE HR DN'.split(),
            [[r.get(k,'') for k in 'source req pid sub cc target result reason send_exit buffer_rsp cores loop_match task_us mutex_at_us start_us ready_us back_us'.split()]
             for r in raw[:100]])
    return out
