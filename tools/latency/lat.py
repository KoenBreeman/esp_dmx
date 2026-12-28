"""ESP-DMX host latency analyzer. Python 3.9+, standard library only."""
import argparse
import csv
import html
import re
from collections import Counter, defaultdict
from pathlib import Path

import k14
import f21
import k18
import lat41
import lat42

VERSION = "0.4.2"
HEX = r"0x[0-9a-f]+"
ANSI = re.compile(r"\x1b\[[0-9;]*m")
PATTERNS = {
    "LATE": (rf"MESS LATE #(\d+) req (\d+) pid ({HEX}) cc ({HEX}) sub (\d+) (.+?): answered (yes|no) "
             r"\| since completion_observed_us: task (-?\d+), rdm_mutex_ (-?\d+), handler start (-?\d+), "
             r"ready (-?\d+), back (-?\d+) us \| run (-?\d+) us",
             "seq req pid cc sub target result task_us mutex_at_us start_us ready_us back_us run_us"),
    "LATE2": (r"MESS LATE2 #(\d+) req (\d+) \| eop - completion: at task (-?\d+), after (-?\d+) us "
              r"\(eop at task (\w+)\) \| mux before: (.+?) \| core (\d+/\d+) \| pending valid (\d+) own (\d+) error (-?\d+) dropped before (\d+)",
              "seq req eop_task eop_after eop_state mux cores valid own error dropped"),
    "SETALL": (rf"MESS SETALL pid ({HEX}): request end -> task (-?\d+) us, -> handler start (-?\d+) us, "
               r"-> response ready (-?\d+) us; answered: (yes|no); back in the task (-?\d+) us after the request end(?: #(\d+))?",
               "pid task_us start_us ready_us result back_us seq"),
    "WARN": (rf"PID ({HEX}) did not send a response \(cc: (\w+), size: (\d+), time: (-?\d+) [uµ]s\)",
             "pid cc size warning_us"),
    "20A": (rf"RDM PID ({HEX}) cc=({HEX}) size=(\d+) reason=(\S+) request_age_us=(-?\d+)",
            "pid cc size reason age_us"),
    "LOOP_WARN": (r"dmx took a long time for an operation \((\d+) ms\)", "duration_ms"),
    "CTL": (r"RDMCTL (.+?): ret=(-?\d+) (NONE|INVALID|NACK|ACK_TIMER|ACK_OVERFLOW|ACK)\b", "command ret result"),
    "RDM": (r"MESS RDM: requests (\d+), answered (\d+), not answered (\d+).*?max (\d+) us.*?wait max (\d+) us.*?sent max (\d+) us",
            "requests answered unanswered max_task max_mutex max_back"),
    "RDM2": (r"MESS RDM2 #(\d+): to A (\d+), to A not answered (\d+) \(no handler (\d+)\)",
             "seq directed silent no_handler"),
    "RDM3": (r"MESS RDM3 #(\d+): .*?max (\d+) us.*?max (\d+) us.*?another task (\d+)",
             "seq max_ready max_send busy"),
    "RDM4": (r"MESS RDM4 #(\d+): .*?min (-?\d+) max (-?\d+) us .*?<1 ms (\d+), 1-2 ms (\d+), 2-3 ms (\d+), >=3 ms (\d+)",
             "seq min_eop max_eop under1 one_two two_three over3")
}
RULES = [(k, re.compile(p, re.I), names.split()) for k,(p,names) in PATTERNS.items()]


def parse(line):
    extra = lat42.functional(line)
    if extra:
        return extra
    extra = k18.parse(line)
    if extra:
        return extra
    if 'K14' in line or 'K15' in line or 'K16' in line:
        try:
            record = k14.parse(line)
        except ValueError:
            return None
        if record:
            return record
    for kind, regex, fields in RULES:
        m = regex.search(line)
        if not m:
            continue
        d = dict(zip(fields, m.groups("")), kind=kind)
        if kind == "CTL":
            for key, pattern in [("pid", rf"(?:^RDMCTL \w+ |pid=)({HEX})"),
                                 ("sub", rf"sub ({HEX}|\d+)"), ("reason", r"reason=(\S+)")]:
                hit = re.search(pattern, line[m.start():], re.I)
                if hit:
                    d[key] = hit[1]
        if kind == "SETALL":
            d.update(cc="SET", sub="65535")
        if kind == "RDM":
            seq = re.search(r"#(\d+)\s*$", line)
            if seq:
                d["seq"] = seq[1]
        if "pid" in d:
            d["pid"] = "0x" + d["pid"][2:].upper()
        cc = d.get("cc", "").upper()
        d["cc"] = {"0X20":"GET","0X30":"SET","0X10":"DISC"}.get(cc, cc)
        d["result"] = d.get("result","").upper()
        for key in list(d):
            if key.endswith("_us"):
                value = int(d[key])
                if value < 0:
                    del d[key]
                else:
                    d[key] = value
        for a,b,k in [("task_us","mutex_at_us","wait_us"),("start_us","ready_us","handler_us")]:
            if a in d and b in d and d[b] >= d[a]:
                d[k] = d[b]-d[a]
        return d

    extra = re.search(r"RDMCTL\s+(DISC|DIAG|STREAM|MAPWIN|WATCH|PERSIST|SUMMARY|FAIL|SETALLREP|SETSAME|sub|device|discovery|dynamic|reference)\b(.*)", line)
    if extra:
        return dict(kind="CTL_"+extra[1].upper(), payload=extra[2].strip())
    if re.search(r"RDMCTL\s+=====", line):
        return dict(kind="CTL_BOUNDARY", payload=line.split("RDMCTL",1)[1].strip())


def read(path, meter_rows=(), association_checks=()):
    # LAT41 segment-aware legacy parsing
    boundaries = {
        row["line"]: row
        for row in meter_rows
        if row["kind"] == "F21"
    }
    suspended = {
        number for number, message in association_checks
        if "association suspended" in message.lower()
    }
    context = None
    epoch = 0
    events, notes, pending, seen = [], [], {}, set()
    last = {}
    requests = set()
    ignored = 0
    with path.open(encoding="utf-8-sig", errors="replace") as f:
        for i, raw in enumerate(f, 1):
            if i in suspended:
                context = None
                epoch += 1
                seen.clear()
                last.clear()
                requests.clear()
                # LAT41 preserve incomplete pairs
                notes.extend(
                    f"L{x['line']} missing LATE2 at segment boundary"
                    for x in pending.values()
                )
                pending.clear()
            if i in boundaries:
                meter = boundaries[i]
                if context is None or (
                    context["segment"] != meter["segment"]
                ):
                    epoch += 1
                    seen.clear()
                    last.clear()
                    requests.clear()
                    # LAT41 preserve incomplete pairs
                    notes.extend(
                        f"L{x['line']} missing LATE2 at segment boundary"
                        for x in pending.values()
                    )
                    pending.clear()
                context = meter
            line = ANSI.sub("", raw.strip())
            if not line:
                continue
            d = parse(line)
            if not d:
                ignored += 1
                if re.search(r"MESS |RDMCTL |did not send|request_age_us|K14[WSLRab] |K15(?:Z|a|z(?:max)?) |K16N ",line):
                    notes.append(f"L{i} unknown format")
                continue
            d.update(source=path.name, line=i, raw=line)
            stamp = re.match(r"(\d{4}-\d{2}-\d{2} \d{2}:\d{2}:\d{2}\.\d+)", line)
            if stamp: d["log_time"] = stamp[1]
            d["legacy_epoch"] = epoch
            if context is not None:
                for key in ("segment", "build", "cfg", "phase"):
                    d[key] = context[key]
                d["meter_run"] = context["run"]
            kind = d["kind"]
            if d.get("seq") not in (None, ""):
                n = int(d["seq"])
                family = kind if kind in ("K15Z", "K16N") else "K14" if kind.startswith("K14") else "MESS"
                if (family,n) in seen:
                    notes.append(f"L{i} duplicate sequence #{n} or restart; excluded")
                    continue
                if family in last and n != last[family]+1:
                    notes.append(f"L{i} sequence #{last[family]} → #{n}")
                seen.add((family,n))
                last[family] = n
            if kind in ("K14R","K14-loss","K15-loss","LATE"):
                identity = (kind,d.get("run"),d.get("devices"),d["req"])
                if identity in requests:
                    notes.append(f"L{i} duplicate request or restart; excluded")
                    continue
                requests.add(identity)
            if kind == "LATE":
                if d["req"] in pending:
                    notes.append(f"L{pending[d['req']]['line']} missing LATE2")
                pending[d["req"]] = d
            if kind == "LATE2":
                p = pending.get(d["req"])
                if p and int(p["seq"])+1 == int(d["seq"]):
                    p.update({k:v for k,v in d.items() if k not in p})
                    del pending[d["req"]]
                else:
                    notes.append(f"L{i} unmatched LATE2")
            if kind == "RDM" and int(d["requests"]) != int(d["answered"])+int(d["unanswered"]):
                notes.append(f"L{i} inconsistent totals")
            if kind == "RDM2" and int(d["silent"]) > int(d["directed"]):
                notes.append(f"L{i} invalid directed count")
            times = [d[k] for k in ("task_us","mutex_at_us","start_us","ready_us","back_us") if k in d]
            if times != sorted(times):
                notes.append(f"L{i} non-monotonic timing; excluded from percentiles")
                d["invalid"] = 1
            if kind != "LATE2":
                events.append(d)
    notes.extend(f"L{x['line']} missing LATE2" for x in pending.values())
    k14.check(events, notes)
    return events, notes, ignored


def stats(values):
    v = sorted(values)
    return [len(v)] + [v[(len(v)*p-1)//100] for p in (50,95,99,100)]


def summarize(events):
    groups = defaultdict(list)
    for d in events:
        if d.get("invalid"):
            continue
        group = tuple(d.get(k,"") for k in ("source","kind","pid","cc","target","result","reason"))
        if d["kind"] == "K14R":
            detail = "/".join(filter(None, (d.get("reason"), d.get("send_exit"), d["buffer_rsp"], "multi-handler" if d.get("hc") == 2 else "")))
            group = group[:6] + (detail,)
        sub = d.get("sub","")
        scope = {"0":"root","65535":"ALL"}.get(sub,"sub") if d["kind"] in ("K14R","K14-loss","K15-loss","LATE") else ""
        group += (scope,)
        for k,v in d.items():
            if k.endswith("_us"):
                groups[group+(k,)].append(v)
    return [list(k)+stats(v) for k,v in sorted(groups.items())]


def safe(value):
    if isinstance(value,str) and value.lstrip().startswith(("=","+","-","@")):
        return "'"+value
    return value


def save(path, rows):
    with path.open("w", newline="", encoding="utf-8-sig") as f:
        csv.writer(f).writerows([safe(x) for x in row] for row in rows)


def esc(x):
    return html.escape(str(x))


def table(headers, rows, bars=False):
    top = max((r[-1] for r in rows), default=1) if bars else 1
    s = "<div><table><tr>"+"".join(f"<th>{esc(h)}</th>" for h in headers)+"</tr>"
    for r in rows:
        s += "<tr>"
        for j,x in enumerate(r):
            style = ""
            if bars and j >= len(headers)-4:
                style = f' style="background:linear-gradient(90deg,#96e3d3 {100*x/max(top,1):.2f}%,transparent 0)"'
            s += f"<td{style}>{esc(x)}</td>"
        s += "</tr>"
    return s+"</table></div>"


def analyze(paths, out, official_window=None, metadata=None):
    if len({p.name.casefold() for p in paths}) != len(paths):
        raise ValueError("Use unique filenames per capture")
    events, overview, alerts = [], [], []
    for path in paths:
        own, own_checks, digest = f21.read(path)
        rows, notes, ignored = read(path, own, own_checks)
        if own:
            # Preserve both parser families in mixed captures.
            # Segment attribution is handled separately.
            rows = sorted(rows + own, key=lambda row: row["line"])
            notes.extend(f"L{n} {msg}" for n, msg in own_checks)
            ignored = "not counted (mixed capture)"
            for row in rows:
                row.update(source=path.name, sha256=digest)
        events.extend(rows)
        counts = Counter(d["kind"] for d in rows)
        ctl = Counter(d["result"] for d in rows if d["kind"]=="CTL")
        overview.append([path.name,counts["LATE"],counts["SETALL"],counts["WARN"]+counts["20A"],
                         counts["CTL"],ctl["NONE"],ctl["NACK"],counts["RDM"],counts["LOOP_WARN"],
                         sum(v for k,v in counts.items() if k.startswith("K14")),counts["K15-loss"],counts["K15Z"],ignored])
        alerts.extend([path.name,n] for n in notes)
        if not rows:
            alerts.append([path.name,"No recognized records"])
    official = f21.official_windows(events, *official_window) if official_window else []
    lat41.apply_metadata(events, metadata)
    out.mkdir(parents=True,exist_ok=True)
    keys = ["source","line","kind"]+sorted(set().union(*(d.keys() for d in events))-{"source","line","kind"})
    save(out/"events.csv",[keys]+[[d.get(k,"") for k in keys] for d in events])
    summary = summarize(events)
    cols = "source kind pid cc target result reason scope metric n P50 P95 P99 max".split()
    save(out/"stats.csv",[cols]+summary)

    # LAT41: preserve original statistics and add segmented output.
    segmented = defaultdict(list)
    for row in events:
        key = (
            row["source"],
            row.get("segment", ""),
            row.get("legacy_epoch", ""),
            row.get("build", ""),
            row.get("cfg", ""),
        )
        segmented[key].append(row)

    segment_stats = []
    coverage = []

    for key, group in segmented.items():
        segment_stats.extend(
            [*key, *row[1:]]
            for row in summarize(group)
        )
        coverage.extend(
            [*key, kind, count]
            for kind, count in sorted(
                Counter(row["kind"] for row in group).items()
            )
        )

    segment_cols = [
        "source", "segment", "legacy_epoch", "build", "cfg"
    ]

    save(
        out/"stats_segments.csv",
        [segment_cols + cols[1:]] + segment_stats,
    )
    save(
        out/"coverage.csv",
        [segment_cols + ["kind", "count"]] + coverage,
    )

    save(
        out/"latency_totals.csv",
        [lat41.HEADER] + lat41.totals(events),
    )
    for name, rows in lat42.tables(events).items():
        save(out/name, rows)
    trace, trace_checks = k18.trace_rows(events)
    if trace:
        save(out/"trace.csv", [["source","snapshot","request","core","index","cycle32","delta_cycles","event","payload28","word","relative_to_core_snapshot_us_at_240mhz","estimated_device_time_us","calibration_sample_width_us"]]+trace)
    intervals = k18.task_intervals(trace)
    if intervals:
        save(out/"task_intervals.csv", [["source","snapshot","request","core","start_index","end_index","task_field","priority_at_switch","start_relative_us","end_relative_us","elapsed_including_interrupts_us"]]+intervals)
    combined = k18.combined_intervals(trace)
    if combined:
        save(out/"combined_intervals.csv", [["source","snapshot","request","core","start_index","end_index","task_field","priority_at_switch","start_relative_us","end_relative_us","elapsed_us","observed_isr_union_us","elapsed_minus_observed_isr_us","qualification"]]+combined)
    interrupts = k18.interrupt_intervals(trace)
    if interrupts:
        save(out/"interrupt_intervals.csv", [["source","snapshot","request","core","start_index","end_index","interrupt_number","observed_depth","start_relative_us","end_relative_us","elapsed_including_nested_us","exit_kind"]]+interrupts)
    alerts.extend(trace_checks)
    save(out/"checks.csv",[["source","check"]]+alerts)
    report = """<!doctype html><html lang="nl"><meta charset="utf-8"><meta name="viewport" content="width=device-width">
<title>ESP-DMX | Latency</title><style>body{margin:4%;font:16px/1.5 system-ui;color:#162e44;background:#f4f7fb}
div{overflow:auto;background:white;border-radius:10px;margin-bottom:24px}table{width:100%;border-collapse:collapse;font-size:14px}
th,td{text-align:left;padding:8px;white-space:nowrap;border-bottom:1px solid #e4eaf3}th{background:#173651;color:white}
tr:hover{background:#ebf4ff}small{color:#146858;font-weight:bold}p{max-width:90ch}summary{cursor:pointer;padding:12px 0;font-weight:bold}details{border-bottom:1px solid #ccd7e0}h2{margin-top:32px}</style>
<small>ESP-DMX • LAT """+esc(VERSION)+"""</small><h1>RDM-responstijden</h1>
<p>Elke rij beschrijft één invoerbestand. Fragmenten kunnen geselecteerd zijn op trage of mislukte antwoorden.
Tel kolommen niet bij elkaar op. Een waarschuwing en een ontbrekend controllerantwoord kunnen dezelfde aanvraag betreffen.
<strong>Geen automatisch verliespercentage of causaliteitsbewijs.</strong> Geselecteerde missers zijn geen representatieve steekproef.
Ontbrekende records of onvolledige vensters kunnen aantallen vertekenen.</p>"""
    report += table(["Bestand","LATE","SETALL","Waarsch.","CTL","CTL NONE","CTL NACK","Vensters","Loopwarn.","K14 (+ex)","K15-lijst","K15Z","Genegeerd"],overview)
    report += (
        "<p>CTL and RDMCTL can represent the same event. "
        "Do not add their counts. Use stats_segments.csv "
        "and latency_totals.csv for segment comparisons.</p>"
    )
    report += "<h2>LAT 0.4.2 outcome tables</h2><p>See response_outcomes.csv, response_failures.csv, deadline_events.csv and controller_outcomes.csv. Observed NO and NONE are not inferred wire losses. Deadline observations from different parser families may overlap. Interrupted captures are excluded from these new tables only.</p>"
    report += k14.report(events, table, stats)
    report += k18.report(events, table)
    if trace:
        report += f"<h2>K17 decoded trace</h2><p>{len(trace)} words in trace.csv; per-core cycle order and relative time assuming 240 MHz; estimated device time from nearest calibration where available; sample width is not a total uncertainty bound; no task attribution.</p>"
    if intervals:
        report += f"<h2>K17 task switch spans</h2><p>{len(intervals)} spans in task_intervals.csv; inclusive of interrupts, not CPU runtime. No extrapolation across missing indices or snapshot boundaries.</p>"
    if interrupts:
        report += f"<h2>K17 interrupt spans</h2><p>{len(interrupts)} matched spans in interrupt_intervals.csv; nested durations overlap; incomplete spans omitted.</p>"
    ctl_extra = Counter((e["source"],e["kind"]) for e in events if e["kind"].startswith("CTL_"))
    if ctl_extra:
        report += "<h2>Controller auxiliary records</h2>"+table(["File","Kind","Count"], [[a,b,n] for (a,b),n in sorted(ctl_extra.items())])
    groups = defaultdict(list)
    for d in events:
        if d["kind"] == "F21":
            groups[(d["source"], d["segment"], d["run"])].append(d)
    if groups:
        streams = defaultdict(list)
        for d in events:
            if d["kind"] == "STREAM":
                streams[(d["source"], d["segment"], d["run"])].append(d)
        run_rows = []
        for key, r in groups.items():
            st = streams[key]
            fps = ""
            if len(st) >= 2 and st[-1]["up_ms"] > st[0]["up_ms"]:
                fps = round(1000 * (st[-1]["frames"]-st[0]["frames"])/(st[-1]["up_ms"]-st[0]["up_ms"]), 3)
            run_rows.append([*key, r[0]["build"], r[0]["cfg"], r[0]["target"], r[0]["up_s"], r[-1]["up_s"], len(r), r[0]["heap"], r[-1]["heap"], min(d["min_heap"] for d in r), len(st), fps])
        report += "<h2>Fix21 meter runs</h2><p>FPS is the observed TX counter delta over the observed stream interval, not RX delivery or a complete target window.</p>" + table(
            ["File", "Segment", "Run", "Build", "Config", "Target s", "First uptime s", "Last uptime s", "Samples", "First heap", "Last heap", "Minimum observed heap", "Stream samples", "Observed TX fps"], run_rows)
    windows = f21.windows(events)
    if windows:
        report += "<h2>Fix21 uptime windows</h2><p>Target is relative to device boot, not the official test start. Boundary-crossing stream intervals are excluded. Heap is sampled current heap, not the lifetime minimum. Missing coverage is not inferred.</p>" + table(["File", "Segment", "Run", "Window", "Target s", "First meter s", "Last meter s", "Meter samples", "Lowest sampled heap", "Stream samples", "TX counter fps"], windows)
    if official_window:
        report += "<h2>Official capture-clock windows</h2><p>Explicit local capture clock: " + esc(str(official_window)) + ". End exclusive. No cross-boundary counter deltas; missing coverage is not inferred. Untimed records are excluded from timed windows.</p>" + table(["File","Segment","Run","Window","First log time","Last log time","Meter samples","Lowest sampled heap","Stream samples","TX counter fps","Directed replies","Directed NONE"], official)
    replies, rounds = f21.rdm_report(events)
    if replies or rounds:
        report += "<h2>Fix21 RDM observations</h2><p>NACK is a reply. NONE is an observed outcome, not necessarily loss. Round counters and individual observations overlap; never add them. Cumulative totals are snapshots.</p>"
        report += table(["File", "Segment", "Run", "Operation", "ACK", "NACK", "NONE", "ACK_TIMER", "ACK_OVERFLOW"], replies)
        report += table(["File", "Segment", "Run", "Round", "Checks", "Fail", "Requests", "No response", "Total requests", "Total no response"], rounds)
    nack, fail = f21.detail_report(events)
    if nack:
        report += "<h2>Fix21 NACK reasons</h2><p>Observed replies; no automatic judgment of protocol correctness.</p>" + table(["File", "Segment", "Run", "Operation", "PID", "Reason", "Count"], nack)
    if fail:
        report += "<h2>Fix21 recurring functional failures</h2><p>Literal test expectations; not proof of responder defects.</p>" + table(["File", "Segment", "Run", "Description", "Count"], fail)
    cumulative = f21.cumulative_report(events)
    if cumulative:
        report += "<h2>Fix21 cumulative counter checks</h2><p>Deltas cover the indicated number of rounds. Gaps are aggregates, not reconstructed individual rounds.</p>" + table(["File", "Segment", "Run", "Round", "Rounds covered", "Delta checks", "Delta fail", "Delta requests", "Delta no response", "Status"], cumulative)
    outcomes = f21.outcome_report(events)
    if outcomes:
        report += "<h2>Fix21 outcome categories</h2><p>Discovery silence is not automatically failure. Directed NONE is an observed missing reply, not a wire-loss measurement. Functional FAIL markers may describe the same request and must not be added to NONE.</p>" + table(["File", "Segment", "Run", "Directed replies", "Directed NONE", "Discovery ACK", "Discovery NONE", "Discovery NACK", "Functional FAIL markers"], outcomes)
    report += "<h2>Controles</h2>"+(table(["Bestand","Signaal"],alerts[:100]) if alerts else "<p>Geen afwijkingen in de uitgevoerde controles. Volledigheid onbekend.</p>")
    if len(alerts) > 100:
        report += f"<p>Eerste 100 van {len(alerts)} controles. Alle meldingen staan in checks.csv.</p>"
    report += """<h2>Tijden in µs</h2><p>Per meetpunt één schaal voor alle bestanden. P50, P95 en P99 zijn waargenomen waarden op de naar boven afgeronde rang.
<strong>n &lt; 100: P99 is het maximum; n &lt; 20: ook P95.</strong> Dit zijn geen schattingen van de volledige populatie.
YES en NO zijn resultaten van de responder. NONE komt van de controller. NACK is een antwoord.</p>
<p>task, start, ready en back zijn tijdstippen vanaf de softwarematige ontvangstobservatie. wait loopt van ontvangstterugkeer tot de componentmutex, inclusief de meetcode. dispatch loopt van de mutex tot handlerstart, return van handlereinde tot terugkeer. without_handler meet de periode van mutex tot terugkeer zonder geregistreerde handler. back omvat ook de verzendaanroep. warning en age zijn foutmetingen. Geen van deze velden meet fysieke TX-start.</p>"""
    for key in ("ready_us","wait_us","task_us","start_us","handler_us","dispatch_us","return_us","without_handler_us","back_us","warning_us","age_us","run_us","mutex_at_us"):
        subset = [r[:8]+r[9:] for r in summary if r[8]==key]
        if subset:
            report += f"<details><summary>{key} · {len(subset)} groepen</summary>"+table(cols[:8]+cols[9:],subset,True)+"</details>"
    details = [[d.get(k,"") for k in ("source","line","req","pid","sub","result","cores","mux","wait_us","ready_us","back_us")] for d in events if d["kind"]=="LATE"]
    if details:
        report += "<h2>LATE en LATE2 · eerste 100</h2>"+table("Bestand Regel Req PID Sub Result Cores Mux Wait Ready Back".split(),details[:100])
    report += "<p>Alle details staan in events.csv. Vensters bevatten ook verkeer waarvoor stilte verwacht is. De kolom Genegeerd telt onbekende of overige tekstregels.</p></html>"
    (out/"report.html").write_text(report,encoding="utf-8")
    print(out/"report.html",len(events),"records,",len(alerts),"checks flagged")
    return bool(events)


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("files",type=Path,nargs="*",help="One UTF-8 capture per file")
    cli.add_argument("--demo",action="store_true")
    cli.add_argument("--out",type=Path,default=Path("lat-report"))
    cli.add_argument("--version",action="version",version=VERSION)
    cli.add_argument("--official-window", nargs=2, metavar=("START", "END"), help="Local HH:MM:SS or YYYY-MM-DDTHH:MM:SS, end exclusive")
    cli.add_argument(
        "--metadata", type=Path,
        help="JSON capture:segment to variant mapping"
    )
    args = cli.parse_args()
    if args.demo == bool(args.files):
        cli.error("Supply either --demo or input files")
    paths = sorted(Path(__file__).resolve().with_name("demo").glob("*.txt")) if args.demo else args.files
    try:
        if any(p.resolve() in {(args.out/q).resolve() for q in ["events.csv","stats.csv","checks.csv","report.html","trace.csv","task_intervals.csv","interrupt_intervals.csv","combined_intervals.csv","stats_segments.csv","coverage.csv","latency_totals.csv"] + lat42.OUTPUTS} for p in paths):
            cli.error("Output would overwrite input")
        if not analyze(paths,args.out,args.official_window,args.metadata):
            raise SystemExit(2)
    except (OSError,ValueError) as exc:
        cli.error(str(exc))
